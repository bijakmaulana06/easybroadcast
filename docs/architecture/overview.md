# EasyBroadcast Architecture Overview (Phase 0)

## Layers

```
 Dashboard / UI (future)         -- not in Phase 0
        |
 Companion Service (TypeScript)  -- services/companion  (persistent, runs without OBS)
        |  authenticated Named Pipe (client side)
 Native core (C++)               -- native/core (platform-independent protocol + Win32 transport)
        |
 OBS plugin adapter (C++)        -- native/obs-plugin (links libobs + obs-frontend-api)
        |
 OBS Studio 32.1.2               -- production engine
```

Contracts (`packages/contracts`) are the single source of truth: JSON Schema
Draft 2020-12 validated by Ajv (TS) and jsoncons (C++), with shared fixtures
proving identical accept/reject behaviour.

## IPC server lifecycle (ADR-03 / Condition 1)

### Dependency introduced

The native component (OBS plugin, or `easybroadcast_native_host.exe` in tests) is the
Named Pipe **server** and owns `%LOCALAPPDATA%\EasyBroadcast\run\ipc-session.json`.
Consequence: **the IPC channel exists only while OBS (or the native host) is running.**
The Companion Service is the Named Pipe **client** and is the persistent component.

### States and behaviour

| Situation                          | Behaviour                                                                                                                                                                                                                                |
| ---------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Companion starts, OBS not running  | Companion starts normally. State `DISCONNECTED` (reason `OBS_NOT_RUNNING`). OBS-targeted calls fail fast with `OBS_NOT_CONNECTED`. Companion keeps retrying with bounded backoff.                                                        |
| OBS starts                         | Plugin creates a fresh `sessionId` + 256-bit secret, creates the pipe (`FILE_FLAG_FIRST_PIPE_INSTANCE`), atomically writes the token file. Companion's next retry re-reads the token file, connects, handshakes -> `AUTHENTICATED`.      |
| Mid-session disconnect / OBS crash | Kernel closes the pipe handles. Companion sees EOF/reset (or 45 s idle timeout), rejects all pending requests with `CONNECTION_CLOSED`, resets sequence counters, enters `RECONNECTING`.                                                 |
| Stale token file left by crash     | Companion treats connect failure (`ENOENT`/`ECONNREFUSED`) or handshake failure as stale; it **re-reads the token file on every attempt** and never caches a dead `sessionId`/secret. On next OBS start the file is atomically replaced. |
| Reconnect policy                   | Exponential backoff: base 250 ms, x2, max 2000 ms, +/-20 % jitter.                                                                                                                                                                       |
| Graceful OBS shutdown              | Server stops accepting, disconnects client, overwrites token file with zeros, deletes it, joins worker thread within a 2000 ms bound so OBS exit never blocks.                                                                           |

### Topology trade-off evaluation (selected topology unchanged)

|                                                                                      | A. OBS plugin = server (**selected**)   | B. Companion = server                                                          | C. Separate native broker              |
| ------------------------------------------------------------------------------------ | --------------------------------------- | ------------------------------------------------------------------------------ | -------------------------------------- |
| Pipe ACL control (`CreateNamedPipeW`: protected DACL, first-instance, reject-remote) | Yes, native                             | No: Node/libuv `net.listen` does not expose these; needs a custom native addon | Yes, native                            |
| Pipe available while OBS is off                                                      | No                                      | Yes                                                                            | Yes                                    |
| Extra processes                                                                      | None                                    | None                                                                           | +1 daemon to supervise/update          |
| Hops                                                                                 | 1                                       | 1                                                                              | 2 (Companion -> Broker -> OBS)         |
| Crash cleanup                                                                        | Kernel frees pipe with OBS              | Companion owns lifetime                                                        | Broker lifetime to manage; orphan risk |
| Multi-client (dashboard + companion + tools)                                         | Single authenticated session in Phase 0 | Single                                                                         | Natural fit                            |

**Decision:** Option A is retained for Phase 0. A broker would better support an
always-on dashboard plus Companion across OBS restarts, but at the cost of a third
supervised process and an extra hop. `ITransport` and the platform-independent
`easybroadcast_core` keep migration to Option C possible; **any such change requires a
documented review and approval** and is not made silently.

## Same-user threat model (Condition 2)

**Protects against**

- Other local Windows users (protected DACL `D:P(A;;GA;;;SY)(A;;GA;;;<UserSid>)` on pipe, run directory, and token file).
- Remote / SMB clients (`PIPE_REJECT_REMOTE_CLIENTS`, no Everyone/Network ACEs).
- Pipe-name squatting (`FILE_FLAG_FIRST_PIPE_INSTANCE`).
- Unauthenticated local probes, accidental corruption, replay of captured traffic, malformed or oversized frames, and non-allowlisted commands (mutual HMAC handshake, nonce replay cache, per-frame monotonic `seq` + MAC, schema validation, allowlist).

**Does NOT protect against**

- **A malicious process running under the same Windows user account** (or Administrator/SYSTEM). Such a process can read the token file, satisfy the ACL, and inspect/inject into user-owned processes. The IPC layer provides multi-user, network, and protocol-integrity isolation — **not same-user malware sandboxing**.
- Secrets in the token file are protected by file ACLs only, not encrypted at rest in Phase 0. (Production secrets such as stream keys must use OS credential facilities in later phases.)

## Transport abstraction (ADR-04)

Protocol, framing, handshake, crypto, validation, and dispatch are OS-independent.
Windows Named Pipe is the only implemented transport. The POSIX transport is an
explicit `NotImplemented` stub; CI does not claim Unix Domain Socket coverage.
