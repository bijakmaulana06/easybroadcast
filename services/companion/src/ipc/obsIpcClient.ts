import { EventEmitter } from 'node:events';
import {
  COMMAND_SCHEMAS,
  ContractValidator,
  HANDSHAKE_TIMEOUT_MS,
  HEARTBEAT_INTERVAL_MS,
  MAX_CLOCK_SKEW_MS,
  POST_AUTH_MAX_FRAME_BYTES,
  PROTOCOL_VERSION,
  REQUEST_TIMEOUT_MS,
  clientProofInput,
  constantTimeHexEqual,
  frameMacInput,
  hmacHex,
  isAllowlistedCommand,
  randomHex,
  secretFromHex,
  serverProofInput,
  type AllowlistedCommand,
  type AuthAuthenticatePayload,
  type AuthAuthenticatedPayload,
  type AuthChallengePayload,
  type AuthHelloPayload,
  type IpcEnvelope,
  type IpcError,
  type ObsEventPayload,
  type ObsGetPluginStatusResponse,
  type SessionTokenFile,
  type SignedFrame,
  type SystemGetStatusResponse,
  type SystemPingRequest,
  type SystemPingResponse,
} from '@easybroadcast/contracts';
import type { IpcClientTransport, IpcStreamConnection } from './transport/interface.js';

export class IpcClientError extends Error {
  readonly code: string;
  readonly retryable: boolean;

  constructor(code: string, message: string, retryable = false) {
    super(message);
    this.name = 'IpcClientError';
    this.code = code;
    this.retryable = retryable;
  }
}

export interface ObsIpcClientOptions {
  transport: IpcClientTransport;
  validator: ContractValidator;
  clientName?: string;
  clientVersion?: string;
  handshakeTimeoutMs?: number;
  requestTimeoutMs?: number;
  heartbeatIntervalMs?: number;
  clock?: () => number;
}

export interface RequestOptions {
  correlationId?: string;
  timeoutMs?: number;
  signal?: AbortSignal;
}

interface PendingRequest {
  command: AllowlistedCommand;
  timer: ReturnType<typeof setTimeout>;
  cleanupAbort?: () => void;
  resolve: (payload: Record<string, unknown>) => void;
  reject: (err: Error) => void;
}

/**
 * Authenticated, schema-validated IPC client for a single session.
 * Executes the 4-step mutual HMAC-SHA256 handshake and verifies monotonic `seq` + HMAC on every
 * post-auth frame (including `auth.authenticated` at `s2c seq=1`).
 */
export class ObsIpcClient extends EventEmitter {
  private readonly transport: IpcClientTransport;
  private readonly validator: ContractValidator;
  private readonly clientName: string;
  private readonly clientVersion: string;
  private readonly handshakeTimeoutMs: number;
  private readonly requestTimeoutMs: number;
  private readonly heartbeatIntervalMs: number;
  private readonly now: () => number;

  private conn: IpcStreamConnection | null = null;
  private secretBuf: Buffer | null = null;
  private sessionId = '';
  private clientNonce = '';
  private serverNonce = '';
  private txSeq = 1;
  private rxSeq = 1;
  private authenticated = false;
  private serverVersion = '';
  private heartbeatTimer: ReturnType<typeof setInterval> | null = null;
  private readonly pending = new Map<string, PendingRequest>();

  constructor(opts: ObsIpcClientOptions) {
    super();
    this.transport = opts.transport;
    this.validator = opts.validator;
    this.clientName = opts.clientName ?? 'easybroadcast-companion';
    this.clientVersion = opts.clientVersion ?? '0.1.0';
    this.handshakeTimeoutMs = opts.handshakeTimeoutMs ?? HANDSHAKE_TIMEOUT_MS;
    this.requestTimeoutMs = opts.requestTimeoutMs ?? REQUEST_TIMEOUT_MS;
    this.heartbeatIntervalMs = opts.heartbeatIntervalMs ?? HEARTBEAT_INTERVAL_MS;
    this.now = opts.clock ?? (() => Date.now());
  }

  get isAuthenticated(): boolean {
    return this.authenticated && this.conn !== null && !this.conn.closed;
  }

  get remoteServerVersion(): string {
    return this.serverVersion;
  }

  get activeSessionId(): string {
    return this.sessionId;
  }

  async connectAndAuthenticate(
    token: SessionTokenFile,
    opts?: { onSocketConnected?: () => void },
  ): Promise<void> {
    if (this.conn) {
      throw new Error('Client already connected or used');
    }

    this.sessionId = token.sessionId;
    this.secretBuf = secretFromHex(token.secretHex);
    this.clientNonce = randomHex(32);

    const conn = await this.transport.connect(token.pipeName, this.handshakeTimeoutMs);
    this.conn = conn;
    opts?.onSocketConnected?.();

    try {
      await this.runHandshake(conn);
      conn.setMaxFrameBytes(POST_AUTH_MAX_FRAME_BYTES);
      this.authenticated = true;

      conn.on('frame', (raw: string) => this.handleSignedFrame(raw));
      conn.on('protocolError', (err: string) => {
        this.teardown(
          new IpcClientError('PROTOCOL_ERROR', `Transport framing error: ${err}`, true),
        );
      });
      conn.on('error', (err: Error) => {
        this.teardown(new IpcClientError('CONNECTION_CLOSED', err.message, true));
      });
      conn.on('close', () => {
        this.teardown(new IpcClientError('CONNECTION_CLOSED', 'Named pipe closed', true));
      });

      if (this.heartbeatIntervalMs > 0) {
        this.heartbeatTimer = setInterval(() => {
          if (!this.isAuthenticated) {
            return;
          }
          void this.ping('hb').catch((err: unknown) => {
            this.teardown(
              err instanceof Error
                ? err
                : new IpcClientError('CONNECTION_CLOSED', String(err), true),
            );
          });
        }, this.heartbeatIntervalMs);
        this.heartbeatTimer.unref?.();
      }
    } catch (err) {
      this.close();
      throw err;
    }
  }

  async request<TReq extends object, TRes>(
    command: AllowlistedCommand,
    payload: TReq,
    options?: RequestOptions,
  ): Promise<TRes> {
    if (!isAllowlistedCommand(command)) {
      throw new IpcClientError('COMMAND_NOT_ALLOWED', `Command is not allowlisted: ${command}`);
    }

    const reqSchema = COMMAND_SCHEMAS[command].request;
    const reqCheck = this.validator.validate(reqSchema, payload);
    if (!reqCheck.valid) {
      throw new IpcClientError('INVALID_SCHEMA', reqCheck.errors.join('; '));
    }
    return this.sendValidatedRequest<TReq, TRes>(command, payload, options);
  }

  async sendRawRequest<TReq extends object, TRes>(
    command: AllowlistedCommand,
    payload: TReq,
    options?: RequestOptions,
  ): Promise<TRes> {
    if (!isAllowlistedCommand(command)) {
      throw new IpcClientError('COMMAND_NOT_ALLOWED', `Command is not allowlisted: ${command}`);
    }
    return this.sendValidatedRequest<TReq, TRes>(command, payload, options);
  }

  private sendValidatedRequest<TReq extends object, TRes>(
    command: AllowlistedCommand,
    payload: TReq,
    options?: RequestOptions,
  ): Promise<TRes> {
    if (!this.isAuthenticated || !this.conn || !this.secretBuf) {
      throw new IpcClientError(
        'OBS_NOT_CONNECTED',
        'Not authenticated to OBS native endpoint',
        true,
      );
    }
    if (options?.signal?.aborted) {
      throw new IpcClientError('EXECUTION_CANCELLED', 'Command execution cancelled', false);
    }

    const messageId = options?.correlationId ?? `m${randomHex(8)}`;
    const timeoutMs = options?.timeoutMs ?? this.requestTimeoutMs;
    const envelope: IpcEnvelope<TReq> = {
      protocolVersion: PROTOCOL_VERSION,
      messageId,
      timestampMs: this.now(),
      kind: 'request',
      command,
      payload,
    };

    const envelopeJson = JSON.stringify(envelope);
    const seq = this.txSeq++;
    const mac = hmacHex(
      this.secretBuf,
      frameMacInput(this.sessionId, this.clientNonce, this.serverNonce, 'c2s', seq, envelopeJson),
    );
    const signed: SignedFrame = { seq, direction: 'c2s', envelopeJson, mac };

    return new Promise<TRes>((resolve, reject) => {
      const timer = setTimeout(() => {
        const entry = this.pending.get(messageId);
        this.pending.delete(messageId);
        entry?.cleanupAbort?.();
        reject(
          new IpcClientError(
            'REQUEST_TIMEOUT',
            `Request ${command} timed out after ${timeoutMs} ms`,
            true,
          ),
        );
      }, timeoutMs);

      let cleanupAbort: (() => void) | undefined;
      if (options?.signal) {
        const signal = options.signal;
        const onAbort = () => {
          const entry = this.pending.get(messageId);
          if (!entry) return;
          this.pending.delete(messageId);
          clearTimeout(entry.timer);
          cleanupAbort?.();
          reject(new IpcClientError('EXECUTION_CANCELLED', 'Command execution cancelled', false));
        };
        signal.addEventListener('abort', onAbort, { once: true });
        cleanupAbort = () => signal.removeEventListener('abort', onAbort);
      }

      const pendingEntry: PendingRequest = {
        command,
        timer,
        resolve: (p) => resolve(p as TRes),
        reject,
        ...(cleanupAbort ? { cleanupAbort } : {}),
      };
      this.pending.set(messageId, pendingEntry);

      try {
        this.conn?.writeFrame(JSON.stringify(signed));
      } catch (err) {
        clearTimeout(timer);
        cleanupAbort?.();
        this.pending.delete(messageId);
        reject(err instanceof Error ? err : new Error(String(err)));
      }
    });
  }

  ping(echo?: string): Promise<SystemPingResponse> {
    const req: SystemPingRequest = echo !== undefined ? { echo } : {};
    return this.request('system.ping', req);
  }

  getStatus(): Promise<SystemGetStatusResponse> {
    return this.request('system.getStatus', {});
  }

  getPluginStatus(): Promise<ObsGetPluginStatusResponse> {
    return this.request('obs.getPluginStatus', {});
  }

  close(): void {
    this.teardown(new IpcClientError('CONNECTION_CLOSED', 'Client closed', false));
  }

  // ------------------------------------------------------------------ internals

  private runHandshake(conn: IpcStreamConnection): Promise<void> {
    return new Promise((resolve, reject) => {
      let step: 'AWAITING_CHALLENGE' | 'AWAITING_AUTHENTICATED' = 'AWAITING_CHALLENGE';
      let done = false;

      const fail = (err: Error) => {
        if (done) return;
        done = true;
        clearTimeout(deadline);
        conn.off('frame', onFrame);
        conn.off('error', onError);
        conn.off('close', onClose);
        reject(err);
      };

      const deadline = setTimeout(() => {
        fail(new IpcClientError('REQUEST_TIMEOUT', 'IPC handshake timed out', true));
      }, this.handshakeTimeoutMs);

      const onError = (err: Error) => {
        fail(new IpcClientError('CONNECTION_CLOSED', err.message, true));
      };
      const onClose = () => {
        fail(new IpcClientError('CONNECTION_CLOSED', 'Pipe closed during handshake', true));
      };

      const onFrame = (raw: string) => {
        try {
          if (step === 'AWAITING_CHALLENGE') {
            const env = this.parseAndValidateEnvelope(raw);
            if (env.error) {
              fail(new IpcClientError(env.error.code, env.error.message, env.error.retryable));
              return;
            }
            if (env.kind !== 'response' || env.command !== 'auth.challenge') {
              fail(
                new IpcClientError('PROTOCOL_ERROR', `Expected auth.challenge, got ${env.command}`),
              );
              return;
            }
            const v = this.validator.validate('auth-challenge', env.payload);
            if (!v.valid) {
              fail(new IpcClientError('INVALID_SCHEMA', v.errors.join('; ')));
              return;
            }
            const chal = env.payload as unknown as AuthChallengePayload;
            if (!constantTimeHexEqual(chal.sessionId, this.sessionId)) {
              fail(new IpcClientError('UNAUTHORIZED', 'Challenge sessionId mismatch'));
              return;
            }
            if (chal.serverNonce === this.clientNonce) {
              fail(new IpcClientError('PROTOCOL_ERROR', 'serverNonce equals clientNonce'));
              return;
            }
            if (Math.abs(this.now() - chal.serverTimestampMs) > MAX_CLOCK_SKEW_MS) {
              fail(new IpcClientError('TIMESTAMP_OUT_OF_RANGE', 'Server timestamp skew too large'));
              return;
            }

            if (!this.secretBuf) {
              fail(new IpcClientError('INTERNAL_ERROR', 'Missing secret'));
              return;
            }
            const expectedSrvProof = hmacHex(
              this.secretBuf,
              serverProofInput(
                this.sessionId,
                this.clientNonce,
                chal.serverNonce,
                chal.serverTimestampMs,
              ),
            );
            if (!constantTimeHexEqual(expectedSrvProof, chal.serverProof)) {
              // Server failed mutual authentication — abort before sending clientProof.
              fail(new IpcClientError('UNAUTHORIZED', 'Server proof verification failed'));
              return;
            }

            this.serverNonce = chal.serverNonce;
            const authTs = this.now();
            const clientProof = hmacHex(
              this.secretBuf,
              clientProofInput(this.sessionId, this.clientNonce, this.serverNonce, authTs),
            );

            const authPayload: AuthAuthenticatePayload = {
              sessionId: this.sessionId,
              clientNonce: this.clientNonce,
              serverNonce: this.serverNonce,
              clientAuthTimestampMs: authTs,
              clientProof,
            };
            const authEnv: IpcEnvelope<AuthAuthenticatePayload> = {
              protocolVersion: PROTOCOL_VERSION,
              messageId: `m${randomHex(8)}`,
              timestampMs: authTs,
              kind: 'request',
              command: 'auth.authenticate',
              payload: authPayload,
            };
            step = 'AWAITING_AUTHENTICATED';
            conn.writeFrame(JSON.stringify(authEnv));
          } else {
            // auth.authenticated arrives as the first SignedFrame (s2c seq=1).
            const env = this.verifyAndUnwrapSignedFrame(raw);
            if (env.error) {
              fail(new IpcClientError(env.error.code, env.error.message, env.error.retryable));
              return;
            }
            if (env.kind !== 'response' || env.command !== 'auth.authenticated') {
              fail(
                new IpcClientError(
                  'PROTOCOL_ERROR',
                  `Expected auth.authenticated, got ${env.command}`,
                ),
              );
              return;
            }
            const v = this.validator.validate('auth-authenticated', env.payload);
            if (!v.valid) {
              fail(new IpcClientError('INVALID_SCHEMA', v.errors.join('; ')));
              return;
            }
            const okPayload = env.payload as unknown as AuthAuthenticatedPayload;
            this.serverVersion = okPayload.serverVersion;

            done = true;
            clearTimeout(deadline);
            conn.off('frame', onFrame);
            conn.off('error', onError);
            conn.off('close', onClose);
            resolve();
          }
        } catch (err) {
          fail(err instanceof Error ? err : new Error(String(err)));
        }
      };

      conn.on('frame', onFrame);
      conn.on('error', onError);
      conn.on('close', onClose);

      const helloTs = this.now();
      const helloPayload: AuthHelloPayload = {
        protocolVersion: PROTOCOL_VERSION,
        clientName: this.clientName,
        clientVersion: this.clientVersion,
        sessionId: this.sessionId,
        clientNonce: this.clientNonce,
        clientTimestampMs: helloTs,
      };
      const helloEnv: IpcEnvelope<AuthHelloPayload> = {
        protocolVersion: PROTOCOL_VERSION,
        messageId: `m${randomHex(8)}`,
        timestampMs: helloTs,
        kind: 'request',
        command: 'auth.hello',
        payload: helloPayload,
      };
      conn.writeFrame(JSON.stringify(helloEnv));
    });
  }

  private parseAndValidateEnvelope(raw: string): IpcEnvelope {
    let parsed: unknown;
    try {
      parsed = JSON.parse(raw);
    } catch {
      throw new IpcClientError('INVALID_SCHEMA', 'Received invalid JSON envelope');
    }
    const v = this.validator.validate('ipc-envelope', parsed);
    if (!v.valid) {
      throw new IpcClientError('INVALID_SCHEMA', `Invalid envelope: ${v.errors.join('; ')}`);
    }
    return parsed as IpcEnvelope;
  }

  private verifyAndUnwrapSignedFrame(raw: string): IpcEnvelope {
    if (!this.secretBuf) {
      throw new IpcClientError('INTERNAL_ERROR', 'Missing session secret');
    }
    let parsed: unknown;
    try {
      parsed = JSON.parse(raw);
    } catch {
      throw new IpcClientError('INVALID_SCHEMA', 'Received invalid JSON frame');
    }
    const fv = this.validator.validate('signed-frame', parsed);
    if (!fv.valid) {
      throw new IpcClientError('INVALID_SCHEMA', `Invalid signed frame: ${fv.errors.join('; ')}`);
    }
    const frame = parsed as SignedFrame;
    if (frame.direction !== 's2c') {
      throw new IpcClientError('PROTOCOL_ERROR', `Unexpected frame direction: ${frame.direction}`);
    }
    if (frame.seq !== this.rxSeq) {
      throw new IpcClientError(
        'REPLAY_DETECTED',
        `Unexpected s2c seq: expected ${this.rxSeq}, got ${frame.seq}`,
      );
    }
    const expectedMac = hmacHex(
      this.secretBuf,
      frameMacInput(
        this.sessionId,
        this.clientNonce,
        this.serverNonce,
        's2c',
        frame.seq,
        frame.envelopeJson,
      ),
    );
    if (!constantTimeHexEqual(expectedMac, frame.mac)) {
      throw new IpcClientError('UNAUTHORIZED', 'Frame MAC verification failed');
    }
    this.rxSeq++;
    return this.parseAndValidateEnvelope(frame.envelopeJson);
  }

  private handleSignedFrame(raw: string): void {
    let env: IpcEnvelope;
    try {
      env = this.verifyAndUnwrapSignedFrame(raw);
    } catch (err) {
      this.teardown(err instanceof Error ? err : new IpcClientError('PROTOCOL_ERROR', String(err)));
      return;
    }

    if (env.kind === 'event') {
      this.emit('event', env);
      if (env.command === 'obs.event') {
        const evCheck = this.validator.validate('obs-event', env.payload);
        if (evCheck.valid) {
          this.emit('obsEvent', env.payload as unknown as ObsEventPayload);
        }
      }
      return;
    }
    if (env.kind !== 'response' || !env.correlationId) {
      return;
    }
    const req = this.pending.get(env.correlationId);
    if (!req) {
      return;
    }
    this.pending.delete(env.correlationId);
    clearTimeout(req.timer);
    req.cleanupAbort?.();

    if (env.error) {
      const e: IpcError = env.error;
      req.reject(new IpcClientError(e.code, e.message, e.retryable));
      return;
    }

    const resSchema = COMMAND_SCHEMAS[req.command].response;
    const resCheck = this.validator.validate(resSchema, env.payload);
    if (!resCheck.valid) {
      req.reject(
        new IpcClientError(
          'INVALID_SCHEMA',
          `Response for ${req.command} failed schema check: ${resCheck.errors.join('; ')}`,
        ),
      );
      return;
    }
    req.resolve(env.payload);
  }

  private teardown(reason: Error): void {
    const wasConnected = this.conn !== null || this.authenticated;
    this.authenticated = false;
    if (this.heartbeatTimer) {
      clearInterval(this.heartbeatTimer);
      this.heartbeatTimer = null;
    }
    if (this.conn) {
      const c = this.conn;
      this.conn = null;
      c.removeAllListeners();
      c.close();
    }
    if (this.secretBuf) {
      this.secretBuf.fill(0);
      this.secretBuf = null;
    }
    for (const [, p] of this.pending) {
      clearTimeout(p.timer);
      p.cleanupAbort?.();
      p.reject(reason);
    }
    this.pending.clear();
    if (wasConnected) {
      this.emit('disconnected', reason);
    }
  }
}
