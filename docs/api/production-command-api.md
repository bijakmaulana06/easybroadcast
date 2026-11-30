# Production Command API (Phase 1)

All commands are allowlisted in `@easybroadcast/contracts` (`packages/contracts/src/allowlist.ts`) and validated with JSON Schema Draft 2020-12 on both TypeScript (`Ajv2020`) and C++ (`jsoncons`).

## Ready-to-Use CLI

With OBS Studio running and `obs-easybroadcast.dll` loaded:

```bash
npm run build
npm run ctl -- context
npm run ctl -- obs.getPluginStatus
npm run ctl -- scene.list
npm run ctl -- scene.switch "{\"sceneName\":\"Scene\"}"
npm run ctl -- source.setVisibility "{\"sceneName\":\"Scene\",\"sourceName\":\"Camera\",\"visible\":true}"
npm run ctl -- audio.setVolume "{\"sourceName\":\"Mic/Aux\",\"volumeDb\":-6}"
npm run ctl -- audio.setMute "{\"sourceName\":\"Mic/Aux\",\"muted\":true}"
npm run ctl -- output.startRecording
npm run ctl -- output.stopRecording
npm run ctl -- device.list
npm run ctl -- system.getTelemetry
```

## Permission Tiers

| Tier                 | Commands                                                                                                                                                                                                                                                                                         |
| -------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| `READ_ONLY`          | `system.ping`, `system.getStatus`, `obs.getPluginStatus`, `scene.list`, `scene.getActive`, `source.list`, `source.getInfo`, `source.listForScene`, `source.getVisibility`, `audio.listSources`, `audio.getSource`, `audio.listDevices`, `output.getStatus`, `device.list`, `system.getTelemetry` |
| `PRODUCTION_CONTROL` | `scene.switch`, `source.setVisibility`, `audio.setVolume`, `audio.setMute`, `output.startRecording`, `output.stopRecording`, `output.startVirtualCam`, `output.stopVirtualCam`                                                                                                                   |
| `SYSTEM_MUTATION`    | `output.startStreaming`, `output.stopStreaming`                                                                                                                                                                                                                                                  |

## Command Reference

### Base & Telemetry (`READ_ONLY`)

- `system.ping` (`{ echo?: string }` -> `{ pong: true, echo?, serverTimeMs }`)
- `system.getStatus` (`{}` -> `{ service, version, mode, uptimeMs, authenticated: true }`)
- `obs.getPluginStatus` (`{}` -> `{ pluginLoaded, obsVersion, frontendReady, ipcClientsConnected }`)
- `system.getTelemetry` (`{}` -> `{ obsVersion, activeFps, totalRenderedFrames, laggedRenderedFrames, cpuUsagePercent, processResidentBytes, physicalCores, systemTotalMemoryBytes, systemAvailableMemoryBytes }`, nullable per field; standalone mock host returns `null` for OBS-only fields)

### Scene Controller

- `scene.list` (`{}` -> `{ activeSceneName, previewSceneName, studioMode, scenes[] }`)
- `scene.getActive` (`{}` -> `{ name, uuid, itemCount, transitionName, transitionDurationMs }`)
- `scene.switch` (`{ sceneName? | sceneUuid? }` -> `{ previousSceneName, activeSceneName, activeSceneUuid, verified: true }`) — post-verified via `scene.getActive`.

### Source Controller

- `source.list` (`{}` -> `{ sources[] }`)
- `source.getInfo` (`{ sourceName? | sourceUuid? }` -> `{ ...SourceSummary, width, height, configuredDeviceId }`)
- `source.listForScene` (`{ sceneName? | sceneUuid? }` -> `{ sceneName, sceneUuid, items[] }`)
- `source.getVisibility` (`{ sceneName, sourceName? | sceneItemId? }` -> `{ sceneName, sceneItemId, sourceName, visible }`)
- `source.setVisibility` (`{ sceneName, sourceName? | sceneItemId?, visible }` -> `{ sceneName, sceneItemId, sourceName, visible, verified: true }`) — post-verified via `source.getVisibility`.

### Audio Controller

- `audio.listSources` (`{}` -> `{ sources[] }` with `volumeMul`, `volumeDb`, `muted`, `deviceAvailable`, and `meter` snapshot)
- `audio.getSource` (`{ sourceName? | sourceUuid? }` -> `AudioSourceInfo`)
- `audio.setVolume` (`{ sourceName? | sourceUuid?, volumeMul? | volumeDb? }` -> `{ name, uuid, volumeMul, volumeDb, verified: true }`) — post-verified via `audio.getSource`.
- `audio.setMute` (`{ sourceName? | sourceUuid?, muted }` -> `{ name, uuid, muted, verified: true }`) — post-verified via `audio.getSource`.
- `audio.listDevices` (`{}` -> `{ inputDevices[], outputDevices[] }`)

### Output Controller

- `output.getStatus` (`{}` -> `{ streaming, recording, virtualCam }`)
- `output.startStreaming` / `output.stopStreaming` (`{}` -> `{ active, verified: true, totalFrames }`) — rejects duplicate state with `CONFLICT_STATE`; rejects unconfigured streaming service with `TARGET_UNAVAILABLE`; post-verified via `output.getStatus`.
- `output.startRecording` / `output.stopRecording` (`{}` -> `{ active, verified: true, outputPath, lastRecordingPath }`) — rejects duplicate state with `CONFLICT_STATE`; post-verified via `output.getStatus`.
- `output.startVirtualCam` / `output.stopVirtualCam` (`{}` -> `{ active, verified: true }`) — rejects duplicate state with `CONFLICT_STATE`; post-verified via `output.getStatus`.

### Device Detection

- `device.list` (`{}` -> `{ osDevices[], obsConfiguredDevices[] }`) — distinguishes OS-enumerated devices (`AVAILABLE`) from OBS-configured sources (`AVAILABLE | UNAVAILABLE | UNSUPPORTED`).

## Signed `obs.event` Types

Server-pushed signed event envelopes (`command: "obs.event"`) validate against `obs-event.schema.json`:
`scene.changed`, `scene.listChanged`, `source.changed`, `source.visibilityChanged`, `audio.volumeChanged`, `audio.muteChanged`, `output.streamingStarted`, `output.streamingStopped`, `output.recordingStarted`, `output.recordingStopped`, `output.virtualCamStarted`, `output.virtualCamStopped`, `device.availabilityChanged`, `obs.exiting`.

## Error Codes

`OBS_NOT_CONNECTED`, `COMMAND_NOT_ALLOWED`, `INVALID_SCHEMA`, `PERMISSION_DENIED`, `TARGET_NOT_FOUND`, `TARGET_UNAVAILABLE`, `CONFLICT_STATE`, `STATE_VERIFICATION_FAILED`, `EXECUTION_CANCELLED`, `REQUEST_TIMEOUT`, `UNSUPPORTED_OPERATION`, `UNAUTHORIZED`, `REPLAY_DETECTED`, `TIMESTAMP_OUT_OF_RANGE`, `PROTOCOL_ERROR`, `CONNECTION_CLOSED`, `INTERNAL_ERROR`.
