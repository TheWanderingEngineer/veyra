// Drag and drop basics of veyra://vault/ that must run inside the drop event (the DataTransfer empties when it
// ends) and so cannot wait for the lazy upload helpers (components/stash/upload.ts).
import type { Dropped } from '../../components/stash/upload';
import { VAULT_MIME } from './core';

export { VAULT_MIME };

/** Files, links or text from outside the page (not an internal move). */
export const isExternal = (dt: DataTransfer | null): boolean =>
  !!dt && !dt.types.includes(VAULT_MIME) && (dt.types.includes('Files') || dt.types.includes('text/uri-list') || dt.types.includes('text/plain'));

/** What a drop carried, read synchronously in its drop event. */
export function snapshot(dt: DataTransfer): Dropped {
  const files = [...dt.files];
  let entries: (FileSystemEntry | null)[] | null = null;
  if (files.length) {
    const list = [...dt.items].filter((i) => i.kind === 'file').map((i) => i.webkitGetAsEntry?.() ?? null);
    if (list.some((e) => e?.isDirectory)) entries = list;
  }
  const url = (dt.getData('text/uri-list') || '').split(/\r?\n/).find((u) => /^https?:\/\//i.test(u)) ?? '';
  const text = (dt.getData('text/plain') || '').trim();
  return { files, entries, url, text: text && text !== url ? text : '', internal: (dt.getData(VAULT_MIME) || '').split(',').filter(Boolean) };
}
