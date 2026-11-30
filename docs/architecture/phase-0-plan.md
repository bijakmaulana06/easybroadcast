# Phase 0 Plan (approved Rev 2 + 3 final conditions)

Goal: reproducible, secure, verifiable foundation. No Phase 1+ features.

## Decisions

- ADR-01 OBS SDK: no official prebuilt SDK exists. It is built from `OBS-Studio-32.1.2-Sources.tar.gz` with pinned obs-deps/Qt6 `2025-08-23`. Bootstrap (`scripts/setup-obs-sdk.ps1`) and verification (`scripts/verify-obs-sdk.ps1`, real DLL probe) are separate. Plugin work is gated on verification.
- ADR-02 Schemas: JSON Schema Draft 2020-12. Ajv2020 (TS), jsoncons v1.10.0 (C++). nlohmann/json has no schema validation. Shared fixtures run in both.
- ADR-03 IPC: native server, Companion client, protected user-SID DACL, token file, mutual HMAC handshake, signed frames. See `ipc-protocol.md`.
- ADR-04 Transport: Windows Named Pipe implemented; POSIX stub is `NotImplemented`; Linux CI is protocol-only.
- ADR-05 Node `>=24.0.0`; only stable built-ins; `node:sqlite` deferred to Phase 2 behind a storage interface.
- Conditions: server lifecycle/broker trade-off, same-user threat model, SDK build isolation (see `overview.md`).

## External dependencies

| Dependency                                                                                | Version                  | Source                                                                                      | SHA-256                                                          |
| ----------------------------------------------------------------------------------------- | ------------------------ | ------------------------------------------------------------------------------------------- | ---------------------------------------------------------------- |
| OBS Studio sources                                                                        | 32.1.2                   | github.com/obsproject/obs-studio/releases/download/32.1.2/OBS-Studio-32.1.2-Sources.tar.gz  | c6532380c68a75327fe8b551461adeca8f184dcbe4015096251a6de76362a554 |
| obs-deps win x64                                                                          | 2025-08-23               | github.com/obsproject/obs-deps/releases/download/2025-08-23/windows-deps-2025-08-23-x64.zip | 8de229cff6f1981508c0eb646b35e644633a5855787b9f5d3b90ae2aeb87ffc1 |
| obs-deps win x86                                                                          | 2025-08-23               | .../windows-deps-2025-08-23-x86.zip                                                         | fb3c68b75911f292b3206e346053638db1c73605957207445a0a92b33ab5e00a |
| obs-deps Qt6 win x64                                                                      | 2025-08-23               | .../windows-deps-qt6-2025-08-23-x64.zip                                                     | c62e82483bc7c0bf199e8ac3220c66a85a6e8a0cd69a05b6d44f873b830e415f |
| jsoncons                                                                                  | v1.10.0 (commit 9e57e42) | github.com/danielaparker/jsoncons                                                           | c829350a2eece662beb378143e2ab1c1cbb07d703687bf168626665a8a7d8bc1 |
| ajv, typescript (~5.9), vitest (^5.1.2), eslint, typescript-eslint, prettier, @types/node | see package.json         | registry.npmjs.org                                                                          | package-lock.json                                                |

## Tasks

0.1 repo/docs; 0.2 TS tooling; 0.3 contracts+fixtures; 0.4 native core+host+tests; 0.5 SDK bootstrap/verify;
0.6 plugin skeleton; 0.7 companion; 0.8 E2E/security tests; 0.9 CI/docs/sweep.

## Exit criteria

SDK verified by compiled/linked DLL probe; clean build of TS + native + plugin DLL; fixture parity TS/C++;
authenticated E2E round trip; security failure-path suite green; honest platform/docs boundaries.
