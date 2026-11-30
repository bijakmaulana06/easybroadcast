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
  | 'INTERNAL_ERROR'
  | 'OBS_NOT_CONNECTED'
  | 'PERMISSION_DENIED'
  | 'TARGET_NOT_FOUND'
  | 'TARGET_UNAVAILABLE'
  | 'CONFLICT_STATE'
  | 'STATE_VERIFICATION_FAILED'
  | 'EXECUTION_CANCELLED'
  | 'UNSUPPORTED_OPERATION';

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

// ------------------------------------------------------------------ Phase 1 Production Command Types

export interface SceneInfo {
  name: string;
  uuid: string;
  index: number;
  itemCount: number;
  isActive: boolean;
}

export interface SceneListResponse {
  activeSceneName: string | null;
  previewSceneName: string | null;
  studioMode: boolean;
  scenes: SceneInfo[];
}

export interface SceneGetActiveResponse {
  name: string | null;
  uuid: string | null;
  itemCount: number;
  transitionName: string | null;
  transitionDurationMs: number | null;
}

export interface SceneSwitchRequest {
  sceneName?: string;
  sceneUuid?: string;
}

export interface SceneSwitchResponse {
  previousSceneName: string | null;
  activeSceneName: string;
  activeSceneUuid: string;
  verified: true;
}

export interface SourceSummary {
  name: string;
  uuid: string;
  typeId: string;
  unversionedTypeId: string;
  hasVideo: boolean;
  hasAudio: boolean;
  active: boolean;
  showing: boolean;
}

export interface SourceListResponse {
  sources: SourceSummary[];
}

export interface SourceTargetRequest {
  sourceName?: string;
  sourceUuid?: string;
}

export interface SourceGetInfoResponse extends SourceSummary {
  width: number;
  height: number;
  configuredDeviceId: string | null;
}

export interface SourceListForSceneRequest {
  sceneName?: string;
  sceneUuid?: string;
}

export interface SceneItemInfo {
  sceneItemId: number;
  sourceName: string;
  sourceUuid: string;
  sourceTypeId: string;
  visible: boolean;
  locked: boolean;
  isGroup: boolean;
}

export interface SourceListForSceneResponse {
  sceneName: string;
  sceneUuid: string;
  items: SceneItemInfo[];
}

export interface SourceGetVisibilityRequest {
  sceneName: string;
  sourceName?: string;
  sceneItemId?: number;
}

export interface SourceGetVisibilityResponse {
  sceneName: string;
  sceneItemId: number;
  sourceName: string;
  visible: boolean;
}

export interface SourceSetVisibilityRequest {
  sceneName: string;
  sourceName?: string;
  sceneItemId?: number;
  visible: boolean;
}

export interface SourceSetVisibilityResponse {
  sceneName: string;
  sceneItemId: number;
  sourceName: string;
  visible: boolean;
  verified: true;
}

export interface AudioMeterSnapshot {
  available: boolean;
  channels: number;
  magnitudeDb: number[];
  peakDb: number[];
  inputPeakDb: number[];
  updatedAtMs: number | null;
}

export interface AudioSourceInfo {
  name: string;
  uuid: string;
  typeId: string;
  volumeMul: number;
  volumeDb: number;
  muted: boolean;
  active: boolean;
  audioMixers: number;
  configuredDeviceId: string | null;
  deviceAvailable: boolean | null;
  meter: AudioMeterSnapshot;
}

export interface AudioListSourcesResponse {
  sources: AudioSourceInfo[];
}

export interface AudioSetVolumeRequest {
  sourceName?: string;
  sourceUuid?: string;
  volumeMul?: number;
  volumeDb?: number;
}

export interface AudioSetVolumeResponse {
  name: string;
  uuid: string;
  volumeMul: number;
  volumeDb: number;
  verified: true;
}

export interface AudioSetMuteRequest {
  sourceName?: string;
  sourceUuid?: string;
  muted: boolean;
}

export interface AudioSetMuteResponse {
  name: string;
  uuid: string;
  muted: boolean;
  verified: true;
}

export type DeviceAvailabilityState = 'AVAILABLE' | 'UNAVAILABLE';
export type DeviceDiscoverySource =
  'obs-plugin-properties' | 'win32-mmdevice' | 'win32-dshow' | 'mock';

export interface AudioDeviceInfo {
  deviceId: string;
  name: string;
  isDefault: boolean;
  state: DeviceAvailabilityState;
  discoverySource: DeviceDiscoverySource;
}

export interface AudioListDevicesResponse {
  inputDevices: AudioDeviceInfo[];
  outputDevices: AudioDeviceInfo[];
}

export interface StreamingStatus {
  active: boolean;
  starting: boolean;
  stopping: boolean;
  reconnecting: boolean;
  totalBytes: number;
  totalFrames: number;
  droppedFrames: number;
  congestion: number;
  lastError: string | null;
  serviceConfigured: boolean;
}

export interface RecordingStatus {
  active: boolean;
  paused: boolean;
  starting: boolean;
  stopping: boolean;
  outputPath: string | null;
  lastRecordingPath: string | null;
  totalBytes: number;
  totalFrames: number;
  droppedFrames: number;
  lastError: string | null;
}

export interface VirtualCamStatus {
  active: boolean;
}

export interface OutputGetStatusResponse {
  streaming: StreamingStatus;
  recording: RecordingStatus;
  virtualCam: VirtualCamStatus;
}

export interface OutputStreamingChangeResponse {
  active: boolean;
  verified: true;
  totalFrames: number;
}

export interface OutputRecordingChangeResponse {
  active: boolean;
  verified: true;
  outputPath: string | null;
  lastRecordingPath: string | null;
}

export interface OutputVirtualCamChangeResponse {
  active: boolean;
  verified: true;
}

export type OsDeviceKind = 'video_input' | 'audio_input' | 'audio_output';

export interface OsDeviceDescriptor {
  deviceId: string;
  name: string;
  kind: OsDeviceKind;
  isDefault: boolean;
  state: DeviceAvailabilityState;
  discoverySource: DeviceDiscoverySource;
}

export interface ObsConfiguredDevice {
  sourceName: string;
  sourceUuid: string;
  sourceTypeId: string;
  kind: OsDeviceKind | 'media_source';
  configuredDeviceId: string | null;
  localFile: string | null;
  availability: 'AVAILABLE' | 'UNAVAILABLE' | 'UNSUPPORTED';
  matchedOsDeviceName: string | null;
}

export interface DeviceListResponse {
  osDevices: OsDeviceDescriptor[];
  obsConfiguredDevices: ObsConfiguredDevice[];
}

export interface SystemGetTelemetryResponse {
  obsVersion: string | null;
  activeFps: number | null;
  totalRenderedFrames: number | null;
  laggedRenderedFrames: number | null;
  cpuUsagePercent: number | null;
  processResidentBytes: number | null;
  physicalCores: number | null;
  systemTotalMemoryBytes: number | null;
  systemAvailableMemoryBytes: number | null;
}

export type ObsEventType =
  | 'scene.changed'
  | 'scene.listChanged'
  | 'source.changed'
  | 'source.visibilityChanged'
  | 'audio.volumeChanged'
  | 'audio.muteChanged'
  | 'output.streamingStarted'
  | 'output.streamingStopped'
  | 'output.recordingStarted'
  | 'output.recordingStopped'
  | 'output.virtualCamStarted'
  | 'output.virtualCamStopped'
  | 'device.availabilityChanged'
  | 'obs.exiting';

export interface ObsEventPayload {
  eventType: ObsEventType;
  occurredAtMs: number;
  data: Record<string, unknown>;
}

export type CommandExecutionStage =
  | 'REQUEST'
  | 'SCHEMA_VALIDATION'
  | 'TARGET_VALIDATION'
  | 'PERMISSION_CHECK'
  | 'EXECUTION'
  | 'STATE_VERIFICATION'
  | 'RESPONSE';

export type CommandExecutionStatus = 'PENDING' | 'SUCCEEDED' | 'FAILED' | 'CANCELLED';

export interface CommandExecutionRecord {
  commandId: string;
  correlationId: string;
  commandName: string;
  target: string | null;
  parameters: Record<string, unknown>;
  timestampMs: number;
  stage: CommandExecutionStage;
  status: CommandExecutionStatus;
  durationMs: number;
  verified: boolean;
  result?: Record<string, unknown>;
  error?: {
    code: string;
    message: string;
    retryable: boolean;
  };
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
