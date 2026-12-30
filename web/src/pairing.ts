import { x25519 } from '@noble/curves/ed25519';
import { hmac } from '@noble/hashes/hmac';
import { sha256 } from '@noble/hashes/sha256';

const encoder = new TextEncoder();
const bytes = (value: string) => encoder.encode(value);

function concat(...parts: Uint8Array[]): Uint8Array {
  const result = new Uint8Array(parts.reduce((sum, part) => sum + part.length, 0));
  let offset = 0;
  for (const part of parts) { result.set(part, offset); offset += part.length; }
  return result;
}

function requireLength(value: Uint8Array, expected: number, label: string): void {
  if (value.length !== expected) throw new RangeError(`${label} must be ${expected} bytes`);
}

export type PairingKey = { privateKey: Uint8Array; publicKey: Uint8Array };

/** Create the browser's ephemeral X25519 keypair. Keep privateKey only in memory. */
export function createPairingKey(): PairingKey {
  const privateKey = x25519.utils.randomPrivateKey();
  return { privateKey, publicKey: x25519.getPublicKey(privateKey) };
}

/** Derive the short comparison code and persistent device token used by pairing.c. */
export function finishPairing(privateKey: Uint8Array, devicePublicKey: Uint8Array,
  clientNonce: Uint8Array, serverNonce: Uint8Array) {
  requireLength(privateKey, 32, 'private key');
  requireLength(devicePublicKey, 32, 'device public key');
  requireLength(clientNonce, 16, 'client nonce');
  requireLength(serverNonce, 16, 'server nonce');
  const sharedSecret = x25519.getSharedSecret(privateKey, devicePublicKey);
  const token = hmac(sha256, sharedSecret,
    concat(bytes('AirKeys token v1'), clientNonce, serverNonce));
  const codeDigest = hmac(sha256, sharedSecret,
    concat(bytes('AirKeys compare v1'), clientNonce, serverNonce));
  const value = new DataView(codeDigest.buffer, codeDigest.byteOffset, codeDigest.byteLength).getUint32(0, false) % 1_000_000;
  // The caller keeps the ephemeral key only for the approval window and wipes it after approval/cancel.
  sharedSecret.fill(0);
  codeDigest.fill(0);
  return { token, code: String(value).padStart(6, '0') };
}

export function encodeBase64Url(value: Uint8Array): string {
  let binary = '';
  for (const byte of value) binary += String.fromCharCode(byte);
  return btoa(binary).replaceAll('+', '-').replaceAll('/', '_').replace(/=+$/u, '');
}

export function decodeBase64Url(value: string, length: number): Uint8Array {
  if (!/^[A-Za-z0-9_-]+$/u.test(value)) throw new TypeError('invalid base64url data');
  const binary = atob(value.replaceAll('-', '+').replaceAll('_', '/') + '='.repeat((4 - value.length % 4) % 4));
  const result = Uint8Array.from(binary, char => char.charCodeAt(0));
  requireLength(result, length, 'decoded value');
  if (encodeBase64Url(result) !== value) throw new TypeError('non-canonical base64url data');
  return result;
}
