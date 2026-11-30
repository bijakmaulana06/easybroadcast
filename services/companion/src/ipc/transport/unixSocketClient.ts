import {
  UnsupportedTransportError,
  type IpcClientTransport,
  type IpcStreamConnection,
} from './interface.js';

/**
 * Explicit placeholder for future Unix Domain Socket support.
 * Never claims UDS works before it is implemented and verified.
 */
export class UnixSocketClientStub implements IpcClientTransport {
  readonly name = 'unix-domain-socket (not implemented)';

  connect(_endpoint: string, _connectTimeoutMs: number): Promise<IpcStreamConnection> {
    void _endpoint;
    void _connectTimeoutMs;
    return Promise.reject(new UnsupportedTransportError());
  }
}
