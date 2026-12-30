export type Frame = { type: number; seq: number; payload: Uint8Array };
export function encodeFrame(frame: Frame): Uint8Array {
  if (frame.payload.length > 240) throw new RangeError('payload too large');
  const out = new Uint8Array(5 + frame.payload.length);
  out[0] = frame.type; new DataView(out.buffer).setUint32(1, frame.seq, false); out.set(frame.payload, 5); return out;
}
export function decodeFrame(data: Uint8Array): Frame {
  if (data.length < 5 || data.length > 245) throw new RangeError('invalid frame size');
  return { type: data[0], seq: new DataView(data.buffer, data.byteOffset, data.byteLength).getUint32(1, false), payload: data.slice(5) };
}
