# EasyBroadcast

AI-assisted broadcasting workflow system built around OBS Studio.

> **Status: Phase 0 (Foundation).** Only the build foundation, contracts, and an
> authenticated native <-> companion IPC prototype exist. No production features yet.

## Layout

| Path                 | Purpose                                                                       |
| -------------------- | ----------------------------------------------------------------------------- |
| `packages/contracts` | Canonical JSON Schemas (Draft 2020-12), TS types, validators, shared fixtures |
| `services/companion` | TypeScript local companion service (IPC client)                               |
| `native/core`        | Platform-independent C++ protocol core + Windows Named Pipe transport         |
| `native/host`        | Standalone native IPC host used for E2E verification                          |
| `native/obs-plugin`  | OBS plugin adapter (skeleton)                                                 |
| `native/sdk-probe`   | Real DLL probe used to verify the OBS SDK                                     |
| `scripts`            | Build / SDK bootstrap / verification scripts                                  |
| `docs`               | Architecture and developer documentation                                      |

See [docs/development/setup.md](docs/development/setup.md) and
[docs/architecture/overview.md](docs/architecture/overview.md).

## License note

EasyBroadcast links `libobs` (GPL-2.0-or-later) when built as an OBS plugin; the
plugin binary must be distributed under GPL-2.0-or-later compatible terms. A final
license decision is pending project owner review.
