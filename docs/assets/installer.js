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
const release = {
  id: '0.1.1',
  label: 'AirKeys 0.1.1 · XIAO ESP32-S3 · 8 MB',
  image: 'firmware/airkeys-factory-0.1.1.bin',
  bytes: 8323072,
};

let transport = null;
let loader = null;
let compatible = false;
let busy = false;

function message(value) {
  status.textContent = value;
}

function appendLog(value) {
  // Keep device identifiers out of the visible log.
  const line = String(value).replace(/^.*\bMAC:\s*.*$/gim, '[device identifier omitted]');
  log.textContent = (log.textContent + '\n' + line).slice(-40000);
  log.scrollTop = log.scrollHeight;
}

const terminal = {
  clean() { log.textContent = ''; },
  writeLine: appendLog,
  write: appendLog,
};

function update() {
  connect.disabled = busy || !!transport || !('serial' in navigator) || !window.isSecureContext;
  disconnect.disabled = busy || !transport;
  profile.disabled = busy || !compatible;
  confirmBoard.disabled = busy || !compatible;
  install.disabled = busy || !compatible || !confirmBoard.checked || profile.value !== release.id;
}

function setProgress(value) {
  const percent = Math.max(0, Math.min(100, Math.round(value)));
  progress.value = percent;
  byId('percent').textContent = percent + '%';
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
  try {
    const port = await navigator.serial.requestPort();
    transport = new Transport(port, true);
    loader = new ESPLoader({ transport, baudrate: 115200, terminal, debugLogging: false });
    message('Identifying the connected chip…');
    const description = await loader.main();
    const chip = loader.chip.CHIP_NAME;
    const flashSize = await loader.detectFlashSize();
    byId('device').textContent = description + (flashSize ? ' · ' + flashSize : '');
    appendLog('Detected ' + chip + ' · flash ' + (flashSize || 'unknown'));
    compatible = chip === 'ESP32-S3' && flashSize === '8MB';
    if (compatible) {
      profile.replaceChildren(new Option(release.label, release.id));
      byId('release').textContent = 'v' + release.id + ' · Factory image';
      message('Device detected. Confirm your board model to install.');
    } else {
      message('Unsupported chip or flash size. AirKeys requires a XIAO ESP32-S3 with 8 MB flash.');
    }
  } catch (error) {
    appendLog('Connection: ' + error.message);
    await closePort();
    message('Connection failed or was cancelled. Check the USB cable and try again.');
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
  message('Disconnected.');
  update();
});

confirmBoard.addEventListener('change', update);
profile.addEventListener('change', update);

install.addEventListener('click', async () => {
  if (install.disabled || !loader) return;
  busy = true;
  update();
  setProgress(0);
  message('Downloading the factory image…');
  let written = false;
  try {
    const response = await fetch(release.image, { cache: 'no-store' });
    if (!response.ok) throw new Error('Firmware download failed (' + response.status + ')');
    const image = new Uint8Array(await response.arrayBuffer());
    if (image.byteLength !== release.bytes) throw new Error('Unexpected firmware image size (' + image.byteLength + ')');
    message('Installing firmware. Keep the board connected.');
    appendLog('Installing AirKeys ' + release.id + ' factory image at offset 0x0.');
    await loader.writeFlash({
      fileArray: [{ data: image, address: 0 }],
      flashMode: 'keep',
      flashFreq: 'keep',
      flashSize: 'keep',
      eraseAll: false,
      compress: true,
      reportProgress: (_index, count, total) => setProgress(100 * count / total),
    });
    written = true;
    setProgress(100);
    await loader.after('hard_reset');
    appendLog('Installation complete.');
    message('Installation complete. Connect to the AirKeys Wi-Fi network to open the control page.');
  } catch (error) {
    appendLog('Installation: ' + error.message);
    const logDetails = log.closest('details');
    if (logDetails) logDetails.open = true;
    message(written
      ? 'Firmware was written, but reset failed. Reset the board manually.'
      : 'Installation failed (' + error.message + '). Reconnect the board and try again.');
  } finally {
    await closePort();
    busy = false;
    update();
  }
});

if (!('serial' in navigator)) {
  message('Web Serial is unavailable. Use desktop Chrome or Edge.');
} else if (!window.isSecureContext) {
  message('The installer requires HTTPS or localhost.');
}

navigator.serial?.addEventListener('disconnect', async () => {
  if (busy || !transport) return;
  busy = true;
  update();
  await closePort();
  busy = false;
  message('The device was unplugged. Connect it again to continue.');
  update();
});

update();
