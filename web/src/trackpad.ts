export type Point = { x: number; y: number };

export type PointerDelta = {
  dx: number;
  dy: number;
  remX: number;
  remY: number;
};

export type ScrollDelta = {
  wheel: number;
  pan: number;
  remY: number;
  remX: number;
};

const MOVE_DEADZONE_PX = 0.25;
const SCROLL_STEP_PX = 14;
const SCROLL_DEADZONE_PX = 0.4;

/**
 * Apply a smooth pointer acceleration curve so slow finger drags stay
 * pixel-accurate while fast flicks cross large monitors comfortably.
 */
export function scalePointerDelta(
  rawDx: number,
  rawDy: number,
  sensitivity: number,
  acceleration: boolean,
): Point {
  const mag = Math.hypot(rawDx, rawDy);
  if (mag < MOVE_DEADZONE_PX) return { x: 0, y: 0 };
  const gain = acceleration
    ? sensitivity * Math.min(2.6, Math.max(0.65, 0.72 + Math.pow(mag, 0.65) * 0.16))
    : sensitivity;
  return { x: rawDx * gain, y: rawDy * gain };
}

/** Accumulate floating-point deltas so slow movement never rounds away to zero. */
export function accumulatePointerDelta(
  accX: number,
  accY: number,
): PointerDelta {
  const dx = Math.max(-32767, Math.min(32767, Math.trunc(accX))) || 0;
  const dy = Math.max(-32767, Math.min(32767, Math.trunc(accY))) || 0;
  return {
    dx,
    dy,
    remX: accX - dx,
    remY: accY - dy,
  };
}

/**
 * Accumulate two-finger scroll deltas with gentle axis dominance so vertical
 * scrolling does not accidentally jitter sideways.
 */
export function accumulateScrollDelta(
  accX: number,
  accY: number,
  naturalScroll: boolean,
  stepPx = SCROLL_STEP_PX,
): ScrollDelta {
  const cleanX = Math.abs(accX) < SCROLL_DEADZONE_PX ? 0 : accX;
  const cleanY = Math.abs(accY) < SCROLL_DEADZONE_PX ? 0 : accY;
  const dir = naturalScroll ? 1 : -1;

  let nextX = cleanX;
  let nextY = cleanY;
  if (Math.abs(cleanY) > Math.abs(cleanX) * 2.2) {
    nextX *= 0.25;
  } else if (Math.abs(cleanX) > Math.abs(cleanY) * 2.2) {
    nextY *= 0.25;
  }

  const rawWheel = Math.trunc(nextY / stepPx);
  const rawPan = Math.trunc(nextX / stepPx);
  const wheel = Math.max(-12, Math.min(12, rawWheel));
  const pan = Math.max(-12, Math.min(12, rawPan));

  return {
    wheel: (wheel * dir) || 0,
    pan: (pan * -dir) || 0,
    remX: cleanX - rawPan * stepPx,
    remY: cleanY - rawWheel * stepPx,
  };
}

/** Return the midpoint of the first two active pointers. */
export function midpoint(a: Point, b: Point): Point {
  return { x: (a.x + b.x) / 2, y: (a.y + b.y) / 2 };
}
