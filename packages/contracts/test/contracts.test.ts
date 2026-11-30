import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { describe, expect, it } from 'vitest';
import {
  ALLOWLISTED_COMMANDS,
  COMMAND_SCHEMAS,
  ContractValidator,
  clientProofInput,
  constantTimeHexEqual,
  fixturesDir,
  frameMacInput,
  hmacHex,
  isAllowlistedCommand,
  isHandshakeCommand,
  secretFromHex,
  serverProofInput,
} from '../src/index.js';

interface Manifest {
  cases: { schema: string; file: string; valid: boolean }[];
}

const validator = new ContractValidator();
const manifest = JSON.parse(readFileSync(join(fixturesDir(), 'manifest.json'), 'utf8')) as Manifest;

describe('shared fixtures (Ajv2020)', () => {
  it('has at least 12 valid and 18 invalid fixtures', () => {
    expect(manifest.cases.filter((c) => c.valid).length).toBeGreaterThanOrEqual(12);
    expect(manifest.cases.filter((c) => !c.valid).length).toBeGreaterThanOrEqual(18);
  });

  for (const c of manifest.cases) {
    it(`${c.valid ? 'accepts' : 'rejects'} ${c.file} against ${c.schema}`, () => {
      const data: unknown = JSON.parse(readFileSync(join(fixturesDir(), c.file), 'utf8'));
      const result = validator.validate(c.schema, data);
      expect(result.valid, result.errors.join('; ')).toBe(c.valid);
    });
  }
});

describe('allowlist', () => {
  it('allows Phase 0 and Phase 1 allowlisted commands only', () => {
    expect(ALLOWLISTED_COMMANDS).toContain('system.ping');
    expect(ALLOWLISTED_COMMANDS).toContain('scene.switch');
    expect(ALLOWLISTED_COMMANDS).toContain('source.setVisibility');
    expect(ALLOWLISTED_COMMANDS).toContain('audio.setVolume');
    expect(ALLOWLISTED_COMMANDS).toContain('output.startRecording');
    expect(ALLOWLISTED_COMMANDS).toContain('device.list');
    expect(ALLOWLISTED_COMMANDS).toContain('system.getTelemetry');
    expect(isAllowlistedCommand('system.ping')).toBe(true);
    expect(isAllowlistedCommand('scene.switch')).toBe(true);
    expect(isAllowlistedCommand('shell.exec')).toBe(false);
    expect(isAllowlistedCommand('auth.hello')).toBe(false);
    expect(isHandshakeCommand('auth.hello')).toBe(true);
    expect(isHandshakeCommand('system.ping')).toBe(false);
  });

  it('has request and response schemas for every allowlisted command', () => {
    for (const cmd of ALLOWLISTED_COMMANDS) {
      expect(validator.has(COMMAND_SCHEMAS[cmd].request)).toBe(true);
      expect(validator.has(COMMAND_SCHEMAS[cmd].response)).toBe(true);
    }
  });
});

describe('crypto helpers', () => {
  it('matches RFC 4231 test case 2 for HMAC-SHA256', () => {
    const mac = hmacHex(Buffer.from('Jefe', 'utf8'), 'what do ya want for nothing?');
    expect(mac).toBe('5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843');
  });

  it('builds the exact canonical proof strings', () => {
    expect(serverProofInput('S', 'CN', 'SN', 5)).toBe('eb-v1|srv|S|CN|SN|5');
    expect(clientProofInput('S', 'CN', 'SN', 6)).toBe('eb-v1|cli|S|CN|SN|6');
    expect(frameMacInput('S', 'CN', 'SN', 'c2s', 7, '{"a":1}')).toBe(
      'eb-v1|msg|S|CN|SN|c2s|7|{"a":1}',
    );
  });

  it('compares hex in constant time and rejects length mismatch', () => {
    expect(constantTimeHexEqual('ab', 'ab')).toBe(true);
    expect(constantTimeHexEqual('ab', 'ac')).toBe(false);
    expect(constantTimeHexEqual('ab', 'abc')).toBe(false);
  });

  it('rejects malformed secrets', () => {
    expect(() => secretFromHex('zz')).toThrow();
    expect(secretFromHex('a'.repeat(64)).length).toBe(32);
  });
});
