export const HANDSHAKE_COMMANDS = [
  'auth.hello',
  'auth.challenge',
  'auth.authenticate',
  'auth.authenticated',
] as const;

export const ALLOWLISTED_COMMANDS = [
  // Phase 0 foundation
  'system.ping',
  'system.getStatus',
  'obs.getPluginStatus',
  // Phase 1 — Scene Controller
  'scene.list',
  'scene.getActive',
  'scene.switch',
  // Phase 1 — Source Controller
  'source.list',
  'source.getInfo',
  'source.listForScene',
  'source.getVisibility',
  'source.setVisibility',
  // Phase 1 — Audio Controller
  'audio.listSources',
  'audio.getSource',
  'audio.setVolume',
  'audio.setMute',
  'audio.listDevices',
  // Phase 1 — Output Controller
  'output.getStatus',
  'output.startStreaming',
  'output.stopStreaming',
  'output.startRecording',
  'output.stopRecording',
  'output.startVirtualCam',
  'output.stopVirtualCam',
  // Phase 1 — Device & System Telemetry
  'device.list',
  'system.getTelemetry',
] as const;

export type HandshakeCommand = (typeof HANDSHAKE_COMMANDS)[number];
export type AllowlistedCommand = (typeof ALLOWLISTED_COMMANDS)[number];

export function isHandshakeCommand(command: string): command is HandshakeCommand {
  return (HANDSHAKE_COMMANDS as readonly string[]).includes(command);
}

export function isAllowlistedCommand(command: string): command is AllowlistedCommand {
  return (ALLOWLISTED_COMMANDS as readonly string[]).includes(command);
}

/** Request / response payload schema names for each allowlisted command. */
export const COMMAND_SCHEMAS: Record<AllowlistedCommand, { request: string; response: string }> = {
  'system.ping': { request: 'system-ping-request', response: 'system-ping-response' },
  'system.getStatus': { request: 'empty-request', response: 'system-getStatus-response' },
  'obs.getPluginStatus': { request: 'empty-request', response: 'obs-getPluginStatus-response' },
  'scene.list': { request: 'empty-request', response: 'scene-list-response' },
  'scene.getActive': { request: 'empty-request', response: 'scene-getActive-response' },
  'scene.switch': { request: 'scene-switch-request', response: 'scene-switch-response' },
  'source.list': { request: 'empty-request', response: 'source-list-response' },
  'source.getInfo': { request: 'source-target-request', response: 'source-getInfo-response' },
  'source.listForScene': {
    request: 'source-listForScene-request',
    response: 'source-listForScene-response',
  },
  'source.getVisibility': {
    request: 'source-getVisibility-request',
    response: 'source-getVisibility-response',
  },
  'source.setVisibility': {
    request: 'source-setVisibility-request',
    response: 'source-setVisibility-response',
  },
  'audio.listSources': { request: 'empty-request', response: 'audio-listSources-response' },
  'audio.getSource': { request: 'source-target-request', response: 'audio-source-info' },
  'audio.setVolume': { request: 'audio-setVolume-request', response: 'audio-setVolume-response' },
  'audio.setMute': { request: 'audio-setMute-request', response: 'audio-setMute-response' },
  'audio.listDevices': { request: 'empty-request', response: 'audio-listDevices-response' },
  'output.getStatus': { request: 'empty-request', response: 'output-getStatus-response' },
  'output.startStreaming': {
    request: 'empty-request',
    response: 'output-streaming-change-response',
  },
  'output.stopStreaming': {
    request: 'empty-request',
    response: 'output-streaming-change-response',
  },
  'output.startRecording': {
    request: 'empty-request',
    response: 'output-recording-change-response',
  },
  'output.stopRecording': {
    request: 'empty-request',
    response: 'output-recording-change-response',
  },
  'output.startVirtualCam': {
    request: 'empty-request',
    response: 'output-virtualCam-change-response',
  },
  'output.stopVirtualCam': {
    request: 'empty-request',
    response: 'output-virtualCam-change-response',
  },
  'device.list': { request: 'empty-request', response: 'device-list-response' },
  'system.getTelemetry': { request: 'empty-request', response: 'system-getTelemetry-response' },
};

/** Payload schema names for handshake commands (by command). */
export const HANDSHAKE_SCHEMAS: Record<HandshakeCommand, string> = {
  'auth.hello': 'auth-hello',
  'auth.challenge': 'auth-challenge',
  'auth.authenticate': 'auth-authenticate',
  'auth.authenticated': 'auth-authenticated',
};
