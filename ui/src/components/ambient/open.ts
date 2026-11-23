// Opens and closes the ambient mini-player (AmbientPopover.svelte). Lazily loaded together with it by
// AmbientButton.svelte, so the startup bundle holds no popover code at all. The panel is mounted into the sidebar
// footer (its positioned ancestor) and opens upwards; the chevron's aria-expanded follows it.
import { mount, unmount } from 'svelte';
import AmbientPopover from './AmbientPopover.svelte';

let open: { inst: Record<string, unknown>; chevron: HTMLElement | null } | null = null;

function close(returnFocus: boolean): void {
  if (!open) return;
  const { inst, chevron } = open;
  open = null;
  void unmount(inst);
  chevron?.setAttribute('aria-expanded', 'false');
  if (returnFocus) chevron?.focus();
}

/** Toggles the panel for the footer that holds |from| (the ambient button or its chevron). */
export function toggle(from: HTMLElement): void {
  if (open) {
    close(false);
    return;
  }
  const footer = from.closest('footer');
  if (!footer) return;
  const chevron = footer.querySelector<HTMLElement>('.amb-x');
  const inst = mount(AmbientPopover, { target: footer, props: { onclose: close } });
  open = { inst, chevron };
  chevron?.setAttribute('aria-expanded', 'true');
}
