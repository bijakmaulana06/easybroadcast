# IPC Protocol v1.0 (Phase 0)

## Transport

- Windows: Named Pipe `\\.\pipe\easybroadcast-ipc-v1-<16 hex of SHA-256(UserSid)>` (overridable for tests).
- Server = native component (`CreateNamedPipeW`): `PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE`, `PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS`, `nMaxInstances = 2`.
- Security descriptor: `D:P(A;;GA;;;SY)(A;;GA;;;<UserSid>)` (protected; SYSTEM + current user only).
- Client = Companion (`node:net`).

## Token file

`%LOCALAPPDATA%\EasyBroadcast\run\ipc-session.json` (directory override for tests):
`{ "protocolVersion":"1.0", "sessionId":"<uuid>", "pipeName":"...", "secretHex":"<64 hex>", "createdAtMs":<int> }`.

- Directory and file carry protected DACLs (SYSTEM + user). Reparse points are rejected on both sides.
- Written atomically: temp file -> `MoveFileExW(MOVEFILE_REPLACE_EXISTING)`.
- Removed (zeroed then deleted) on graceful shutdown. May be stale after a crash; clients must not trust it without a successful handshake.

## Framing

`uint32 big-endian length` + UTF-8 JSON. Length is validated when the 4 header bytes arrive, before any payload allocation.
Pre-auth: 1..16384 bytes. Post-auth: 1..1048576 bytes. Reassembly handles split headers, split bodies, and coalesced frames.

## Handshake (mutual HMAC-SHA256)

```
Client                                     Server
connect  ------------------------------->  AWAITING_HELLO (3000 ms deadline)
auth.hello{sessionId,clientNonce,ts} ---->  check schema, version, sessionId, |now-ts|<=30s,
                                            clientNonce not in replay cache(1024/60s)
<------ auth.challenge{serverNonce,ts,serverProof}
verify serverProof (constant time)
auth.authenticate{...,clientProof} ------>  verify nonces, ts, clientProof
<------ auth.authenticated (SignedFrame s2c seq=1)   AUTHENTICATED, txSeq=1, rxSeq=1
```

K = 32 bytes from `secretHex`.

- `serverProof = hex(HMAC(K, "eb-v1|srv|"+sessionId+"|"+clientNonce+"|"+serverNonce+"|"+serverTimestampMs))`
- `clientProof = hex(HMAC(K, "eb-v1|cli|"+sessionId+"|"+clientNonce+"|"+serverNonce+"|"+clientAuthTimestampMs))`
- `frameMac   = hex(HMAC(K, "eb-v1|msg|"+sessionId+"|"+clientNonce+"|"+serverNonce+"|"+direction+"|"+seq+"|"+envelopeJson))`

`auth.authenticated` is sent as the **first** signed frame (`direction="s2c"`, `seq=1`) so the client cryptographically verifies server acceptance; the client's `rxSeq` advances to `2` for the first command response while `txSeq` starts at `1`. Every subsequent frame is a signed frame `{ seq, direction, envelopeJson, mac }`.
The MAC covers the exact `envelopeJson` string, avoiding JSON canonicalization differences.
`seq` must equal the expected next value per direction.

## Failure behaviour

| Condition                                         | Result                                                             |
| ------------------------------------------------- | ------------------------------------------------------------------ |
| Command before handshake                          | `UNAUTHORIZED`, disconnect                                         |
| Bad schema / oversize / zero-length frame         | `INVALID_SCHEMA` or `PROTOCOL_ERROR`, disconnect                   |
| Wrong sessionId / bad proof                       | `UNAUTHORIZED`, disconnect                                         |
| Replayed clientNonce                              | `REPLAY_DETECTED`, disconnect                                      |
| Timestamp outside +/-30 s                         | `TIMESTAMP_OUT_OF_RANGE`, disconnect                               |
| Bad frame MAC / seq replay or gap                 | disconnect                                                         |
| Handshake not complete in 3000 ms                 | disconnect                                                         |
| Partial frame stalled 5000 ms                     | disconnect                                                         |
| No traffic 45000 ms (client pings every 15000 ms) | disconnect                                                         |
| Second client while a session is active           | `CONNECTION_LIMIT_EXCEEDED`, disconnect (first session unaffected) |
| Authenticated, command not allowlisted            | `COMMAND_NOT_ALLOWED` response, session stays up                   |
| Request unanswered 5000 ms                        | caller gets `REQUEST_TIMEOUT`                                      |

## Threat model

See [overview.md](overview.md#same-user-threat-model-condition-2). The token and ACL protect
against other local users and remote clients; they do **not** protect against malicious
processes under the same Windows user.
