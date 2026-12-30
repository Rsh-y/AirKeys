const plainUs: Record<string, number> = {
  '-': 0x2d, '=': 0x2e, '[': 0x2f, ']': 0x30, '\\': 0x31, ';': 0x33,
  "'": 0x34, ',': 0x36, '.': 0x37, '/': 0x38, '`': 0x35,
};

const shiftedUs: Record<string, number> = {
  '!': 0x1e, '@': 0x1f, '#': 0x20, '$': 0x21, '%': 0x22, '^': 0x23,
  '&': 0x24, '*': 0x25, '(': 0x26, ')': 0x27, '_': 0x2d, '+': 0x2e,
  '{': 0x2f, '}': 0x30, '|': 0x31, ':': 0x33, '"': 0x34, '<': 0x36,
  '>': 0x37, '?': 0x38, '~': 0x35,
};

function keyInfo(label: string): { usage: number; shifted: boolean } | null {
  const upper = label.toUpperCase();
  const isLetter = /^[A-Z]$/u.test(upper);
  const shifted = Object.prototype.hasOwnProperty.call(shiftedUs, label);
  const special: Record<string, number> = {
    '⌫': 0x2a, '↵': 0x28, 'Space': 0x2c,
    'Esc': 0x29, 'Tab': 0x2b, 'Del': 0x4c,
    'Home': 0x4a, 'End': 0x4d, 'PgUp': 0x4b, 'PgDn': 0x4e,
    '→': 0x4f, '←': 0x50, '↓': 0x51, '↑': 0x52,
  };
  const usage = isLetter ? upper.charCodeAt(0) - 65 + 4 :
    plainUs[label] ?? shiftedUs[label] ?? special[label] ?? 0;
  return usage ? { usage, shifted } : null;
}

/** Build a boot-keyboard report for all currently held US-layout keys. */
export function makeKeyboardReport(labels: string[], modifiers = 0): Uint8Array {
  const report = new Uint8Array(8);
  report[0] = modifiers & 0xff;
  const keys: number[] = [];
  for (const label of labels) {
    const info = keyInfo(label);
    if (!info) continue;
    if (info.shifted) report[0] |= 0x02;
    if (!keys.includes(info.usage)) keys.push(info.usage);
  }
  if (keys.length > 6) report.set([1, 1, 1, 1, 1, 1], 2);
  else report.set(keys, 2);
  return report;
}

/** Single-key utility retained for isolated mapping checks. */
export function makeKeyReport(label: string, down: boolean, modifiers = 0): Uint8Array | null {
  if (!keyInfo(label)) return null;
  return makeKeyboardReport(down ? [label] : [], modifiers);
}
