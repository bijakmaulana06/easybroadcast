# Developer Setup (Phase 0)

## Prerequisites (Windows x64)

- **Node.js `>= 24.0.0`** and **npm `>= 10.8.0`** (enforced via `package.json` `engines` and `.npmrc` `engine-strict=true`).
  - Phase 0 uses only Stability-2 Node built-ins (`node:crypto`, `node:net`, `node:fs`, `node:path`, `node:events`).
  - `node:sqlite` is intentionally **deferred to Phase 2** behind a storage interface pending stability/concurrency testing.
- **Visual Studio 2022 (17) or Visual Studio 2026 (18) / Build Tools** with:
  - `MSVC v14x x64/x86 build tools` (OBS builds a small x86 helper target alongside x64 `libobs`)
  - **Windows SDK `>= 10.0.20348.0`** (verified on `10.0.26100.0`)
  - Bundled CMake (`>= 3.28`) & Ninja
- **OBS Studio `32.1.2`** (for runtime testing; plugin SDK is built into `.deps/obs-sdk` from official sources).
- **PowerShell note:** On systems where PowerShell blocks `.ps1` shims (`npm.ps1`), invoke `npm.cmd` / `npx.cmd` in PowerShell, and run repo `.ps1` scripts with `powershell.exe -NoProfile -ExecutionPolicy Bypass -File <script>`.

## 1. TypeScript Setup & Checks

```cmd
npm.cmd install
npm.cmd run format:check
npm.cmd run lint
npm.cmd run build
npm.cmd test
```

## 2. Native C++ Core, Host, & CTest (No OBS SDK Required)

```cmd
powershell.exe -NoProfile -ExecutionPolicy Bypass -File scripts/build-native.ps1
powershell.exe -NoProfile -ExecutionPolicy Bypass -File scripts/test-native.ps1
```

## 3. OBS Studio 32.1.2 SDK Bootstrap & Verification Gate

1. **Bootstrap** (downloads verified OBS `32.1.2` sources + `obs-deps`/`qt6` `2025-08-23` into `.deps/obs-sdk-work` and installs `--component Development` into `.deps/obs-sdk`):

```cmd
powershell.exe -NoProfile -ExecutionPolicy Bypass -File scripts/setup-obs-sdk.ps1
```

2. **Verify** (read-only check + compiles/links real `obs-sdk-probe.dll` and checks `dumpbin` headers/exports/imports):

```cmd
powershell.exe -NoProfile -ExecutionPolicy Bypass -File scripts/verify-obs-sdk.ps1
```

3. **Build `obs-easybroadcast.dll`** alongside core & host:

```cmd
powershell.exe -NoProfile -ExecutionPolicy Bypass -File scripts/build-native.ps1 -Plugin
```

## 4. Live Native-Companion E2E & Security Suite

```cmd
npm.cmd run test:e2e
```

Spawns `build/native/bin/easybroadcast_native_host.exe` and exercises offline `OBS_NOT_CONNECTED` fail-fast, mutual HMAC authentication, rotated-token crash recovery, concurrent session limits, replay/skew/tamper/oversize/timeout rejections, and command allowlisting.

## Known Phase 0 Limitations

- **Windows-only transport:** Windows Named Pipe is implemented; POSIX Unix Domain Socket returns `NotImplemented` / `UnsupportedTransportError`.
- **Single active session:** `NamedPipeServer` permits at most 1 authenticated session (`CONNECTION_LIMIT_EXCEEDED` for concurrent probes).
- **No OBS production features yet:** `obs-easybroadcast.dll` is a lifecycle + IPC status skeleton only (`obs.getPluginStatus`); scene/source/audio/output controls belong to Phase 1.
- **Same-user boundary:** Token file & pipe ACLs protect against other local users and remote clients, not malicious processes running under the same Windows user account.
