<script lang="ts">
  // NTP-004 optional widget: recently closed tabs and windows (session feature). Off by default.
  import './recently-closed.css';
  import { hostOf, label, monogram, tint, type ClosedItem } from './api';
  import Glyph from './Glyph.svelte';

  let { items, onReopen }: { items: ClosedItem[]; onReopen: (item: ClosedItem) => void } = $props();

  const rtf = new Intl.RelativeTimeFormat(undefined, { numeric: 'auto', style: 'short' });
  function ago(ms: number): string {
    const s = Math.round((ms - Date.now()) / 1000);
    if (s > -60) return rtf.format(Math.min(s, 0), 'second');
    if (s > -3600) return rtf.format(Math.round(s / 60), 'minute');
    if (s > -86400) return rtf.format(Math.round(s / 3600), 'hour');
    return rtf.format(Math.round(s / 86400), 'day');
  }
</script>

<section class="recent nt-recent" aria-labelledby="recent-title">
  <h2 id="recent-title">Recently closed</h2>
  <ul>
    {#each items as item (item.id)}
      {@const text = item.kind === 'window' ? `Window: ${label(item.title, item.url)}` : label(item.title, item.url)}
      <li>
        <button type="button" onclick={() => onReopen(item)} title={item.url}>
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
      </li>
    {/each}
  </ul>
</section>

