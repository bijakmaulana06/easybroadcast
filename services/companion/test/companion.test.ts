import { EventEmitter } from 'node:events';
import { mkdtempSync, rmSync, symlinkSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { afterEach, describe, expect, it } from 'vitest';
import {
  ContractValidator,
  PRE_AUTH_MAX_FRAME_BYTES,
  PROTOCOL_VERSION,
  hmacHex,
  randomHex,
  serverProofInput,
  type IpcEnvelope,
} from '@easybroadcast/contracts';
import {
  IpcClientError,
  LengthPrefixedFrameDecoder,
  ObsConnectionSupervisor,
  ObsIpcClient,
  TokenReadError,
  UnixSocketClientStub,
  UnsupportedTransportError,
  encodeLengthPrefixedFrame,
  readSessionToken,
  type IpcClientTransport,
  type IpcStreamConnection,
} from '../src/index.js';

class MockConnection extends EventEmitter implements IpcStreamConnection {
  closed = false;
  maxBytes = PRE_AUTH_MAX_FRAME_BYTES;
  sent: string[] = [];

  writeFrame(payload: string): void {
    this.sent.push(payload);
    this.emit('clientSent', payload);
  }
  setMaxFrameBytes(n: number): void {
    this.maxBytes = n;
  }
  close(): void {
    if (!this.closed) {
      this.closed = true;
      this.emit('close');
    }
  }
}

const tempDirs: string[] = [];
function makeTempDir(): string {
  const d = mkdtempSync(join(tmpdir(), 'eb-comp-test-'));
  tempDirs.push(d);
  return d;
}

afterEach(() => {
  while (tempDirs.length > 0) {
    const d = tempDirs.pop();
    if (d) rmSync(d, { recursive: true, force: true });
  }
});

describe('LengthPrefixedFrameDecoder', () => {
  it('reassembles 1-byte chunks and coalesced frames', () => {
    const dec = new LengthPrefixedFrameDecoder(1024);
    const wire = Buffer.concat([
      encodeLengthPrefixedFrame('one'),
      encodeLengthPrefixedFrame('two'),
    ]);
    const got: string[] = [];
    for (let i = 0; i < wire.length; i++) {
      const r = dec.push(wire.subarray(i, i + 1));
      expect(r.error).toBeNull();
      got.push(...r.frames);
    }
    expect(got).toEqual(['one', 'two']);
  });

  it('rejects zero-length and oversized frames on header bytes', () => {
    const decZero = new LengthPrefixedFrameDecoder(1024);
    expect(decZero.push(Buffer.from([0, 0, 0, 0])).error).toBe('ZERO_LENGTH');

    const decBig = new LengthPrefixedFrameDecoder(PRE_AUTH_MAX_FRAME_BYTES);
    const hdr = Buffer.alloc(4);
    hdr.writeUInt32BE(PRE_AUTH_MAX_FRAME_BYTES + 1, 0);
    expect(decBig.push(hdr).error).toBe('TOO_LARGE');
  });
});

describe('UnixSocketClientStub', () => {
  it('explicitly fails with UnsupportedTransportError', async () => {
    const stub = new UnixSocketClientStub();
    await expect(stub.connect('/tmp/eb.sock', 1000)).rejects.toBeInstanceOf(
      UnsupportedTransportError,
    );
  });
});

describe('readSessionToken', () => {
  const validator = new ContractValidator();

  it('throws TOKEN_MISSING when file does not exist', () => {
    const dir = makeTempDir();
    expect(() => readSessionToken(join(dir, 'ipc-session.json'), validator)).toThrowError(
      TokenReadError,
    );
    try {
      readSessionToken(join(dir, 'ipc-session.json'), validator);
    } catch (e) {
      expect((e as TokenReadError).code).toBe('TOKEN_MISSING');
    }
  });

  it('rejects symlinked token files when symlinks can be created', () => {
    const dir = makeTempDir();
    const target = join(dir, 'real.json');
    const link = join(dir, 'ipc-session.json');
    writeFileSync(target, '{}');
    let created = false;
    try {
      symlinkSync(target, link);
      created = true;
    } catch {
      // Unprivileged Windows accounts without Developer Mode may disallow symlinks; skip if EPERM.
    }
    if (created) {
      try {
        readSessionToken(link, validator);
        throw new Error('Expected TokenReadError');
      } catch (e) {
        expect(e).toBeInstanceOf(TokenReadError);
        expect((e as TokenReadError).code).toBe('TOKEN_UNSAFE_SYMLINK');
      }
    }
  });
});

describe('ObsConnectionSupervisor offline & rogue server behavior', () => {
  it('stays DISCONNECTED when OBS is offline and fails fast with OBS_NOT_CONNECTED', async () => {
    const dir = makeTempDir();
    const sup = new ObsConnectionSupervisor({
      transport: new UnixSocketClientStub(),
      tokenPath: join(dir, 'ipc-session.json'),
      baseBackoffMs: 1000,
    });
    sup.start();
    // Allow microtask tick
    await new Promise((r) => setTimeout(r, 20));
    const snap = sup.getStatusSnapshot();
    expect(snap.state).toBe('DISCONNECTED');
    expect(snap.reason).toBe('OBS_NOT_RUNNING');

    await expect(sup.ping()).rejects.toMatchObject({ code: 'OBS_NOT_CONNECTED' });
    sup.stop();
    expect(sup.getStatusSnapshot().state).toBe('STOPPED');
  });

  it('aborts handshake immediately if server returns tampered serverProof', async () => {
    const mockConn = new MockConnection();
    const transport: IpcClientTransport = {
      name: 'mock',
      connect: async () => mockConn,
    };
    const validator = new ContractValidator();
    const client = new ObsIpcClient({ transport, validator, heartbeatIntervalMs: 0 });
    const sessionId = '123e4567-e89b-42d3-a456-426614174000';
    const secretHex = 'a'.repeat(64);

    mockConn.on('clientSent', (raw: string) => {
      const env = JSON.parse(raw) as IpcEnvelope<{ clientNonce: string }>;
      if (env.command === 'auth.hello') {
        const ts = Date.now();
        const serverNonce = randomHex(32);
        // Compute valid proof then flip 1 character to simulate rogue server
        const validProof = hmacHex(
          Buffer.from(secretHex, 'hex'),
          serverProofInput(sessionId, env.payload.clientNonce, serverNonce, ts),
        );
        const badProof = (validProof[0] === '0' ? '1' : '0') + validProof.slice(1);
        const chal: IpcEnvelope = {
          protocolVersion: PROTOCOL_VERSION,
          messageId: `m${randomHex(8)}`,
          correlationId: env.messageId,
          timestampMs: ts,
          kind: 'response',
          command: 'auth.challenge',
          payload: {
            protocolVersion: PROTOCOL_VERSION,
            sessionId,
            serverNonce,
            serverTimestampMs: ts,
            serverProof: badProof,
          },
        };
        mockConn.emit('frame', JSON.stringify(chal));
      }
    });

    await expect(
      client.connectAndAuthenticate({
        protocolVersion: '1.0',
        sessionId,
        pipeName: '\\\\.\\pipe\\mock',
        secretHex,
        createdAtMs: Date.now(),
      }),
    ).rejects.toBeInstanceOf(IpcClientError);

    // Client must NOT have sent auth.authenticate after rejecting serverProof
    expect(mockConn.sent.length).toBe(1);
    expect(mockConn.closed).toBe(true);
  });
});
