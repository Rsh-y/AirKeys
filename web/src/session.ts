import { hmac } from '@noble/hashes/hmac';
import { sha256 } from '@noble/hashes/sha256';

export const AUTH_FRAME_TAG_BYTES = 8;
export const AUTH_FRAME_MAX_PAYLOAD = 240;
export const SESSION_HELLO_TYPE = 0x7f;
export const SESSION_CHALLENGE_TYPE = 0x80;
export const SESSION_AUTH_TYPE = 0x81;
const NONCE_BYTES = 16;
const TOKEN_BYTES = 32;
const encoder = new TextEncoder();

function concat(...parts: Uint8Array[]): Uint8Array {
  const length = parts.reduce((sum, part) => sum + part.length, 0);
  const result = new Uint8Array(length);
  let offset = 0;
  for (const part of parts) { result.set(part, offset); offset += part.length; }
  return result;
}

function tagEqual(a: Uint8Array, b: Uint8Array): boolean {
  if (a.length !== b.length) return false;
  let diff = 0;
  for (let i = 0; i < a.length; i++) diff |= a[i] ^ b[i];
  return diff === 0;
}

function assertNonce(nonce: Uint8Array, name: string): void {
  if (nonce.length !== NONCE_BYTES) throw new RangeError(`${name} must be 16 bytes`);
}

export function makeSessionHello(clientNonce: Uint8Array): Uint8Array {
  assertNonce(clientNonce, 'client nonce');
  return concat(Uint8Array.of(SESSION_HELLO_TYPE), clientNonce);
}

export function readSessionChallenge(frame: Uint8Array): Uint8Array {
  if (frame.length !== NONCE_BYTES + 1 || frame[0] !== SESSION_CHALLENGE_TYPE) throw new Error('invalid server challenge');
  return frame.slice(1);
}

export function makeSessionAuth(clientNonce: Uint8Array, proof: Uint8Array): Uint8Array {
  assertNonce(clientNonce, 'client nonce');
  if (proof.length !== TOKEN_BYTES) throw new RangeError('auth proof must be 32 bytes');
  return concat(Uint8Array.of(SESSION_AUTH_TYPE), clientNonce, proof);
}

export function tokenHash(token: Uint8Array): Uint8Array {
  if (token.length !== TOKEN_BYTES) throw new RangeError('device token must be 32 bytes');
  return sha256(token);
}

export function makeAuthProof(token: Uint8Array, serverNonce: Uint8Array, clientNonce: Uint8Array): Uint8Array {
  assertNonce(serverNonce, 'server nonce');
  assertNonce(clientNonce, 'client nonce');
  return hmac(sha256, tokenHash(token), concat(encoder.encode('AirKeys auth v1'), serverNonce, clientNonce));
}

function directionalKeys(token: Uint8Array, serverNonce: Uint8Array, clientNonce: Uint8Array) {
  assertNonce(serverNonce, 'server nonce');
  assertNonce(clientNonce, 'client nonce');
  const secret = hmac(sha256, tokenHash(token), concat(encoder.encode('AirKeys session v1'), serverNonce, clientNonce));
  return {
    tx: hmac(sha256, secret, encoder.encode('AirKeys c2s v1')),
    rx: hmac(sha256, secret, encoder.encode('AirKeys s2c v1')),
  };
}

export type AuthenticatedFrame = { type: number; counter: number; payload: Uint8Array };

export class SecureChannel {
  readonly proof: Uint8Array;
  private readonly txKey: Uint8Array;
  private readonly rxKey: Uint8Array;
  private txCounter = 1;
  private rxCounter = 1;
  private active = true;

  constructor(token: Uint8Array, serverNonce: Uint8Array, clientNonce: Uint8Array, role: 'client' | 'server' = 'client') {
    this.proof = makeAuthProof(token, serverNonce, clientNonce);
    const keys = directionalKeys(token, serverNonce, clientNonce);
    this.txKey = role === 'client' ? keys.tx : keys.rx;
    this.rxKey = role === 'client' ? keys.rx : keys.tx;
  }

  encode(type: number, payload = new Uint8Array()): Uint8Array {
    if (!this.active) throw new Error('session is closed');
    if (!Number.isInteger(type) || type < 0 || type > 255 || payload.length > AUTH_FRAME_MAX_PAYLOAD) throw new RangeError('invalid frame');
    if (this.txCounter > 0xffffffff) throw new Error('transmit counter exhausted');
    const out = new Uint8Array(13 + payload.length);
    out[0] = type;
    new DataView(out.buffer).setUint32(1, this.txCounter, false);
    out.set(payload, 5);
    const tag = hmac(sha256, this.txKey, out.subarray(0, 5 + payload.length));
    out.set(tag.subarray(0, AUTH_FRAME_TAG_BYTES), 5 + payload.length);
    this.txCounter++;
    if (this.txCounter > 0xffffffff) this.active = false;
    return out;
  }

  decode(frame: Uint8Array): AuthenticatedFrame {
    if (!this.active) throw new Error('session is closed');
    if (frame.length < 13 || frame.length > 13 + AUTH_FRAME_MAX_PAYLOAD) throw new RangeError('invalid authenticated frame size');
    const view = new DataView(frame.buffer, frame.byteOffset, frame.byteLength);
    const counter = view.getUint32(1, false);
    if (counter !== this.rxCounter || counter === 0) throw new Error('replayed or out-of-order frame');
    const signedLength = frame.length - AUTH_FRAME_TAG_BYTES;
    const expected = hmac(sha256, this.rxKey, frame.subarray(0, signedLength)).subarray(0, AUTH_FRAME_TAG_BYTES);
    if (!tagEqual(expected, frame.subarray(signedLength))) throw new Error('invalid frame authentication tag');
    const payload = frame.slice(5, signedLength);
    this.rxCounter++;
    if (this.rxCounter > 0xffffffff) this.active = false;
    return { type: frame[0], counter, payload };
  }

  close(): void {
    this.txKey.fill(0);
    this.rxKey.fill(0);
    this.proof.fill(0);
    this.active = false;
  }
}
