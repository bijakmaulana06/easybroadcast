import { EventEmitter } from 'node:events';

export interface IpcStreamConnection extends EventEmitter {
  writeFrame(payload: string): void;
  setMaxFrameBytes(maxBytes: number): void;
  close(): void;
  readonly closed: boolean;
}

export interface IpcClientTransport {
  readonly name: string;
  connect(endpoint: string, connectTimeoutMs: number): Promise<IpcStreamConnection>;
}

export class UnsupportedTransportError extends Error {
  readonly code = 'UNSUPPORTED_TRANSPORT';
  constructor(message = 'Unix Domain Socket transport is not implemented yet') {
    super(message);
    this.name = 'UnsupportedTransportError';
  }
}

export function encodeLengthPrefixedFrame(payload: string): Buffer {
  const body = Buffer.from(payload, 'utf8');
  const out = Buffer.allocUnsafe(4 + body.length);
  out.writeUInt32BE(body.length, 0);
  body.copy(out, 4);
  return out;
}

/**
 * Incremental decoder for `uint32 big-endian length + UTF-8 JSON`.
 * Validates frame length on the 4-byte header before copying/extracting any payload.
 */
export class LengthPrefixedFrameDecoder {
  private buf: Buffer = Buffer.alloc(0);
  private maxBytes: number;
  private poisoned: 'ZERO_LENGTH' | 'TOO_LARGE' | null = null;

  constructor(maxBytes: number) {
    this.maxBytes = maxBytes;
  }

  setMaxFrameBytes(maxBytes: number): void {
    this.maxBytes = maxBytes;
  }

  push(chunk: Buffer): { frames: string[]; error: 'ZERO_LENGTH' | 'TOO_LARGE' | null } {
    if (this.poisoned) {
      return { frames: [], error: this.poisoned };
    }
    this.buf = this.buf.length === 0 ? chunk : Buffer.concat([this.buf, chunk]);
    const frames: string[] = [];

    while (this.buf.length >= 4) {
      const len = this.buf.readUInt32BE(0);
      if (len === 0) {
        this.poisoned = 'ZERO_LENGTH';
        this.buf = Buffer.alloc(0);
        return { frames, error: this.poisoned };
      }
      if (len > this.maxBytes) {
        this.poisoned = 'TOO_LARGE';
        this.buf = Buffer.alloc(0);
        return { frames, error: this.poisoned };
      }
      if (this.buf.length < 4 + len) {
        break;
      }
      const payload = this.buf.subarray(4, 4 + len).toString('utf8');
      this.buf = this.buf.subarray(4 + len);
      frames.push(payload);
    }

    return { frames, error: null };
  }
}
