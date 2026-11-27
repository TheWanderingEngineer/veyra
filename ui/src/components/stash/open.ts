// Opens and closes the Stash popover for the footer's Stash button (StashButton.svelte). A lazy chunk with the
// popover, its model and the "Deletes in" formatting, so the sidebar's startup bundle holds only the button
// (VAULT_SPEC §12.4). A drop on the button (or on the open popover) stashes what was dropped.
import { mount, unmount } from 'svelte';
import StashPopover from './StashPopover.svelte';
import type { Dropped } from './upload';

/** What the eager button read from a drop (DataTransfer empties after the event). */
export interface RawDrop {
  files: File[];
  url: string;
  text: string;
}

let inst: Record<string, unknown> | null = null;
let btn: HTMLElement | null = null;

function close(returnFocus: boolean): void {
  if (!inst) return;
  const i = inst;
  inst = null;
  void unmount(i, { outro: false });
  btn?.setAttribute('aria-expanded', 'false');
  if (returnFocus) btn?.focus();
}

const normalize = (d: RawDrop): Dropped => {
  const url = d.url.split(/\r?\n/).find((u) => /^https?:\/\//i.test(u)) ?? '';
  const text = d.text.trim();
  return { files: d.files, entries: null, url, text: text && text !== url ? text : '', internal: [] };
};

/** Opens the popover (closes it when open and nothing was dropped). */
export function toggle(button: HTMLElement, drop?: RawDrop): void {
  if (!button.isConnected) return;
  if (inst && !drop) return close(true);
  if (inst) close(false);
  btn = button;
  const target = button.closest('.footer') ?? document.body;
  inst = mount(StashPopover, { target, props: { button, drop: drop ? normalize(drop) : null, onclose: close } });
  button.setAttribute('aria-expanded', 'true');
}
