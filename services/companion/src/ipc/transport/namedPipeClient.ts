import { EventEmitter } from 'node:events';
import net from 'node:net';
import { PRE_AUTH_MAX_FRAME_BYTES } from '@easybroadcast/contracts';
import {
  encodeLengthPrefixedFrame,
  LengthPrefixedFrameDecoder,
  type IpcClientTransport,
  type IpcStreamConnection,
} from './interface.js';

class NamedPipeConnection extends EventEmitter implements IpcStreamConnection {
  private readonly socket: net.Socket;
  private readonly decoder: LengthPrefixedFrameDecoder;
  private isClosed = false;

  constructor(socket: net.Socket) {
    super();
    this.socket = socket;
    this.decoder = new LengthPrefixedFrameDecoder(PRE_AUTH_MAX_FRAME_BYTES);

    socket.on('data', (chunk: Buffer) => {
      const { frames, error } = this.decoder.push(chunk);
      for (const frame of frames) {
        this.emit('frame', frame);
      }
      if (error) {
        this.emit('protocolError', error);
        this.close();
      }
    });

    socket.on('error', (err: Error) => {
      if (!this.isClosed) {
        this.emit('error', err);
      }
    });

    socket.on('close', () => {
      if (!this.isClosed) {
        this.isClosed = true;
        this.emit('close');
      }
    });
  }

  get closed(): boolean {
    return this.isClosed;
  }

  setMaxFrameBytes(maxBytes: number): void {
    this.decoder.setMaxFrameBytes(maxBytes);
  }

  writeFrame(payload: string): void {
    if (this.isClosed) {
      throw new Error('Cannot write to closed Named Pipe connection');
    }
    this.socket.write(encodeLengthPrefixedFrame(payload));
  }

  close(): void {
    if (!this.isClosed) {
      this.isClosed = true;
      this.socket.destroy();
      this.emit('close');
    }
  }
}

export class WindowsNamedPipeTransport implements IpcClientTransport {
  readonly name = 'windows-named-pipe';

  connect(pipeName: string, connectTimeoutMs: number): Promise<IpcStreamConnection> {
    if (process.platform !== 'win32') {
      return Promise.reject(new Error('WindowsNamedPipeTransport is only supported on win32'));
    }

    return new Promise((resolve, reject) => {
      const socket = net.createConnection(pipeName);
      let settled = false;

      const timer = setTimeout(() => {
        if (!settled) {
          settled = true;
          socket.destroy();
          reject(new Error(`Named pipe connect timed out after ${connectTimeoutMs} ms`));
        }
      }, connectTimeoutMs);

      socket.once('connect', () => {
        if (!settled) {
          settled = true;
          clearTimeout(timer);
          resolve(new NamedPipeConnection(socket));
        }
      });

      socket.once('error', (err: Error) => {
        if (!settled) {
          settled = true;
          clearTimeout(timer);
          socket.destroy();
          reject(err);
        }
      });
    });
  }
}
