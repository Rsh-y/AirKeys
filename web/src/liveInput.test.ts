import { describe, expect, it } from 'vitest';
import { computeLiveDiff, formatLivePreview, SENTINEL } from './liveInput';

describe('live phone keyboard autocorrect diffing', () => {
  it('appends new characters without backspacing unchanged prefix', () => {
    const diff = computeLiveDiff(`${SENTINEL}hel`, `${SENTINEL}hello`);
    expect(diff).toEqual({ removed: 0, added: 'lo', nextBuffer: `${SENTINEL}hello`, trimmed: false });
  });

  it('replaces only the changed suffix when autocorrect rewrites a word', () => {
    const diff = computeLiveDiff(`${SENTINEL}teh`, `${SENTINEL}the `);
    expect(diff.removed).toBe(2);
    expect(diff.added).toBe('he ');
    expect(diff.nextBuffer).toBe(`${SENTINEL}the `);
  });

  it('replaces a whole autocorrected word accurately', () => {
    const diff = computeLiveDiff(`${SENTINEL}hello wrld`, `${SENTINEL}hello world`);
    expect(diff.removed).toBe(3);
    expect(diff.added).toBe('orld');
  });

  it('sends a single backspace and resets to sentinel when emptied', () => {
    const diff = computeLiveDiff(SENTINEL, '');
    expect(diff).toEqual({ removed: 1, added: '', nextBuffer: SENTINEL, trimmed: true });
  });

  it('diffs by grapheme clusters so multi-codepoint emojis count as 1 backspace', () => {
    const smile = String.fromCodePoint(0x1f642);
    const upsideDown = String.fromCodePoint(0x1f643);
    const diff = computeLiveDiff(`${SENTINEL}hi ${smile}`, `${SENTINEL}hi ${upsideDown}`);
    expect(diff.removed).toBe(1);
    expect(diff.added).toBe(upsideDown);

    const heartVs = String.fromCodePoint(0x2764, 0xfe0f);
    const thumbsTone = String.fromCodePoint(0x1f44d, 0x1f3fd);
    const multi = computeLiveDiff(`${SENTINEL}hi ${heartVs}`, `${SENTINEL}hi ${thumbsTone}`);
    expect(multi.removed).toBe(1);
    expect(multi.added).toBe(thumbsTone);
  });

  it('trims long buffers while keeping the trailing context and sentinel', () => {
    const long = SENTINEL + 'a'.repeat(80);
    const diff = computeLiveDiff(SENTINEL + 'a'.repeat(79), long);
    expect(diff.added).toBe('a');
    expect(diff.removed).toBe(0);
    expect(diff.trimmed).toBe(true);
    expect(diff.nextBuffer.startsWith(SENTINEL)).toBe(true);
    expect(diff.nextBuffer.length).toBeLessThan(30);
    expect(formatLivePreview(diff.nextBuffer).length).toBe(18);
  });
});
