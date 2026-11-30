# Phase 1 Verification Report

**Branch:** `feature/phase-1-production-command-engine`  
**Base Commit:** `128f254c6a0df5fbe7cd5eb041af2e5e354bbc64` (verified Phase 0)  
**Host:** Windows x64 (`OBS Studio 32.1.2`, `Node.js v26.12.1`, MSVC 14.51 `/W4 /WX`, WSL2 GCC 15.2.0 `-std=c++20 -Werror`)

## Verification Summary Matrix

| Suite                    | Scope                                                                                                        | Command                                | Result                  |
| ------------------------ | ------------------------------------------------------------------------------------------------------------ | -------------------------------------- | ----------------------- |
| Format & Lint            | All TS/JS/JSON/MD workspaces                                                                                 | `npm run format:check && npm run lint` | Passed (0 errors)       |
| TypeScript Build         | `packages/contracts` + `services/companion`                                                                  | `npm run build`                        | Passed                  |
| Vitest Unit Tests        | 64 contracts + 7 Phase 0 + 5 Phase 1 tests                                                                   | `npm test`                             | 76/76 passed            |
| Windows Native Build     | Core, Host, 6 Tests, `obs-easybroadcast.dll`                                                                 | `scripts/build-native.ps1 -Plugin`     | Passed (`/W4 /WX`)      |
| Windows CTest            | `crypto`, `frame_codec`, `contract_fixtures`, `handshake_dispatcher`, `production_backend`, `win32_security` | `scripts/test-native.ps1`              | 6/6 passed              |
| Linux GCC C++20          | 5 POSIX-portable C++ suites (`-Wall -Wextra -Wpedantic -Werror`)                                             | WSL2 `g++ 15.2.0`                      | 5/5 passed (245 checks) |
| Phase 0 IPC Security E2E | Named Pipe handshake, attacks, reconnect                                                                     | `npm run test:e2e`                     | Passed                  |
| Phase 1 Engine E2E       | All 7 modules, events, conflicts, crash -> `STALE` -> reconnect, `--fail-stream-start`                       | `npm run test:e2e:phase1`              | Passed                  |
| Live OBS 32.1.2 Phase 0  | Real `obs64.exe` load/unload, pipe/token cleanup, restart                                                    | `node scripts/verify-obs-runtime.mjs`  | Passed                  |
| Live OBS 32.1.2 Phase 1  | Isolated profile/collection on real `obs64.exe`                                                              | `npm run test:obs:phase1`              | Passed                  |

## Live OBS Studio 32.1.2 Phase 1 Evidence

Verified against `C:\Program Files\obs-studio\bin\64bit\obs64.exe` (`32.1.2`) with staged `C:\ProgramData\obs-studio\plugins\obs-easybroadcast\bin\64bit\obs-easybroadcast.dll` and 40 contract schemas:

- **Plugin & Frontend:** `pluginLoaded=true`, `obsVersion="32.1.2"`, `frontendReady=true`.
- **Scenes & Events:** Listed `Main Scene` & `Secondary Scene`, switched both ways (`verified: true`), received signed `scene.changed` event, rejected missing scene with `TARGET_NOT_FOUND`.
- **Sources & Visibility:** Listed `Test Color` (`color_source_v3`), inspected metadata, toggled visibility `false -> true` with post-toggle verification.
- **Audio & Devices:** Enumerated real Windows WASAPI endpoints (`15` input, `11` output), set `-6 dB` volume, toggled mute `true -> false`, and detected `"Missing Mic"` (`nonexistent-device-phase1-id`) as `UNAVAILABLE` in `device.list`.
- **Outputs:**
  - Recording started, rejected duplicate `startRecording` with `CONFLICT_STATE`, stopped, and wrote a non-empty `.mkv` file on disk.
  - Virtual Camera started, rejected duplicate `startVirtualCam` with `CONFLICT_STATE`, and stopped cleanly.
  - Unconfigured `startStreaming` failed cleanly with `TARGET_UNAVAILABLE` without broadcasting externally.
- **System Telemetry & Context Monitor:** Reported `AVAILABLE` FPS/CPU/resident memory (`~30 fps`, `~530 MB`), `UNSUPPORTED` for `gpuUsagePercent`, transitioned all `AVAILABLE` fields to `STALE` on OBS exit, removed `ipc-session.json` and Named Pipe, and left zero `.sentinel` crash files.

## Known Scope & Limitations

- `telemetry.gpuUsagePercent` is reported as `UNSUPPORTED` because the OBS C API does not expose cross-vendor GPU utilization.
- Linux CI covers TypeScript and C++20 protocol/crypto/contract/production-backend parity only; POSIX Unix Domain Socket transport (`unix_socket_server_stub.cpp`) remains a stub for a later phase.
- `test:obs:phase1` requires a desktop session with OBS Studio 32.1.2 installed and is executed locally rather than on headless GitHub Actions runners.
