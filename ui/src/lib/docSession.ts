// One open workspace document (docs/bridge/workspace.md) for a page that keeps its data as an immutable value: loads
// `?id=`, validates the data with the page's parser, saves edits through the debounced autosaver, follows edits made
// in other tabs of the same document and keeps the tab title in step with the document title.
//
// Conflicts (a save based on an old rev, 409): the edit made here wins: the page keeps what is on screen and saves it
// again on top of the current rev (two tabs editing within the same 400 ms is the only way to get there).
import { autosaver, docIdFromUrl, isMissing, isRestorable, workspace, type Doc, type Kind } from './workspace';

export interface DocSession<T> {
  readonly id: string;
  title: string;
  data: T;
  /** Saves a new value (debounced). */
  save(data: T): void;
  rename(title: string): void;
  flush(): Promise<void>;
}

/** Not opened: `restorable` when the document is in "recently deleted" (the page offers Restore). */
export type LoadResult<T> = { ok: true; session: DocSession<T> } | { ok: false; id: string; restorable?: boolean; error?: string };

export interface DocOptions<T> {
  kind: Kind;
  /** Never throws: bad or empty data becomes a valid value (a new document gets the page's starting content). */
  parse: (raw: Record<string, unknown>, title: string) => T;
  /** Whether the stored data was empty (a new document): its starting content is saved at once. */
  isNew?: (raw: Record<string, unknown>) => boolean;
  toJson: (data: T) => Record<string, unknown>;
  /** Another tab changed the document: show this. */
  onRemote: (data: T, title: string) => void;
  /** The document was deleted (in another tab or the sidebar); restoring it reloads the page. */
  onGone: () => void;
}

export const cleanTitle = (t: string, fallback: string) => t.replace(/\s+/g, ' ').trim().slice(0, 120) || fallback;

export async function openDoc<T>(opts: DocOptions<T>): Promise<LoadResult<T>> {
  const id = docIdFromUrl();
  if (!id) return { ok: false, id: '' };
  let doc: Doc;
  try {
    doc = await workspace.get(id);
  } catch (e) {
    if (isRestorable(e)) {
      reloadOnRestore(id);
      return { ok: false, id, restorable: true };
    }
    return isMissing(e) ? { ok: false, id } : { ok: false, id, error: e instanceof Error ? e.message : String(e) };
  }
  if (doc.kind !== opts.kind) return { ok: false, id, error: `This is a ${doc.kind} document.` };
  let data = opts.parse(doc.data, doc.title);
  let title = doc.title;
  document.title = title;
  const saver = autosaver(id, doc.rev, (current) => {
    // Ours wins: save what is shown on top of the current rev.
    saver.reset(current.rev);
    saver.schedule({ data: opts.toJson(data), title });
  });
  let busy = false;
  let again = false;
  const pull = async () => {
    if (busy) {
      again = true;
      return;
    }
    busy = true;
    try {
      do {
        again = false;
        if (saver.dirty) await saver.flush();
        const d = await workspace.get(id);
        if (d.rev <= saver.rev || saver.dirty) continue;
        saver.reset(d.rev);
        data = opts.parse(d.data, d.title);
        title = d.title;
        document.title = title;
        opts.onRemote(data, title);
      } while (again);
    } catch (err) {
      if (isMissing(err) && !gone) {
        gone = true;
        opts.onGone();
      }
    } finally {
      busy = false;
    }
  };
  let gone = false;
  workspace.subscribe((e) => {
    if (e.event !== 'workspace.changed' || e.data.id !== id) return;
    if (e.data.deleted === true) {
      if (!gone) opts.onGone();
      gone = true;
      return;
    }
    // Restored (in another tab or the sidebar) while this page shows the deleted state.
    if (gone) return reload();
    const rev = typeof e.data.rev === 'number' ? e.data.rev : 0;
    if (rev && rev <= saver.rev) return;
    void pull();
  });
  const session: DocSession<T> = {
    id,
    get title() {
      return title;
    },
    set title(t: string) {
      session.rename(t);
    },
    get data() {
      return data;
    },
    set data(d: T) {
      session.save(d);
    },
    save(d) {
      data = d;
      saver.schedule({ data: opts.toJson(d) });
    },
    rename(t) {
      const next = cleanTitle(t, title);
      if (next === title) return;
      title = next;
      document.title = title;
      saver.schedule({ title });
    },
    flush: () => saver.flush(),
  };
  if (opts.isNew?.(doc.data)) session.save(data);
  return { ok: true, session };
}

/**
 * Reloads the page through the browser (nav.reload on its own tab). location.reload() works as well since the
 * browser allows a page to load its own address again (it used to be refused, and the refusal ended the page's
 * event subscription); nav.reload stays the first choice.
 */
export const reload = (): void => void workspace.call('nav.reload').catch(() => location.reload());

/** Opens another document in this tab (through the browser, as reload). */
export const openHere = (kind: Kind, id: string): void =>
  void workspace.call('nav.go', { text: `veyra://${kind}/?id=${id}` }).catch(() => location.replace(`?id=${id}`));

/** A page opened on a deleted document reloads when it is restored elsewhere. */
function reloadOnRestore(id: string): void {
  workspace.subscribe((e) => {
    if (e.event === 'workspace.changed' && e.data.id === id && e.data.deleted === false) reload();
  });
}
