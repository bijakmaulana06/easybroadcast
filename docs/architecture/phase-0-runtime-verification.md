# Phase 0 Live OBS Studio 32.1.2 Runtime Verification Report

**Date:** 2026-11-30  
**Branch:** `feature/phase-0-foundation`  
**Host:** Windows x64 (`OBS Studio 32.1.2`, `Node.js v26.12.1`)

## Staging Location

Staged via `scripts/stage-obs-plugin.ps1`:

- `C:\ProgramData\obs-studio\plugins\obs-easybroadcast\bin\64bit\obs-easybroadcast.dll`
- `C:\ProgramData\obs-studio\plugins\obs-easybroadcast\data\locale\en-US.ini`
- `C:\ProgramData\obs-studio\plugins\obs-easybroadcast\data\schemas\*.schema.json` (12 schema files)

## Automated Runtime Lifecycle Test (`node scripts/verify-obs-runtime.mjs`)

1. **Pre-flight:** Confirmed no `obs64.exe` running, `.sentinel` empty, no `%LOCALAPPDATA%\EasyBroadcast\run\ipc-session.json`, and `0` `easybroadcast` Named Pipes.
2. **Phase A (OBS Offline):** `ObsConnectionSupervisor` started while OBS was not running -> transitioned to `DISCONNECTED` (`reason: OBS_NOT_RUNNING`); `supervisor.ping()` rejected immediately with `OBS_NOT_CONNECTED`.
3. **Phase B (OBS Launch #1, PID `18184`):**
   - `obs64.exe` launched with `cwd=C:\Program Files\obs-studio\bin\64bit`, `--disable-updater --disable-missing-files-check`.
   - Companion automatically discovered `ipc-session.json` (`sessionId=912d5c2b-4566-495f-85cc-62222412b568`), connected to `\\.\pipe\easybroadcast-ipc-v1-47190b0f325e8f73`, and completed mutual HMAC-SHA256 authentication (`state=AUTHENTICATED`).
   - Verified live responses: `system.ping` (`pong=true`, `echo='obs-live-run-1'`), `system.getStatus` (`mode='obs-plugin'`, `authenticated=true`), `obs.getPluginStatus` (`pluginLoaded=true`, `obsVersion='32.1.2'`, `frontendReady=true`, `ipcClientsConnected=1`).
4. **Phase C (Graceful Shutdown #1):**
   - Closed OBS cleanly via `CloseMainWindow()` (`WM_CLOSE`), exit code `0`, `.sentinel` cleared.
   - `ipc-session.json` securely deleted, `0` `easybroadcast` Named Pipes remaining.
   - Companion transitioned to `RECONNECTING` and rejected `ping()` with `OBS_NOT_CONNECTED`.
5. **Phase D (OBS Restart #2, PID `5308` & Final Shutdown):**
   - Second OBS instance rotated `sessionId` (`0cc15249-c416-4ea9-b9e6-ecb7c2a7ed75`).
   - Same `ObsConnectionSupervisor` instance automatically re-read the new token, re-authenticated, and verified `ping('obs-live-run-2')` and `getPluginStatus()` (`obsVersion='32.1.2'`, `frontendReady=true`).
   - Closed OBS #2 via `CloseMainWindow()` (exit code `0`), verified token deletion, `0` pipes remaining, `.sentinel` empty, and `supervisor.stop()` -> `STOPPED`.

## OBS Studio 32.1.2 Log Evidence

- **Run #1 (`C:\Users\bijak\AppData\Roaming\obs-studio\logs\2026-11-30 07-00-44.txt`):**
  - `07:00:53.128: OBS 32.1.2 (64-bit, windows)`
  - `07:00:59.933: [obs-easybroadcast] listening on \\.\pipe\easybroadcast-ipc-v1-47190b0f325e8f73`
  - `07:00:59.934:   Loaded Modules:` -> `obs-easybroadcast.dll`
  - `07:01:05.068: ==== Shutting down ==================================================`
  - `07:01:05.382:      ┃ ┣obs_init_module(obs-easybroadcast.dll): 182.704 ms`
- **Run #2 (`C:\Users\bijak\AppData\Roaming\obs-studio\logs\2026-11-30 07-01-05.txt`):**
  - `07:01:06.956: OBS 32.1.2 (64-bit, windows)`
  - `07:01:08.466: [obs-easybroadcast] listening on \\.\pipe\easybroadcast-ipc-v1-47190b0f325e8f73`
  - `07:01:08.466:   Loaded Modules:` -> `obs-easybroadcast.dll`
  - `07:01:13.039: ==== Shutting down ==================================================`
  - `07:01:13.356:      ┃ ┣obs_init_module(obs-easybroadcast.dll): 34.457 ms`

Zero initialization, runtime, or shutdown errors or warnings were logged for `obs-easybroadcast`.
