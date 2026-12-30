import { describe, expect, it } from 'vitest';
import { makeAuthProof, makeSessionAuth, makeSessionHello, readSessionChallenge, SecureChannel } from './session';
import { decodeFrame, encodeFrame } from './protocol';

describe('authenticated session framing', () => {
  const token = Uint8Array.from({ length: 32 }, (_, i) => i + 1);
  const serverNonce = Uint8Array.from({ length: 16 }, (_, i) => 0xa0 + i);
  const clientNonce = Uint8Array.from({ length: 16 }, (_, i) => 0x10 + i);

  it('authenticates the token and carries a frame in each direction', () => {
    const client = new SecureChannel(token, serverNonce, clientNonce);
    const server = new SecureChannel(token, serverNonce, clientNonce, 'server');
    expect(client.proof).toEqual(makeAuthProof(token, serverNonce, clientNonce));
    const outgoing = client.encode(1, Uint8Array.of(2, 0, 4));
    expect(Array.from(outgoing, byte => byte.toString(16).padStart(2, '0')).join(''))
      .toBe('010000000102000492511bf81a20d056');
    expect(server.decode(outgoing)).toEqual({ type: 1, counter: 1, payload: Uint8Array.of(2, 0, 4) });
    const reply = server.encode(0x80, Uint8Array.of(0));
    expect(client.decode(reply)).toEqual({ type: 0x80, counter: 1, payload: Uint8Array.of(0) });
    client.close(); server.close();
  });

  it('rejects tampering, replay and out-of-order counters without advancing', () => {
    const client = new SecureChannel(token, serverNonce, clientNonce);
    const server = new SecureChannel(token, serverNonce, clientNonce, 'server');
    const frame = client.encode(2, Uint8Array.of(0, 0, 1));
    const tampered = frame.slice(); tampered[6] ^= 1;
    expect(() => server.decode(tampered)).toThrow('invalid frame authentication tag');
    expect(server.decode(frame).counter).toBe(1);
    expect(() => server.decode(frame)).toThrow('replayed or out-of-order frame');
    client.close(); server.close();
  });

  it('rejects malformed token and nonce lengths', () => {
    expect(() => new SecureChannel(new Uint8Array(8), serverNonce, clientNonce)).toThrow('device token must be 32 bytes');
    expect(() => makeAuthProof(token, new Uint8Array(8), clientNonce)).toThrow('server nonce must be 16 bytes');
  });

  it('encodes and validates the unauthenticated handshake messages', () => {
    const hello = makeSessionHello(clientNonce);
    expect(hello).toHaveLength(17);
    expect(hello[0]).toBe(0x7f);
    expect(hello.slice(1)).toEqual(clientNonce);

    const challenge = Uint8Array.of(0x80, ...serverNonce);
    expect(readSessionChallenge(challenge)).toEqual(serverNonce);
    expect(() => readSessionChallenge(challenge.slice(0, 16))).toThrow('invalid server challenge');
    expect(() => readSessionChallenge(Uint8Array.of(0x81, ...serverNonce))).toThrow('invalid server challenge');

    const proof = new Uint8Array(32).fill(0x5a);
    const auth = makeSessionAuth(clientNonce, proof);
    expect(auth).toHaveLength(49);
    expect(auth[0]).toBe(0x81);
    expect(auth.slice(1, 17)).toEqual(clientNonce);
    expect(auth.slice(17)).toEqual(proof);
    expect(() => makeSessionHello(new Uint8Array(15))).toThrow('client nonce must be 16 bytes');
    expect(() => makeSessionAuth(clientNonce, new Uint8Array(31))).toThrow('auth proof must be 32 bytes');
  });

  it('carries the sequenced dispatcher frame inside the authenticated input payload', () => {
    const client = new SecureChannel(token, serverNonce, clientNonce);
    const server = new SecureChannel(token, serverNonce, clientNonce, 'server');
    const keyboard = Uint8Array.of(0, 0, 0x04, 0, 0, 0, 0, 0);
    const input = encodeFrame({ type: 1, seq: 1, payload: keyboard });
    const verified = server.decode(client.encode(1, input));
    expect(verified.type).toBe(1);
    expect(decodeFrame(verified.payload)).toEqual({ type: 1, seq: 1, payload: keyboard });
    client.close(); server.close();
  });
});
