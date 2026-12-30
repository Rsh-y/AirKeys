import { describe, expect, it } from 'vitest';
import { x25519 } from '@noble/curves/ed25519';
import { finishPairing, createPairingKey, decodeBase64Url, encodeBase64Url } from './pairing';

describe('browser pairing primitives', () => {
  it('derives the same token and comparison code from either X25519 side', () => {
    const browser = createPairingKey();
    const devicePrivate = x25519.utils.randomPrivateKey();
    const devicePublic = x25519.getPublicKey(devicePrivate);
    const clientNonce = Uint8Array.from({ length: 16 }, (_, i) => i);
    const serverNonce = Uint8Array.from({ length: 16 }, (_, i) => 31 - i);
    const browserResult = finishPairing(browser.privateKey, devicePublic, clientNonce, serverNonce);
    const deviceResult = finishPairing(devicePrivate, browser.publicKey, clientNonce, serverNonce);
    expect(browserResult.token).toEqual(deviceResult.token);
    expect(browserResult.code).toBe(deviceResult.code);
    expect(browserResult.code).toMatch(/^\d{6}$/u);
  });

  it('matches the documented pairing derivation vector', () => {
    const browserPrivate = Uint8Array.from({ length: 32 }, (_, i) => i + 1);
    const devicePrivate = Uint8Array.from({ length: 32 }, (_, i) => i + 100);
    const browserPublic = x25519.getPublicKey(browserPrivate);
    const devicePublic = x25519.getPublicKey(devicePrivate);
    const clientNonce = Uint8Array.from({ length: 16 }, (_, i) => i);
    const serverNonce = Uint8Array.from({ length: 16 }, (_, i) => 31 - i);
    const result = finishPairing(browserPrivate, devicePublic, clientNonce, serverNonce);
    expect(Array.from(result.token, byte => byte.toString(16).padStart(2, '0')).join(''))
      .toBe('48fcd629dd21509f25be0210232f4a631af4395f03bb97e691938fadc40bdfb4');
    expect(result.code).toBe('208559');
    expect(browserPublic).toHaveLength(32);
  });

  it('encodes and validates base64url values', () => {
    const source = Uint8Array.from([0, 1, 2, 253, 254, 255]);
    expect(decodeBase64Url(encodeBase64Url(source), source.length)).toEqual(source);
    expect(() => decodeBase64Url('abc=', 2)).toThrow();
    expect(() => decodeBase64Url('AA', 2)).toThrow();
  });
});
