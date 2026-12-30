import { describe, expect, it } from 'vitest';
import { validateMacroScript } from './macros';

describe('macro validation', () => {
  it('accepts bounded scripts and nested repeats', () => {
    expect(validateMacroScript('TEXT Hello!\nWAIT 250\nREPEAT 2\nACTION slide.next\nREPEAT 3\nKEY 0x28 0x02\nEND\nEND')).toBeUndefined();
  });
  it('rejects malformed commands, unbalanced repeats, unknown actions, and excess runtime', () => {
    expect(validateMacroScript('ACTION shell.launch')).toContain('Unknown action');
    expect(validateMacroScript('REPEAT 2\nWAIT 1')).toContain('missing END');
    expect(validateMacroScript('REPEAT 2\nWAIT 10000\nWAIT 10000\nWAIT 10000\nWAIT 10000\nWAIT 10000\nWAIT 10000\nWAIT 10000\nEND')).toContain('runtime');
    expect(validateMacroScript('KEY 0x03')).toContain('KEY usage');
  });
});
