import { describe, expect, it } from 'vitest';
import { decodeFrame, encodeFrame } from './protocol';
describe('binary frame helper', () => {
  it('round trips type, sequence and payload', () => {
    const f = { type: 3, seq: 0x10203040, payload: new Uint8Array([4, 5]) };
    expect(decodeFrame(encodeFrame(f))).toEqual(f);
  });
  it('keeps the dispatcher header inside the authenticated session payload', () => {
    const heartbeat = encodeFrame({ type: 6, seq: 1, payload: new Uint8Array() });
    expect(Array.from(heartbeat)).toEqual([6, 0, 0, 0, 1]);
    expect(decodeFrame(heartbeat)).toEqual({ type: 6, seq: 1, payload: new Uint8Array() });
  });
  it('rejects oversized payloads and truncated frames', () => {
    expect(() => encodeFrame({ type: 1, seq: 1, payload: new Uint8Array(241) })).toThrow(RangeError);
    expect(() => decodeFrame(new Uint8Array(4))).toThrow(RangeError);
  });
});
