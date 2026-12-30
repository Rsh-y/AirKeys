import { render } from 'preact';
import { useEffect, useRef, useState } from 'preact/hooks';
import { TrackpadSurface, Stick, PresentationTimer, KeyCap } from '../src/controlViews';
import '../src/style.css';
import '../src/modes.css';
import '../src/joystick.css';
import '../src/refine.css';
import '../src/ui.css';
import './demo.css';

type Mode = 'remote' | 'pad' | 'presenter' | 'tv' | 'gamepad';
type Axis = { x: number; y: number };
const modes: Mode[] = ['remote', 'pad', 'presenter', 'tv', 'gamepad'];
const labels: Record<Mode, string> = { remote: 'Remote', pad: 'Pad', presenter: 'Presenter', tv: 'TV', gamepad: 'Gamepad' };
const isMode = (value: unknown): value is Mode => typeof value === 'string' && modes.includes(value as Mode);
const initialMode = () => {
  const value = new URLSearchParams(location.search).get('mode');
  return isMode(value) ? value : 'remote';
};
const zero = (): Axis => ({ x: 0, y: 0 });

function App() {
  const [mode, setMode] = useState<Mode>(initialMode);
  const [menu, setMenu] = useState(false);
  const [inputMode, setInputMode] = useState<'phone' | 'grid' | 'paste'>('phone');
  const [layer, setLayer] = useState<'abc' | 'num' | 'sym'>('abc');
  const [text, setText] = useState('');
  const [tvText, setTvText] = useState('');
  const [tvPanel, setTvPanel] = useState<'numbers' | 'keyboard' | null>(null);
  const [slide, setSlide] = useState(1);
  const [drag, setDrag] = useState(false);
  const [speed, setSpeed] = useState(1.5);
  const [accel, setAccel] = useState(true);
  const [natural, setNatural] = useState(true);
  const [auto, setAuto] = useState(true);
  const [cursor, setCursor] = useState({ x: 50, y: 50 });
  const [left, setLeft] = useState<Axis>(zero);
  const [right, setRight] = useState<Axis>(zero);
  const [last, setLast] = useState('');
  const [modifiers, setModifiers] = useState<string[]>([]);
  const workspace = useRef<HTMLElement>(null);
  const phoneInput = useRef<HTMLInputElement>(null);
  const clearTimer = useRef<number | undefined>();

  function choose(next: Mode, notify = true) {
    setMode(next); setMenu(false); setLast('');
    setLeft(zero()); setRight(zero());
    if (notify && window.parent !== window) {
      window.parent.postMessage({ type: 'airkeys-demo-selected', mode: next }, location.origin);
    }
  }
  useEffect(() => {
    const onMessage = (event: MessageEvent) => {
      if (event.source === window.parent && event.origin === location.origin &&
          event.data?.type === 'airkeys-demo-mode' && isMode(event.data.mode)) {
        choose(event.data.mode, false);
      }
    };
    const onKey = (event: KeyboardEvent) => { if (event.key === 'Escape') setMenu(false); };
    window.addEventListener('message', onMessage);
    window.addEventListener('keydown', onKey);
    return () => {
      window.removeEventListener('message', onMessage);
      window.removeEventListener('keydown', onKey);
      if (clearTimer.current !== undefined) clearTimeout(clearTimer.current);
    };
  }, []);

  useEffect(() => { if (workspace.current) workspace.current.scrollTop = 0; }, [mode]);

  function flash(label: string) {
    setLast(label);
    if (clearTimer.current !== undefined) clearTimeout(clearTimer.current);
    clearTimer.current = window.setTimeout(() => setLast(''), 1200);
  }
  function moveMouse(_buttons: number, x: number, y: number, wheel = 0) {
    if (x || y) setCursor(p => ({ x: Math.max(3, Math.min(97, p.x + x * .2)), y: Math.max(3, Math.min(97, p.y + y * .2)) }));
    if (wheel) flash('Scroll');
  }
  const clickMouse = (button: number) => flash(button === 1 ? 'Left click' : button === 2 ? 'Right click' : 'Middle click');
  const toggleMod = (key: string) => setModifiers(current => current.includes(key) ? current.filter(k => k !== key) : [...current, key]);
  const pad = (standalone = false, compact = false) => <TrackpadSurface
    sendMouse={moveMouse} clickMouse={clickMouse} dragLock={drag} onDragLockChange={setDrag}
    standalone={standalone} compact={compact} sensitivity={speed} acceleration={accel} naturalScroll={natural} haptics={false}
  />;
  const action = (label: string, className = 'action-key') => <button type="button" class={className} onClick={() => flash(label)}>{label}</button>;
  const pcKeys = <div class="pc-keys-bar" role="toolbar" aria-label="PC keys and modifiers">
    {['Ctrl', 'Alt', 'Shift', 'Win'].map(k => <button type="button" class={'pc-key' + (modifiers.includes(k) ? ' is-latched' : '')} aria-pressed={modifiers.includes(k)} onClick={() => toggleMod(k)}>{k}</button>)}
    <span class="pc-keys-sep" aria-hidden="true" />
    {['Esc', 'Tab', '←', '↓', '↑', '→', 'Del', 'Home', 'End', '^C', '^V', '^Z'].map(k => action(k, 'pc-key'))}
  </div>;
  const keyRows = layer === 'abc' ? ['QWERTYUIOP', 'ASDFGHJKL', 'ZXCVBNM'] :
    layer === 'num' ? ['1234567890', '-/:();$@', '.,?!'] : ['~`|=+_{}^', '#%*<>', '[]'];
  const typeKey = (key: string) => setText(v => key === '⌫' ? v.slice(0, -1) : v + (key === 'Space' ? ' ' : key));
  const gameKey = (label: string, cls: string) => <button type="button" class={cls} onClick={() => flash(label)}>{label}</button>;

  return <main class="deck demo-deck">
    <header class="topbar">
      <button type="button" class={'icon menu-btn' + (menu ? ' active' : '')} aria-label={menu ? 'Close menu' : 'Open menu'} aria-expanded={menu} onClick={() => setMenu(!menu)}>
        <svg viewBox="0 0 24 24" aria-hidden="true"><path d="M4 7h16M4 12h16M4 17h16" /></svg>
      </button>
      <div class="brand"><span class="mark">A</span><span class="view-label">{mode === 'presenter' || mode === 'tv' || mode === 'gamepad' ? 'Modes' : labels[mode]}</span></div>
      <div class="status"><i class="live"></i><span>Demo</span></div>
      <span class="demo-chip">Preview</span>
    </header>
    <section ref={workspace} class="workspace scrollable">
      {mode === 'remote' && <div class="remote-view">
        <div class="type-bar">
          <div class="seg-toggle" role="tablist" aria-label="Remote input mode">
            {(['phone','grid','paste'] as const).map((item, i) => <button type="button" role="tab" aria-selected={inputMode === item} class={inputMode === item ? 'selected' : ''} onClick={() => setInputMode(item)}>{['Phone','Keys','Paste'][i]}</button>)}
          </div>
          <div class="type-bar-right">{inputMode === 'phone' && <button type="button" class={auto ? 'pill-toggle active' : 'pill-toggle'} onClick={() => setAuto(!auto)}>Auto: {auto ? 'On' : 'Off'}</button>}</div>
        </div>
        <div class="media-strip">
          <div class="media-group"><span class="media-label">VOL</span>{['−','Mute','+'].map(k => action(k, 'media-btn'))}</div>
          <div class="media-group"><span class="media-label">BRI</span>{['−','+'].map(k => action(k, 'media-btn'))}</div>
        </div>
        {inputMode === 'phone' && <>
          {pad()}
          {pcKeys}
          <div class="live-dock">
            <input ref={phoneInput} class="demo-text-input" value={text} onInput={e => setText(e.currentTarget.value)} placeholder="Type here to preview" aria-label="Demo typing field" autoComplete="off" />
            <div class="live-meta"><span class="live-preview-text">{text || 'Typing stays in this demo'}</span><button type="button" class="live-clear" onClick={() => setText('')}>Clear</button></div>
          </div>
          <div class="thumb-dock">
            <button class="dock-btn" onClick={() => clickMouse(1)}>Left</button>
            <button class={'dock-btn dock-drag' + (drag ? ' is-active' : '')} onClick={() => setDrag(!drag)}>Drag</button>
            <button class="dock-btn dock-kbd" onClick={() => phoneInput.current?.focus()}><svg viewBox="0 0 24 24" aria-hidden="true"><rect x="2.5" y="5.5" width="19" height="13" rx="2.5"/><path d="M6 9.5h1m2.5 0h1m2.5 0h1m2.5 0h1.5M6 12.5h1m2.5 0h1m2.5 0h1m2.5 0h1.5M7.5 15.5h9"/></svg>Type</button>
            <button class="dock-btn" onClick={() => clickMouse(2)}>Right</button>
          </div>
        </>}
        {inputMode === 'grid' && <div class="grid-mode">
          {pcKeys}
          <div class="wordle-kbd">
            {keyRows.map(row => <div class="wk-row">{row.split('').map(k => <KeyCap label={k} haptics={false} onPress={typeKey} onRelease={() => {}} />)}</div>)}
            <div class="wk-row wk-bottom">
              <button class="wk-key wk-func" onClick={() => setLayer(v => v === 'abc' ? 'num' : v === 'num' ? 'sym' : 'abc')}>{layer === 'abc' ? '123' : layer === 'num' ? '#+=' : 'ABC'}</button>
              {['Ctrl','Alt','Shift'].map(k => <button class={'wk-key wk-func' + (modifiers.includes(k) ? ' wk-mod-latched' : '')} onClick={() => toggleMod(k)}>{k}</button>)}
              <KeyCap label="Space" display="SPACE" className="wk-key wk-space" haptics={false} onPress={typeKey} onRelease={() => {}} />
              <KeyCap label="⌫" className="wk-key wk-wide" haptics={false} onPress={typeKey} onRelease={() => {}} />
            </div>
          </div>
          <p class="demo-buffer">{text || 'Your demo typing appears here'}</p>
        </div>}
        {inputMode === 'paste' && <div class="paste-mode"><div class="paste-card">
          <textarea value={text} onInput={e => setText(e.currentTarget.value)} placeholder="Paste or compose text in the demo…" />
          <div class="paste-actions"><button class="key" onClick={() => setText('')}>Clear</button><button class="primary" onClick={() => flash('Text previewed')}>Send text</button></div>
        </div>{pad(false, true)}</div>}
      </div>}
      {mode === 'pad' && <div class="pad-tab">
        {pad(true)}
        <div class="pad-buttons-row">
          <button class="key" onClick={() => clickMouse(1)}>Left</button>
          <button class={drag ? 'key is-active' : 'key'} onClick={() => setDrag(!drag)}>Drag</button>
          <button class="key" onClick={() => clickMouse(4)}>Middle</button>
          <button class="key" onClick={() => clickMouse(2)}>Right</button>
        </div>
        <div class="pad-controls">
          <label>Speed <strong>{speed.toFixed(1)}×</strong><input type="range" min=".8" max="4" step=".1" value={speed} onInput={e => setSpeed(Number(e.currentTarget.value))}/></label>
          <button class={accel ? 'pill-toggle active' : 'pill-toggle'} onClick={() => setAccel(!accel)}>Accel</button>
          <button class={natural ? 'pill-toggle active' : 'pill-toggle'} onClick={() => setNatural(!natural)}>Natural</button>
        </div>
      </div>}
      {(mode === 'presenter' || mode === 'tv' || mode === 'gamepad') && <>
        {mode !== 'gamepad' && <div class="mode-switcher">
          {(['presenter','tv','gamepad'] as Mode[]).map((m, i) => <button class={mode === m ? 'selected' : ''} onClick={() => choose(m)}><span class="mode-dot">0{i + 1}</span>{labels[m]}</button>)}
        </div>}
        {mode === 'presenter' && <div class="mode-screen presenter-screen">
          <div class="screen-kicker"><span>SLIDE CONTROL</span><span class="live-dot">READY</span></div>
          <div class="slide-counter"><span class="counter-number" aria-live="polite">{String(slide).padStart(2,'0')}</span><button class="key slide-reset" onClick={() => setSlide(1)}>Reset</button></div>
          <div class="presenter-transport">
            <button class="slide-action" onClick={() => setSlide(v => Math.max(1,v-1))}><span class="next-glyph">←</span><strong>Previous</strong><small>Slide</small></button>
            <button class="slide-action" onClick={() => setSlide(v => v+1)}><span class="next-glyph">→</span><strong>Next</strong><small>Slide</small></button>
          </div>
          <div class="presenter-volume"><span>VOLUME</span>{['−','+','Mute'].map(k => action(k, 'key'))}<small class="volume-note">Demo · local preview</small></div>
          <div class="presenter-tools">{['Start show','Blank screen','End show'].map(k => action(k, 'key'))}</div>
          <PresentationTimer />
        </div>}
        {mode === 'tv' && <div class="mode-screen tv-screen">
          <div class="screen-kicker"><span>TV REMOTE</span><span class="live-dot">READY</span></div>
          <div class="tv-top-row">{action('Power')}<span class="remote-caption">Directional pad</span>{action('Menu')}</div>
          <div class="remote-with-volume">
            <div class="remote-ring">
              {(['Up','Left','OK','Right','Down'] as const).map((k,i) => <button class={['ring-up','ring-left','ring-ok','ring-right','ring-down'][i]} aria-label={k} onClick={() => flash(k)}>{['↑','←','OK','→','↓'][i]}</button>)}
            </div>
            <div class="tv-volume"><span>VOL</span>{['+','−','Mute'].map(k => action(k))}</div>
          </div>
          <div class="tv-quick-row">{['Back','Home','Guide'].map(k => action(k))}</div>
          <div class="tv-bottom-row">
            <button class="text-button" onClick={() => setTvPanel(tvPanel === 'numbers' ? null : 'numbers')}>{tvPanel === 'numbers' ? 'Hide keypad' : 'Number pad'}</button>
            <button class="text-button" onClick={() => setTvPanel(tvPanel === 'keyboard' ? null : 'keyboard')}>{tvPanel === 'keyboard' ? 'Hide keyboard' : 'Keyboard'}</button>
            <button class="text-button" onClick={() => flash('Search')}>Search</button>
          </div>
          {tvPanel === 'numbers' && <div class="number-pad">{'1234567890'.split('').map(k => <button class="key" onClick={() => setTvText(v => v+k)}>{k}</button>)}</div>}
          {tvPanel === 'keyboard' && <div class="tv-keyboard"><input value={tvText} onInput={e => setTvText(e.currentTarget.value)} placeholder="Search or enter text"/>
            {['QWERTYUIOP','ASDFGHJKL','ZXCVBNM'].map(row => <div class="tv-key-row">{row.split('').map(k => <button class="key" onClick={() => setTvText(v => v+k)}>{k}</button>)}</div>)}
          </div>}
        </div>}
        {mode === 'gamepad' && <div class="gp-shell" aria-label="Gamepad demo">
          <div class="gp-shoulders">
            <div class="gp-shoulder-group">{gameKey('LT','gp-trigger')}{gameKey('LB','gp-bumper')}</div>
            <div class="gp-meta">{gameKey('VIEW','gp-pill')}{gameKey('X','gp-xbox')}{gameKey('MENU','gp-pill gp-start')}</div>
            <div class="gp-shoulder-group">{gameKey('RB','gp-bumper')}{gameKey('RT','gp-trigger')}</div>
          </div>
          <div class="gp-main">
            <div class="gp-left-zone">
              <div class="gp-stick-col"><Stick label="Left joystick" large value={left} onMove={setLeft} onRelease={() => setLeft(zero())}/>{gameKey('L3','gp-stick-btn')}</div>
              <div class="gp-dpad" role="group" aria-label="D-pad">
                {['▲','◀','▶','▼'].map((k,i) => <button class={'gp-dp '+['gp-dp-u','gp-dp-l','gp-dp-r','gp-dp-d'][i]} aria-label={['D-pad up','D-pad left','D-pad right','D-pad down'][i]} onClick={() => flash('D-pad')}>{k}</button>)}
                <span class="gp-dp-center" aria-hidden="true"/>
              </div>
            </div>
            <div class="gp-right-zone">
              <div class="gp-stick-col gp-rstick-col"><Stick label="Right joystick" small value={right} onMove={setRight} onRelease={() => setRight(zero())}/>{gameKey('R3','gp-stick-btn')}</div>
              <div class="gp-diamond">{['Y','X','B','A'].map(k => gameKey(k,'gp-face gp-'+k.toLowerCase()))}</div>
            </div>
          </div>
        </div>}
      </>}
      {last && <div class="demo-feedback" role="status">{last} · demo only</div>}
    </section>
    {menu && <div class="nav-backdrop" onClick={() => setMenu(false)}>
      <aside class="nav-drawer" aria-label="Demo navigation" onClick={e => e.stopPropagation()}>
        <div class="drawer-head"><div class="brand"><span class="mark">A</span> AirKeys</div><button class="key" onClick={() => setMenu(false)} aria-label="Close menu">×</button></div>
        <div class="drawer-list">
          {(['remote','pad'] as Mode[]).map(m => <button class={'drawer-item'+(mode===m?' active':'')} onClick={() => choose(m)}>{labels[m]}</button>)}
          <div class="drawer-sub"><span class="demo-menu-label">Modes</span>
            {(['gamepad','tv','presenter'] as Mode[]).map(m => <button class={'drawer-item'+(mode===m?' active':'')} onClick={() => choose(m)}>{labels[m]}</button>)}
          </div>
        </div>
      </aside>
    </div>}
    <span class="demo-sr">Demo pointer position {Math.round(cursor.x)}, {Math.round(cursor.y)}</span>
  </main>;
}

render(<App />, document.getElementById('app')!);
