import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { existsSync, mkdtempSync, rmSync } from 'node:fs';
import net from 'node:net';
import { tmpdir } from 'node:os';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import {
  ContractValidator,
  PRE_AUTH_MAX_FRAME_BYTES,
  PROTOCOL_VERSION,
  clientProofInput,
  frameMacInput,
  hmacHex,
  randomHex,
  secretFromHex,
} from '../packages/contracts/dist/index.js';
import {
  LengthPrefixedFrameDecoder,
  ObsConnectionSupervisor,
  WindowsNamedPipeTransport,
  encodeLengthPrefixedFrame,
  readSessionToken,
} from '../services/companion/dist/index.js';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const hostExe = join(root, 'build', 'native', 'bin', 'easybroadcast_native_host.exe');
const schemasDir = join(root, 'packages', 'contracts', 'schemas');

if (process.platform !== 'win32') {
  console.error('[e2e] Windows Named Pipe E2E is Windows-only.');
  process.exit(1);
}
if (!existsSync(hostExe)) {
  console.error(`[e2e] Native host not found at ${hostExe}. Run scripts/build-native.ps1 first.`);
  process.exit(1);
}

const validator = new ContractValidator(schemasDir);

function startNativeHost(runtimeDir, pipeSuffix) {
  return new Promise((resolveReady, rejectReady) => {
    const child = spawn(
      hostExe,
      ['--schemas-dir', schemasDir, '--runtime-dir', runtimeDir, '--pipe-suffix', pipeSuffix],
      { stdio: ['pipe', 'pipe', 'pipe'] },
    );
    let stdoutBuf = '';
    let settled = false;
    const timer = setTimeout(() => {
      if (!settled) {
        settled = true;
        child.kill();
        rejectReady(new Error('Timed out waiting for native host ready line'));
      }
    }, 10_000);

    child.stdout.on('data', (chunk) => {
      stdoutBuf += chunk.toString('utf8');
      const nl = stdoutBuf.indexOf('\n');
      if (nl !== -1 && !settled) {
        settled = true;
        clearTimeout(timer);
        const info = JSON.parse(stdoutBuf.slice(0, nl).trim());
        resolveReady({ child, info });
      }
    });
    child.on('exit', (code) => {
      if (!settled) {
        settled = true;
        clearTimeout(timer);
        rejectReady(new Error(`Native host exited early with code ${code}`));
      }
    });
  });
}

async function stopNativeHost(child) {
  if (child.exitCode !== null) return;
  await new Promise((res) => {
    const t = setTimeout(() => {
      child.kill();
      res();
    }, 3_000);
    child.once('exit', () => {
      clearTimeout(t);
      res();
    });
    child.stdin.end();
  });
}

function waitFor(fn, timeoutMs = 5_000) {
  const start = Date.now();
  return new Promise((resolveWait, rejectWait) => {
    const tick = () => {
      if (fn()) return resolveWait();
      if (Date.now() - start > timeoutMs) return rejectWait(new Error('waitFor timed out'));
      setTimeout(tick, 30);
    };
    tick();
  });
}

function rawPipeSession(pipeName) {
  return new Promise((resolveConn, rejectConn) => {
    const sock = net.createConnection(pipeName);
    const dec = new LengthPrefixedFrameDecoder(1024 * 1024);
    const frames = [];
    const waiters = [];
    let closed = false;

    sock.on('data', (chunk) => {
      const { frames: got } = dec.push(chunk);
      for (const f of got) {
        if (waiters.length > 0) waiters.shift()(f);
        else frames.push(f);
      }
    });
    sock.on('close', () => {
      closed = true;
      while (waiters.length > 0) waiters.shift()(null);
    });
    sock.on('error', () => {});
    sock.once('connect', () => {
      resolveConn({
        sendRaw: (buf) => sock.write(buf),
        sendJson: (obj) => sock.write(encodeLengthPrefixedFrame(JSON.stringify(obj))),
        nextFrame: (timeoutMs = 5_000) =>
          new Promise((res, rej) => {
            if (frames.length > 0) return res(frames.shift());
            if (closed) return res(null);
            const t = setTimeout(() => rej(new Error('rawPipe nextFrame timeout')), timeoutMs);
            waiters.push((f) => {
              clearTimeout(t);
              res(f);
            });
          }),
        waitClose: (timeoutMs = 5_000) =>
          new Promise((res, rej) => {
            if (closed) return res();
            const t = setTimeout(() => rej(new Error('rawPipe waitClose timeout')), timeoutMs);
            sock.once('close', () => {
              clearTimeout(t);
              res();
            });
          }),
        close: () => sock.destroy(),
      });
    });
    sock.once('error', rejectConn);
  });
}

function makeEnv(command, payload, timestampMs = Date.now()) {
  return {
    protocolVersion: PROTOCOL_VERSION,
    messageId: `m${randomHex(8)}`,
    timestampMs,
    kind: 'request',
    command,
    payload,
  };
}

const runtimeDir = mkdtempSync(join(tmpdir(), 'eb-e2e-'));
const pipeSuffix = `e2e-${randomHex(4)}`;
let host1 = null;
let host2 = null;

try {
  // 1. Companion starts BEFORE native host (OBS offline) -> fail-fast OBS_NOT_CONNECTED
  const supervisor = new ObsConnectionSupervisor({
    transport: new WindowsNamedPipeTransport(),
    tokenPath: join(runtimeDir, 'ipc-session.json'),
    validator,
    baseBackoffMs: 100,
    maxBackoffMs: 300,
  });
  supervisor.start();
  await waitFor(() => supervisor.getStatusSnapshot().state === 'DISCONNECTED');
  await assert.rejects(() => supervisor.ping(), { code: 'OBS_NOT_CONNECTED' });
  console.log('[e2e] 1. Offline Companion fail-fast OK');

  // 2. Native host starts -> Companion connects, mutually authenticates, and executes round-trips
  host1 = await startNativeHost(runtimeDir, pipeSuffix);
  await waitFor(() => supervisor.getStatusSnapshot().state === 'AUTHENTICATED');
  const ping1 = await supervisor.ping('hello-e2e');
  assert.equal(ping1.pong, true);
  assert.equal(ping1.echo, 'hello-e2e');
  const status1 = await supervisor.getObsServiceStatus();
  assert.equal(status1.mode, 'standalone-host');
  assert.equal(status1.authenticated, true);
  const plugin1 = await supervisor.getPluginStatus();
  assert.equal(plugin1.ipcClientsConnected, 1);
  console.log('[e2e] 2. Authenticated round-trips (ping, getStatus, getPluginStatus) OK');

  // 3. Crash recovery: kill host1 -> RECONNECTING -> launch host2 (new secret) -> re-authenticated
  host1.child.kill('SIGKILL');
  await waitFor(() => supervisor.getStatusSnapshot().state !== 'AUTHENTICATED');
  await assert.rejects(() => supervisor.ping(), { code: 'OBS_NOT_CONNECTED' });
  host2 = await startNativeHost(runtimeDir, pipeSuffix);
  await waitFor(() => supervisor.getStatusSnapshot().state === 'AUTHENTICATED');
  const ping2 = await supervisor.ping('recovered');
  assert.equal(ping2.echo, 'recovered');
  console.log('[e2e] 3. Crash + rotated-token reconnect recovery OK');

  // 4. Raw-pipe security & attack suite against live host2
  const token = readSessionToken(join(runtimeDir, 'ipc-session.json'), validator);
  const secretBuf = secretFromHex(token.secretHex);

  // 4a. Concurrent 2nd client rejected with CONNECTION_LIMIT_EXCEEDED while 1st stays healthy
  {
    const c = await rawPipeSession(token.pipeName);
    const f = await c.nextFrame();
    const env = JSON.parse(f);
    assert.equal(env.error.code, 'CONNECTION_LIMIT_EXCEEDED');
    await c.waitClose();
    assert.equal((await supervisor.ping('still-alive')).echo, 'still-alive');
    console.log('[e2e] 4a. Concurrent connection limit + primary session intact OK');
  }

  // Close supervisor so raw attack probes can exercise the single session slot
  supervisor.stop();
  await new Promise((r) => setTimeout(r, 150));

  // 4b. Pre-auth command -> UNAUTHORIZED + disconnect
  {
    const c = await rawPipeSession(token.pipeName);
    c.sendJson(makeEnv('system.ping', {}));
    const env = JSON.parse(await c.nextFrame());
    assert.equal(env.error.code, 'UNAUTHORIZED');
    await c.waitClose();
    console.log('[e2e] 4b. Pre-auth command rejected OK');
  }

  // 4c. Tampered clientProof -> UNAUTHORIZED + disconnect
  {
    const c = await rawPipeSession(token.pipeName);
    const cn = randomHex(32);
    c.sendJson(
      makeEnv('auth.hello', {
        protocolVersion: PROTOCOL_VERSION,
        clientName: 'attacker',
        clientVersion: '0.0.1',
        sessionId: token.sessionId,
        clientNonce: cn,
        clientTimestampMs: Date.now(),
      }),
    );
    const chal = JSON.parse(await c.nextFrame());
    assert.equal(chal.command, 'auth.challenge');
    c.sendJson(
      makeEnv('auth.authenticate', {
        sessionId: token.sessionId,
        clientNonce: cn,
        serverNonce: chal.payload.serverNonce,
        clientAuthTimestampMs: Date.now(),
        clientProof: '0'.repeat(64),
      }),
    );
    const errEnv = JSON.parse(await c.nextFrame());
    assert.equal(errEnv.error.code, 'UNAUTHORIZED');
    await c.waitClose();
    console.log('[e2e] 4c. Tampered clientProof rejected OK');
  }

  // 4d. Nonce replay across connections -> REPLAY_DETECTED + disconnect
  {
    const replayNonce = randomHex(32);
    const c1 = await rawPipeSession(token.pipeName);
    c1.sendJson(
      makeEnv('auth.hello', {
        protocolVersion: PROTOCOL_VERSION,
        clientName: 'c1',
        clientVersion: '0.1',
        sessionId: token.sessionId,
        clientNonce: replayNonce,
        clientTimestampMs: Date.now(),
      }),
    );
    assert.equal(JSON.parse(await c1.nextFrame()).command, 'auth.challenge');
    c1.close();

    const c2 = await rawPipeSession(token.pipeName);
    c2.sendJson(
      makeEnv('auth.hello', {
        protocolVersion: PROTOCOL_VERSION,
        clientName: 'c2',
        clientVersion: '0.1',
        sessionId: token.sessionId,
        clientNonce: replayNonce,
        clientTimestampMs: Date.now(),
      }),
    );
    const errEnv = JSON.parse(await c2.nextFrame());
    assert.equal(errEnv.error.code, 'REPLAY_DETECTED');
    await c2.waitClose();
    console.log('[e2e] 4d. Nonce replay rejected OK');
  }

  // 4e. Stale timestamp -> TIMESTAMP_OUT_OF_RANGE + disconnect
  {
    const c = await rawPipeSession(token.pipeName);
    const staleTs = Date.now() - 60_000;
    c.sendJson(
      makeEnv(
        'auth.hello',
        {
          protocolVersion: PROTOCOL_VERSION,
          clientName: 'stale',
          clientVersion: '0.1',
          sessionId: token.sessionId,
          clientNonce: randomHex(32),
          clientTimestampMs: staleTs,
        },
        staleTs,
      ),
    );
    const errEnv = JSON.parse(await c.nextFrame());
    assert.equal(errEnv.error.code, 'TIMESTAMP_OUT_OF_RANGE');
    await c.waitClose();
    console.log('[e2e] 4e. Stale timestamp rejected OK');
  }

  // 4f. Pre-auth oversized frame header (> 16 KiB) -> immediate disconnect
  {
    const c = await rawPipeSession(token.pipeName);
    const hdr = Buffer.alloc(4);
    hdr.writeUInt32BE(PRE_AUTH_MAX_FRAME_BYTES + 1, 0);
    c.sendRaw(hdr);
    await c.waitClose();
    console.log('[e2e] 4f. Oversized pre-auth frame disconnected OK');
  }

  // 4g. Silent handshake stall > 3000 ms -> disconnected automatically
  {
    const c = await rawPipeSession(token.pipeName);
    await c.waitClose(4_500);
    console.log('[e2e] 4g. Handshake timeout disconnected OK');
  }

  // 4h. Post-auth: COMMAND_NOT_ALLOWED keeps session up; bad MAC / replayed seq disconnects
  {
    const c = await rawPipeSession(token.pipeName);
    const cn = randomHex(32);
    c.sendJson(
      makeEnv('auth.hello', {
        protocolVersion: PROTOCOL_VERSION,
        clientName: 'probe',
        clientVersion: '0.1',
        sessionId: token.sessionId,
        clientNonce: cn,
        clientTimestampMs: Date.now(),
      }),
    );
    const chal = JSON.parse(await c.nextFrame());
    const sn = chal.payload.serverNonce;
    const ts = Date.now();
    c.sendJson(
      makeEnv('auth.authenticate', {
        sessionId: token.sessionId,
        clientNonce: cn,
        serverNonce: sn,
        clientAuthTimestampMs: ts,
        clientProof: hmacHex(secretBuf, clientProofInput(token.sessionId, cn, sn, ts)),
      }),
    );
    const authOk = JSON.parse(await c.nextFrame());
    assert.equal(authOk.seq, 1);

    const badCmdJson = JSON.stringify(makeEnv('shell.exec', {}));
    c.sendJson({
      seq: 1,
      direction: 'c2s',
      envelopeJson: badCmdJson,
      mac: hmacHex(secretBuf, frameMacInput(token.sessionId, cn, sn, 'c2s', 1, badCmdJson)),
    });
    const badCmdRes = JSON.parse(await c.nextFrame());
    assert.equal(JSON.parse(badCmdRes.envelopeJson).error.code, 'COMMAND_NOT_ALLOWED');

    // Replay seq=1 -> immediate disconnect
    c.sendJson({
      seq: 1,
      direction: 'c2s',
      envelopeJson: badCmdJson,
      mac: hmacHex(secretBuf, frameMacInput(token.sessionId, cn, sn, 'c2s', 1, badCmdJson)),
    });
    await c.waitClose();
    console.log('[e2e] 4h. Allowlist + post-auth seq replay rejection OK');
  }

  console.log('[e2e] ALL E2E & SECURITY CHECKS PASSED');
} finally {
  if (host1) await stopNativeHost(host1.child);
  if (host2) await stopNativeHost(host2.child);
  rmSync(runtimeDir, { recursive: true, force: true });
}
