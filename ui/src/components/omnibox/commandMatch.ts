// Commands from the address bar (OMN-011): which commands and Settings rows match what was typed, and whether they
// may show at all. Pure and synchronous (tests/commands.test.mjs; it must stay well under a frame per keystroke on a
// 200-command registry: the per-target lowercase text is prepared once in buildModel).
//
// The rules that keep normal typing safe:
//  - nothing for fewer than 2 characters, for anything that looks like an address ("github.com", "localhost:3000",
//    "/path", "a:b"), or without a strong match (every typed word at the start of a word of the command's name, or
//    a curated phrase of the intent lexicon: "make text bigger");
//  - at most 3 rows, shown below the top address / search suggestion, unless the text clearly names a command
//    ("close duplicate tabs", "copy clean link"), then on top; Enter on the field never runs one (only a selected row);
//  - a leading ">" asks for commands only: every command matches loosely, recent ones first, and Enter runs the top.
// Synonyms ("close dupes", "kill tab", "incognito") are word-level alternatives here; plain-language phrasings and
// Arabic come from the intent engine shared with the palette and Settings (src/lib/intent).
import { fuzzyScore } from '../../lib/fuzzy';
import { buildIndex, searchIntents, type Doc, type Index } from '../../lib/intent/engine';

export interface CommandKey {
  spec: string;
  text: string;
  aria: string;
}

export interface CommandInfo {
  id: string;
  title: string;
  category: string;
  keywords: string;
  keys: CommandKey[];
  palette: boolean;
}

/** `commands.list` (docs/bridge/commands.md). */
export interface CommandListing {
  platform: 'win' | 'mac';
  private: boolean;
  commands: CommandInfo[];
  recent: string[];
}

export interface Target {
  /** "cmd:<id>" or "setting:<row id>". */
  key: string;
  kind: 'command' | 'setting';
  /** Command id, or the Settings row / section id. */
  id: string;
  title: string;
  /** Category, or "Settings · <section>". */
  detail: string;
  category: string;
  /** The primary shortcut ("Ctrl+Shift+T"), "" if none, and its aria form. */
  keys: string;
  aria: string;
  /** Position in the recent commands (0 = most recent), -1 if not recent. */
  recent: number;
  /** Lowercase match texts. */
  name: string;
  all: string;
}

export interface Model {
  targets: Target[];
  docs: Doc[];
  /** The intent index, built on first use (or by prepare()); kept while the commands' names stay the same. */
  index: Index | null;
  /** What the index was built from. */
  sig: string;
}

export interface ActionMatch {
  rows: Target[];
  /** The text clearly names a command: the section goes first. */
  top: boolean;
  /** ">" mode: commands only, Enter runs the first row. */
  forced: boolean;
}

/** Commands the address bar never offers (they need a context it does not have, or are the bar itself). */
const HIDDEN = new Set(['location.focus', 'palette.open', 'window.exitFullscreen', 'tab.search']);
/** Not in private windows (they would do nothing there). */
const NOT_PRIVATE = new Set(['page.openInPrivate', 'site.clearData', 'window.newPrivate']);

/** Word-level alternatives: the typed word -> the word the commands use. */
const SYNONYMS: Record<string, string> = {
  dupes: 'duplicate',
  dupe: 'duplicate',
  dups: 'duplicate',
  dup: 'duplicate',
  duplicates: 'duplicate',
  doubles: 'duplicate',
  kill: 'close',
  shut: 'close',
  remove: 'close',
  incognito: 'private',
  inprivate: 'private',
  url: 'link',
  address: 'link',
  silence: 'mute',
  quiet: 'mute',
  unmute: 'mute',
  prefs: 'settings',
  preferences: 'settings',
  options: 'settings',
  config: 'settings',
  star: 'bookmark',
  favorite: 'bookmark',
  favourite: 'bookmark',
  fav: 'bookmark',
  save: 'bookmark',
  logins: 'passwords',
  password: 'passwords',
  cookie: 'cookies',
  hotkeys: 'shortcuts',
  keybindings: 'shortcuts',
  keys: 'shortcuts',
  devtools: 'developer',
  inspect: 'developer',
  refresh: 'reload',
  reopen: 'reopen',
  undo: 'undo',
  unpin: 'pin',
  dark: 'dark',
  read: 'reader',
  reading: 'reader',
  translation: 'translate',
  sleep: 'sleep',
  suspend: 'sleep',
  hibernate: 'sleep',
  wipe: 'clear',
  erase: 'clear',
  delete: 'clear',
  forget: 'clear',
};

/** Leading words that ask for a Settings row: "settings passwords", "prefs proxy". */
const SETTINGS_WORDS = new Set(['settings', 'setting', 'prefs', 'preferences', 'options']);

const MAX_ROWS = 3;
const MAX_FORCED = 8;
/** A typed word at a word start of the name scores 700 (fuzzy.ts), minus a small length penalty. */
const STRONG = 640;
/** A curated phrase of the intent lexicon scores above 1 (engine.ts). */
const STRONG_INTENT = 1;

export interface SectionInfo {
  id: string;
  title: string;
  description: string;
  entries?: { id: string; text: string }[];
}

const STR = String.raw`(?:'((?:[^'\\]|\\.)*)'|"((?:[^"\\]|\\.)*)")`;
const unquote = (m: RegExpExecArray, i: number): string => (m[i] ?? m[i + 1] ?? '').replace(/\\(.)/g, '$1');

/**
 * The id, title, description and search entries of every Settings section, read from the source text of
 * pages/settings/sections.ts. The sidebar loads that text (a lazy chunk) instead of the module itself, which would
 * bring every section component into the sidebar's build. tests/commands.test.mjs checks the result equals SECTIONS.
 */
export function parseSections(src: string): SectionInfo[] {
  const body = src.slice(src.indexOf('export const SECTIONS'));
  const out: SectionInfo[] = [];
  // One section per object at the array's first level: "  {" ... "  },".
  for (const block of body.split(/\n  \{\n/).slice(1)) {
    const field = (name: string) => new RegExp(`^ {4}${name}:\\s*${STR},?$`, 'm').exec(block);
    const id = field('id');
    const title = field('title');
    if (!id || !title) continue;
    const description = field('description');
    const entries: { id: string; text: string }[] = [];
    const re = new RegExp(`\\{\\s*id:\\s*${STR},\\s*text:\\s*${STR},?\\s*\\}`, 'g');
    for (let m = re.exec(block); m; m = re.exec(block)) entries.push({ id: unquote(m, 1), text: unquote(m, 3) });
    out.push({ id: unquote(id, 1), title: unquote(title, 1), description: description ? unquote(description, 1) : '', ...(entries.length ? { entries } : {}) });
  }
  return out;
}

/** True for text that looks like an address or a path, never a command. */
export function looksLikeAddress(text: string): boolean {
  const t = text.trim();
  if (/\s/.test(t)) return false;
  return /[./:\\@]/.test(t) || /^(https?|file|veyra|chrome|about|localhost)\b/i.test(t);
}

/** The model for |listing|; |prev|: the last one, whose intent index is kept if the commands did not change. */
export function buildModel(listing: CommandListing, settingDocs: Doc[], prev?: Model | null): Model {
  const targets: Target[] = [];
  for (const c of listing.commands) {
    if (!c.palette || HIDDEN.has(c.id) || (listing.private && NOT_PRIVATE.has(c.id))) continue;
    targets.push({
      key: `cmd:${c.id}`,
      kind: 'command',
      id: c.id,
      title: c.title,
      detail: c.category,
      category: c.category,
      keys: c.keys[0]?.text ?? '',
      aria: c.keys[0]?.aria ?? '',
      recent: listing.recent.indexOf(c.id),
      name: c.title.toLowerCase(),
      all: `${c.title} ${c.keywords} ${c.category}`.toLowerCase(),
    });
  }
  for (const d of settingDocs) {
    const id = d.target.slice('setting:'.length);
    targets.push({
      key: d.target,
      kind: 'setting',
      id,
      title: d.label,
      detail: d.detail === d.label ? 'Settings' : `Settings · ${d.detail}`,
      category: 'Settings',
      keys: '',
      aria: '',
      recent: -1,
      name: `${d.label} ${d.detail}`.toLowerCase(),
      all: `${d.label} ${d.detail} ${d.keywords}`.toLowerCase(),
    });
  }
  const sig = targets.map((t) => `${t.key}\n${t.all}`).join('\n');
  const index = prev && prev.sig === sig && prev.docs === settingDocs ? prev.index : null;
  return { targets, docs: settingDocs, index, sig };
}

/** The query's words with their synonyms applied ("close dupes" -> "close duplicate"); null if nothing changed. */
function withSynonyms(words: string[]): string | null {
  let changed = false;
  const out = words.map((w) => {
    const s = SYNONYMS[w];
    if (s && s !== w) changed = true;
    return s ?? w;
  });
  return changed ? out.join(' ') : null;
}

/** Builds the intent index ahead of the first keystroke (it takes a few ms; once per change of the registry). */
export const prepare = (model: Model): void => void intentIndex(model);

function intentIndex(model: Model): Index {
  model.index ??= buildIndex([
    ...model.docs,
    ...model.targets
      .filter((t) => t.kind === 'command')
      .map((t) => ({ target: t.key, label: t.title, detail: t.category, keywords: t.all, text: '' })),
  ]);
  return model.index;
}

/** The commands and Settings rows for |text|, best first (OMN-011 rules above). */
export function matchActions(model: Model, text: string): ActionMatch {
  const forced = text[0] === '>';
  const none = { rows: [], top: false, forced };
  const q = (forced ? text.slice(1) : text).trim().toLowerCase().replace(/\s+/g, ' ');
  if (!forced && (q.length < 2 || looksLikeAddress(q))) return none;
  if (q.length > 80) return none;
  if (forced && !q) {
    // ">" alone: recent commands, then the rest in registry order.
    const commands = model.targets.filter((t) => t.kind === 'command');
    const recent = commands.filter((t) => t.recent >= 0).sort((a, b) => a.recent - b.recent);
    return { rows: [...recent, ...commands.filter((t) => t.recent < 0)].slice(0, MAX_FORCED), top: true, forced };
  }
  const words = q.split(' ');
  // fuzzy.ts scores a query of several words (not typed as one phrase) 50 below its weakest word.
  const strong = words.length > 1 ? STRONG - 50 : STRONG;
  const alt = withSynonyms(words);
  // "settings passwords": the rest is looked up among the Settings rows.
  const settingsQuery = words.length > 1 && SETTINGS_WORDS.has(words[0]!) ? words.slice(1).join(' ') : '';

  const scored: { t: Target; s: number; name: number }[] = [];
  for (const t of model.targets) {
    if (forced && t.kind !== 'command') continue;
    const query = settingsQuery && t.kind === 'setting' ? settingsQuery : q;
    let name = fuzzyScore(query, t.name);
    if (alt && t.kind === 'command') name = Math.max(name, fuzzyScore(alt, t.name));
    let s = name;
    // Every typed word at a word start of a command's name ("clear cookies for this site"): the action itself.
    if (words.length > 1 && name >= strong && t.kind === 'command') s += 200;
    // Keywords and category count less (a word only there is not a strong match on its own).
    const loose = fuzzyScore(query, t.all);
    if (loose > 0) s = Math.max(s, loose * 0.8);
    if (s < 0) continue;
    if (settingsQuery && t.kind === 'setting') s += 50;
    // Typed in the address bar, an action is likelier wanted than a Settings row: commands go first on ties.
    if (t.kind === 'setting' && !settingsQuery) s -= 60;
    if (t.recent >= 0) s += 30 - t.recent;
    scored.push({ t, s, name });
  }
  // Plain-language phrasings ("make text bigger"), English and Arabic.
  const hits = searchIntents(intentIndex(model), settingsQuery || q, 4);
  for (const h of hits) {
    if (!forced && (h.score < STRONG_INTENT || words.length < 2)) continue;
    const t = model.targets.find((x) => x.key === h.target);
    if (!t || (forced && t.kind !== 'command')) continue;
    const s = 700 + Math.min(150, h.score * 50);
    const have = scored.find((x) => x.t === t);
    if (have) {
      have.s = Math.max(have.s, s);
      have.name = Math.max(have.name, strong);
    } else {
      scored.push({ t, s, name: strong });
    }
  }
  const pass = forced ? scored.filter((x) => x.s >= 100) : scored.filter((x) => x.name >= strong || x.s >= 720);
  if (!pass.length) return none;
  pass.sort((a, b) => b.s - a.s || a.t.title.length - b.t.title.length);
  const rows = pass.slice(0, forced ? MAX_FORCED : MAX_ROWS).map((x) => x.t);
  // Clearly a command: its whole name typed ("history"), or every word of a multi-word query at word starts of its
  // name ("close dupes"), or a curated phrase for it ("make text bigger").
  const best = pass[0]!;
  const top =
    forced ||
    (best.t.kind === 'command' && (best.name >= 1000 || (words.length >= 2 && best.name >= strong))) ||
    (settingsQuery !== '' && best.t.kind === 'setting');
  return { rows, top, forced };
}
