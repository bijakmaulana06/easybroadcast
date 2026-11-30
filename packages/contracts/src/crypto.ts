import { createHmac, randomBytes, randomUUID, timingSafeEqual } from 'node:crypto';
import type { Direction } from './types.js';

export function randomHex(byteCount: number): string {
  return randomBytes(byteCount).toString('hex');
}

export function newSessionId(): string {
  return randomUUID();
}

export function hmacHex(secret: Buffer, input: string): string {
  return createHmac('sha256', secret).update(input, 'utf8').digest('hex');
}

/** Constant-time comparison of two lowercase-hex strings of equal expected length. */
export function constantTimeHexEqual(a: string, b: string): boolean {
  const ab = Buffer.from(a, 'utf8');
  const bb = Buffer.from(b, 'utf8');
  if (ab.length !== bb.length) {
    return false;
  }
  return timingSafeEqual(ab, bb);
}

export function serverProofInput(
  sessionId: string,
  clientNonce: string,
  serverNonce: string,
  serverTimestampMs: number,
): string {
  return `eb-v1|srv|${sessionId}|${clientNonce}|${serverNonce}|${serverTimestampMs}`;
}

export function clientProofInput(
  sessionId: string,
  clientNonce: string,
  serverNonce: string,
  clientAuthTimestampMs: number,
): string {
  return `eb-v1|cli|${sessionId}|${clientNonce}|${serverNonce}|${clientAuthTimestampMs}`;
}

export function frameMacInput(
  sessionId: string,
  clientNonce: string,
  serverNonce: string,
  direction: Direction,
  seq: number,
  envelopeJson: string,
): string {
  return `eb-v1|msg|${sessionId}|${clientNonce}|${serverNonce}|${direction}|${seq}|${envelopeJson}`;
}

export function secretFromHex(secretHex: string): Buffer {
  if (!/^[0-9a-f]{64}$/.test(secretHex)) {
    throw new Error('secretHex must be 64 lowercase hex characters');
  }
  return Buffer.from(secretHex, 'hex');
}
