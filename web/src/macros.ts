const actionNames = new Set([
  'slide.next','slide.previous','slide.start','slide.start_current','slide.exit','slide.blank',
  'tv.right','tv.left','tv.back','tv.up','tv.down','tv.ok','tv.home','tv.menu','tv.power','tv.guide',
  'volume.up','volume.down','volume.mute','media.play_pause','media.next','media.previous','media.stop',
  'app.switch','window.close','desktop.show','edit.copy','edit.paste','edit.cut','edit.undo','edit.select_all','type.enter','type.space',
]);
const number = '(?:-?(?:0|[1-9][0-9]*)|-?0x[0-9a-f]+)';
type Scope = { count: number; cost: number };

export function validateMacroScript(script: string): string | undefined {
  const bytes = new TextEncoder().encode(script);
  if (!bytes.length || bytes.length > 235) return 'Script must be between 1 and 235 UTF-8 bytes.';
  if ([...bytes].some(byte => byte === 0 || byte < 9 || (byte > 13 && byte < 32))) return 'Script contains an unsupported control character.';
  const scopes: Scope[] = [];
  let operations = 0, total = 0;
  const addCost = (cost: number) => {
    if (scopes.length) scopes[scopes.length - 1].cost += cost;
    else total += cost;
  };
  for (const raw of script.split('\n')) {
    const line = raw.endsWith('\r') ? raw.slice(0, -1) : raw;
    const candidate = line.replace(/^[ \t]+/u, '');
    if (!candidate.trim()) continue;
    const value = candidate.startsWith('TEXT ') || candidate.startsWith('TEXT\t') ? candidate : candidate.trimEnd();
    operations++;
    if (operations > 64) return 'A script can contain at most 64 commands.';
    let match: RegExpMatchArray | null;
    if ((match = value.match(/^TEXT[ \t]+([\x20-\x7e]+)$/))) {
      const text = match[1].replace(/^[ \t]+/u, '');
      if (!text || text.length > 48) return 'TEXT must contain 1 to 48 printable ASCII characters.';
      addCost(text.length * 60);
    }
    else if ((match = value.match(new RegExp(`^KEY (${number})(?: (${number}))?$`, 'i')))) {
      const usage = parseInt(match[1], 0), modifiers = match[2] ? parseInt(match[2], 0) : 0;
      if (usage < 0x04 || usage > 0x65 || modifiers < 0 || modifiers > 0xff) return 'KEY usage must be 0x04–0x65 and modifiers 0–0xFF.';
      addCost(60);
    } else if ((match = value.match(/^WAIT ([0-9]+)$/))) {
      const delay = Number(match[1]); if (delay < 1 || delay > 10000) return 'WAIT must be between 1 and 10000 ms.'; addCost(delay);
    } else if ((match = value.match(/^ACTION ([a-z._]+)$/))) {
      if (!actionNames.has(match[1])) return `Unknown action: ${match[1]}.`;
      addCost(100);
    } else if ((match = value.match(new RegExp(`^MOUSE (${number}) (${number}) (${number}) (${number}) (${number})$`, 'i')))) {
      const [x,y,wheel,pan,buttons] = match.slice(1).map(part => parseInt(part, 0));
      if (x < -32768 || x > 32767 || y < -32768 || y > 32767 || wheel < -127 || wheel > 127 || pan < -127 || pan > 127 || buttons < 0 || buttons > 31) return 'MOUSE values are outside their supported ranges.';
      addCost(60);
    } else if ((match = value.match(/^REPEAT ([0-9]+)$/))) {
      const count=Number(match[1]); if (scopes.length >= 2) return 'REPEAT nesting is limited to two levels.'; if (count < 1 || count > 20) return 'REPEAT must be between 1 and 20.'; scopes.push({count,cost:0});
    } else if (value === 'END') {
      const scope=scopes.pop(); if (!scope) return 'END has no matching REPEAT.'; addCost(scope.cost * scope.count);
    } else return `Invalid command: ${value.split(' ',1)[0]}.`;
    if (total > 120000 || scopes.some(scope => scope.cost > 120000)) return 'Estimated runtime exceeds two minutes.';
  }
  if (scopes.length) return 'A REPEAT is missing END.';
  if (!operations) return 'Add at least one command.';
  if (total > 120000) return 'Estimated runtime exceeds two minutes.';
  return undefined;
}
