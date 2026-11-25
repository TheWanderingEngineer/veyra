<script lang="ts">
  // NTP-004 optional widget: recently closed tabs and windows (session feature). Off by default.
  // Each entry has an X (shown on hover and keyboard focus) that removes it from the list for good
  // (session.removeClosed: saved without it, so it does not come back after a restart; every window's list
  // follows through session.changed), with Undo in a toast (session.undoRemoveClosed). The entry leaves at once
  // (fades and slides aside; the ones below move up), and the keyboard focus goes to the entry that took its place.
  import './recently-closed.css';
  import { flip } from 'svelte/animate';
  import { cubicOut } from 'svelte/easing';
  import { tick } from 'svelte';
  import { call, hostOf, label, monogram, tint, type ClosedItem } from './api';
  import { toast } from '../../lib/toast';
  import Glyph from './Glyph.svelte';

  let { items, onReopen }: { items: ClosedItem[]; onReopen: (item: ClosedItem) => void } = $props();

  /** Removed here, not yet gone from |items| (the reload after session.changed follows). */
  let hidden = $state<number[]>([]);
  const shown = $derived(items.filter((i) => !hidden.includes(i.id)));
  let list: HTMLUListElement | undefined = $state();

  const reduced = matchMedia('(prefers-reduced-motion: reduce)');
  // Only transform and opacity move (ANI-003); reduced motion keeps a short fade (ANI-004).
  function leave(node: Element) {
    (node as HTMLElement).inert = true; // A leaving row takes no clicks and no focus.
    return reduced.matches
      ? { duration: 100, css: (t: number) => `opacity:${t}` }
      : { duration: 180, easing: cubicOut, css: (t: number) => `opacity:${t};transform:translateX(${((1 - t) * 24).toFixed(1)}px)` };
  }

  const rtf = new Intl.RelativeTimeFormat(undefined, { numeric: 'auto', style: 'short' });
  function ago(ms: number): string {
    const s = Math.round((ms - Date.now()) / 1000);
    if (s > -60) return rtf.format(Math.min(s, 0), 'second');
    if (s > -3600) return rtf.format(Math.round(s / 60), 'minute');
    if (s > -86400) return rtf.format(Math.round(s / 3600), 'hour');
    return rtf.format(Math.round(s / 86400), 'day');
  }

  const textOf = (item: ClosedItem) => (item.kind === 'window' ? `Window: ${label(item.title, item.url)}` : label(item.title, item.url));

  async function remove(item: ClosedItem, e: MouseEvent | KeyboardEvent) {
    const index = shown.indexOf(item);
    // A keyboard (or focused) removal keeps the focus in the list: on the entry that takes this one's place.
    const refocus = e.detail === 0 || list?.contains(document.activeElement);
    hidden = [...hidden, item.id];
    if (refocus) {
      await tick();
      const rows = [...(list?.querySelectorAll<HTMLElement>('li:not([inert]) .open') ?? [])];
      (rows[Math.min(index, rows.length - 1)] ?? document.getElementById('recent-title'))?.focus();
    }
    try {
      await call('session.removeClosed', { id: item.id });
    } catch {
      hidden = hidden.filter((id) => id !== item.id);
      toast('Could not remove the entry', { kind: 'error' });
      return;
    }
    toast(`Removed “${textOf(item)}” from Recently closed`, {
      key: 'recent-removed',
      action: {
        label: 'Undo',
        run: async () => {
          try {
            await call('session.undoRemoveClosed', { id: item.id });
            hidden = hidden.filter((id) => id !== item.id);
          } catch {
            toast('Could not bring the entry back', { kind: 'error' });
          }
        },
      },
    });
  }
</script>

<section class="recent nt-recent" aria-labelledby="recent-title">
  <h2 id="recent-title" tabindex="-1">Recently closed</h2>
  <ul bind:this={list}>
    {#each shown as item (item.id)}
      {@const text = textOf(item)}
      <li animate:flip={{ duration: reduced.matches ? 0 : 180, easing: cubicOut }} out:leave>
        <button class="open" type="button" onclick={() => onReopen(item)} title={item.url}>
          {#if item.kind === 'window'}
            <span class="chip win" aria-hidden="true"><Glyph name="window" size={12} /></span>
          {:else}
            <span class="chip mono-{tint(item.url)}" aria-hidden="true">{monogram(item.title, item.url)}</span>
          {/if}
          <span class="title">{text}</span>
          <span class="meta">
            {item.kind === 'window' ? `${item.tabs} tabs · ` : hostOf(item.url) ? `${hostOf(item.url)} · ` : ''}{ago(item.closedAt)}
          </span>
        </button>
        <button
          class="forget"
          type="button"
          aria-label="Remove {text} from Recently closed"
          title="Remove from list"
          onclick={(e) => remove(item, e)}
        >
          <Glyph name="close" size={14} />
        </button>
      </li>
    {/each}
  </ul>
</section>
