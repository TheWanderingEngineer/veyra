// Commands from the address bar (OMN-011), the lazy part: the command registry (commands.list, fetched again on
// every focus of the field: shortcuts and recent commands may have changed) and every Settings row
// (pages/settings/sections.ts), matched by ./commandMatch.ts; running a row. Local only: nothing typed here leaves
// the browser (the address bar sends no remote search suggestions for ">" text either). docs/bridge/commands.md.
import { call, ui } from '../../lib/store.svelte';
import { sectionDocs, type Doc } from '../../lib/intent/engine';
import { buildModel, matchActions, parseSections, prepare, type ActionMatch, type CommandInfo, type CommandListing, type Model, type Target } from './commandMatch';

export type { ActionMatch, Target };

let docs: Doc[] | null = null;
let model: Model | null = null;
let loading: Promise<void> | null = null;

const isObj = (v: unknown): v is Record<string, unknown> => typeof v === 'object' && v !== null && !Array.isArray(v);
const str = (v: unknown, max = 400): string => (typeof v === 'string' ? v.slice(0, max) : '');
const list = (v: unknown): unknown[] => (Array.isArray(v) ? v.slice(0, 1000) : []);

/** Validates a `commands.list` reply (untrusted input). */
export function parseListing(r: unknown): CommandListing {
  if (!isObj(r)) throw new Error('malformed commands.list reply');
  const commands: CommandInfo[] = [];
  for (const c of list(r.commands)) {
    if (!isObj(c) || !str(c.id) || !str(c.title)) continue;
    commands.push({
      id: str(c.id, 64),
      title: str(c.title, 200),
      category: str(c.category, 60),
      keywords: str(c.keywords, 400),
      keys: list(c.keys)
        .filter(isObj)
        .map((k) => ({ spec: str(k.spec, 40), text: str(k.text, 40), aria: str(k.aria, 60) }))
        .filter((k) => k.text),
      palette: c.palette !== false,
    });
  }
  return {
    platform: r.platform === 'mac' ? 'mac' : 'win',
    private: r.private === true,
    commands,
    recent: list(r.recent).map((x) => str(x, 64)).filter(Boolean),
  };
}

function mockListing(): CommandListing {
  const c = (id: string, title: string, category: string, keys = '', keywords = ''): CommandInfo => ({
    id,
    title,
    category,
    keywords,
    keys: keys ? [{ spec: keys, text: keys, aria: keys }] : [],
    palette: true,
  });
  return {
    platform: 'win',
    private: false,
    recent: ['tab.closeDuplicates'],
    commands: [
      c('tab.new', 'New tab', 'Tabs', 'Ctrl+T'),
      c('tab.close', 'Close tab', 'Tabs', 'Ctrl+W'),
      c('tab.closeDuplicates', 'Close duplicate tabs', 'Tabs'),
      c('tab.toggleMute', 'Mute or unmute tab', 'Tabs', '', 'sound audio silence'),
      c('tab.togglePin', 'Pin or unpin tab', 'Tabs'),
      c('tab.duplicate', 'Duplicate tab', 'Tabs', '', 'copy clone'),
      c('page.copyCleanLink', 'Copy clean link', 'Page'),
      c('page.copyLink', 'Copy page link', 'Page'),
      c('site.clearData', 'Clear cookies and data for this site', 'Page'),
      c('bookmarks.add', 'Bookmark this page', 'Bookmarks', 'Ctrl+D'),
      c('settings.themeDark', 'Theme: Dark', 'Appearance'),
    ],
  };
}

/** Loads (again) the registry; the first call also builds the index. Errors leave the last model. */
export function refresh(): Promise<void> {
  loading ??= (async () => {
    try {
      // The Settings rows from the source of sections.ts (see parseSections), once.
      docs ??= sectionDocs(parseSections((await import('../../pages/settings/sections.ts?raw')).default));
      const listing = ui.mock ? mockListing() : parseListing(await call('commands.list'));
      model = buildModel(listing, docs, model);
      // The intent index, between the focus and the first keystroke (not on it).
      const m = model;
      setTimeout(() => prepare(m), 0);
    } catch (err) {
      console.warn('[veyra] commands.list failed', err);
    } finally {
      loading = null;
    }
  })();
  return loading;
}

/** The rows for |text| from the last loaded registry (empty until it loaded). */
export function match(text: string): ActionMatch {
  return model ? matchActions(model, text) : { rows: [], top: false, forced: text[0] === '>' };
}

/** What a row says after it ran, if anything (the page shows no change of its own). */
const DONE: Record<string, string> = {
  'page.copyLink': 'Link copied',
  'page.copyCleanLink': 'Clean link copied',
  'site.clearData': 'Cookies and data of this site cleared',
};

/** Runs |t|: a command in this window (a recent command from now on), or opens its Settings row. */
export async function run(t: Target): Promise<void> {
  try {
    if (t.kind === 'setting') {
      await call('commands.openSettings', { section: t.id });
      return;
    }
    const r = await call('commands.run', { id: t.id, record: true });
    const done = DONE[t.id];
    if (done) {
      const ran = isObj(r) && r.ran === true;
      const { toast } = await import('../../lib/toast');
      if (ran) toast(done);
      else toast(t.id === 'site.clearData' ? 'This page has no site data to clear' : 'Nothing to copy on this page', { kind: 'error' });
    }
  } catch (err) {
    console.warn('[veyra] command failed', t.id, err);
    const { toast } = await import('../../lib/toast');
    toast(`Could not run “${t.title}”`, { kind: 'error' });
  }
}
