export const HANDSHAKE_COMMANDS = [
  'auth.hello',
  'auth.challenge',
  'auth.authenticate',
  'auth.authenticated',
] as const;

export const ALLOWLISTED_COMMANDS = [
  'system.ping',
  'system.getStatus',
  'obs.getPluginStatus',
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
};

/** Payload schema names for handshake commands (by command). */
export const HANDSHAKE_SCHEMAS: Record<HandshakeCommand, string> = {
  'auth.hello': 'auth-hello',
  'auth.challenge': 'auth-challenge',
  'auth.authenticate': 'auth-authenticate',
  'auth.authenticated': 'auth-authenticated',
};
