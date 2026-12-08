// One open workspace document (docs/bridge/workspace.md) for a page that keeps its data as an immutable value: loads
// `?id=`, validates the data with the page's parser, saves edits through the debounced autosaver, follows edits made
// in other tabs of the same document and keeps the tab title in step with the document title.
//
// Conflicts (a save based on an old rev, 409): the edit made here wins: the page keeps what is on screen and saves it
// again on top of the current rev (two tabs editing within the same 400 ms is the only way to get there).
import { autosaver, docIdFromUrl, isMissing, workspace, type Doc, type Kind } from './workspace';

export interface DocSession<T> {
  readonly id: string;
  title: string;
  data: T;
  /** Saves a new value (debounced). */
  save(data: T): void;
  rename(title: string): void;
  flush(): Promise<void>;
}

export type LoadResult<T> = { ok: true; session: DocSession<T> } | { ok: false; id: string; error?: string };

export interface DocOptions<T> {
  kind: Kind;
  /** Never throws: bad or empty data becomes a valid value (a new document gets the page's starting content). */
  parse: (raw: Record<string, unknown>, title: string) => T;
  /** Whether the stored data was empty (a new document): its starting content is saved at once. */
  isNew?: (raw: Record<string, unknown>) => boolean;
  toJson: (data: T) => Record<string, unknown>;
  /** Another tab changed the document: show this. */
  onRemote: (data: T, title: string) => void;
  /** The document was deleted (in another tab or the sidebar). */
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
      if (isMissing(err)) opts.onGone();
    } finally {
      busy = false;
    }
  };
  workspace.subscribe((e) => {
    if (e.event !== 'workspace.changed' || e.data.id !== id) return;
    const rev = typeof e.data.rev === 'number' ? e.data.rev : 0;
    // A delete or restore keeps the rev: look again whatever it says.
    if (rev && rev <= saver.rev) {
      void workspace.get(id).catch((err) => isMissing(err) && opts.onGone());
      return;
    }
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

/** "New board" from the deleted state: a fresh document in this tab. */
export async function replaceWithNew(kind: Kind): Promise<void> {
  const m = await workspace.create(kind);
  location.replace(`?id=${m.id}`);
}

/** "Restore" from the deleted state. */
export async function restoreAndReload(id: string): Promise<void> {
  await workspace.restore(id);
  location.reload();
}
