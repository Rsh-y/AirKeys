import { describe, expect, it } from 'vitest';
import {
  accumulatePointerDelta,
  accumulateScrollDelta,
  midpoint,
  scalePointerDelta,
} from './trackpad';

describe('trackpad math helpers', () => {
  it('filters tiny resting-thumb jitter inside deadzone', () => {
    expect(scalePointerDelta(0.1, -0.1, 2, true)).toEqual({ x: 0, y: 0 });
  });

  it('scales fast swipes higher than slow precision drags when acceleration is on', () => {
    const slow = scalePointerDelta(1, 0, 1.5, true);
    const fast = scalePointerDelta(15, 0, 1.5, true);
    expect(fast.x / 15).toBeGreaterThan(slow.x / 1);
  });

  it('uses linear gain when acceleration is disabled', () => {
    const scaled = scalePointerDelta(2, -4, 1.5, false);
    expect(scaled).toEqual({ x: 3, y: -6 });
  });

  it('preserves sub-pixel fractional remainders across frames', () => {
    const first = accumulatePointerDelta(0.7, -0.6);
    expect(first).toEqual({ dx: 0, dy: 0, remX: 0.7, remY: -0.6 });
    const second = accumulatePointerDelta(first.remX + 0.7, first.remY - 0.6);
    expect(second.dx).toBe(1);
    expect(second.dy).toBe(-1);
    expect(second.remX).toBeCloseTo(0.4, 5);
    expect(second.remY).toBeCloseTo(-0.2, 5);
  });

  it('accumulates scroll ticks cleanly and respects natural scroll direction', () => {
    const classic = accumulateScrollDelta(0, 28, false);
    const natural = accumulateScrollDelta(0, 28, true);
    expect(classic.wheel).toBe(-2);
    expect(natural.wheel).toBe(2);
    expect(classic.pan).toBe(0);
  });

  it('dampens accidental sideways wobble during vertical scrolling', () => {
    const res = accumulateScrollDelta(6, 30, true);
    expect(res.wheel).toBe(2);
    expect(res.pan).toBe(0);
  });

  it('computes midpoint between two fingers', () => {
    expect(midpoint({ x: 10, y: 20 }, { x: 30, y: 60 })).toEqual({ x: 20, y: 40 });
  });
});
