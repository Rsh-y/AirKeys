export const SENTINEL = ' ';
const MAX_BUFFER_POINTS = 72;
const KEEP_TAIL_POINTS = 18;

export type LiveDiff = {
  removed: number;
  added: string;
  nextBuffer: string;
  trimmed: boolean;
};

const segmenter = typeof Intl !== 'undefined' && 'Segmenter' in Intl
  ? new (Intl as unknown as { Segmenter: new (loc?: string, opts?: { granularity: string }) => { segment: (s: string) => Iterable<{ segment: string }> } }).Segmenter(undefined, { granularity: 'grapheme' })
  : null;

/** Split text into user-perceived characters (grapheme clusters) so multi-codepoint emojis count as 1 unit. */
export function splitGraphemes(text: string): string[] {
  if (!segmenter) return Array.from(text);
  const out: string[] = [];
  for (const part of segmenter.segment(text)) out.push(part.segment);
  return out;
}

/**
 * Compute grapheme-safe minimal backspace/insert delta so mobile keyboard
 * autocorrect, swipe, and emoji edits rewrite only the changed suffix.
 */
export function computeLiveDiff(prev: string, raw: string): LiveDiff {
  if (raw.length === 0) {
    return { removed: 1, added: '', nextBuffer: SENTINEL, trimmed: true };
  }

  const prevChars = splitGraphemes(prev);
  const rawChars = splitGraphemes(raw);
  let i = 0;
  const limit = Math.min(prevChars.length, rawChars.length);
  while (i < limit && prevChars[i] === rawChars[i]) i++;

  const removed = prevChars.length - i;
  const added = rawChars.slice(i).join('');

  if (rawChars.length > MAX_BUFFER_POINTS) {
    const keepStart = Math.max(0, rawChars.length - KEEP_TAIL_POINTS);
    const keep = SENTINEL + rawChars.slice(keepStart).join('');
    return { removed, added, nextBuffer: keep, trimmed: true };
  }

  return { removed, added, nextBuffer: raw, trimmed: false };
}

/** Extract readable tail text (without the leading sentinel space) for display. */
export function formatLivePreview(buffer: string): string {
  const withoutSentinel = buffer.startsWith(SENTINEL) ? buffer.slice(SENTINEL.length) : buffer;
  return withoutSentinel;
}
