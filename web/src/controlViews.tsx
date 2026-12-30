import { useEffect, useRef, useState } from 'preact/hooks';
import { accumulatePointerDelta, accumulateScrollDelta, midpoint, scalePointerDelta, type Point } from './trackpad';

type Axis = { x: number; y: number };
type GestureMode = 'idle' | 'move' | 'drag' | 'scroll' | 'cooldown';

function triggerHaptic(enabled: boolean, duration = 8) {
  if (!enabled) return;
  try { navigator.vibrate?.(duration); } catch {}
}

export function TrackpadSurface({
  sendMouse,
  clickMouse,
  dragLock,
  onDragLockChange,
  standalone = false,
  compact = false,
  sensitivity,
  acceleration,
  naturalScroll,
  haptics,
}: {
  sendMouse: (buttons: number, x: number, y: number, wheel?: number, pan?: number) => void;
  clickMouse: (button: number) => void;
  dragLock: boolean;
  onDragLockChange: (next: boolean) => void;
  standalone?: boolean;
  compact?: boolean;
  sensitivity: number;
  acceleration: boolean;
  naturalScroll: boolean;
  haptics: boolean;
}) {
  const [draggingUi, setDraggingUi] = useState(false);
  const [scrollingUi, setScrollingUi] = useState(false);
  const [stripActive, setStripActive] = useState(false);
  const [ripple, setRipple] = useState<{ id: number; x: number; y: number } | null>(null);

  const pointers = useRef(new Map<number, Point>());
  const primaryId = useRef<number | null>(null);
  const gesture = useRef<GestureMode>('idle');
  const downTime = useRef(0);
  const downPos = useRef<Point>({ x: 0, y: 0 });
  const totalMove = useRef(0);
  const lastMid = useRef<Point | null>(null);
  const twoFingerMoved = useRef(false);
  const twoFingerStart = useRef(0);
  const holdTimer = useRef<number | undefined>();
  const lastTapTime = useRef(0);
  const rippleSeq = useRef(0);

  // Sub-pixel accumulators + frame coalescing (~60 Hz cap to keep ESP32 WS smooth)
  const accX = useRef(0);
  const accY = useRef(0);
  const accWheelX = useRef(0);
  const accWheelY = useRef(0);
  const rafId = useRef<number | null>(null);
  const lastFlushMs = useRef(0);

  const scrollPointerId = useRef<number | null>(null);
  const scrollLastY = useRef<number | null>(null);
  const scrollStripAcc = useRef(0);

  const latest = useRef({ sendMouse, clickMouse, dragLock, onDragLockChange, sensitivity, acceleration, naturalScroll, haptics });
  latest.current = { sendMouse, clickMouse, dragLock, onDragLockChange, sensitivity, acceleration, naturalScroll, haptics };

  const activeButtons = () => (latest.current.dragLock || gesture.current === 'drag') ? 1 : 0;

  const cancelTimers = () => {
    if (holdTimer.current !== undefined) {
      clearTimeout(holdTimer.current);
      holdTimer.current = undefined;
    }
  };

  const flushNow = (force = false) => {
    rafId.current = null;
    const now = performance.now();
    if (!force && now - lastFlushMs.current < 12) {
      rafId.current = window.requestAnimationFrame(() => flushNow(false));
      return;
    }
    let dx = 0;
    let dy = 0;
    let wheel = 0;
    let pan = 0;

    if (accX.current !== 0 || accY.current !== 0) {
      const res = accumulatePointerDelta(accX.current, accY.current);
      dx = res.dx;
      dy = res.dy;
      accX.current = res.remX;
      accY.current = res.remY;
    }
    if (accWheelX.current !== 0 || accWheelY.current !== 0) {
      const res = accumulateScrollDelta(accWheelX.current, accWheelY.current, latest.current.naturalScroll);
      wheel = res.wheel;
      pan = res.pan;
      accWheelX.current = res.remX;
      accWheelY.current = res.remY;
    }

    if (dx !== 0 || dy !== 0 || wheel !== 0 || pan !== 0) {
      lastFlushMs.current = now;
      latest.current.sendMouse(activeButtons(), dx, dy, wheel, pan);
    }
  };

  const scheduleFlush = () => {
    if (rafId.current === null) {
      rafId.current = window.requestAnimationFrame(() => flushNow(false));
    }
  };

  const showRipple = (event: PointerEvent, el: HTMLElement) => {
    const rect = el.getBoundingClientRect();
    const id = ++rippleSeq.current;
    setRipple({ id, x: event.clientX - rect.left, y: event.clientY - rect.top });
    window.setTimeout(() => {
      setRipple(cur => (cur && cur.id === id ? null : cur));
    }, 320);
  };

  useEffect(() => () => {
    cancelTimers();
    if (rafId.current !== null) cancelAnimationFrame(rafId.current);
  }, []);

  const clearMotion = () => {
    accX.current = 0;
    accY.current = 0;
    accWheelX.current = 0;
    accWheelY.current = 0;
  };

  const down = (event: PointerEvent) => {
    event.preventDefault();
    const target = event.currentTarget as HTMLElement;
    try { target.setPointerCapture(event.pointerId); } catch {}
    pointers.current.set(event.pointerId, { x: event.clientX, y: event.clientY });

    if (pointers.current.size === 1) {
      primaryId.current = event.pointerId;
      downTime.current = performance.now();
      downPos.current = { x: event.clientX, y: event.clientY };
      totalMove.current = 0;
      clearMotion();

      const isDoubleTap = downTime.current - lastTapTime.current < 260;
      if (latest.current.dragLock) {
        gesture.current = 'move';
        return;
      }
      if (isDoubleTap) {
        gesture.current = 'drag';
        setDraggingUi(true);
        triggerHaptic(latest.current.haptics, 10);
        latest.current.sendMouse(1, 0, 0);
        return;
      }
      gesture.current = 'move';
      holdTimer.current = window.setTimeout(() => {
        if (pointers.current.size === 1 && totalMove.current < 8 && gesture.current === 'move') {
          gesture.current = 'drag';
          setDraggingUi(true);
          triggerHaptic(latest.current.haptics, 12);
          latest.current.sendMouse(1, 0, 0);
        }
      }, 300);
    } else if (pointers.current.size === 2) {
      cancelTimers();
      if (gesture.current === 'drag') {
        latest.current.sendMouse(latest.current.dragLock ? 1 : 0, 0, 0);
        setDraggingUi(false);
      }
      gesture.current = 'scroll';
      setScrollingUi(true);
      twoFingerMoved.current = false;
      twoFingerStart.current = performance.now();
      const [a, b] = Array.from(pointers.current.values());
      lastMid.current = midpoint(a, b);
      accX.current = 0;
      accY.current = 0;
    } else {
      cancelTimers();
      gesture.current = 'cooldown';
    }
  };

  const move = (event: PointerEvent) => {
    const previous = pointers.current.get(event.pointerId);
    if (!previous) return;
    event.preventDefault();
    const curr: Point = { x: event.clientX, y: event.clientY };
    pointers.current.set(event.pointerId, curr);

    if (gesture.current === 'cooldown') return;

    if (gesture.current === 'scroll') {
      if (pointers.current.size < 2) return;
      const [a, b] = Array.from(pointers.current.values());
      const mid = midpoint(a, b);
      if (lastMid.current) {
        const dx = mid.x - lastMid.current.x;
        const dy = mid.y - lastMid.current.y;
        if (Math.hypot(dx, dy) > 1.2) twoFingerMoved.current = true;
        accWheelX.current += dx;
        accWheelY.current += dy;
        scheduleFlush();
      }
      lastMid.current = mid;
      return;
    }

    // Only react to the primary bound finger so stray touches never teleport the cursor
    if (event.pointerId !== primaryId.current || pointers.current.size !== 1) return;

    const rawDx = curr.x - previous.x;
    const rawDy = curr.y - previous.y;
    totalMove.current = Math.max(totalMove.current, Math.hypot(curr.x - downPos.current.x, curr.y - downPos.current.y));

    if (totalMove.current > 8) {
      cancelTimers();
    }

    const scaled = scalePointerDelta(rawDx, rawDy, latest.current.sensitivity, latest.current.acceleration);
    if (scaled.x !== 0 || scaled.y !== 0) {
      accX.current += scaled.x;
      accY.current += scaled.y;
      scheduleFlush();
    }
  };

  const up = (event: PointerEvent) => {
    if (!pointers.current.has(event.pointerId)) return;
    cancelTimers();
    const target = event.currentTarget as HTMLElement;
    const prevCount = pointers.current.size;
    pointers.current.delete(event.pointerId);

    if (gesture.current === 'scroll') {
      flushNow(true);
      if (prevCount === 2 && !twoFingerMoved.current && performance.now() - twoFingerStart.current < 280) {
        triggerHaptic(latest.current.haptics, 10);
        showRipple(event, target);
        latest.current.clickMouse(2);
      }
      lastMid.current = null;
      setScrollingUi(false);
      gesture.current = pointers.current.size === 0 ? 'idle' : 'cooldown';
      if (pointers.current.size === 0) primaryId.current = null;
      return;
    }

    if (gesture.current === 'drag' && event.pointerId === primaryId.current) {
      flushNow(true);
      latest.current.sendMouse(latest.current.dragLock ? 1 : 0, 0, 0);
      setDraggingUi(false);
      gesture.current = pointers.current.size === 0 ? 'idle' : 'cooldown';
      lastTapTime.current = 0;
      if (pointers.current.size === 0) primaryId.current = null;
      return;
    }

    if (gesture.current === 'move' && event.pointerId === primaryId.current) {
      flushNow(true);
      const elapsed = performance.now() - downTime.current;
      if (totalMove.current < 9 && elapsed < 260) {
        triggerHaptic(latest.current.haptics, 6);
        showRipple(event, target);
        if (latest.current.dragLock) {
          latest.current.onDragLockChange(false);
        } else {
          latest.current.clickMouse(1);
          lastTapTime.current = performance.now();
        }
      }
    }

    if (pointers.current.size === 0) {
      gesture.current = 'idle';
      primaryId.current = null;
      lastMid.current = null;
      setScrollingUi(false);
      setDraggingUi(false);
    } else if (event.pointerId === primaryId.current) {
      gesture.current = 'cooldown';
    }
  };

  const scrollDown = (event: PointerEvent) => {
    event.preventDefault();
    if (scrollPointerId.current !== null) return;
    scrollPointerId.current = event.pointerId;
    try { (event.currentTarget as HTMLElement).setPointerCapture(event.pointerId); } catch {}
    scrollLastY.current = event.clientY;
    scrollStripAcc.current = 0;
    setStripActive(true);
  };
  const scrollMove = (event: PointerEvent) => {
    if (event.pointerId !== scrollPointerId.current || scrollLastY.current === null) return;
    event.preventDefault();
    const dy = event.clientY - scrollLastY.current;
    scrollLastY.current = event.clientY;
    scrollStripAcc.current += dy;
    const res = accumulateScrollDelta(0, scrollStripAcc.current, latest.current.naturalScroll, 11);
    scrollStripAcc.current = res.remY;
    if (res.wheel !== 0) {
      latest.current.sendMouse(activeButtons(), 0, 0, res.wheel, 0);
    }
  };
  const scrollUp = (event: PointerEvent) => {
    if (event.pointerId !== scrollPointerId.current) return;
    scrollPointerId.current = null;
    scrollLastY.current = null;
    scrollStripAcc.current = 0;
    setStripActive(false);
  };

  const padClasses = [
    'trackpad',
    standalone ? 'standalone' : '',
    compact ? 'compact' : '',
    (draggingUi || dragLock) ? 'is-dragging' : '',
    scrollingUi ? 'is-scrolling' : '',
  ].filter(Boolean).join(' ');

  return <div class="trackpad-wrap">
    <div
      class={padClasses}
      aria-label="Trackpad surface"
      onPointerDown={down}
      onPointerMove={move}
      onPointerUp={up}
      onPointerCancel={up}
      onLostPointerCapture={up}
      onContextMenu={e => e.preventDefault()}
    >
      <span class="pad-crosshair" aria-hidden="true"><i></i></span>
      {ripple && <span key={ripple.id} class="pad-ripple" style={{ left: `${ripple.x}px`, top: `${ripple.y}px` }} aria-hidden="true" />}
      {(draggingUi || dragLock) && <span class="pad-badge" aria-live="polite">{dragLock ? 'DRAG LOCK' : 'DRAGGING'}</span>}
      {scrollingUi && !draggingUi && !dragLock && <span class="pad-badge scroll">SCROLL</span>}
      {!compact && <span class="pad-hint">Tap click · 2-finger tap right-click · hold drag</span>}
    </div>
    <div
      class={stripActive ? 'scroll-strip is-active' : 'scroll-strip'}
      aria-label="Scroll strip"
      onPointerDown={scrollDown}
      onPointerMove={scrollMove}
      onPointerUp={scrollUp}
      onPointerCancel={scrollUp}
      onLostPointerCapture={scrollUp}
      onContextMenu={e => e.preventDefault()}
    >
      <span aria-hidden="true">↑</span>
      <span aria-hidden="true">↓</span>
    </div>
  </div>;
}

export function Stick({ label, value, onMove, onRelease, small = false, large = false }: { label: string; value: Axis; onMove: (axis: Axis) => void; onRelease: () => void; small?: boolean; large?: boolean }) {
  const update = (event: PointerEvent) => {
    const target = event.currentTarget as HTMLElement;
    const rect = target.getBoundingClientRect();
    const radius = Math.max(1, Math.min(rect.width, rect.height) / 2 - (small ? 11 : 18));
    let x = (event.clientX - (rect.left + rect.width / 2)) / radius;
    let y = ((rect.top + rect.height / 2) - event.clientY) / radius;
    const length = Math.hypot(x, y);
    if (length > 1) { x /= length; y /= length; }
    onMove({ x, y });
  };
  const read = (v: number) => `${v >= 0 ? '+' : ''}${v.toFixed(2)}`;
  return <div class={small ? 'stick small-stick' : 'stick'} role="slider" tabIndex={0} aria-label={label} aria-valuenow={Math.round(value.x * 100)} aria-valuetext={`X ${read(value.x)}, Y ${read(value.y)}`} aria-valuemin={-100} aria-valuemax={100}
    onPointerDown={e => { (e.currentTarget as HTMLElement).setPointerCapture(e.pointerId); update(e as PointerEvent); }}
    onPointerMove={e => { if ((e.currentTarget as HTMLElement).hasPointerCapture(e.pointerId)) update(e as PointerEvent); }}
    onPointerUp={onRelease} onPointerCancel={onRelease} onLostPointerCapture={onRelease}
    onKeyDown={e => { const step = e.shiftKey ? 0.25 : 0.08; if (e.key === 'ArrowLeft' || e.key === 'ArrowRight' || e.key === 'ArrowUp' || e.key === 'ArrowDown') { e.preventDefault(); onMove({ x: Math.max(-1, Math.min(1, value.x + (e.key === 'ArrowLeft' ? -step : e.key === 'ArrowRight' ? step : 0))), y: Math.max(-1, Math.min(1, value.y + (e.key === 'ArrowDown' ? -step : e.key === 'ArrowUp' ? step : 0))) }); } else if (e.key === 'Home') { e.preventDefault(); onRelease(); } }}>
    <span class="stick-ring"></span><i style={{ transform: `translate(calc(-50% + ${value.x * (small ? 15 : large ? 54 : 30)}px), calc(-50% - ${value.y * (small ? 15 : large ? 54 : 30)}px))` }}></i>
    <span class="stick-readout"><b>{read(value.x)}</b><b>{read(value.y)}</b></span>
  </div>;
}

export function PresentationTimer() {
  const [remaining, setRemaining] = useState(30 * 60);
  const [running, setRunning] = useState(false);
  useEffect(() => {
    if (!running) return;
    const timer = window.setInterval(() => setRemaining(value => Math.max(0, value - 1)), 1000);
    return () => clearInterval(timer);
  }, [running]);
  useEffect(() => { if (remaining === 0) setRunning(false); }, [remaining]);
  const display = `${String(Math.floor(remaining / 60)).padStart(2, '0')}:${String(remaining % 60).padStart(2, '0')}`;
  const adjust = (delta: number) => setRemaining(value => Math.max(60, Math.min(4 * 60 * 60, value + delta)));
  return <div class="timer-card">
    <div class="timer-readout"><span class="timer-label">PRESENTATION TIMER</span><strong>{display}</strong>
      {remaining === 0 ? <span class="timer-warning" role="status">Time is up</span> : remaining <= 300 ? <span class="timer-warning" role="status">5 min or less</span> : null}
    </div>
    <div class="timer-controls"><button class="text-button" disabled={running} onClick={() => adjust(-300)}>−5m</button>
      <button class="text-button" onClick={() => setRunning(value => remaining > 0 && !value)}>{running ? 'Pause' : remaining === 0 ? 'Finished' : 'Start'}</button>
      <button class="text-button" disabled={running} onClick={() => adjust(300)}>+5m</button>
      <button class="text-button" disabled={running} onClick={() => setRemaining(30 * 60)}>Reset</button></div>
  </div>;
}

export function KeyCap({
  label,
  display,
  className = 'wk-key',
  repeatable = false,
  haptics = true,
  onPress,
  onRelease,
}: {
  label: string;
  display?: string;
  className?: string;
  repeatable?: boolean;
  haptics?: boolean;
  onPress: (label: string) => void;
  onRelease: (label: string) => void;
}) {
  const [down, setDown] = useState(false);
  const holdTimer = useRef<number | undefined>();
  const repeatTimer = useRef<number | undefined>();
  const activeRef = useRef(false);

  const stopRepeat = () => {
    if (holdTimer.current !== undefined) { clearTimeout(holdTimer.current); holdTimer.current = undefined; }
    if (repeatTimer.current !== undefined) { clearInterval(repeatTimer.current); repeatTimer.current = undefined; }
  };
  useEffect(() => stopRepeat, []);

  const handleDown = (event: PointerEvent) => {
    event.preventDefault();
    if (activeRef.current) return;
    activeRef.current = true;
    setDown(true);
    triggerHaptic(haptics, 6);
    try { (event.currentTarget as HTMLElement).setPointerCapture(event.pointerId); } catch {}
    onPress(label);
    if (repeatable) {
      holdTimer.current = window.setTimeout(() => {
        repeatTimer.current = window.setInterval(() => {
          onRelease(label);
          onPress(label);
        }, 55);
      }, 360);
    }
  };
  const handleUp = () => {
    if (!activeRef.current) return;
    activeRef.current = false;
    stopRepeat();
    setDown(false);
    onRelease(label);
  };

  return <button
    type="button"
    class={down ? `${className} is-down` : className}
    onPointerDown={handleDown}
    onPointerUp={handleUp}
    onPointerCancel={handleUp}
    onLostPointerCapture={handleUp}
    onContextMenu={e => e.preventDefault()}
  >{display ?? label}</button>;
}
