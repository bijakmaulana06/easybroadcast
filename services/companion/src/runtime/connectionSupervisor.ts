import { EventEmitter } from 'node:events';
import {
  ContractValidator,
  type AllowlistedCommand,
  type ObsGetPluginStatusResponse,
  type SystemGetStatusResponse,
  type SystemPingResponse,
} from '@easybroadcast/contracts';
import { IpcClientError, ObsIpcClient } from '../ipc/obsIpcClient.js';
import type { IpcClientTransport } from '../ipc/transport/interface.js';
import { defaultTokenPath, readSessionToken } from '../security/tokenReader.js';

export type ConnectionState =
  'DISCONNECTED' | 'CONNECTING' | 'AUTHENTICATED' | 'RECONNECTING' | 'STOPPED';

export interface ConnectionStatusSnapshot {
  state: ConnectionState;
  reason?: string;
  serverVersion?: string;
  reconnectAttempt: number;
}

export interface ConnectionSupervisorOptions {
  transport: IpcClientTransport;
  tokenPath?: string;
  validator?: ContractValidator;
  baseBackoffMs?: number;
  maxBackoffMs?: number;
  jitterRatio?: number;
  handshakeTimeoutMs?: number;
  requestTimeoutMs?: number;
  heartbeatIntervalMs?: number;
}

/**
 * Manages the persistent Companion -> OBS IPC lifecycle (Condition 1):
 * - Starts cleanly even when OBS is not running (`DISCONNECTED`, `OBS_NOT_RUNNING`).
 * - Fails fast with `OBS_NOT_CONNECTED` when queried while offline.
 * - Re-reads `ipc-session.json` from disk on every reconnect attempt (never caches stale secrets).
 * - Uses bounded exponential backoff with jitter (`250 ms` -> `2000 ms`, `+/-20%`).
 */
export class ObsConnectionSupervisor extends EventEmitter {
  private readonly transport: IpcClientTransport;
  private readonly tokenPath: string;
  private readonly validator: ContractValidator;
  private readonly baseBackoffMs: number;
  private readonly maxBackoffMs: number;
  private readonly jitterRatio: number;
  private readonly handshakeTimeoutMs: number | undefined;
  private readonly requestTimeoutMs: number | undefined;
  private readonly heartbeatIntervalMs: number | undefined;

  private state: ConnectionState = 'DISCONNECTED';
  private reason: string | undefined = 'OBS_NOT_RUNNING';
  private client: ObsIpcClient | null = null;
  private retryTimer: ReturnType<typeof setTimeout> | null = null;
  private reconnectAttempt = 0;
  private stopped = false;

  constructor(opts: ConnectionSupervisorOptions) {
    super();
    this.transport = opts.transport;
    this.tokenPath = opts.tokenPath ?? defaultTokenPath();
    this.validator = opts.validator ?? new ContractValidator();
    this.baseBackoffMs = opts.baseBackoffMs ?? 250;
    this.maxBackoffMs = opts.maxBackoffMs ?? 2_000;
    this.jitterRatio = opts.jitterRatio ?? 0.2;
    this.handshakeTimeoutMs = opts.handshakeTimeoutMs;
    this.requestTimeoutMs = opts.requestTimeoutMs;
    this.heartbeatIntervalMs = opts.heartbeatIntervalMs;
  }

  getStatusSnapshot(): ConnectionStatusSnapshot {
    const snap: ConnectionStatusSnapshot = {
      state: this.state,
      reconnectAttempt: this.reconnectAttempt,
    };
    if (this.reason !== undefined) {
      snap.reason = this.reason;
    }
    if (this.client?.isAuthenticated) {
      snap.serverVersion = this.client.remoteServerVersion;
    }
    return snap;
  }

  start(): void {
    if (this.stopped) {
      this.stopped = false;
    }
    if (this.state === 'AUTHENTICATED' || this.state === 'CONNECTING') {
      return;
    }
    void this.attemptConnect();
  }

  stop(): void {
    this.stopped = true;
    if (this.retryTimer) {
      clearTimeout(this.retryTimer);
      this.retryTimer = null;
    }
    if (this.client) {
      const c = this.client;
      this.client = null;
      c.removeAllListeners();
      c.close();
    }
    this.setState('STOPPED', 'STOPPED');
  }

  async request<TReq extends object, TRes>(
    command: AllowlistedCommand,
    payload: TReq,
  ): Promise<TRes> {
    if (this.state !== 'AUTHENTICATED' || !this.client || !this.client.isAuthenticated) {
      throw new IpcClientError(
        'OBS_NOT_CONNECTED',
        `OBS native endpoint is not connected (state=${this.state}, reason=${this.reason ?? 'unknown'})`,
        true,
      );
    }
    return this.client.request<TReq, TRes>(command, payload);
  }

  ping(echo?: string): Promise<SystemPingResponse> {
    return this.request('system.ping', echo !== undefined ? { echo } : {});
  }

  getObsServiceStatus(): Promise<SystemGetStatusResponse> {
    return this.request('system.getStatus', {});
  }

  getPluginStatus(): Promise<ObsGetPluginStatusResponse> {
    return this.request('obs.getPluginStatus', {});
  }

  // ------------------------------------------------------------------ internals

  private setState(next: ConnectionState, reason?: string): void {
    this.state = next;
    this.reason = reason;
    this.emit('stateChange', this.getStatusSnapshot());
  }

  private async attemptConnect(): Promise<void> {
    if (this.stopped) {
      return;
    }
    this.setState(this.reconnectAttempt === 0 ? 'CONNECTING' : 'RECONNECTING', this.reason);

    try {
      // Always re-read token file from disk on every attempt (never cache a dead session's secret).
      const token = readSessionToken(this.tokenPath, this.validator);

      const clientOpts = {
        transport: this.transport,
        validator: this.validator,
        ...(this.handshakeTimeoutMs !== undefined
          ? { handshakeTimeoutMs: this.handshakeTimeoutMs }
          : {}),
        ...(this.requestTimeoutMs !== undefined ? { requestTimeoutMs: this.requestTimeoutMs } : {}),
        ...(this.heartbeatIntervalMs !== undefined
          ? { heartbeatIntervalMs: this.heartbeatIntervalMs }
          : {}),
      };
      const client = new ObsIpcClient(clientOpts);
      this.client = client;

      client.once('disconnected', (err: Error) => {
        if (this.client === client) {
          this.client = null;
        }
        if (!this.stopped) {
          this.setState('RECONNECTING', err.message);
          this.scheduleReconnect();
        }
      });

      await client.connectAndAuthenticate(token);
      if (this.stopped) {
        client.close();
        return;
      }
      this.reconnectAttempt = 0;
      this.setState('AUTHENTICATED');
    } catch (err) {
      if (this.client) {
        this.client.removeAllListeners();
        this.client.close();
        this.client = null;
      }
      if (this.stopped) {
        return;
      }
      const code = err instanceof IpcClientError ? err.code : (err as { code?: string }).code;
      const reason =
        code === 'TOKEN_MISSING' || code === 'ENOENT' || code === 'ECONNREFUSED'
          ? 'OBS_NOT_RUNNING'
          : err instanceof Error
            ? err.message
            : String(err);

      // First failure when OBS is not running reports DISCONNECTED; subsequent retries RECONNECTING.
      this.setState(this.reconnectAttempt === 0 ? 'DISCONNECTED' : 'RECONNECTING', reason);
      this.scheduleReconnect();
    }
  }

  private scheduleReconnect(): void {
    if (this.stopped || this.retryTimer) {
      return;
    }
    const exp = Math.min(this.maxBackoffMs, this.baseBackoffMs * 2 ** this.reconnectAttempt);
    const jitter = 1 + (Math.random() * 2 - 1) * this.jitterRatio;
    const delayMs = Math.max(10, Math.round(exp * jitter));
    this.reconnectAttempt++;

    this.retryTimer = setTimeout(() => {
      this.retryTimer = null;
      void this.attemptConnect();
    }, delayMs);
    this.retryTimer.unref?.();
  }
}
