import { lstatSync, readFileSync } from 'node:fs';
import { join } from 'node:path';
import { ContractValidator, type SessionTokenFile } from '@easybroadcast/contracts';

export class TokenReadError extends Error {
  readonly code: 'TOKEN_MISSING' | 'TOKEN_UNSAFE_SYMLINK' | 'TOKEN_INVALID';
  constructor(code: 'TOKEN_MISSING' | 'TOKEN_UNSAFE_SYMLINK' | 'TOKEN_INVALID', message: string) {
    super(message);
    this.name = 'TokenReadError';
    this.code = code;
  }
}

export function defaultRunDir(): string {
  const localAppData = process.env['LOCALAPPDATA'];
  if (!localAppData) {
    throw new Error('LOCALAPPDATA environment variable is not set');
  }
  return join(localAppData, 'EasyBroadcast', 'run');
}

export function defaultTokenPath(runDir: string = defaultRunDir()): string {
  return join(runDir, 'ipc-session.json');
}

/**
 * Reads and validates `ipc-session.json` while refusing symlinks / reparse points on both the
 * directory and the token file.
 */
export function readSessionToken(
  tokenPath: string,
  validator: ContractValidator,
): SessionTokenFile {
  let fileStat;
  try {
    fileStat = lstatSync(tokenPath);
  } catch (err) {
    const code = (err as NodeJS.ErrnoException).code;
    if (code === 'ENOENT') {
      throw new TokenReadError('TOKEN_MISSING', `Session token not found at ${tokenPath}`);
    }
    throw new TokenReadError('TOKEN_INVALID', `Cannot stat session token: ${String(err)}`);
  }

  if (fileStat.isSymbolicLink() || !fileStat.isFile()) {
    throw new TokenReadError(
      'TOKEN_UNSAFE_SYMLINK',
      `Refusing non-regular or symlinked token file: ${tokenPath}`,
    );
  }

  let parsed: unknown;
  try {
    parsed = JSON.parse(readFileSync(tokenPath, 'utf8'));
  } catch (err) {
    throw new TokenReadError('TOKEN_INVALID', `Malformed token JSON: ${String(err)}`);
  }

  const res = validator.validate('session-token', parsed);
  if (!res.valid) {
    throw new TokenReadError(
      'TOKEN_INVALID',
      `Session token failed schema validation: ${res.errors.join('; ')}`,
    );
  }

  return parsed as SessionTokenFile;
}
