import { h, render } from 'preact';
import { useEffect, useRef, useState } from 'preact/hooks';
import './style.css';
import './modes.css';
import './joystick.css';
import './refine.css';
import './macros.css';
import './ui.css';
import { validateMacroScript } from './macros';
import { makeSessionAuth, makeSessionHello, readSessionChallenge, SecureChannel } from './session';
import { encodeFrame } from './protocol';
import { makeKeyboardReport } from './keyboard';
import { computeLiveDiff, formatLivePreview, SENTINEL } from './liveInput';
import {
  accumulatePointerDelta,
  accumulateScrollDelta,
  midpoint,
  scalePointerDelta,
  type Point,
} from './trackpad';
import qrcode from 'qrcode-generator';

const tabs = ['Remote', 'Pad', 'Vault', 'Modes', 'Macros'] as const;
type Tab = typeof tabs[number];
type Mode = 'Presenter' | 'TV' | 'Gamepad';
type InputMode = 'phone' | 'grid' | 'paste';
type KbdLayer = 'abc' | 'num' | 'sym';
type VaultCategory = 'login' | 'email' | 'phone' | 'other';
type VaultEntryMeta = {
  id: number;
  category: VaultCategory;
  label: string;
  identifier: string;
  hasSecret: boolean;
};
type Axis = { x: number; y: number };
type GestureMode = 'idle' | 'move' | 'drag' | 'scroll' | 'cooldown';

function safeLoad(key: string, fallback: string) {
  try { return localStorage.getItem(key) ?? fallback; } catch { return fallback; }
}
function safeSave(key: string, value: string) {
  try { localStorage.setItem(key, value); return true; } catch { return false; }
}
function triggerHaptic(enabled: boolean, duration = 8) {
  if (!enabled) return;
  try { navigator.vibrate?.(duration); } catch {}
}

function NavIcon({ tab }: { tab: Tab }) {
  if (tab === 'Remote') {
    return <svg viewBox="0 0 24 24" aria-hidden="true">
      <rect x="4" y="4" width="16" height="10" rx="2.5" />
      <path d="M5 18h2M9 18h6M17 18h2" />
    </svg>;
  }
  if (tab === 'Pad') {
    return <svg viewBox="0 0 24 24" aria-hidden="true">
      <rect x="3.5" y="4.5" width="17" height="15" rx="3" />
      <path d="M12 15.5v4M3.5 15.5h17" />
    </svg>;
  }
  if (tab === 'Vault') {
    return <svg viewBox="0 0 24 24" aria-hidden="true">
      <rect x="5" y="10.5" width="14" height="9.5" rx="2.5" />
      <path d="M8 10.5V7.5a4 4 0 0 1 8 0v3" />
      <circle cx="12" cy="15.2" r="1.2" />
    </svg>;
  }
  if (tab === 'Modes') {
    return <svg viewBox="0 0 24 24" aria-hidden="true">
      <rect x="4" y="4" width="6.5" height="6.5" rx="1.5" />
      <rect x="13.5" y="4" width="6.5" height="6.5" rx="1.5" />
      <rect x="4" y="13.5" width="6.5" height="6.5" rx="1.5" />
      <rect x="13.5" y="13.5" width="6.5" height="6.5" rx="1.5" />
    </svg>;
  }
  return <svg viewBox="0 0 24 24" aria-hidden="true">
    <path d="M5 7h14M5 12h10M5 17h14" />
  </svg>;
}



function ModeIcon({ mode }: { mode: Mode }) {
  if (mode === 'Gamepad') return <svg viewBox="0 0 24 24" aria-hidden="true"><path d="M7 7h10c2 0 3 1.5 3.5 4l1 5c.4 2-1.5 3-3 1.5L15 15H9l-3.5 2.5C4 19 2.1 18 2.5 16l1-5C4 8.5 5 7 7 7Z"/><path d="M7 9v4m-2-2h4m6 0h.1m2 2h.1"/></svg>;
  if (mode === 'TV') return <svg viewBox="0 0 24 24" aria-hidden="true"><rect x="3" y="5" width="18" height="13" rx="2.5"/><path d="M8 21h8m-4-3v3"/></svg>;
  return <svg viewBox="0 0 24 24" aria-hidden="true"><rect x="3" y="4" width="18" height="13" rx="2"/><path d="M12 17v4m-4 0h8m-8-9 3-3 3 2 3-3"/></svg>;
}

function TrackpadSurface({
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

function VaultPanel({
  localPreview,
  connected,
  haptics,
}: {
  localPreview: boolean;
  connected: boolean;
  haptics: boolean;
}) {
  const [configured, setConfigured] = useState<boolean | null>(localPreview ? false : null);
  const [unlocked, setUnlocked] = useState(false);
  const [entries, setEntries] = useState<VaultEntryMeta[]>([]);
  const [maxEntries, setMaxEntries] = useState(24);
  const [lockoutSec, setLockoutSec] = useState(0);
  const [pin, setPin] = useState('');
  const [pinConfirm, setPinConfirm] = useState('');
  const [showPin, setShowPin] = useState(false);
  const [busy, setBusy] = useState(false);
  const [msg, setMsg] = useState('');
  const [search, setSearch] = useState('');
  const [showAdd, setShowAdd] = useState(false);
  const [showWipe, setShowWipe] = useState(false);

  const [category, setCategory] = useState<VaultCategory>('login');
  const [label, setLabel] = useState('');
  const [identifier, setIdentifier] = useState('');
  const [secret, setSecret] = useState('');
  const [showSecret, setShowSecret] = useState(false);

  const vaultHeaders = { 'Content-Type': 'text/plain; charset=utf-8', 'X-AirKeys-Request': 'vault-v1' };

  const loadList = async () => {
    if (localPreview) return;
    const res = await fetch('/api/vault/list', { headers: { 'X-AirKeys-Request': 'vault-v1' }, cache: 'no-store' });
    if (!res.ok) throw new Error('Could not load vault entries');
    const data = await res.json() as { entries: VaultEntryMeta[] };
    setEntries(data.entries ?? []);
  };

  const refreshStatus = async () => {
    if (localPreview) {
      setConfigured(false);
      return;
    }
    try {
      const res = await fetch('/api/vault/status', { cache: 'no-store' });
      if (!res.ok) return;
      const data = await res.json() as {
        configured: boolean;
        unlocked: boolean;
        max: number;
        lockoutSec: number;
      };
      setConfigured(data.configured);
      setUnlocked(data.unlocked);
      setMaxEntries(data.max || 24);
      setLockoutSec(data.lockoutSec || 0);
      if (data.unlocked) await loadList();
      else setEntries([]);
    } catch {}
  };

  useEffect(() => { void refreshStatus(); }, []);

  useEffect(() => {
    if (lockoutSec <= 0) return;
    const id = window.setInterval(() => {
      setLockoutSec(s => (s <= 1 ? 0 : s - 1));
    }, 1000);
    return () => clearInterval(id);
  }, [lockoutSec]);

  const setupVault = async (e: Event) => {
    e.preventDefault();
    setMsg('');
    if (pin.length < 6 || pin.length > 63) { setMsg('Use 6–63 characters for your Vault PIN.'); return; }
    if (pin !== pinConfirm) { setMsg('PINs do not match.'); return; }
    if (localPreview) {
      setConfigured(true);
      setUnlocked(true);
      setPin('');
      setPinConfirm('');
      setMsg('Preview Vault unlocked (on-device AES-256-GCM runs on ESP32).');
      return;
    }
    setBusy(true);
    try {
      const res = await fetch('/api/vault/setup', {
        method: 'POST',
        headers: vaultHeaders,
        body: `pin=${pin.replaceAll('\n', '')}`,
      });
      if (!res.ok) throw new Error(await res.text() || 'Setup failed');
      setPin('');
      setPinConfirm('');
      setConfigured(true);
      setUnlocked(true);
      setEntries([]);
      setShowAdd(true);
      setMsg('Vault encrypted with AES-256-GCM and unlocked.');
    } catch (err) {
      setMsg(err instanceof Error ? err.message : 'Vault setup failed.');
    } finally {
      setBusy(false);
    }
  };

  const unlockVault = async (e: Event) => {
    e.preventDefault();
    setMsg('');
    if (pin.length < 6) { setMsg('Enter your Vault PIN (at least 6 characters).'); return; }
    if (localPreview) {
      setUnlocked(true);
      setPin('');
      return;
    }
    setBusy(true);
    try {
      const res = await fetch('/api/vault/unlock', {
        method: 'POST',
        headers: vaultHeaders,
        body: `pin=${pin.replaceAll('\n', '')}`,
      });
      setPin('');
      if (res.status === 429 || res.status === 403) {
        const data = await res.json().catch(() => ({})) as { lockoutSec?: number; fails?: number };
        if (data.lockoutSec) setLockoutSec(data.lockoutSec);
        throw new Error(data.lockoutSec ? `Too many attempts. Wait ${data.lockoutSec}s.` : `Wrong PIN (attempt ${data.fails ?? 1}).`);
      }
      if (!res.ok) throw new Error('Could not unlock Vault.');
      setUnlocked(true);
      await loadList();
      setMsg('Unlocked. Auto-locks after 5 min idle.');
    } catch (err) {
      setMsg(err instanceof Error ? err.message : 'Unlock failed.');
    } finally {
      setBusy(false);
    }
  };

  const lockVault = async () => {
    triggerHaptic(haptics, 6);
    setMsg('');
    setShowAdd(false);
    setEntries([]);
    setUnlocked(false);
    if (!localPreview) {
      await fetch('/api/vault/lock', { method: 'POST', headers: vaultHeaders }).catch(() => {});
    }
  };

  const addEntry = async (e: Event) => {
    e.preventDefault();
    setMsg('');
    const cleanLabel = label.replaceAll('\n', ' ').trim();
    const cleanId = identifier.replaceAll('\n', ' ').trim();
    const cleanSecret = secret.replaceAll('\n', '');
    if (!cleanLabel || (!cleanId && !cleanSecret)) {
      setMsg('Enter a label and at least one field.');
      return;
    }
    if (localPreview) {
      setEntries(prev => [...prev, { id: Date.now(), category, label: cleanLabel, identifier: cleanId, hasSecret: Boolean(cleanSecret) }]);
      setLabel(''); setIdentifier(''); setSecret(''); setShowAdd(false);
      return;
    }
    setBusy(true);
    try {
      const body = `category=${category}\nlabel=${cleanLabel}\nidentifier=${cleanId}\nsecret=${cleanSecret}`;
      const res = await fetch('/api/vault/add', { method: 'POST', headers: vaultHeaders, body });
      if (!res.ok) throw new Error(await res.text() || 'Could not save');
      setLabel('');
      setIdentifier('');
      setSecret('');
      setShowSecret(false);
      setShowAdd(false);
      await loadList();
      setMsg('Saved encrypted on ESP32.');
    } catch (err) {
      setMsg(err instanceof Error ? err.message : 'Save failed.');
    } finally {
      setBusy(false);
    }
  };

  const deleteEntry = async (id: number) => {
    triggerHaptic(haptics, 8);
    if (localPreview) {
      setEntries(prev => prev.filter(x => x.id !== id));
      return;
    }
    try {
      const res = await fetch('/api/vault/delete', { method: 'POST', headers: vaultHeaders, body: `id=${id}` });
      if (!res.ok) throw new Error('Delete failed');
      await loadList();
    } catch (err) {
      setMsg(err instanceof Error ? err.message : 'Delete failed.');
    }
  };

  const autotype = async (id: number, mode: 'user' | 'pass' | 'both' | 'login') => {
    triggerHaptic(haptics, 8);
    setMsg('');
    if (!connected && !localPreview) {
      setMsg('Connect USB to type onto the computer.');
      return;
    }
    if (localPreview) {
      setMsg(`Preview autotype: ${mode}`);
      return;
    }
    try {
      const res = await fetch('/api/vault/type', {
        method: 'POST',
        headers: vaultHeaders,
        body: `id=${id}\nmode=${mode}`,
      });
      if (res.status === 403) {
        setUnlocked(false);
        setEntries([]);
        throw new Error('Vault locked — unlock again.');
      }
      if (!res.ok) throw new Error(await res.text() || 'Autotype failed');
      setMsg(`Typing ${mode === 'both' ? 'user + Tab + pass' : mode}…`);
    } catch (err) {
      setMsg(err instanceof Error ? err.message : 'Autotype failed.');
    }
  };

  const wipeVault = async () => {
    setMsg('');
    if (localPreview) {
      setConfigured(false); setUnlocked(false); setEntries([]); setShowWipe(false);
      return;
    }
    setBusy(true);
    try {
      const res = await fetch('/api/vault/wipe', { method: 'POST', headers: vaultHeaders });
      if (!res.ok) throw new Error(res.status === 403 ? 'Hold BOOT on the ESP32 while tapping Erase Vault.' : 'Erase failed');
      setConfigured(false);
      setUnlocked(false);
      setEntries([]);
      setShowWipe(false);
      setLockoutSec(0);
      setMsg('Vault erased from ESP32.');
    } catch (err) {
      setMsg(err instanceof Error ? err.message : 'Erase failed.');
    } finally {
      setBusy(false);
    }
  };

  const q = search.trim().toLowerCase();
  const filtered = entries.filter(e =>
    !q || e.label.toLowerCase().includes(q) || e.identifier.toLowerCase().includes(q) || e.category.includes(q),
  );

  if (configured === null) {
    return <section class="vault-view"><div class="settings-card"><small>ONBOARD VAULT</small><h2>Checking ESP32 Vault…</h2></div></section>;
  }

  if (!configured) {
    return <section class="vault-view">
      <div class="settings-card vault-card">
        <small>ONBOARD ENCRYPTED VAULT</small>
        <h2>Create your Vault PIN</h2>
        <p>Stores logins, emails, and phone numbers encrypted on the ESP32 using <strong>AES-256-GCM</strong> (PBKDF2-HMAC-SHA256). Passwords never leave the ESP32 after saving — they are typed directly over USB.</p>
        <form class="setup-form" onSubmit={setupVault}>
          <label>Master PIN / passphrase (6–63 chars)
            <div class="setup-password">
              <input type={showPin ? 'text' : 'password'} value={pin} onInput={e => setPin((e.currentTarget as HTMLInputElement).value)} minLength={6} maxLength={63} autoComplete="new-password" placeholder="At least 6 characters" required />
              <button type="button" class="text-button" onClick={() => setShowPin(!showPin)}>{showPin ? 'Hide' : 'Show'}</button>
            </div>
          </label>
          <label>Confirm PIN / passphrase
            <input type={showPin ? 'text' : 'password'} value={pinConfirm} onInput={e => setPinConfirm((e.currentTarget as HTMLInputElement).value)} minLength={6} maxLength={63} autoComplete="new-password" required />
          </label>
          <button type="submit" class="primary" disabled={busy}>{busy ? 'Encrypting…' : 'Create & unlock Vault'}</button>
          {msg && <p class="wifi-password-message" role="status">{msg}</p>}
        </form>
      </div>
    </section>;
  }

  if (!unlocked) {
    return <section class="vault-view">
      <div class="settings-card vault-card">
        <small>ONBOARD ENCRYPTED VAULT</small>
        <h2>Vault locked</h2>
        <p>Enter your Master PIN to unlock autotype. Wrong attempts trigger exponential lockout; secrets stay encrypted in flash.</p>
        <form class="setup-form" onSubmit={unlockVault}>
          <label>Master PIN / passphrase
            <div class="setup-password">
              <input type={showPin ? 'text' : 'password'} value={pin} onInput={e => setPin((e.currentTarget as HTMLInputElement).value)} minLength={6} maxLength={63} autoComplete="current-password" placeholder="Enter Vault PIN" required />
              <button type="button" class="text-button" onClick={() => setShowPin(!showPin)}>{showPin ? 'Hide' : 'Show'}</button>
            </div>
          </label>
          <div class="toggle-row">
            <button type="submit" class="primary" disabled={busy || lockoutSec > 0}>
              {lockoutSec > 0 ? `Locked (${lockoutSec}s)` : busy ? 'Unlocking…' : 'Unlock Vault'}
            </button>
            <button type="button" class="key" onClick={() => setShowWipe(!showWipe)}>Forgot PIN?</button>
          </div>
          {msg && <p class="wifi-password-message" role="status">{msg}</p>}
        </form>
        {showWipe && <div class="danger-confirm">
          <p class="danger-warn"><strong>Hold BOOT on the ESP32</strong> while tapping Erase Vault to permanently delete all saved credentials and start fresh.</p>
          <div class="toggle-row">
            <button type="button" class="danger-btn solid" disabled={busy} onClick={() => void wipeVault()}>Erase Vault</button>
            <button type="button" class="key" disabled={busy} onClick={() => setShowWipe(false)}>Cancel</button>
          </div>
        </div>}
      </div>
    </section>;
  }

  return <section class="vault-view">
    <div class="vault-toolbar">
      <input class="vault-search" type="search" value={search} onInput={e => setSearch((e.currentTarget as HTMLInputElement).value)} placeholder={`Search (${entries.length}/${maxEntries})…`} aria-label="Search vault" />
      <button type="button" class={showAdd ? 'pill-toggle active' : 'primary vault-add-btn'} onClick={() => setShowAdd(!showAdd)}>{showAdd ? 'Close' : '+ Add'}</button>
      <button type="button" class="pill-toggle" onClick={() => void lockVault()}>Lock</button>
    </div>

    {msg && <p class="vault-status-msg" role="status">{msg}</p>}

    {showAdd && <form class="settings-card vault-form" onSubmit={addEntry}>
      <div class="vault-cats" role="group" aria-label="Entry type">
        {(['login', 'email', 'phone', 'other'] as VaultCategory[]).map(c => (
          <button type="button" class={category === c ? 'pill-toggle active' : 'pill-toggle'} onClick={() => setCategory(c)}>
            {c === 'login' ? 'Login' : c === 'email' ? 'Email' : c === 'phone' ? 'Phone' : 'Other'}
          </button>
        ))}
      </div>
      <label>Label (site or note)
        <input type="text" value={label} onInput={e => setLabel((e.currentTarget as HTMLInputElement).value)} maxLength={32} placeholder={category === 'email' ? 'e.g. Personal Gmail' : category === 'phone' ? 'e.g. My Mobile' : 'e.g. GitHub, Wi-Fi'} required />
      </label>
      <label>{category === 'phone' ? 'Phone number' : category === 'email' ? 'Email address' : 'Username / Email / Phone'}
        <input type={category === 'phone' ? 'tel' : category === 'email' ? 'email' : 'text'} value={identifier} onInput={e => setIdentifier((e.currentTarget as HTMLInputElement).value)} maxLength={64} placeholder={category === 'phone' ? '+91 98765 43210' : category === 'email' ? 'you@example.com' : 'username or email'} />
      </label>
      <label>{category === 'login' ? 'Password' : 'Password / PIN / Extra (optional)'}
        <div class="setup-password">
          <input type={showSecret ? 'text' : 'password'} value={secret} onInput={e => setSecret((e.currentTarget as HTMLInputElement).value)} maxLength={64} autoComplete="new-password" placeholder="Stored encrypted; never readable back" />
          <button type="button" class="text-button" onClick={() => setShowSecret(!showSecret)}>{showSecret ? 'Hide' : 'Show'}</button>
        </div>
      </label>
      <div class="toggle-row">
        <button type="submit" class="primary" disabled={busy}>{busy ? 'Encrypting…' : 'Save to ESP32'}</button>
        <button type="button" class="key" onClick={() => setShowAdd(false)}>Cancel</button>
      </div>
    </form>}

    <div class="vault-list">
      {filtered.length === 0 ? <div class="settings-card vault-empty">
        <p>{entries.length === 0 ? 'No saved items yet. Tap + Add to store a login, email, or phone number.' : 'No matches found.'}</p>
      </div> : filtered.map(item => (
        <article key={item.id} class="settings-card vault-item">
          <div class="vault-item-head">
            <span class={`vault-cat ${item.category}`}>{item.category.toUpperCase()}</span>
            <strong>{item.label}</strong>
            <button type="button" class="vault-del" aria-label={`Delete ${item.label}`} onClick={() => void deleteEntry(item.id)}>Delete</button>
          </div>
          <div class="vault-item-sub">
            {item.identifier && <span>{item.identifier}</span>}
            {item.hasSecret && <span class="vault-dots">••••••••</span>}
          </div>
          <div class="vault-item-actions">
            {item.identifier && <button type="button" class="key" onClick={() => void autotype(item.id, 'user')}>
              {item.category === 'phone' ? 'Type Phone' : item.category === 'email' ? 'Type Email' : 'Type User'}
            </button>}
            {item.hasSecret && <button type="button" class="key" onClick={() => void autotype(item.id, 'pass')}>Type Pass</button>}
            {item.identifier && item.hasSecret && <button type="button" class="primary vault-both" onClick={() => void autotype(item.id, 'both')}>User + Tab + Pass</button>}
          </div>
        </article>
      ))}
    </div>
  </section>;
}

function Stick({ label, value, onMove, onRelease, small = false, large = false }: { label: string; value: Axis; onMove: (axis: Axis) => void; onRelease: () => void; small?: boolean; large?: boolean }) {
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

function VolumeHold({ send, usage, label, className = 'key' }: { send: (type: number, payload?: Uint8Array) => void; usage: number; label: string; className?: string }) {
  const repeat = useRef<number | undefined>();
  const held = useRef(false);
  const sendLatest = useRef(send); sendLatest.current = send;
  const emit = (down: boolean) => sendLatest.current(4, Uint8Array.of((usage >> 8) & 0xff, usage & 0xff, down ? 1 : 0));
  const release = () => {
    if (!held.current) return;
    held.current = false;
    if (repeat.current !== undefined) { clearInterval(repeat.current); repeat.current = undefined; }
    emit(false);
  };
  useEffect(() => () => {
    if (repeat.current !== undefined) clearInterval(repeat.current);
    if (held.current) { held.current = false; emit(false); }
  }, []);
  return <button class={className} onPointerDown={event => {
    if (held.current) return;
    held.current = true;
    (event.currentTarget as HTMLElement).setPointerCapture(event.pointerId);
    emit(true);
    if (repeat.current === undefined) repeat.current = window.setInterval(() => emit(true), 180);
  }} onPointerUp={release} onPointerCancel={release} onLostPointerCapture={release}>{label}</button>;
}

function PresentationTimer() {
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

function KeyCap({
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

const LAYER_ROWS: Record<KbdLayer, { row1: string[]; row2: string[]; row3: string[] }> = {
  abc: {
    row1: ['Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P'],
    row2: ['A', 'S', 'D', 'F', 'G', 'H', 'J', 'K', 'L'],
    row3: ['Z', 'X', 'C', 'V', 'B', 'N', 'M'],
  },
  num: {
    row1: ['1', '2', '3', '4', '5', '6', '7', '8', '9', '0'],
    row2: ['-', '/', ':', ';', '(', ')', '$', '&', '@', '"'],
    row3: ['.', ',', '?', '!', "'", '[', ']'],
  },
  sym: {
    row1: ['~', '`', '|', '=', '+', '_', '\\', '{', '}', '^'],
    row2: ['#', '%', '*', '<', '>'],
    row3: ['Esc', 'Tab', 'Home', 'End', 'Del'],
  },
};

function App() {
  const localPreview = location.hostname === 'localhost' || location.hostname === '127.0.0.1';
  const [tab, setTab] = useState<Tab>('Remote');
  const [theme, setTheme] = useState(safeLoad('airkeys.theme', 'dark'));
  const [status, setStatus] = useState('Offline');
  const [hostState, setHostState] = useState('USB?');
  const [lockLeds, setLockLeds] = useState(0);
  const [inputMode, setInputMode] = useState<InputMode>(() => {
    const saved = safeLoad('airkeys.inputMode', 'phone');
    return saved === 'grid' || saved === 'paste' ? saved : 'phone';
  });
  const [kbdLayer, setKbdLayer] = useState<KbdLayer>('abc');
  const [autocorrect, setAutocorrect] = useState(() => safeLoad('airkeys.autocorrect', 'true') !== 'false');
  const [haptics, setHaptics] = useState(() => safeLoad('airkeys.haptics', 'true') !== 'false');
  const [text, setText] = useState('');
  const [liveStatus, setLiveStatus] = useState('Tap Keyboard to type');
  const [livePreview, setLivePreview] = useState('');
  const [keyboardFocused, setKeyboardFocused] = useState(false);
  const [viewportCompact, setViewportCompact] = useState(false);
  const [padSensitivity, setPadSensitivity] = useState(() => {
    const v = Number(safeLoad('airkeys.padSens', '1.8'));
    return Number.isFinite(v) && v >= 0.8 && v <= 4 ? v : 1.8;
  });
  const [padAccel, setPadAccel] = useState(() => safeLoad('airkeys.padAccel', 'true') !== 'false');
  const [naturalScroll, setNaturalScroll] = useState(safeLoad('airkeys.natScroll', 'true') === 'true');
  const [dragLock, setDragLock] = useState(false);
  const [macroScript, setMacroScript] = useState(safeLoad('airkeys.macroDraft', 'TEXT Hello from AirKeys!\nWAIT 250\nKEY 0x28'));
  const [macroMessage, setMacroMessage] = useState('Saved on this browser. Runs only when connected to the device.');
  const [sent, setSent] = useState(false);
  const [modifierState, setModifierState] = useState({ latched: 0, locked: 0 });
  const [mode, setMode] = useState<Mode>('Presenter');
  const [slideNumber, setSlideNumber] = useState(1);
  const [navOpen, setNavOpen] = useState(false);
  const [tvNumbers, setTvNumbers] = useState(false);
  const [tvKeyboard, setTvKeyboard] = useState(false);
  const [settingsOpen, setSettingsOpen] = useState(false);
  const [isFullscreen, setIsFullscreen] = useState(false);
  const [fsSupported, setFsSupported] = useState(false);
  const [wifiPasswordChanged, setWifiPasswordChanged] = useState<boolean | null>(localPreview ? true : null);
  const [wifiSsid, setWifiSsid] = useState('AirKeys');
  const [wifiPassword, setWifiPassword] = useState('');
  const [wifiPasswordConfirm, setWifiPasswordConfirm] = useState('');
  const [wifiPasswordMessage, setWifiPasswordMessage] = useState('');
  const [wifiPasswordSaving, setWifiPasswordSaving] = useState(false);
  const [showWifiPassword, setShowWifiPassword] = useState(false);
  const [resetArmed, setResetArmed] = useState(false);
  const [resetBusy, setResetBusy] = useState(false);
  const [resetMessage, setResetMessage] = useState('');
  const [thermal, setThermal] = useState<{
    tempC: number | null;
    peakTempC: number | null;
    tempWarnC: number;
    tempShutdownC: number;
    tempStatus: 'ok' | 'warm' | 'hot' | 'unavailable';
  } | null>(null);
  const [leftAxis, setLeftAxis] = useState<Axis>({ x: 0, y: 0 });
  const [rightAxis, setRightAxis] = useState<Axis>({ x: 0, y: 0 });
  const [trigHeld, setTrigHeld] = useState({ lt: false, rt: false });
  const [tvText, setTvText] = useState('');
  const [installPrompt, setInstallPrompt] = useState<{ prompt: () => Promise<void>; userChoice: Promise<{ outcome: string }> } | null>(null);
  const [appInstalled, setAppInstalled] = useState(() =>
    window.matchMedia('(display-mode: standalone)').matches ||
    window.matchMedia('(display-mode: fullscreen)').matches ||
    Boolean((navigator as { standalone?: boolean }).standalone),
  );
  const [installMsg, setInstallMsg] = useState('');

  const sendRef = useRef<(type: number, payload?: Uint8Array) => void>(() => {});
  const heldButtons = useRef(0);
  const heldHat = useRef(8);
  const heldTriggers = useRef({ lt: 0, rt: 0 });
  const trigPointerIds = useRef<{ lt: number | null; rt: number | null }>({ lt: null, rt: null });
  const leftAxisRef = useRef<Axis>({ x: 0, y: 0 });
  const rightAxisRef = useRef<Axis>({ x: 0, y: 0 });
  const heldKeys = useRef(new Set<string>());
  const typingGeneration = useRef(0);
  const typingQueue = useRef<Promise<void>>(Promise.resolve());
  const modRef = useRef(modifierState);
  modRef.current = modifierState;
  const dragLockRef = useRef(dragLock);
  dragLockRef.current = dragLock;
  const liveInputRef = useRef<HTMLInputElement | null>(null);
  const livePrevRef = useRef(SENTINEL);
  const liveComposingRef = useRef(false);
  const clickTimers = useRef<number[]>([]);

  useEffect(() => {
    if (localPreview) return;
    let active = true;
    void fetch('/api/wifi/password-status', { headers: { Accept: 'application/json' } })
      .then(response => { if (!response.ok) throw new Error(''); return response.json() as Promise<{ passwordChanged: boolean }>; })
      .then(result => {
        if (!active) return;
        setWifiPasswordChanged(result.passwordChanged);
        if (!result.passwordChanged) setSettingsOpen(true);
      })
      .catch(() => { if (active) setWifiPasswordChanged(null); });
    return () => { active = false; };
  }, [localPreview]);

  useEffect(() => {
    const onBeforeInstall = (e: Event) => {
      e.preventDefault();
      setInstallPrompt(e as unknown as { prompt: () => Promise<void>; userChoice: Promise<{ outcome: string }> });
    };
    const onInstalled = () => {
      setAppInstalled(true);
      setInstallPrompt(null);
      setInstallMsg('AirKeys installed on your home screen.');
    };
    window.addEventListener('beforeinstallprompt', onBeforeInstall);
    window.addEventListener('appinstalled', onInstalled);
    return () => {
      window.removeEventListener('beforeinstallprompt', onBeforeInstall);
      window.removeEventListener('appinstalled', onInstalled);
    };
  }, []);

  // Track visualViewport height so opening the phone keyboard adapts cleanly without dead gaps
  useEffect(() => {
    const vv = window.visualViewport;
    const baseHeight = { value: window.innerHeight };
    const update = () => {
      const h = vv ? vv.height : window.innerHeight;
      document.documentElement.style.setProperty('--vvh', `${Math.round(h)}px`);
      if (h > baseHeight.value) baseHeight.value = h;
      setViewportCompact(h < baseHeight.value * 0.78);
    };
    update();
    vv?.addEventListener('resize', update);
    vv?.addEventListener('scroll', update);
    window.addEventListener('resize', update);
    return () => {
      vv?.removeEventListener('resize', update);
      vv?.removeEventListener('scroll', update);
      window.removeEventListener('resize', update);
    };
  }, []);

  useEffect(() => {
    const doc = document as Document & { webkitFullscreenElement?: Element | null };
    const el = document.documentElement as HTMLElement & { webkitRequestFullscreen?: () => Promise<void> | void };
    setFsSupported(Boolean(el.requestFullscreen || el.webkitRequestFullscreen));
    const onChange = () => setIsFullscreen(Boolean(document.fullscreenElement || doc.webkitFullscreenElement));
    onChange();
    document.addEventListener('fullscreenchange', onChange);
    document.addEventListener('webkitfullscreenchange', onChange);
    return () => {
      document.removeEventListener('fullscreenchange', onChange);
      document.removeEventListener('webkitfullscreenchange', onChange);
    };
  }, []);

  const toggleFullscreen = () => {
    triggerHaptic(haptics, 6);
    const doc = document as Document & {
      webkitFullscreenElement?: Element | null;
      webkitExitFullscreen?: () => Promise<void> | void;
    };
    const el = document.documentElement as HTMLElement & {
      webkitRequestFullscreen?: (options?: FullscreenOptions) => Promise<void> | void;
    };
    const active = Boolean(document.fullscreenElement || doc.webkitFullscreenElement);
    if (active) {
      if (document.exitFullscreen) void document.exitFullscreen().catch(() => {});
      else if (doc.webkitExitFullscreen) void doc.webkitExitFullscreen();
    } else if (el.requestFullscreen) {
      void el.requestFullscreen({ navigationUI: 'hide' }).catch(() => {
        void el.requestFullscreen?.().catch(() => {});
      });
    } else if (el.webkitRequestFullscreen) {
      void el.webkitRequestFullscreen();
    }
  };

  useEffect(() => {
    if (localPreview || !settingsOpen) return;
    let active = true;
    const poll = () => {
      void fetch('/api/diagnostics', { headers: { Accept: 'application/json' }, cache: 'no-store' })
        .then(response => { if (!response.ok) throw new Error(''); return response.json(); })
        .then((data: {
          tempC?: number | null;
          peakTempC?: number | null;
          tempWarnC?: number;
          tempShutdownC?: number;
          tempStatus?: 'ok' | 'warm' | 'hot' | 'unavailable';
        }) => {
          if (!active) return;
          setThermal({
            tempC: typeof data.tempC === 'number' ? data.tempC : null,
            peakTempC: typeof data.peakTempC === 'number' ? data.peakTempC : null,
            tempWarnC: typeof data.tempWarnC === 'number' ? data.tempWarnC : 80,
            tempShutdownC: typeof data.tempShutdownC === 'number' ? data.tempShutdownC : 95,
            tempStatus: data.tempStatus ?? 'unavailable',
          });
        })
        .catch(() => {});
    };
    poll();
    const timer = window.setInterval(poll, 2000);
    return () => { active = false; clearInterval(timer); };
  }, [localPreview, settingsOpen]);

  useEffect(() => { document.documentElement.dataset.theme = theme; safeSave('airkeys.theme', theme); }, [theme]);
  useEffect(() => { safeSave('airkeys.inputMode', inputMode); }, [inputMode]);
  useEffect(() => { safeSave('airkeys.autocorrect', String(autocorrect)); }, [autocorrect]);
  useEffect(() => { safeSave('airkeys.haptics', String(haptics)); }, [haptics]);
  useEffect(() => { safeSave('airkeys.padSens', String(padSensitivity)); }, [padSensitivity]);
  useEffect(() => { safeSave('airkeys.padAccel', String(padAccel)); }, [padAccel]);
  useEffect(() => { safeSave('airkeys.natScroll', String(naturalScroll)); }, [naturalScroll]);

  useEffect(() => () => {
    for (const id of clickTimers.current) clearTimeout(id);
    clickTimers.current = [];
  }, []);

  useEffect(() => {
    let ws: WebSocket | undefined, stopped = false, wait = 400;
    let channel: SecureChannel | undefined, heartbeat: number | undefined, reconnect: number | undefined;
    let clientSequence = 1;
    let clientNonce: Uint8Array | undefined, handshake: 'challenge' | 'accept' | 'ready' = 'challenge';
    const connect = () => {
      if (stopped || !location.host) return;
      const token = new Uint8Array(32);
      try {
        ws = new WebSocket(`ws://${location.host}/ws`); ws.binaryType = 'arraybuffer';
        handshake = 'challenge'; channel = undefined; clientNonce = undefined; clientSequence = 1;
        sendRef.current = (type, payload = new Uint8Array()) => {
          if (ws?.readyState === WebSocket.OPEN && channel && handshake === 'ready') {
            try {
              const input = encodeFrame({ type, seq: clientSequence, payload });
              clientSequence++;
              ws.send(channel.encode(type, input));
            } catch { ws.close(); }
          }
        };
        ws.onopen = () => {
          clientNonce = crypto.getRandomValues(new Uint8Array(16));
          ws?.send(makeSessionHello(clientNonce));
          wait = 400;
        };
        ws.onmessage = event => {
          if (!(event.data instanceof ArrayBuffer)) { ws?.close(); return; }
          const data = new Uint8Array(event.data);
          try {
            if (handshake === 'challenge') {
              if (!clientNonce) throw new Error('missing client nonce');
              const serverNonce = readSessionChallenge(data);
              channel = new SecureChannel(token, serverNonce, clientNonce);
              const auth = makeSessionAuth(clientNonce, channel.proof);
              ws?.send(auth); token.fill(0); clientNonce.fill(0); handshake = 'accept'; return;
            }
            if (!channel) throw new Error('missing secure session');
            const frame = channel.decode(data);
            if (handshake === 'accept') {
              if (frame.type !== 0x80 || frame.payload.length !== 1 || frame.payload[0] !== 1) throw new Error('device rejected session');
              handshake = 'ready'; setStatus('Connected');
              heartbeat = window.setInterval(() => sendRef.current(6), 10000);
            } else if (frame.type === 0x82 && frame.payload.length === 2) {
              setHostState(frame.payload[0] === 1 ? 'Awake' : frame.payload[0] === 2 ? 'Sleep' : 'No USB');
              setLockLeds(frame.payload[1] & 0x07);
            } else if (frame.type === 0x83) {
              if (!frame.payload.length) setMacroMessage('No macro is saved on this device yet.');
              else {
                const saved = new TextDecoder('utf-8', { fatal: true }).decode(frame.payload);
                setMacroScript(saved); safeSave('airkeys.macroDraft', saved); setMacroMessage('Loaded from this device.');
              }
            } else if (frame.type === 0x84 && frame.payload.length === 2) {
              if (frame.payload[0] === 8) setMacroMessage(frame.payload[1] ? 'Saved to the device.' : 'Device could not save this macro.');
              else setMacroMessage(frame.payload[1] ? 'Macro queued on the device.' : 'Device rejected this macro or its queue is full.');
            }
          } catch { ws?.close(); }
        };
        ws.onclose = () => {
          token.fill(0);
          if (heartbeat !== undefined) clearInterval(heartbeat);
          channel?.close(); channel = undefined;
          heldKeys.current.clear();
          setModifierState({ latched: 0, locked: 0 });
          setDragLock(false);
          setHostState('USB?'); setLockLeds(0);
          setStatus('Reconnecting'); if (!stopped) reconnect = window.setTimeout(connect, wait);
          wait = Math.min(wait * 2, 10000);
        };
        ws.onerror = () => ws?.close();
      } catch { token.fill(0); setStatus('Offline'); }
    };
    connect();
    const neutral = () => {
      heldKeys.current.clear();
      sendRef.current(0x7e);
      setModifierState({ latched: 0, locked: 0 });
      setDragLock(false);
    };
    const visibility = () => { if (document.hidden) neutral(); };
    addEventListener('pagehide', neutral); document.addEventListener('visibilitychange', visibility);
    addEventListener('blur', neutral);
    return () => {
      stopped = true; neutral(); sendRef.current = () => {};
      if (heartbeat !== undefined) clearInterval(heartbeat);
      if (reconnect !== undefined) clearTimeout(reconnect);
      channel?.close(); ws?.close();
      removeEventListener('pagehide', neutral); removeEventListener('blur', neutral);
      document.removeEventListener('visibilitychange', visibility);
    };
  }, []);

  useEffect(() => () => {
    heldKeys.current.clear();
    sendRef.current(0x7e);
    setModifierState({ latched: 0, locked: 0 });
    setDragLock(false);
  }, [tab, mode, settingsOpen]);

  const sendText = () => {
    if (text && status === 'Connected') {
      queueHostText(text);
      setSent(true);
      setTimeout(() => setSent(false), 1200);
    }
  };
  const runMacro = () => {
    const bytes = new TextEncoder().encode(macroScript);
    const validationError = validateMacroScript(macroScript);
    if (validationError) { setMacroMessage(validationError); return; }
    if (status !== 'Connected') { setMacroMessage('Connect to the device before running a macro.'); return; }
    sendRef.current(7, bytes); setMacroMessage('Sent to the device. Use Stop to cancel.');
  };
  const saveMacro = () => {
    const validationError = validateMacroScript(macroScript);
    if (validationError) { setMacroMessage(validationError); return; }
    if (status !== 'Connected') { setMacroMessage('Connect to the device before saving.'); return; }
    sendRef.current(8, new TextEncoder().encode(macroScript)); setMacroMessage('Saving on the device…');
  };
  const loadMacro = () => {
    if (status !== 'Connected') { setMacroMessage('Connect to the device before loading.'); return; }
    sendRef.current(9); setMacroMessage('Loading from the device…');
  };

  const changeWifiPassword = async (event: Event) => {
    event.preventDefault();
    setWifiPasswordMessage('');
    const cleanSsid = wifiSsid.replaceAll('\n', '').trim();
    if (cleanSsid.length < 1 || cleanSsid.length > 32) { setWifiPasswordMessage('Network name (SSID) must be 1–32 characters.'); return; }
    if (wifiPassword.length < 8 || wifiPassword.length > 63) { setWifiPasswordMessage('Use 8–63 characters.'); return; }
    if (wifiPassword !== wifiPasswordConfirm) { setWifiPasswordMessage('The passwords do not match.'); return; }
    setWifiPasswordSaving(true);
    try {
      const response = await fetch('/api/wifi/password', {
        method: 'POST',
        headers: { 'Content-Type': 'text/plain; charset=utf-8', 'X-AirKeys-Request': 'wifi-pass-v1' },
        body: `ssid=${cleanSsid}\npassword=${wifiPassword}`,
      });
      if (!response.ok) {
        if (response.status === 403) throw new Error('Hold BOOT on the ESP32 while pressing Save.');
        throw new Error('AirKeys could not save the Wi‑Fi settings. Try again.');
      }
      setWifiPasswordChanged(true);
      setWifiPassword('');
      setWifiPasswordConfirm('');
      setWifiPasswordMessage(`Saved. AirKeys is restarting Wi‑Fi; reconnect to "${cleanSsid}" using your new password.`);
    } catch (error) {
      setWifiPasswordMessage(error instanceof Error ? error.message : 'Could not change the Wi‑Fi password.');
    } finally {
      setWifiPasswordSaving(false);
    }
  };

  const clearBrowserPrefs = () => {
    try {
      for (const key of [
        'airkeys.theme',
        'airkeys.inputMode',
        'airkeys.autocorrect',
        'airkeys.haptics',
        'airkeys.padSens',
        'airkeys.padAccel',
        'airkeys.natScroll',
        'airkeys.macroDraft',
        'airkeys.splitPad',
      ]) {
        localStorage.removeItem(key);
      }
    } catch {}
    setTheme('dark');
    setInputMode('phone');
    setAutocorrect(true);
    setHaptics(true);
    setPadSensitivity(1.8);
    setPadAccel(true);
    setNaturalScroll(true);
    setMacroScript('TEXT Hello from AirKeys!\nWAIT 250\nKEY 0x28');
  };

  const runFactoryReset = async () => {
    setResetMessage('');
    if (localPreview) {
      clearBrowserPrefs();
      setResetArmed(false);
      setResetMessage('Browser preferences reset (device reset is available only on the ESP32).');
      return;
    }
    setResetBusy(true);
    try {
      const response = await fetch('/api/factory-reset', {
        method: 'POST',
        headers: { 'X-AirKeys-Request': 'factory-reset-v1' },
      });
      if (!response.ok) {
        if (response.status === 403) throw new Error('Hold BOOT on the ESP32 while tapping Confirm factory reset.');
        throw new Error('AirKeys could not complete the factory reset. Try again.');
      }
      clearBrowserPrefs();
      setWifiPasswordChanged(false);
      setResetArmed(false);
      setResetMessage('Factory reset complete. Reconnect to Wi-Fi "AirKeys" with password "airkeys123" and open 10.0.0.1.');
    } catch (error) {
      setResetMessage(error instanceof Error ? error.message : 'Factory reset failed.');
    } finally {
      setResetBusy(false);
    }
  };

  const sendAction = (name: string) => {
    const encoded = new TextEncoder().encode(name);
    const payload = new Uint8Array(encoded.length + 1); payload[0] = encoded.length; payload.set(encoded, 1);
    sendRef.current(3, payload);
  };

  const sendKeyState = (label: string, down: boolean) => {
    const current = modRef.current;
    const modifiers = current.latched | current.locked;
    if (down) heldKeys.current.add(label); else heldKeys.current.delete(label);
    sendRef.current(1, makeKeyboardReport([...heldKeys.current], modifiers));
    if (!down && current.latched) {
      const remaining = current.locked;
      setModifierState({ latched: 0, locked: remaining });
      sendRef.current(1, makeKeyboardReport([...heldKeys.current], remaining));
    }
  };

  const sendShortcut = (mods: number, label: string) => {
    triggerHaptic(haptics, 6);
    const combinedMods = mods | modRef.current.latched | modRef.current.locked;
    sendRef.current(1, makeKeyboardReport([label], combinedMods));
    window.setTimeout(() => {
      if (modRef.current.latched) setModifierState({ latched: 0, locked: modRef.current.locked });
      sendRef.current(1, makeKeyboardReport([...heldKeys.current], modRef.current.locked));
    }, 32);
  };

  const toggleModifier = (label: string) => {
    triggerHaptic(haptics, 6);
    const bit = label === 'Ctrl' ? 0x01 : label === 'Shift' ? 0x02 : label === 'Alt' ? 0x04 : 0x08;
    setModifierState(current => {
      if (current.locked & bit) return { ...current, locked: current.locked & ~bit };
      if (current.latched & bit) return { latched: current.latched & ~bit, locked: current.locked | bit };
      return { ...current, latched: current.latched | bit };
    });
  };

  const modBtnClass = (label: string) => {
    const bit = label === 'Ctrl' ? 0x01 : label === 'Shift' ? 0x02 : label === 'Alt' ? 0x04 : 0x08;
    if (modifierState.locked & bit) return 'pc-key is-locked';
    if (modifierState.latched & bit) return 'pc-key is-latched';
    return 'pc-key';
  };

  const gridModClass = (label: string) => {
    const bit = label === 'Ctrl' ? 0x01 : label === 'Shift' ? 0x02 : label === 'Alt' ? 0x04 : 0x08;
    if (modifierState.locked & bit) return 'wk-key wk-func wk-mod-locked';
    if (modifierState.latched & bit) return 'wk-key wk-func wk-mod-latched';
    return 'wk-key wk-func';
  };

  const typeHostText = async (value: string, generation: number) => {
    const plainKeys: Record<string, number> = { '-':0x2d,'=':0x2e,'[':0x2f,']':0x30,'\\':0x31,';':0x33,"'":0x34,',':0x36,'.':0x37,'/':0x38,'`':0x35 };
    const shiftedKeys: Record<string, number> = { '!':0x1e,'@':0x1f,'#':0x20,'$':0x21,'%':0x22,'^':0x23,'&':0x24,'*':0x25,'(':0x26,')':0x27,'_':0x2d,'+':0x2e,'{':0x2f,'}':0x30,'|':0x31,':':0x33,'"':0x34,'<':0x36,'>':0x37,'?':0x38,'~':0x35 };
    const usageFor = (char: string): { usage: number; shift: boolean } | null => {
      if (/^[a-z]$/u.test(char)) return { usage: char.charCodeAt(0) - 97 + 4, shift: false };
      if (/^[A-Z]$/u.test(char)) return { usage: char.charCodeAt(0) - 65 + 4, shift: true };
      const digitIndex = '1234567890'.indexOf(char);
      if (digitIndex >= 0) return { usage: 0x1e + (digitIndex === 9 ? 9 : digitIndex), shift: false };
      if (plainKeys[char]) return { usage: plainKeys[char], shift: false };
      if (shiftedKeys[char]) return { usage: shiftedKeys[char], shift: true };
      if (char === ' ') return { usage: 0x2c, shift: false };
      if (char === '\n' || char === '\r') return { usage: 0x28, shift: false };
      if (char === '\t') return { usage: 0x2b, shift: false };
      if (char === '\b') return { usage: 0x2a, shift: false };
      return null;
    };
    for (const char of value) {
      if (generation !== typingGeneration.current) return;
      const key = usageFor(char);
      if (!key) continue;
      const activeMods = modRef.current.latched | modRef.current.locked;
      const report = new Uint8Array(8);
      report[0] = activeMods | (key.shift ? 0x02 : 0);
      report[2] = key.usage;
      sendRef.current(1, report);
      await new Promise(resolve => setTimeout(resolve, 12));
      sendRef.current(1, new Uint8Array(8));
      await new Promise(resolve => setTimeout(resolve, 14));
      if (modRef.current.latched) setModifierState({ latched: 0, locked: modRef.current.locked });
    }
  };
  const queueHostText = (value: string) => {
    const generation = typingGeneration.current;
    typingQueue.current = typingQueue.current.then(() => typeHostText(value, generation)).catch(() => {});
  };

  // Real-time phone soft-keyboard diffing with code-point-safe autocorrect handling
  const resetLiveInput = (el?: HTMLInputElement | null, statusMsg?: string) => {
    const input = el ?? liveInputRef.current;
    if (input) {
      input.value = SENTINEL;
      try { input.setSelectionRange(1, 1); } catch {}
    }
    livePrevRef.current = SENTINEL;
    setLivePreview('');
    if (statusMsg) setLiveStatus(statusMsg);
  };
  const syncLiveDiff = (input: HTMLInputElement) => {
    const raw = input.value;
    const diff = computeLiveDiff(livePrevRef.current, raw);
    if (diff.removed > 0) queueHostText('\b'.repeat(diff.removed));
    if (diff.added.length > 0) queueHostText(diff.added);
    if (diff.removed > 0 && diff.added.length > 0) {
      setLiveStatus(`Corrected -${diff.removed} -> "${diff.added.replaceAll(' ', '·')}"`);
    } else if (diff.added.length > 0) {
      setLiveStatus(`+${diff.added.replaceAll(' ', '·').slice(-20)}`);
    } else if (diff.removed > 0) {
      setLiveStatus(`Backspace x${diff.removed}`);
    }
    livePrevRef.current = diff.nextBuffer;
    if (diff.trimmed) {
      input.value = diff.nextBuffer;
      try { input.setSelectionRange(diff.nextBuffer.length, diff.nextBuffer.length); } catch {}
    }
    setLivePreview(formatLivePreview(diff.nextBuffer));
  };
  const onLiveInput = (event: Event) => {
    if (liveComposingRef.current) return;
    syncLiveDiff(event.currentTarget as HTMLInputElement);
  };
  const onLiveKeyDown = (event: KeyboardEvent) => {
    if (event.key === 'Enter') {
      event.preventDefault();
      queueHostText('\n');
      resetLiveInput(event.currentTarget as HTMLInputElement, 'Enter');
    } else if (event.key === 'Tab') {
      event.preventDefault();
      queueHostText('\t');
      resetLiveInput(event.currentTarget as HTMLInputElement, 'Tab');
    } else if (event.key === 'Escape') {
      event.preventDefault();
      sendShortcut(0, 'Esc');
      resetLiveInput(event.currentTarget as HTMLInputElement, 'Esc');
    }
  };

  const openPhoneKeyboard = () => {
    triggerHaptic(haptics, 6);
    setInputMode('phone');
    window.requestAnimationFrame(() => {
      const el = liveInputRef.current;
      if (el) {
        el.focus();
        try { el.setSelectionRange(el.value.length, el.value.length); } catch {}
      }
    });
  };
  const dismissPhoneKeyboard = () => {
    liveInputRef.current?.blur();
    setKeyboardFocused(false);
  };

  const sendMouse = (buttons: number, x: number, y: number, wheel = 0, pan = 0) => {
    const payload = new Uint8Array(7); payload[0] = buttons;
    const view = new DataView(payload.buffer);
    view.setInt16(1, Math.max(-32768, Math.min(32767, x)), false);
    view.setInt16(3, Math.max(-32768, Math.min(32767, y)), false);
    payload[5] = Math.max(-127, Math.min(127, wheel)); payload[6] = Math.max(-127, Math.min(127, pan));
    sendRef.current(2, payload);
  };
  const clickMouse = (button: number) => {
    const holdMask = dragLockRef.current ? 1 : 0;
    sendMouse(button | holdMask, 0, 0);
    const id = window.setTimeout(() => {
      sendMouse(holdMask, 0, 0);
      clickTimers.current = clickTimers.current.filter(t => t !== id);
    }, 24);
    clickTimers.current.push(id);
  };
  const setDragLockState = (next: boolean) => {
    if (next === dragLockRef.current) return;
    triggerHaptic(haptics, 10);
    dragLockRef.current = next;
    setDragLock(next);
    sendMouse(next ? 1 : 0, 0, 0);
  };

  const stopTyping = () => {
    typingGeneration.current++;
    heldKeys.current.clear();
    setModifierState({ latched: 0, locked: 0 });
    setDragLock(false);
    dragLockRef.current = false;
    heldButtons.current = 0;
    heldHat.current = 8;
    heldTriggers.current = { lt: 0, rt: 0 };
    trigPointerIds.current = { lt: null, rt: null };
    setTrigHeld({ lt: false, rt: false });
    leftAxisRef.current = { x: 0, y: 0 };
    rightAxisRef.current = { x: 0, y: 0 };
    setLeftAxis({ x: 0, y: 0 });
    setRightAxis({ x: 0, y: 0 });
    sendRef.current(0x7e);
  };

  const sendGamepad = (
    buttons = heldButtons.current,
    lxAxis = leftAxisRef.current,
    rxAxis = rightAxisRef.current,
    hat = heldHat.current,
    triggers = heldTriggers.current,
  ) => {
    let mask = buttons;
    if (triggers.lt > 0) mask |= 1 << 6;
    if (triggers.rt > 0) mask |= 1 << 7;
    if (hat === 0) mask |= 1 << 12;
    else if (hat === 4) mask |= 1 << 13;
    else if (hat === 6) mask |= 1 << 14;
    else if (hat === 2) mask |= 1 << 15;
    const payload = new Uint8Array(15);
    payload[0] = 1;
    payload[1] = (mask >>> 16) & 0xff;
    payload[2] = (mask >>> 8) & 0xff;
    payload[3] = mask & 0xff;
    payload[4] = hat;
    const view = new DataView(payload.buffer);
    view.setInt16(5, Math.round(lxAxis.x * 32767), false);
    view.setInt16(7, Math.round(-lxAxis.y * 32767), false);
    view.setInt16(9, Math.round(rxAxis.x * 32767), false);
    view.setInt16(11, Math.round(-rxAxis.y * 32767), false);
    payload[13] = triggers.lt;
    payload[14] = triggers.rt;
    sendRef.current(5, payload);
  };
  const gameButton = (bit: number, down: boolean) => {
    heldButtons.current = down ? heldButtons.current | (1 << bit) : heldButtons.current & ~(1 << bit);
    sendGamepad();
  };
  const gameHat = (dir: number) => {
    heldHat.current = dir;
    sendGamepad();
  };
  const gameTrigger = (side: 'lt' | 'rt', value: number) => {
    const clamped = Math.max(0, Math.min(255, Math.round(value)));
    if (heldTriggers.current[side] === clamped) return;
    heldTriggers.current = { ...heldTriggers.current, [side]: clamped };
    setTrigHeld(prev => (prev[side] === (clamped > 0) ? prev : { ...prev, [side]: clamped > 0 }));
    sendGamepad();
  };
  const actionNames: Record<string, string> = {
    'Start show': 'slide.start', 'Blank screen': 'slide.blank', 'End show': 'slide.exit',
    Power: 'tv.power', Menu: 'tv.menu', Back: 'tv.back', Home: 'tv.home', Guide: 'tv.guide',
  };
  const action = (label: string) => <button class="action-key" onPointerDown={e => { (e.currentTarget as HTMLElement).setPointerCapture(e.pointerId); }} onClick={() => { if (/^\d$/u.test(label)) queueHostText(label); else sendAction(actionNames[label] ?? `tv.${label.toLowerCase().replaceAll(' ', '.')}`); }}>{label}</button>;

  const link = localPreview ? 'http://airkeys.local/' : location.origin + location.pathname;
  const qr = qrcode(0, 'M'); qr.addData(link); qr.make();
  const qrPath = Array.from({ length: qr.getModuleCount() }, (_, row) => Array.from({ length: qr.getModuleCount() }, (_, col) => qr.isDark(row, col) ? `M${col + 4},${row + 4}h1v1h-1z` : '').join('')).join('');
  const showSetupFlow = !localPreview && wifiPasswordChanged === false;
  const rows = LAYER_ROWS[kbdLayer];
  const needsScroll = settingsOpen || tab === 'Vault' || (tab === 'Modes' && mode !== 'Gamepad') || tab === 'Macros';
  const kbdActive = !settingsOpen && tab === 'Remote' && inputMode === 'phone' && (keyboardFocused || viewportCompact);
  const viewLabel = settingsOpen ? 'Settings' : tab === 'Modes' ? mode : tab;

  const selectNav = (nextTab: Tab, nextMode?: Mode) => {
    triggerHaptic(haptics, 6);
    setTab(nextTab);
    if (nextMode) setMode(nextMode);
    setSettingsOpen(false);
    setNavOpen(false);
  };

  const gameBtnProps = (bit: number) => ({
    onPointerDown: (e: PointerEvent) => {
      e.preventDefault();
      triggerHaptic(haptics, 8);
      try { (e.currentTarget as HTMLElement).setPointerCapture(e.pointerId); } catch {}
      gameButton(bit, true);
    },
    onPointerUp: () => gameButton(bit, false),
    onPointerCancel: () => gameButton(bit, false),
    onLostPointerCapture: () => gameButton(bit, false),
    onContextMenu: (e: Event) => e.preventDefault(),
  });
  const gameHatProps = (dir: number) => ({
    onPointerDown: (e: PointerEvent) => {
      e.preventDefault();
      triggerHaptic(haptics, 8);
      try { (e.currentTarget as HTMLElement).setPointerCapture(e.pointerId); } catch {}
      gameHat(dir);
    },
    onPointerUp: () => gameHat(8),
    onPointerCancel: () => gameHat(8),
    onLostPointerCapture: () => gameHat(8),
    onContextMenu: (e: Event) => e.preventDefault(),
  });
  const gameTrigProps = (side: 'lt' | 'rt') => ({
    onPointerDown: (e: PointerEvent) => {
      e.preventDefault();
      if (trigPointerIds.current[side] !== null) {
        if (side !== 'rt' || trigPointerIds.current.rt === e.pointerId) return;
        trigPointerIds.current.rt = null;
        gameTrigger('rt', 0);
      }
      trigPointerIds.current[side] = e.pointerId;
      triggerHaptic(haptics, 8);
      try { (e.currentTarget as HTMLElement).setPointerCapture(e.pointerId); } catch {}
      gameTrigger(side, 255);
    },
    onPointerUp: (e: PointerEvent) => {
      if (trigPointerIds.current[side] !== e.pointerId) return;
      trigPointerIds.current[side] = null;
      gameTrigger(side, 0);
    },
    onPointerCancel: (e: PointerEvent) => {
      if (trigPointerIds.current[side] !== e.pointerId) return;
      trigPointerIds.current[side] = null;
      gameTrigger(side, 0);
    },
    onLostPointerCapture: (e: PointerEvent) => {
      if (trigPointerIds.current[side] !== e.pointerId) return;
      trigPointerIds.current[side] = null;
      gameTrigger(side, 0);
    },
    onContextMenu: (e: Event) => e.preventDefault(),
  });

  const pcKeysBar = <div class="pc-keys-bar" role="toolbar" aria-label="PC keys and modifiers">
    <button type="button" class={modBtnClass('Ctrl')} onClick={() => toggleModifier('Ctrl')}>Ctrl</button>
    <button type="button" class={modBtnClass('Alt')} onClick={() => toggleModifier('Alt')}>Alt</button>
    <button type="button" class={modBtnClass('Shift')} onClick={() => toggleModifier('Shift')}>Shift</button>
    <button type="button" class={modBtnClass('Win')} onClick={() => toggleModifier('Win')}>Win</button>
    <span class="pc-keys-sep" aria-hidden="true" />
    <button type="button" class="pc-key" onClick={() => { sendShortcut(0, 'Esc'); resetLiveInput(); }}>Esc</button>
    <button type="button" class="pc-key" onClick={() => { sendShortcut(0, 'Tab'); resetLiveInput(); }}>Tab</button>
    <button type="button" class="pc-key" onClick={() => { sendShortcut(0, '←'); resetLiveInput(); }}>←</button>
    <button type="button" class="pc-key" onClick={() => { sendShortcut(0, '↓'); resetLiveInput(); }}>↓</button>
    <button type="button" class="pc-key" onClick={() => { sendShortcut(0, '↑'); resetLiveInput(); }}>↑</button>
    <button type="button" class="pc-key" onClick={() => { sendShortcut(0, '→'); resetLiveInput(); }}>→</button>
    <button type="button" class="pc-key" onClick={() => { sendShortcut(0, 'Del'); resetLiveInput(); }}>Del</button>
    <button type="button" class="pc-key" onClick={() => { sendShortcut(0, 'Home'); resetLiveInput(); }}>Home</button>
    <button type="button" class="pc-key" onClick={() => { sendShortcut(0, 'End'); resetLiveInput(); }}>End</button>
    <span class="pc-keys-sep" aria-hidden="true" />
    <button type="button" class="pc-key combo" onClick={() => { sendShortcut(0x01, 'C'); resetLiveInput(); }}>^C</button>
    <button type="button" class="pc-key combo" onClick={() => { sendShortcut(0x01, 'V'); resetLiveInput(); }}>^V</button>
    <button type="button" class="pc-key combo" onClick={() => { sendShortcut(0x01, 'Z'); resetLiveInput(); }}>^Z</button>
    <button type="button" class="pc-key combo" onClick={() => { sendShortcut(0x01, 'A'); resetLiveInput(); }}>^A</button>
    <button type="button" class="pc-key combo" onClick={() => { sendShortcut(0x04, 'Tab'); resetLiveInput(); }}>Alt+Tab</button>
  </div>;

  return <main class={kbdActive ? 'deck kbd-open' : 'deck'}>
    <header class="topbar">
      <button type="button" class={navOpen ? 'icon menu-btn active' : 'icon menu-btn'} aria-label="Open menu" aria-expanded={navOpen} onClick={() => { triggerHaptic(haptics, 6); setNavOpen(!navOpen); }}>
        <svg viewBox="0 0 24 24" aria-hidden="true"><path d="M4 7h16M4 12h16M4 17h16" /></svg>
      </button>
      <div class="brand"><span class="mark">A</span><span class="view-label">{viewLabel}</span></div>
      <div class="status">
        <i class={status === 'Connected' ? 'live' : ''}></i>
        <span>{status}</span>
        <span class="host">{hostState}</span>
        {(lockLeds & 1) !== 0 && <span class="lock-chip">CAPS</span>}
        {(lockLeds & 2) !== 0 && <span class="lock-chip">NUM</span>}
        {(lockLeds & 4) !== 0 && <span class="lock-chip">SCRL</span>}
      </div>
      {fsSupported && <button type="button" class={isFullscreen ? 'icon active' : 'icon'} aria-label={isFullscreen ? 'Exit fullscreen' : 'Enter fullscreen'} title={isFullscreen ? 'Exit fullscreen' : 'Fullscreen'} onClick={toggleFullscreen}>
        {isFullscreen ? <svg viewBox="0 0 24 24" aria-hidden="true">
          <path d="M9 4v4a1 1 0 0 1-1 1H4M15 4v4a1 1 0 0 0 1 1h4M9 20v-4a1 1 0 0 0-1-1H4M15 20v-4a1 1 0 0 1 1-1h4" />
        </svg> : <svg viewBox="0 0 24 24" aria-hidden="true">
          <path d="M4 9V5a1 1 0 0 1 1-1h4M20 9V5a1 1 0 0 0-1-1h-4M4 15v4a1 1 0 0 0 1 1h4M20 15v4a1 1 0 0 1-1 1h-4" />
        </svg>}
      </button>}
      <button type="button" class={settingsOpen ? 'icon active' : 'icon'} aria-label="Settings" onClick={() => { setNavOpen(false); setSettingsOpen(!settingsOpen); }}>
        <svg viewBox="0 0 24 24" aria-hidden="true">
          <circle cx="12" cy="12" r="3.2" />
          <path d="M19.4 15a1.6 1.6 0 0 0 .3 1.8l.1.1a2 2 0 1 1-2.8 2.8l-.1-.1a1.6 1.6 0 0 0-1.8-.3 1.6 1.6 0 0 0-1 1.5V21a2 2 0 1 1-4 0v-.1a1.6 1.6 0 0 0-1-1.5 1.6 1.6 0 0 0-1.8.3l-.1.1a2 2 0 1 1-2.8-2.8l.1-.1a1.6 1.6 0 0 0 .3-1.8 1.6 1.6 0 0 0-1.5-1H3a2 2 0 1 1 0-4h.1a1.6 1.6 0 0 0 1.5-1 1.6 1.6 0 0 0-.3-1.8l-.1-.1a2 2 0 1 1 2.8-2.8l.1.1a1.6 1.6 0 0 0 1.8.3H9a1.6 1.6 0 0 0 1-1.5V3a2 2 0 1 1 4 0v.1a1.6 1.6 0 0 0 1 1.5 1.6 1.6 0 0 0 1.8-.3l.1-.1a2 2 0 1 1 2.8 2.8l-.1.1a1.6 1.6 0 0 0-.3 1.8V9a1.6 1.6 0 0 0 1.5 1H21a2 2 0 1 1 0 4h-.1a1.6 1.6 0 0 0-1.5 1Z" />
        </svg>
      </button>
    </header>

    <section class={needsScroll ? 'workspace scrollable' : 'workspace'}>
      {settingsOpen && <div class="settings-view">
        {showSetupFlow && <section class="settings-card setup-card" aria-live="polite">
          <div class="setup-heading"><div><small>WELCOME TO AIRKEYS</small><h2>Set up your Wi‑Fi network</h2></div><span class="setup-count">SETUP</span></div>
          <div class="setup-notice"><span class="setup-notice-icon">i</span><p><strong>Stay connected to AirKeys.</strong> If Android shows “Sign in to AirKeys,” tap the ⋮ menu → “Use this network as is,” then open <code>10.0.0.1</code> (or <code>airkeys.local</code>) in Chrome and tap the Fullscreen button.</p></div>
          <p>Keep the default network name (<code>AirKeys</code>) or customize it, and choose a Wi‑Fi password (8–63 characters).</p>
          <form onSubmit={changeWifiPassword} class="setup-form">
            <label>Wi‑Fi network name (SSID)<input type="text" value={wifiSsid} onInput={event => setWifiSsid((event.currentTarget as HTMLInputElement).value)} minLength={1} maxLength={32} placeholder="AirKeys" required /></label>
            <label>New Wi‑Fi password<div class="setup-password"><input type={showWifiPassword ? 'text' : 'password'} value={wifiPassword} onInput={event => setWifiPassword((event.currentTarget as HTMLInputElement).value)} minLength={8} maxLength={63} autoComplete="new-password" placeholder="At least 8 characters" required /><button type="button" class="text-button" onClick={() => setShowWifiPassword(!showWifiPassword)}>{showWifiPassword ? 'Hide' : 'Show'}</button></div></label>
            <label>Confirm password<input type={showWifiPassword ? 'text' : 'password'} value={wifiPasswordConfirm} onInput={event => setWifiPasswordConfirm((event.currentTarget as HTMLInputElement).value)} minLength={8} maxLength={63} autoComplete="new-password" required /></label>
            <button class="primary" type="submit" disabled={wifiPasswordSaving}>{wifiPasswordSaving ? 'Saving…' : 'Save and secure AirKeys'}</button>
            <p class="setup-footnote">Hold the board’s BOOT button while tapping Save. AirKeys restarts Wi‑Fi after saving.</p>
            {wifiPasswordMessage && <p class="wifi-password-message" role="status">{wifiPasswordMessage}</p>}
          </form>
        </section>}
        <div class="settings-card thermal-card"><div class="thermal-head"><div><small>THERMAL PROTECTION</small><h2>ESP32 temperature</h2></div><span class={`thermal-pill ${thermal?.tempStatus ?? 'unavailable'}`}>{thermal?.tempStatus === 'hot' ? 'HOT' : thermal?.tempStatus === 'warm' ? 'WARM' : thermal?.tempStatus === 'ok' ? 'NORMAL' : localPreview ? 'PREVIEW' : 'READING'}</span></div>
          <div class="thermal-readout">
            <strong>{thermal?.tempC != null ? `${thermal.tempC.toFixed(1)} °C` : '— °C'}</strong>
            <span class="thermal-meta">Peak {thermal?.peakTempC != null ? `${thermal.peakTempC.toFixed(1)} °C` : '—'} · Auto-shutdown {thermal?.tempShutdownC ?? 95} °C</span>
          </div>
          <div class="thermal-bar" aria-hidden="true">
            <i class={thermal?.tempStatus ?? 'ok'} style={{ width: `${thermal?.tempC != null ? Math.max(2, Math.min(100, ((thermal.tempC - 20) / 80) * 100)) : 0}%` }} />
            <span class="thermal-mark" style={{ left: `${((thermal?.tempShutdownC ?? 95) - 20) / 80 * 100}%` }} />
          </div>
          <p class="thermal-note">Updates every 2 s while Settings is open. Shuts down into deep sleep if die temp stays at or above {thermal?.tempShutdownC ?? 95} °C for 6 s.</p>
        </div>
        <div class="settings-card qr-card"><div><small>DEVICE LINK</small><h2>Open AirKeys on another device</h2><p>{localPreview ? 'Preview address only. Device networking is available only on the ESP firmware.' : 'Connect to AirKeys, then scan this code or open the local address in Chrome/Safari.'}</p><div class="link-copy"><code>{link}</code><button class="key" onClick={() => navigator.clipboard?.writeText(link)}>Copy</button></div></div><svg class="qr-code" viewBox={`0 0 ${qr.getModuleCount() + 8} ${qr.getModuleCount() + 8}`} role="img" aria-label="QR code for this AirKeys page"><rect width="100%" height="100%" fill="white"/><path d={qrPath} fill="#111"/></svg></div>
        <div class="settings-card"><div class="thermal-head"><div><small>PHONE APP</small><h2>Install AirKeys as an app</h2></div>{appInstalled && <span class="thermal-pill ok">INSTALLED</span>}</div>
          {appInstalled ? <p>AirKeys is running as an installed app on your device.</p> : <>
            <p>Add AirKeys to your phone’s home screen so it launches directly without the browser address bar.</p>
            {installPrompt ? <div class="toggle-row">
              <button type="button" class="primary" onClick={async () => {
                setInstallMsg('');
                try {
                  await installPrompt.prompt();
                  const choice = await installPrompt.userChoice;
                  if (choice.outcome === 'accepted') { setAppInstalled(true); setInstallPrompt(null); }
                } catch { setInstallMsg('Use your browser menu → Add to Home screen.'); }
              }}>Install AirKeys app</button>
            </div> : <div class="setup-notice"><span class="setup-notice-icon">i</span><p><strong>Android (Chrome):</strong> tap <strong>⋮</strong> → <strong>Add to Home screen</strong>.<br/><strong>iPhone / iPad (Safari):</strong> tap <strong>Share</strong> → <strong>Add to Home Screen</strong>.</p></div>}
            {installMsg && <p class="wifi-password-message" role="status">{installMsg}</p>}
          </>}
        </div>
        <div class="settings-card"><small>TRACKPAD</small><h2>Pointer feel</h2>
          <div class="pad-controls">
            <label>Speed <strong>{padSensitivity.toFixed(1)}×</strong><input type="range" min="0.8" max="4" step="0.1" value={padSensitivity} onInput={e => setPadSensitivity(Number((e.currentTarget as HTMLInputElement).value))} /></label>
          </div>
          <div class="toggle-row">
            <button type="button" class={padAccel ? 'pill-toggle active' : 'pill-toggle'} onClick={() => setPadAccel(!padAccel)}>Acceleration</button>
            <button type="button" class={naturalScroll ? 'pill-toggle active' : 'pill-toggle'} onClick={() => setNaturalScroll(!naturalScroll)}>Natural scroll</button>
          </div>
        </div>
        <div class="settings-card"><small>TYPING & FEEDBACK</small><h2>Phone keyboard</h2>
          <p>Phone mode syncs autocorrect and swipe edits by rewriting only the changed suffix.</p>
          <div class="toggle-row">
            <button type="button" class={autocorrect ? 'pill-toggle active' : 'pill-toggle'} onClick={() => setAutocorrect(!autocorrect)}>Autocorrect</button>
            <button type="button" class={haptics ? 'pill-toggle active' : 'pill-toggle'} onClick={() => setHaptics(!haptics)}>Haptics</button>
          </div>
        </div>
        {!localPreview && <div class="settings-card recovery-card"><small>HARDWARE RECOVERY</small><h2>Board button shortcuts</h2><p><strong>Reset Wi‑Fi only:</strong> Press and release <strong>BOOT</strong> 5 times within 5 seconds while AirKeys is running to reset the SSID and password back to <code>AirKeys</code> / <code>airkeys123</code>.</p><p><strong>Full factory reset:</strong> Press and hold <strong>BOOT</strong> continuously for ~20 seconds to wipe all Vault entries, macros, pairings, and Wi‑Fi settings and reboot to a fresh state.</p></div>}
        <div class="settings-card"><small>DISPLAY</small><h2>Appearance</h2><div class="segmented"><button class={theme==='dark'?'selected':''} onClick={() => setTheme('dark')}>Dark</button><button class={theme==='light'?'selected':''} onClick={() => setTheme('light')}>Light</button></div></div>
        <div class="settings-card danger-card"><small>DANGER ZONE</small><h2>Factory reset</h2>
          <p>Wipes Wi‑Fi credentials back to SSID <code>AirKeys</code> and password <code>airkeys123</code>, deletes your Vault, saved on-device macros and pairing records, clears browser preferences, and reboots the ESP32. You can also trigger this from the board by holding <strong>BOOT</strong> continuously for ~20 seconds.</p>
          {!resetArmed ? <div class="toggle-row">
            <button type="button" class="danger-btn" onClick={() => { setResetMessage(''); setResetArmed(true); }}>Factory reset everything</button>
            <button type="button" class="key" onClick={() => { clearBrowserPrefs(); setResetMessage('Browser preferences reset to defaults.'); }}>Reset UI only</button>
          </div> : <div class="danger-confirm">
            <p class="danger-warn"><strong>Hold BOOT on the ESP32</strong> while tapping Confirm. This cannot be undone.</p>
            <div class="toggle-row">
              <button type="button" class="danger-btn solid" disabled={resetBusy} onClick={() => void runFactoryReset()}>{resetBusy ? 'Resetting…' : 'Confirm factory reset'}</button>
              <button type="button" class="key" disabled={resetBusy} onClick={() => setResetArmed(false)}>Cancel</button>
            </div>
          </div>}
          {resetMessage && <p class="wifi-password-message" role="status">{resetMessage}</p>}
        </div>
      </div>}

      {!settingsOpen && tab === 'Remote' && <div class="remote-view">
        <div class="type-bar">
          <div class="seg-toggle" role="tablist" aria-label="Input mode">
            <button type="button" role="tab" aria-selected={inputMode === 'phone'} class={inputMode === 'phone' ? 'selected' : ''} onClick={() => setInputMode('phone')}>Phone</button>
            <button type="button" role="tab" aria-selected={inputMode === 'grid'} class={inputMode === 'grid' ? 'selected' : ''} onClick={() => { dismissPhoneKeyboard(); setInputMode('grid'); }}>Keys</button>
            <button type="button" role="tab" aria-selected={inputMode === 'paste'} class={inputMode === 'paste' ? 'selected' : ''} onClick={() => { dismissPhoneKeyboard(); setInputMode('paste'); }}>Paste</button>
          </div>
          <div class="type-bar-right">
            {inputMode === 'phone' && <button type="button" class={autocorrect ? 'pill-toggle active' : 'pill-toggle'} onClick={() => setAutocorrect(!autocorrect)} title="Allow phone keyboard autocorrect and swipe">
              {autocorrect ? 'Auto: On' : 'Auto: Off'}
            </button>}
            {kbdActive && <button type="button" class="pill-toggle done-btn" onClick={dismissPhoneKeyboard}>Done</button>}
          </div>
        </div>

        {!kbdActive && <div class="media-strip" role="toolbar" aria-label="Volume and brightness">
          <div class="media-group">
            <span class="media-label">VOL</span>
            <VolumeHold send={sendRef.current} usage={0x00ea} label="−" className="media-btn" />
            <button type="button" class="media-btn mute" onClick={() => { triggerHaptic(haptics, 6); sendAction('volume.mute'); }}>Mute</button>
            <VolumeHold send={sendRef.current} usage={0x00e9} label="+" className="media-btn" />
          </div>
          <div class="media-group">
            <span class="media-label">BRI</span>
            <VolumeHold send={sendRef.current} usage={0x0070} label="−" className="media-btn" />
            <VolumeHold send={sendRef.current} usage={0x006f} label="+" className="media-btn" />
          </div>
        </div>}

        {inputMode === 'phone' && <>
          <TrackpadSurface
            sendMouse={sendMouse}
            clickMouse={clickMouse}
            dragLock={dragLock}
            onDragLockChange={setDragLockState}
            compact={kbdActive}
            sensitivity={padSensitivity}
            acceleration={padAccel}
            naturalScroll={naturalScroll}
            haptics={haptics}
          />

          {pcKeysBar}

          <div class={kbdActive ? 'live-dock is-focused' : 'live-dock'}>
            <input
              ref={liveInputRef}
              class="live-input-field"
              type="text"
              defaultValue={SENTINEL}
              autoCapitalize={autocorrect ? 'sentences' : 'none'}
              autoCorrect={autocorrect ? 'on' : 'off'}
              autoComplete="off"
              spellcheck={autocorrect}
              enterKeyHint="send"
              aria-label="Live phone keyboard input"
              onFocus={() => setKeyboardFocused(true)}
              onBlur={() => setKeyboardFocused(false)}
              onInput={onLiveInput}
              onKeyDown={onLiveKeyDown}
              onCompositionStart={() => { liveComposingRef.current = true; }}
              onCompositionEnd={e => { liveComposingRef.current = false; syncLiveDiff(e.currentTarget as HTMLInputElement); }}
            />
            <div class="live-meta">
              <span class="live-preview-text">{livePreview || liveStatus}</span>
              {livePreview && <span class="live-diff-chip" role="status">{liveStatus}</span>}
              <button type="button" class="live-clear" onPointerDown={e => e.preventDefault()} onClick={() => resetLiveInput(undefined, 'Buffer cleared')}>Clear</button>
            </div>
          </div>

          {!kbdActive && <div class="thumb-dock">
            <button type="button" class="dock-btn" onClick={() => { triggerHaptic(haptics, 6); clickMouse(1); }}>Left</button>
            <button type="button" class={dragLock ? 'dock-btn dock-drag is-active' : 'dock-btn dock-drag'} onClick={() => setDragLockState(!dragLock)}>Drag</button>
            <button type="button" class="dock-btn dock-kbd" onClick={openPhoneKeyboard}>
              <svg viewBox="0 0 24 24" aria-hidden="true">
                <rect x="2.5" y="5.5" width="19" height="13" rx="2.5" />
                <path d="M6 9.5h1M9.5 9.5h1M13 9.5h1M16.5 9.5h1.5M6 12.5h1M9.5 12.5h1M13 12.5h1M16.5 12.5h1.5M7.5 15.5h9" />
              </svg>
              <span>Type</span>
            </button>
            <button type="button" class="dock-btn" onClick={() => { triggerHaptic(haptics, 6); clickMouse(2); }}>Right</button>
          </div>}
        </>}

        {inputMode === 'grid' && <div class="grid-mode">
          {pcKeysBar}
          <div class="wordle-kbd" aria-label="On-screen keyboard">
            <div class="wk-row">
              {rows.row1.map(k => <KeyCap key={`${kbdLayer}-${k}`} label={k} haptics={haptics} onPress={l => sendKeyState(l, true)} onRelease={l => sendKeyState(l, false)} />)}
            </div>
            <div class="wk-row">
              {kbdLayer === 'abc' && <div class="wk-spacer" />}
              {rows.row2.map(k => <KeyCap key={`${kbdLayer}-${k}`} label={k} haptics={haptics} onPress={l => sendKeyState(l, true)} onRelease={l => sendKeyState(l, false)} />)}
              {kbdLayer === 'abc' && <div class="wk-spacer" />}
            </div>
            <div class="wk-row">
              <KeyCap label="↵" className="wk-key wk-wide wk-enter" haptics={haptics} onPress={l => sendKeyState(l, true)} onRelease={l => sendKeyState(l, false)} />
              {rows.row3.map(k => <KeyCap key={`${kbdLayer}-${k}`} label={k} repeatable={k === 'Del'} haptics={haptics} onPress={l => sendKeyState(l, true)} onRelease={l => sendKeyState(l, false)} />)}
              <KeyCap label="⌫" className="wk-key wk-wide" repeatable haptics={haptics} onPress={l => sendKeyState(l, true)} onRelease={l => sendKeyState(l, false)} />
            </div>
            <div class="wk-row wk-bottom">
              <button type="button" class="wk-key wk-func" onClick={() => { triggerHaptic(haptics, 6); setKbdLayer(cur => cur === 'abc' ? 'num' : cur === 'num' ? 'sym' : 'abc'); }}>
                {kbdLayer === 'abc' ? '123' : kbdLayer === 'num' ? '#+=' : 'ABC'}
              </button>
              <button type="button" class={gridModClass('Ctrl')} onClick={() => toggleModifier('Ctrl')}>Ctrl</button>
              <button type="button" class={gridModClass('Alt')} onClick={() => toggleModifier('Alt')}>Alt</button>
              <button type="button" class={gridModClass('Shift')} onClick={() => toggleModifier('Shift')}>Shift</button>
              <KeyCap label="Space" display="SPACE" className="wk-key wk-space" repeatable haptics={haptics} onPress={l => sendKeyState(l, true)} onRelease={l => sendKeyState(l, false)} />
              <button type="button" class={gridModClass('Win')} onClick={() => toggleModifier('Win')}>Win</button>
            </div>
          </div>
        </div>}

        {inputMode === 'paste' && <div class="paste-mode">
          <div class="paste-card">
            <textarea
              value={text}
              onInput={e => setText((e.target as HTMLTextAreaElement).value)}
              placeholder="Paste or compose multi-line text to send to the computer…"
              autocapitalize={autocorrect ? 'sentences' : 'none'}
              spellcheck={autocorrect}
            />
            <div class="paste-actions">
              <button type="button" class="key" onClick={() => setText('')}>Clear</button>
              <button type="button" class="key" onClick={() => queueHostText('\n')}>Enter</button>
              <button type="button" class="primary" onClick={sendText}>{sent ? 'Sent' : 'Send text'}</button>
            </div>
          </div>
          <TrackpadSurface
            sendMouse={sendMouse}
            clickMouse={clickMouse}
            dragLock={dragLock}
            onDragLockChange={setDragLockState}
            compact
            sensitivity={padSensitivity}
            acceleration={padAccel}
            naturalScroll={naturalScroll}
            haptics={haptics}
          />
        </div>}
      </div>}

      {!settingsOpen && tab === 'Pad' && <div class="pad-tab">
        <TrackpadSurface
          sendMouse={sendMouse}
          clickMouse={clickMouse}
          dragLock={dragLock}
          onDragLockChange={setDragLockState}
          standalone
          sensitivity={padSensitivity}
          acceleration={padAccel}
          naturalScroll={naturalScroll}
          haptics={haptics}
        />
        <div class="pad-buttons-row">
          <button type="button" class="key" onClick={() => { triggerHaptic(haptics, 6); clickMouse(1); }}>Left</button>
          <button type="button" class={dragLock ? 'key is-active' : 'key'} onClick={() => setDragLockState(!dragLock)}>Drag</button>
          <button type="button" class="key" onClick={() => { triggerHaptic(haptics, 6); clickMouse(4); }}>Middle</button>
          <button type="button" class="key" onClick={() => { triggerHaptic(haptics, 6); clickMouse(2); }}>Right</button>
        </div>
        <div class="pad-controls">
          <label>Speed <strong>{padSensitivity.toFixed(1)}×</strong><input type="range" min="0.8" max="4" step="0.1" value={padSensitivity} onInput={e => setPadSensitivity(Number((e.currentTarget as HTMLInputElement).value))} /></label>
          <button type="button" class={padAccel ? 'pill-toggle active' : 'pill-toggle'} onClick={() => setPadAccel(!padAccel)}>Accel</button>
          <button type="button" class={naturalScroll ? 'pill-toggle active' : 'pill-toggle'} onClick={() => setNaturalScroll(!naturalScroll)}>Natural</button>
        </div>
      </div>}

      {!settingsOpen && tab === 'Vault' && <VaultPanel
        localPreview={localPreview}
        connected={status === 'Connected'}
        haptics={haptics}
      />}

      {!settingsOpen && tab === 'Modes' && <>
        {mode !== 'Gamepad' && <div class="mode-switcher">{(['Presenter','TV','Gamepad'] as Mode[]).map(x => <button class={mode===x?'selected':''} onClick={() => setMode(x)}><span class="mode-dot">{x==='Presenter'?'01':x==='TV'?'02':'03'}</span>{x}</button>)}</div>}
        {mode === 'Presenter' && <div class="mode-screen presenter-screen"><div class="screen-kicker"><span>SLIDE CONTROL</span><span class="live-dot">READY</span></div><div class="slide-counter"><span class="counter-number" aria-live="polite">{String(slideNumber).padStart(2, '0')}</span><button type="button" class="key slide-reset" onClick={() => setSlideNumber(1)}>Reset</button></div><div class="presenter-transport"><button class="slide-action" onClick={() => { setSlideNumber(n => Math.max(1, n - 1)); sendAction('slide.previous'); }}><span class="next-glyph">←</span><strong>Previous</strong><small>Slide</small></button><button class="slide-action" onClick={() => { setSlideNumber(n => n + 1); sendAction('slide.next'); }}><span class="next-glyph">→</span><strong>Next</strong><small>Slide</small></button></div><div class="presenter-volume"><span>VOLUME</span><VolumeHold send={sendRef.current} usage={0x00ea} label="−"/><VolumeHold send={sendRef.current} usage={0x00e9} label="+"/><button class="key" onClick={() => sendAction('volume.mute')}>Mute</button><small class="volume-note">Relative · host controlled</small></div><div class="presenter-tools">{action('Start show')}{action('Blank screen')}{action('End show')}</div><PresentationTimer /></div>}
        {mode === 'TV' && <div class="mode-screen tv-screen"><div class="screen-kicker"><span>TV REMOTE</span><span class="live-dot">READY</span></div><div class="tv-top-row"><button class="action-key" onClick={() => sendAction('tv.power')}>Power</button><span class="remote-caption">Directional pad</span><button class="action-key" onClick={() => sendAction('tv.menu')}>Menu</button></div><div class="remote-with-volume"><div class="remote-ring"><button class="ring-up" aria-label="Up" onClick={() => sendAction('tv.up')}>↑</button><button class="ring-left" aria-label="Left" onClick={() => sendAction('tv.left')}>←</button><button class="ring-ok" onClick={() => sendAction('tv.ok')}>OK</button><button class="ring-right" aria-label="Right" onClick={() => sendAction('tv.right')}>→</button><button class="ring-down" aria-label="Down" onClick={() => sendAction('tv.down')}>↓</button></div><div class="tv-volume"><span>VOL</span><VolumeHold send={sendRef.current} usage={0x00e9} label="+" className="action-key"/><VolumeHold send={sendRef.current} usage={0x00ea} label="−" className="action-key"/><button class="action-key" onClick={() => sendAction('volume.mute')}>Mute</button></div></div><div class="tv-quick-row">{action('Back')}{action('Home')}{action('Guide')}</div><div class="tv-bottom-row"><button class="text-button" onClick={() => { setTvNumbers(!tvNumbers); setTvKeyboard(false); }}>{tvNumbers ? 'Hide keypad' : 'Number pad'}</button><button class="text-button" onClick={() => { setTvKeyboard(!tvKeyboard); setTvNumbers(false); }}>{tvKeyboard ? 'Hide keyboard' : 'Keyboard'}</button><button class="text-button" onClick={() => queueHostText(tvText + '\n')}>Search</button></div>{tvNumbers && <div class="number-pad">{'1234567890'.split('').map(n => action(n))}</div>}{tvKeyboard && <div class="tv-keyboard"><input value={tvText} onInput={e => setTvText((e.target as HTMLInputElement).value)} placeholder="Search or enter text"/><div>{['QWERTYUIOP','ASDFGHJKL','ZXCVBNM'].map(row => <div class="tv-key-row">{row.split('').map(k => <button class="key" onClick={() => { setTvText(tvText + k); queueHostText(k); }}>{k}</button>)}</div>)}<div class="tv-key-row tv-symbol-row">{['@','.','-','_','⌫','↵'].map(k => <button class="key" onClick={() => { const input = k === '⌫' ? '\b' : k === '↵' ? '\n' : k; setTvText(k === '⌫' ? tvText.slice(0,-1) : tvText + (k === '↵' ? '\n' : k)); queueHostText(input); }}>{k}</button>)}</div></div></div>}</div>}
        {mode === 'Gamepad' && <div class="gp-shell" aria-label="Xbox One style gamepad">
          <div class="gp-shoulders">
            <div class="gp-shoulder-group">
              <button type="button" class={trigHeld.lt ? 'gp-trigger is-active' : 'gp-trigger'} {...gameTrigProps('lt')}>LT</button>
              <button type="button" class="gp-bumper" {...gameBtnProps(4)}>LB</button>
            </div>
            <div class="gp-meta">
              <button type="button" class="gp-pill" aria-label="View" {...gameBtnProps(8)}>VIEW</button>
              <button type="button" class="gp-xbox" aria-label="Xbox button" {...gameBtnProps(16)}>X</button>
              <button type="button" class="gp-pill gp-start" aria-label="Menu" {...gameBtnProps(9)}>MENU</button>
            </div>
            <div class="gp-shoulder-group">
              <button type="button" class="gp-bumper" {...gameBtnProps(5)}>RB</button>
              <button type="button" class={trigHeld.rt ? 'gp-trigger is-active' : 'gp-trigger'} {...gameTrigProps('rt')}>RT</button>
            </div>
          </div>
          <div class="gp-main">
            <div class="gp-left-zone">
              <div class="gp-stick-col">
                <Stick
                  label="Left joystick"
                  large
                  value={leftAxis}
                  onMove={axis => { leftAxisRef.current = axis; setLeftAxis(axis); sendGamepad(heldButtons.current, axis, rightAxisRef.current); }}
                  onRelease={() => { const zero = { x: 0, y: 0 }; leftAxisRef.current = zero; setLeftAxis(zero); sendGamepad(heldButtons.current, zero, rightAxisRef.current); }}
                />
                <button type="button" class="gp-stick-btn" {...gameBtnProps(10)}>L3</button>
              </div>
              <div class="gp-dpad" role="group" aria-label="D-Pad">
                <button type="button" class="gp-dp gp-dp-u" aria-label="D-Pad Up" {...gameHatProps(0)}>▲</button>
                <button type="button" class="gp-dp gp-dp-l" aria-label="D-Pad Left" {...gameHatProps(6)}>◀</button>
                <span class="gp-dp-center" aria-hidden="true" />
                <button type="button" class="gp-dp gp-dp-r" aria-label="D-Pad Right" {...gameHatProps(2)}>▶</button>
                <button type="button" class="gp-dp gp-dp-d" aria-label="D-Pad Down" {...gameHatProps(4)}>▼</button>
              </div>
            </div>
            <div class="gp-right-zone">
              <div class="gp-stick-col gp-rstick-col">
                <Stick
                  label="Right joystick"
                  small
                  value={rightAxis}
                  onMove={axis => { rightAxisRef.current = axis; setRightAxis(axis); sendGamepad(heldButtons.current, leftAxisRef.current, axis); }}
                  onRelease={() => { const zero = { x: 0, y: 0 }; rightAxisRef.current = zero; setRightAxis(zero); sendGamepad(heldButtons.current, leftAxisRef.current, zero); }}
                />
                <button type="button" class="gp-stick-btn" {...gameBtnProps(11)}>R3</button>
              </div>
              <div class="gp-diamond">
                <button type="button" class="gp-face gp-y" {...gameBtnProps(3)}>Y</button>
                <button type="button" class="gp-face gp-x" {...gameBtnProps(2)}>X</button>
                <button type="button" class="gp-face gp-b" {...gameBtnProps(1)}>B</button>
                <button type="button" class="gp-face gp-a" {...gameBtnProps(0)}>A</button>
              </div>
            </div>
          </div>
        </div>}
      </>}

      {!settingsOpen && tab === 'Macros' && <section class="macro-panel"><div class="macro-intro"><small>ON-DEVICE HID AUTOMATION</small><h2>Macro editor</h2><p>Scripts are validated and executed by the firmware. Maximum 235 bytes, 64 commands, two repeat levels, and two minutes runtime.</p></div><textarea class="macro-editor" aria-label="Macro script" spellcheck={false} value={macroScript} onInput={e => { const value=(e.currentTarget as HTMLTextAreaElement).value; setMacroScript(value); safeSave('airkeys.macroDraft',value); setMacroMessage('Draft saved on this browser.'); }}/><div class="macro-help"><strong>Commands</strong><code>TEXT Hello · KEY 0x28 0x02 · WAIT 250 · ACTION slide.next · MOUSE 20 0 0 0 0 · REPEAT 3 … END</code><span>KEY modifier bits: Ctrl 0x01, Shift 0x02, Alt 0x04, GUI 0x08.</span></div><div class="macro-actions"><button class="primary" onClick={runMacro} disabled={status !== 'Connected'}>Run on device</button><button class="key" onClick={saveMacro} disabled={status !== 'Connected'}>Save to device</button><button class="key" onClick={loadMacro} disabled={status !== 'Connected'}>Load from device</button><button class="key" onClick={stopTyping}>Stop</button><span role="status">{macroMessage}</span></div></section>}
    </section>

    {navOpen && <div class="nav-backdrop" onClick={() => setNavOpen(false)}>
      <aside class="nav-drawer" aria-label="Primary navigation" onClick={e => e.stopPropagation()}>
        <div class="drawer-head">
          <div class="brand"><span class="mark">A</span><span>AirKeys</span></div>
          <button type="button" class="icon" aria-label="Close menu" onClick={() => setNavOpen(false)}>
            <svg viewBox="0 0 24 24" aria-hidden="true"><path d="M6 6l12 12M18 6L6 18" /></svg>
          </button>
        </div>
        <div class="drawer-list">
          <div class="drawer-group">
            <small>CONTROLS</small>
            {(['Remote', 'Pad'] as Tab[]).map(t => <button type="button" class={!settingsOpen && tab === t ? 'drawer-item active' : 'drawer-item'} onClick={() => selectNav(t)}>
              <span class="navicon"><NavIcon tab={t} /></span><span>{t}</span>
            </button>)}
          </div>
          <div class="drawer-group">
            <small>MODES</small>
            {(['Gamepad', 'TV', 'Presenter'] as Mode[]).map(m => <button type="button" class={!settingsOpen && tab === 'Modes' && mode === m ? 'drawer-item active' : 'drawer-item'} onClick={() => selectNav('Modes', m)}>
              <span class="navicon"><ModeIcon mode={m} /></span><span>{m}</span>
            </button>)}
          </div>
          <div class="drawer-group">
            <small>TOOLS</small>
            {(['Vault', 'Macros'] as Tab[]).map(t => <button type="button" class={!settingsOpen && tab === t ? 'drawer-item active' : 'drawer-item'} onClick={() => selectNav(t)}>
              <span class="navicon"><NavIcon tab={t} /></span><span>{t}</span>
            </button>)}
          </div>
        </div>
        <button type="button" class={settingsOpen ? 'drawer-item active drawer-foot' : 'drawer-item drawer-foot'} onClick={() => { setSettingsOpen(true); setNavOpen(false); }}>
          <span class="navicon">
            <svg viewBox="0 0 24 24" aria-hidden="true">
              <circle cx="12" cy="12" r="3.2" />
              <path d="M19.4 15a1.6 1.6 0 0 0 .3 1.8l.1.1a2 2 0 1 1-2.8 2.8l-.1-.1a1.6 1.6 0 0 0-1.8-.3 1.6 1.6 0 0 0-1 1.5V21a2 2 0 1 1-4 0v-.1a1.6 1.6 0 0 0-1-1.5 1.6 1.6 0 0 0-1.8.3l-.1.1a2 2 0 1 1-2.8-2.8l.1-.1a1.6 1.6 0 0 0 .3-1.8 1.6 1.6 0 0 0-1.5-1H3a2 2 0 1 1 0-4h.1a1.6 1.6 0 0 0 1.5-1 1.6 1.6 0 0 0-.3-1.8l-.1-.1a2 2 0 1 1 2.8-2.8l.1.1a1.6 1.6 0 0 0 1.8.3H9a1.6 1.6 0 0 0 1-1.5V3a2 2 0 1 1 4 0v.1a1.6 1.6 0 0 0 1 1.5 1.6 1.6 0 0 0 1.8-.3l.1-.1a2 2 0 1 1 2.8 2.8l-.1.1a1.6 1.6 0 0 0-.3 1.8V9a1.6 1.6 0 0 0 1.5 1H21a2 2 0 1 1 0 4h-.1a1.6 1.6 0 0 0-1.5 1Z" />
            </svg>
          </span>
          <span>Settings</span>
        </button>
      </aside>
    </div>}
  </main>;
}

render(<App />, document.getElementById('app')!);
