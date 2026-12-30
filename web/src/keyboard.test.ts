import { describe, expect, it } from 'vitest';
import { makeKeyboardReport, makeKeyReport } from './keyboard';

describe('on-screen US keyboard HID reports', () => {
  it('maps common shifted symbols to the matching usage and left Shift', () => {
    expect(Array.from(makeKeyReport('@', true)!)).toEqual([0x02, 0, 0x1f, 0, 0, 0, 0, 0]);
    expect(Array.from(makeKeyReport('#', true)!)).toEqual([0x02, 0, 0x20, 0, 0, 0, 0, 0]);
    expect(Array.from(makeKeyReport('?', true)!)).toEqual([0x02, 0, 0x38, 0, 0, 0, 0, 0]);
  });

  it('keeps letters lowercase by default and releases keys on pointer up', () => {
    expect(Array.from(makeKeyReport('Q', true)!)).toEqual([0, 0, 0x14, 0, 0, 0, 0, 0]);
    expect(Array.from(makeKeyReport('.', true)!)).toEqual([0, 0, 0x37, 0, 0, 0, 0, 0]);
    expect(Array.from(makeKeyReport('@', false)!)).toEqual(new Array(8).fill(0));
    expect(makeKeyReport('€', true)).toBeNull();
  });

  it('keeps latched modifiers through key-up and combines them with shifted symbols', () => {
    expect(Array.from(makeKeyReport('q', true, 0x01)!)).toEqual([0x01, 0, 0x14, 0, 0, 0, 0, 0]);
    expect(Array.from(makeKeyReport('q', false, 0x01)!)).toEqual([0x01, 0, 0, 0, 0, 0, 0, 0]);
    expect(Array.from(makeKeyReport('@', true, 0x01)!)).toEqual([0x03, 0, 0x1f, 0, 0, 0, 0, 0]);
  });

  it('preserves simultaneous pointer-held keys and uses the HID rollover code above six', () => {
    expect(Array.from(makeKeyboardReport(['a', 'b', '@']))).toEqual([0x02, 0, 0x04, 0x05, 0x1f, 0, 0, 0]);
    expect(Array.from(makeKeyboardReport(['a', 'b', 'c', 'd', 'e', 'f', 'g']))).toEqual([0, 0, 1, 1, 1, 1, 1, 1]);
  });
});
