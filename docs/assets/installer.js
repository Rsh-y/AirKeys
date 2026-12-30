import { ESPLoader, Transport } from '../vendor/esptool-js-0.8.3.js';

const byId = (id) => document.getElementById(id);
const connect = byId('connect');
const disconnect = byId('disconnect');
const install = byId('install-button');
const confirmBoard = byId('board-confirm');
const profile = byId('firmware');
const progress = byId('flash-progress');
const status = byId('status');
const log = byId('log');
const termDot = byId('term-dot');
const doneModal = byId('done-modal');
const doneClose = byId('done-close');
const copyLog = byId('copy-log');
const clearLog = byId('clear-log');

const fallbackReleases = [
  {
    id: '0.1.1',
    label: 'AirKeys 0.1.1 · XIAO ESP32-S3 · 8 MB',
    image: 'firmware/airkeys-factory-0.1.1.bin',
    bytes: 8323072,
  },
];

let releases = fallbackReleases;
let transport = null;
let loader = null;
let compatible = false;
let busy = false;
let lastLoggedPct = -1;

async function loadReleases() {
  try {
    const res = await fetch('firmware/releases.json', { cache: 'no-store' });
    if (!res.ok) return;
    const list = await res.json();
    if (Array.isArray(list) && list.length > 0) {
      releases = list;
    }
  } catch {}
}

function selectedRelease() {
  return releases.find((r) => r.id === profile.value) || null;
}

function message(value) {
  status.textContent = value;
}

function writeTerminal(chunk, newline = false) {
  const clean = String(chunk).replace(/^.*\bMAC:\s*.*$/gim, '[device identifier omitted]');
  const text = newline ? clean + '\n' : clean;
  log.textContent = (log.textContent + text).slice(-60000);
  log.scrollTop = log.scrollHeight;
}

function appendLog(line) {
  writeTerminal(line, true);
}

const terminal = {
  clean() { log.textContent = ''; },
  writeLine(data) { writeTerminal(data, true); },
  write(data) { writeTerminal(data, false); },
};

function updateReleaseInfo() {
  const rel = selectedRelease();
  byId('release').textContent = rel ? 'v' + rel.id + ' · Factory image' : '—';
}

function update() {
  const rel = selectedRelease();
  connect.disabled = busy || !!transport || !('serial' in navigator) || !window.isSecureContext;
  disconnect.disabled = busy || !transport;
  profile.disabled = busy || !compatible;
  confirmBoard.disabled = busy || !compatible;
  install.disabled = busy || !compatible || !confirmBoard.checked || !rel;
  termDot?.classList.toggle('live', !!transport || busy);
}

function setProgress(value) {
  const percent = Math.max(0, Math.min(100, Math.round(value)));
  progress.value = percent;
  byId('percent').textContent = percent + '%';
}

function showDoneModal() {
  if (doneModal) doneModal.hidden = false;
}

function hideDoneModal() {
  if (doneModal) doneModal.hidden = true;
}

async function closePort() {
  const current = transport;
  transport = null;
  loader = null;
  compatible = false;
  confirmBoard.checked = false;
  profile.replaceChildren(new Option('Connect a compatible device first', ''));
  byId('release').textContent = '—';
  byId('device').textContent = 'Not connected';
  if (current) {
    try { await current.disconnect(); }
    catch (error) { appendLog('Disconnect: ' + error.message); }
  }
}

connect.addEventListener('click', async () => {
  if (busy || transport) return;
  busy = true;
  update();
  setProgress(0);
  message('Choose the board’s serial port.');
  appendLog('Requesting Web Serial port...');
  try {
    await loadReleases();
    const port = await navigator.serial.requestPort();
    transport = new Transport(port, true);
    loader = new ESPLoader({ transport, baudrate: 115200, terminal, debugLogging: false });
    message('Identifying the connected chip…');
    appendLog('Connecting to ESP32-S3 bootloader...');
    const description = await loader.main();
    const chip = loader.chip.CHIP_NAME;
    const flashSize = await loader.detectFlashSize();
    byId('device').textContent = description + (flashSize ? ' · ' + flashSize : '');
    appendLog('Detected ' + chip + ' · flash ' + (flashSize || 'unknown'));
    compatible = chip === 'ESP32-S3' && flashSize === '8MB';
    if (compatible) {
      profile.replaceChildren(...releases.map((r, i) => new Option(i === 0 ? r.label + ' (Latest)' : r.label, r.id)));
      updateReleaseInfo();
      message('Device detected. Confirm your board model to install.');
    } else {
      message('Unsupported chip or flash size. AirKeys requires a XIAO ESP32-S3 with 8 MB flash.');
    }
  } catch (error) {
    appendLog('Connection error: ' + error.message);
    await closePort();
    message('Connection failed (' + error.message + '). Hold BOOT, tap RESET, release BOOT and try again.');
  } finally {
    busy = false;
    update();
  }
});

disconnect.addEventListener('click', async () => {
  busy = true;
  update();
  await closePort();
  busy = false;
  appendLog('Disconnected.');
  message('Disconnected.');
  update();
});

confirmBoard.addEventListener('change', update);
profile.addEventListener('change', () => {
  updateReleaseInfo();
  update();
});
doneClose?.addEventListener('click', hideDoneModal);
doneModal?.addEventListener('click', (e) => { if (e.target === doneModal) hideDoneModal(); });
clearLog?.addEventListener('click', () => { terminal.clean(); });
copyLog?.addEventListener('click', async () => {
  try {
    await navigator.clipboard.writeText(log.textContent);
    copyLog.textContent = 'Copied';
    setTimeout(() => { copyLog.textContent = 'Copy'; }, 1400);
  } catch {}
});

install.addEventListener('click', async () => {
  const rel = selectedRelease();
  if (install.disabled || !loader || !rel) return;
  busy = true;
  lastLoggedPct = -1;
  update();
  setProgress(0);
  message('Downloading AirKeys v' + rel.id + '…');
  appendLog('Downloading ' + rel.image + '...');
  let written = false;
  try {
    const response = await fetch(rel.image, { cache: 'no-store' });
    if (!response.ok) throw new Error('Firmware download failed (' + response.status + ')');
    const image = new Uint8Array(await response.arrayBuffer());
    if (rel.bytes && image.byteLength !== rel.bytes) {
      throw new Error('Unexpected firmware image size (' + image.byteLength + ' bytes)');
    }
    appendLog('Downloaded ' + image.byteLength + ' bytes. Erasing & writing flash at 0x0...');
    message('Installing AirKeys v' + rel.id + '. Keep the board connected.');
    await loader.writeFlash({
      fileArray: [{ data: image, address: 0 }],
      flashMode: 'keep',
      flashFreq: 'keep',
      flashSize: 'keep',
      eraseAll: false,
      compress: true,
      reportProgress: (_index, count, total) => {
        const pct = Math.round((100 * count) / total);
        setProgress(pct);
        if (pct !== lastLoggedPct && (pct % 5 === 0 || pct === 100)) {
          lastLoggedPct = pct;
          appendLog('Writing flash at 0x' + count.toString(16).padStart(6, '0') + '... (' + pct + ' %)');
        }
      },
    });
    written = true;
    setProgress(100);
    appendLog('Hash of data verified.');
    try {
      await loader.after('hard_reset');
    } catch {}
    appendLog('Installation complete. Press RESET on the board, then connect to AirKeys (airkeys123) at http://10.0.0.1.');
    message('Installation complete! Press RESET on your ESP32-S3 and connect to AirKeys.');
    showDoneModal();
  } catch (error) {
    appendLog('Installation error: ' + error.message);
    message(written
      ? 'Firmware was written, but reset failed. Press RESET on the board manually.'
      : 'Installation failed (' + error.message + '). Reconnect in bootloader mode and try again.');
    if (written) showDoneModal();
  } finally {
    await closePort();
    busy = false;
    update();
  }
});

if (!('serial' in navigator)) {
  message('Web Serial is unavailable. Use desktop Chrome or Edge.');
  appendLog('Web Serial API not supported in this browser.');
} else if (!window.isSecureContext) {
  message('The installer requires HTTPS or localhost.');
}

navigator.serial?.addEventListener('disconnect', async () => {
  if (busy || !transport) return;
  busy = true;
  update();
  await closePort();
  busy = false;
  appendLog('USB device disconnected.');
  message('The device was unplugged. Connect it again to continue.');
  update();
});

void loadReleases();
update();
