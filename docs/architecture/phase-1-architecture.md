# Phase 1 Architecture — Production Command Engine

## Overview

Phase 1 builds a deterministic, contract-validated production control engine on top of the Phase 0 authenticated Named Pipe IPC foundation. AI planning/workflows remain intentionally excluded; every command is schema-validated, target-checked, permission-checked, executed, and post-verified against OBS state.

```mermaid
flowchart LR
  CLI["Companion CLI / Caller"] --> Engine["CommandEngine (7-Stage Pipeline)"]
  Engine --> Policy["PermissionPolicyEvaluator"]
  Engine --> Logger["BoundedExecutionLogger (Ring Buffer)"]
  Engine --> Controllers["Domain Controllers<br/>(Scene, Source, Audio, Output, Device)"]
  Monitor["SystemContextMonitor<br/>(AVAILABLE|UNAVAILABLE|UNSUPPORTED|STALE)"] --> Engine
  Controllers --> Sup["ObsConnectionSupervisor<br/>(CommunicationState + Stale Session Check)"]
  Sup <-->|"HMAC-SHA256 Signed Frames<br/>(Windows Named Pipe)"| Pipe["NamedPipeServer (C++20)"]
  Pipe --> Backend["ObsProductionBackend"]
  Backend -->|"obs_queue_task(OBS_TASK_UI)"| OBS["OBS Studio 32.1.2 (libobs + frontend API)"]
  OBS -->|"Signals & Frontend Events"| Backend
  Backend -->|"obs.event"| Pipe
```

## Unified Command Engine (`services/companion/src/engine/`)

Every command executed via `CommandEngine.execute()` / `executeOrThrow()` traverses 7 deterministic stages:

1. `REQUEST`: Allocates `commandId` + `correlationId` and checks `AbortSignal`.
2. `SCHEMA_VALIDATION`: Verifies `isAllowlistedCommand(command)` (`25` commands), validates request payload with `ContractValidator` (Ajv Draft 2020-12), and resolves the handler from `CommandRegistry`.
3. `TARGET_VALIDATION`: Ensures `ObsConnectionSupervisor` is `AUTHENTICATED` and executes command-specific pre-flight checks (`validateTarget`: scene/source existence, duplicate active/inactive output conflict detection).
4. `PERMISSION_CHECK`: Evaluates `PermissionPolicyEvaluator` against `READ_ONLY`, `PRODUCTION_CONTROL`, and `SYSTEM_MUTATION` tiers plus explicit `allowedCommands`/`deniedCommands`.
5. `EXECUTION`: Invokes the native IPC call with bounded `timeoutMs`, `correlationId`, and `AbortController` cancellation.
6. `STATE_VERIFICATION`: Validates the response against the contract schema and runs `verifyState` read-backs (active scene check, scene item visibility check, audio volume/mute check, output active/stopped check).
7. `RESPONSE`: Records a `CommandExecutionRecord` in `BoundedExecutionLogger` (default 500 entries) and returns structured `CommandResult`.

## Upgraded Communication Layer (`services/companion/src/ipc/` & `runtime/`)

- `ObsIpcClient` supports caller-supplied `correlationId`, per-request `timeoutMs`, `AbortSignal` cancellation (`EXECUTION_CANCELLED`), `onSocketConnected` callbacks, and validates incoming `obs.event` frames against `obs-event.schema.json`.
- `ObsConnectionSupervisor` preserves `state` compatibility (`DISCONNECTED | CONNECTING | AUTHENTICATED | RECONNECTING | STOPPED`) while exposing granular `connectionState` (`DISCONNECTED | CONNECTING | AUTHENTICATING | CONNECTED | RECONNECTING | ERROR`), `activeSessionId`, `lastError`, `obsEvent` forwarding, and `checkStaleSession()` (detecting rotated/removed `ipc-session.json`).

## Domain Controllers & System Context Monitor

- **Controllers (`services/companion/src/controllers/`):** `SceneController`, `SourceController`, `AudioController`, `OutputController`, `DeviceController` + `registerSystemCommands`.
- **Context Monitor (`services/companion/src/context/systemContextMonitor.ts`):** Maintains `UnifiedProductionContext` with per-field `FieldAvailability` (`AVAILABLE | UNAVAILABLE | UNSUPPORTED | STALE`).
  - Uses real-time signed `obs.event` pushes for immediate domain updates plus bounded fallback polling (`pollIntervalMs`, default `2000 ms`).
  - `gpuUsagePercent` is explicitly `UNSUPPORTED` (OBS C API does not expose cross-vendor GPU utilization).
  - On disconnect or `obs.exiting`, all `AVAILABLE` fields transition immediately to `STALE` while retaining their last known value and `updatedAtMs`.
  - `refreshAll()` deduplicates concurrent refreshes via an in-flight promise and runs `refreshDevices()` after fast domain queries so cold DirectShow driver scans do not stall `scene.list` or `output.getStatus`.

## Native OBS Plugin Threading & Lifecycle (`native/obs-plugin/src/`)

- **RAII Ownership (`obs_raii.hpp`):** `ObsSourceRef`, `ObsOutputRef`, `ObsDataRef`, `ObsPropertiesRef`, `ObsFrontendSourceList`, and `ObsBfreeDeleter` guarantee leak-free `libobs` resource release on all paths.
- **UI Thread Marshalling:** Frontend/scene/output calls marshal onto OBS's UI thread via `obs_queue_task(OBS_TASK_UI, ...)` with a 50ms shutdown-aware wait loop (`2500 ms` total bound).
- **Volmeter Lock Ordering:** `ObsProductionBackend::destroyAllVolmeters()` swaps `volmeters_` into a local map under `meterMutex_` and calls `obs_volmeter_remove_callback` / `obs_volmeter_detach_source` / `obs_volmeter_destroy` with **no** mutex held, eliminating ABBA lock-order inversion with `onVolmeterData` on OBS's audio thread.
- **Pre-`ClearSceneData` Shutdown:** OBS Studio's `OBSBasic::closeWindow()` fires `OBS_FRONTEND_EVENT_SCRIPTING_SHUTDOWN` **before** `ClearSceneData()` drains `obs_wait_for_destroy_queue()` and before `OBS_FRONTEND_EVENT_EXIT`. Stopping `ObsProductionBackend` and `NamedPipeServer` on `OBS_FRONTEND_EVENT_SCRIPTING_SHUTDOWN` (with `OBS_FRONTEND_EVENT_SCENE_COLLECTION_CLEANUP` detaching volmeters on collection switches) ensures OBS shuts down cleanly with zero orphan source references.
- **Device Discovery:** Audio commands call `collectAudioOsDevices()` (`Win32 IMMDeviceEnumerator` + `wasapi_*` properties, ~5 ms). Full `device.list` merges audio devices with non-intrusive Win32 `ICreateDevEnum` + `IMoniker::BindToStorage(IID_IPropertyBag)` enumeration (`win32-dshow`), avoiding `obs_get_source_properties("dshow_input")` / `BindToObject` so third-party DirectShow filter DLLs are never loaded into `obs64.exe` during enumeration.
