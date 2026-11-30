export const PROTOCOL_VERSION = '1.0' as const;

export type MessageKind = 'request' | 'response' | 'event';

export type IpcErrorCode =
  | 'UNAUTHORIZED'
  | 'REPLAY_DETECTED'
  | 'TIMESTAMP_OUT_OF_RANGE'
  | 'CONNECTION_LIMIT_EXCEEDED'
  | 'INVALID_SCHEMA'
  | 'COMMAND_NOT_ALLOWED'
  | 'PROTOCOL_ERROR'
  | 'REQUEST_TIMEOUT'
  | 'INTERNAL_ERROR';

export interface IpcError {
  code: IpcErrorCode;
  message: string;
  retryable: boolean;
}

export interface IpcEnvelope<P = Record<string, unknown>> {
  protocolVersion: typeof PROTOCOL_VERSION;
  messageId: string;
  correlationId?: string;
  timestampMs: number;
  kind: MessageKind;
  command: string;
  payload: P;
  error?: IpcError;
}

export type Direction = 'c2s' | 's2c';

export interface SignedFrame {
  seq: number;
  direction: Direction;
  envelopeJson: string;
  mac: string;
}

export interface AuthHelloPayload {
  protocolVersion: typeof PROTOCOL_VERSION;
  clientName: string;
  clientVersion: string;
  sessionId: string;
  clientNonce: string;
  clientTimestampMs: number;
}

export interface AuthChallengePayload {
  protocolVersion: typeof PROTOCOL_VERSION;
  sessionId: string;
  serverNonce: string;
  serverTimestampMs: number;
  serverProof: string;
}

export interface AuthAuthenticatePayload {
  sessionId: string;
  clientNonce: string;
  serverNonce: string;
  clientAuthTimestampMs: number;
  clientProof: string;
}

export interface AuthAuthenticatedPayload {
  authenticated: true;
  serverVersion: string;
}

export interface SessionTokenFile {
  protocolVersion: typeof PROTOCOL_VERSION;
  sessionId: string;
  pipeName: string;
  secretHex: string;
  createdAtMs: number;
}

export interface SystemPingRequest {
  echo?: string;
}
export interface SystemPingResponse {
  pong: true;
  echo?: string;
  serverTimeMs: number;
}
export interface SystemGetStatusResponse {
  service: 'easybroadcast-native';
  version: string;
  mode: 'standalone-host' | 'obs-plugin';
  uptimeMs: number;
  authenticated: true;
}
export interface ObsGetPluginStatusResponse {
  pluginLoaded: boolean;
  obsVersion: string;
  frontendReady: boolean;
  ipcClientsConnected: number;
}

/** Frame size limits (bytes). Enforced on the 4-byte length header before allocation. */
export const PRE_AUTH_MAX_FRAME_BYTES = 16 * 1024;
export const POST_AUTH_MAX_FRAME_BYTES = 1024 * 1024;

/** Time windows (milliseconds). */
export const MAX_CLOCK_SKEW_MS = 30_000;
export const HANDSHAKE_TIMEOUT_MS = 3_000;
export const FRAME_STALL_TIMEOUT_MS = 5_000;
export const IDLE_TIMEOUT_MS = 45_000;
export const HEARTBEAT_INTERVAL_MS = 15_000;
export const REQUEST_TIMEOUT_MS = 5_000;
