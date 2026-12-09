// veyra://canvas/?id=<doc> (WRK-003): an infinite whiteboard, one workspace document per tab
// (docs/bridge/workspace.md). Loads the document, saves with the shared autosaver, and merges changes another tab
// saved (by object id: this tab's edits win for the objects it touched). States for a missing or deleted document.
import '../../styles/page.css';
import '../../styles/kit.css';
import './canvas.css';
import { initPageTheme } from '../../lib/theme';
import { autosaver, docIdFromUrl, isMissing, isRestorable, workspace, type Doc } from '../../lib/workspace';
import { setKindFavicon } from '../../lib/workspaceFavicon';
import { Editor } from './editor';
import { lazy } from './load';
import { merge, parseData, toData, MAX_DATA_BYTES, type Obj } from './model';
import { mountUi } from './ui';

initPageTheme();
// The tab icon: the canvas line icon in the accent, drawn again when the theme or palette changes (<html> attributes).
setKindFavicon('canvas');
let iconFrame = 0;
new MutationObserver(() => (iconFrame ||= requestAnimationFrame(() => ((iconFrame = 0), setKindFavicon('canvas'))))).observe(document.documentElement, { attributes: true });
const app = document.getElementById('app')!;
const id = docIdFromUrl();

function el<K extends keyof HTMLElementTagNameMap>(tag: K, cls: string, text = ''): HTMLElementTagNameMap[K] {
  const e = document.createElement(tag);
  e.className = cls;
  if (text) e.textContent = text;
  return e;
}

let toastTimer: ReturnType<typeof setTimeout> | undefined;
function toast(text: string, error = false): void {
  let t = document.querySelector<HTMLElement>('.toast');
  if (!t) {
    t = el('div', 'ui toast');
    t.setAttribute('role', error ? 'alert' : 'status');
    document.body.append(t);
  }
  t.textContent = text;
  t.classList.toggle('error', error);
  t.hidden = false;
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => (t!.hidden = true), 5000);
}

/** The page instead of a canvas: no id, deleted, or not readable. */
function showState(kind: 'none' | 'deleted' | 'error'): void {
  document.title = kind === 'deleted' ? 'Deleted canvas' : 'Canvas';
  const card = el('div', 'state');
  card.append(
    el('h1', '', kind === 'deleted' ? 'This canvas was deleted' : kind === 'none' ? 'No canvas here' : 'This canvas could not be opened'),
    el('p', '', kind === 'deleted' ? 'You can bring it back for 30 days after it was deleted.' : kind === 'none' ? 'Start a new one to sketch, plan and brainstorm.' : 'Something went wrong while loading it.'),
  );
  const row = el('div', 'actions');
  const button = (label: string, primary: boolean, run: (b: HTMLButtonElement) => Promise<void>) => {
    const b = el('button', `button${primary ? ' primary' : ''}`, label);
    b.type = 'button';
    b.onclick = () => {
      b.disabled = true;
      run(b).catch(() => {
        b.disabled = false;
        toast(`Could not ${label.toLowerCase()}`, true);
      });
    };
    row.append(b);
  };
  if (kind === 'deleted') button('Restore', true, async () => (await workspace.restore(id), location.reload()));
  if (kind === 'error') button('Try again', true, async () => location.reload());
  button('New canvas', kind !== 'deleted' && kind !== 'error', async () => location.replace(`?id=${(await workspace.create('canvas')).id}`));
  card.append(row);
  app.replaceChildren(card);
  (row.querySelector('button') as HTMLButtonElement | null)?.focus();
}

async function boot(): Promise<void> {
  if (!id) return showState('none');
  let doc: Doc;
  try {
    doc = await workspace.get(id);
  } catch (e) {
    return showState(isRestorable(e) ? 'deleted' : isMissing(e) ? 'none' : 'error');
  }
  start(doc);
}

function start(doc: Doc): void {
  const parsed = parseData(doc.data);
  document.title = doc.title;
  const vp = el('main', 'vp');
  vp.tabIndex = 0;
  vp.setAttribute('role', 'application');
  vp.setAttribute('aria-roledescription', 'canvas');
  vp.setAttribute('aria-label', `${doc.title}. Tab moves between objects, Enter edits text, question mark lists the shortcuts.`);
  const world = el('div', 'world');
  const ov = document.createElementNS('http://www.w3.org/2000/svg', 'svg');
  ov.setAttribute('class', 'ov');
  const live = el('div', 'sr');
  live.setAttribute('aria-live', 'polite');
  const uiRoot = el('div', 'chrome');
  vp.append(world, ov);
  app.replaceChildren(vp, uiRoot, live);

  const ed = new Editor(vp, world, ov, live);
  ed.readOnly = parsed.future;
  ed.load(parsed.objects);
  let base: Obj[] = parsed.objects;
  let title = doc.title;

  const saver = autosaver(id, doc.rev, (current) => applyRemote(current));
  const save = () => {
    if (ed.readOnly) return;
    // Pictures make up nearly all of a big canvas: measure exactly only when it might be near the limit.
    const estimate = ed.objects.reduce((n, o) => n + (o.type === 'image' ? o.src.length : o.type === 'pen' ? o.pts.length * 8 : 400), 0);
    const data = toData(ed.objects);
    if (estimate > MAX_DATA_BYTES * 0.75 && JSON.stringify(data).length > MAX_DATA_BYTES - 4096) {
      toast('This canvas is too big to save (8 MB). Remove a picture or two.', true);
      return;
    }
    saver.schedule({ data: data as unknown as Record<string, unknown> });
    watchSaved();
  };
  // <main data-saved>: "0" while a change waits to be saved, "1" once stored (the e2e waits for it).
  let savedTimer: ReturnType<typeof setInterval> | undefined;
  const watchSaved = () => {
    vp.dataset.saved = '0';
    clearInterval(savedTimer);
    savedTimer = setInterval(() => {
      if (saver.dirty) return;
      clearInterval(savedTimer);
      vp.dataset.saved = '1';
    }, 150);
  };
  ed.onChange = save;
  ed.onError = (m) => toast(m, true);
  ed.onHelp = () => void import('./help').then((m) => m.showHelp());

  const ui = mountUi(uiRoot, ed, {
    title,
    setTitle(t) {
      title = t;
      document.title = t;
      if (ed.readOnly) return;
      saver.schedule({ title: t });
      watchSaved();
    },
    exportAs(format, selection) {
      const objs = selection ? ed.selected() : ed.objects;
      if (!objs.length) return toast('Nothing to export yet');
      void import('./export')
        .then((m) => m.exportImage(objs, ed.get, format, title))
        .catch(() => toast('Could not export the picture', true));
    },
  });
  ed.onUi = () => ui.refresh();

  if (parsed.future) {
    const b = el('div', 'ui banner', 'This canvas was made by a newer version of Veyra. You can look, but changes are off here.');
    uiRoot.append(b);
  }
  if (parsed.dropped) toast(`${parsed.dropped === 1 ? 'One damaged object' : `${parsed.dropped} damaged objects`} could not be read and will be left out.`);

  /** Another tab's version: merged with this tab's own edits since the last known version. */
  function applyRemote(remoteDoc: Doc): void {
    const remote = parseData(remoteDoc.data).objects;
    const byId = new Map(remote.map((o) => [o.id, o]));
    const merged = merge(base, ed.objects, remote).map((o) => {
      const r = byId.get(o.id);
      return r && r !== o && JSON.stringify(r) === JSON.stringify(o) ? r : o;
    });
    base = remote;
    saver.reset(remoteDoc.rev);
    ed.load(merged);
    if (remoteDoc.title !== title) {
      title = remoteDoc.title;
      document.title = title;
      ui.setTitle(title);
    }
    if (merged.length !== remote.length || merged.some((o, i) => o !== remote[i])) save();
  }
  workspace.subscribe((e) => {
    if (e.event !== 'workspace.changed' || e.data.id !== id) return;
    // Restored in another tab while this one shows "deleted": open it again.
    if (app.querySelector('.state')) return void (e.data.deleted ? undefined : location.reload());
    workspace.get(id).then(applyRemote, (err) => {
      if (isMissing(err)) showState(isRestorable(err) ? 'deleted' : 'none');
    });
  });

  // The view is this tab's own (not part of the document): kept per document in this profile's local storage.
  const VIEW_KEY = `veyra.canvas.view.${id}`;
  const saved = ((): { tx: number; ty: number; z: number } | null => {
    try {
      const v = JSON.parse(localStorage.getItem(VIEW_KEY) ?? 'null') as { tx: number; ty: number; z: number } | null;
      return v && [v.tx, v.ty, v.z].every((n) => typeof n === 'number' && Number.isFinite(n)) ? v : null;
    } catch {
      return null;
    }
  })();
  if (saved) ed.setView(saved);
  else ed.fit(false, false);
  let viewTimer: ReturnType<typeof setTimeout> | undefined;
  const onView = ed.onViewChange;
  ed.onViewChange = () => {
    onView();
    clearTimeout(viewTimer);
    viewTimer = setTimeout(() => {
      try {
        localStorage.setItem(VIEW_KEY, JSON.stringify(ed.view));
      } catch {
        /* storage full or off */
      }
    }, 400);
  };
  ui.refresh();
  vp.focus({ preventScroll: true });
  // The editing chunk: fetched once the first frame is up, so the first edit never waits for it.
  requestIdleCallback(() => void lazy(), { timeout: 1500 });

}

void boot();
