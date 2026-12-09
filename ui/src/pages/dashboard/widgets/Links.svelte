<script lang="ts">
  // Quick links (WRK-005): your sites as tiles; a click opens a new tab next to the dashboard (Ctrl/Cmd or the middle
  // button: in the background). Each tile shows the site's icon, fetched once by the browser from the site
  // (<origin>/favicon.ico, through dashboard.fetch) and kept small (32 px) with the dashboard; until then, or when the
  // site has none, a letter on a tint (the sidebar's monograms).
  import { onMount } from 'svelte';
  import Head from './Head.svelte';
  import Setup from './Setup.svelte';
  import { fetchWeb, hostOf, openUrl } from '../live';
  import type { WidgetProps } from '../widgets';

  type Link = { id: string; url: string; title: string; icon: string };
  let { widget, update, openSettings }: WidgetProps = $props();
  const items = $derived((Array.isArray(widget.cfg.items) ? widget.cfg.items : []) as Link[]);
  const icons = $derived(widget.cfg.icons !== false);

  const bucket = (key: string) => {
    let h = 0;
    for (let i = 0; i < key.length; i++) h = (h * 31 + key.charCodeAt(i)) | 0;
    return Math.abs(h) % 6;
  };
  const letter = (l: Link) => (l.title || hostOf(l.url) || '?').trim().charAt(0).toUpperCase();

  /** A data: picture drawn into 32 x 32 px (PNG): small enough to keep with the dashboard. */
  function shrink(src: string): Promise<string> {
    return new Promise((resolve) => {
      const img = new Image();
      img.onload = () => {
        const c = document.createElement('canvas');
        c.width = c.height = 32;
        const ctx = c.getContext('2d');
        if (!ctx || !img.naturalWidth) return resolve('');
        ctx.imageSmoothingQuality = 'high';
        ctx.drawImage(img, 0, 0, 32, 32);
        resolve(c.toDataURL('image/png'));
      };
      img.onerror = () => resolve('');
      img.src = src;
    });
  }

  const tried = new Set<string>();
  async function fetchIcons() {
    if (!icons) return;
    for (const l of items) {
      if (l.icon || tried.has(l.url)) continue;
      tried.add(l.url);
      try {
        const f = await fetchWeb(`${new URL(l.url).origin}/favicon.ico`, 'image');
        const icon = await shrink(f.body);
        if (!icon) continue;
        const now = (Array.isArray(widget.cfg.items) ? widget.cfg.items : []) as Link[];
        update({ items: now.map((x) => (x.id === l.id ? { ...x, icon } : x)) }, false);
      } catch {
        /* No icon: the letter stays. */
      }
    }
  }
  onMount(() => void fetchIcons());
  $effect(() => {
    if (icons && items.some((l) => !l.icon && !tried.has(l.url))) void fetchIcons();
  });

  function open(l: Link, e: MouseEvent) {
    if (e.button > 1) return;
    e.preventDefault();
    openUrl(l.url, e);
  }
</script>

{#if !items.length}
  <Setup icon="links" text="Your favorite sites, one click away." action="Add links" onclick={openSettings} />
{:else}
  <Head title={widget.title || 'Links'} />
  <ul class="tiles">
    {#each items as l (l.id)}
      <li>
        <a href={l.url} title={l.url} onclick={(e) => open(l, e)} onauxclick={(e) => open(l, e)}>
          <span class="icon mono-{bucket(hostOf(l.url))}">
            {#if icons && l.icon}<img src={l.icon} alt="" width="20" height="20" />{:else}{letter(l)}{/if}
          </span>
          <span class="name" dir="auto">{l.title || hostOf(l.url)}</span>
        </a>
      </li>
    {/each}
  </ul>
{/if}

<style>
  .tiles {
    display: grid;
    flex: 1;
    grid-template-columns: repeat(auto-fill, minmax(84px, 1fr));
    grid-auto-rows: min-content;
    align-content: start;
    gap: 4px;
    min-height: 0;
    margin: 0;
    padding: 8px 10px 12px;
    overflow-y: auto;
    list-style: none;
  }
  a {
    display: grid;
    justify-items: center;
    gap: 6px;
    padding: 8px 4px 6px;
    border-radius: var(--radius-lg);
    color: inherit;
    text-decoration: none;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  a:hover {
    background: var(--surface-hover);
  }
  a:active {
    scale: 0.96;
  }
  .icon {
    display: grid;
    place-items: center;
    width: 40px;
    height: 40px;
    border-radius: 12px;
    background: var(--surface-raised);
    box-shadow: var(--rim), inset 0 0 0 var(--border-w) var(--border);
    font-size: var(--text-lg);
    font-weight: var(--weight-semibold);
  }
  .mono-0 { background: var(--mono-0-bg); color: var(--mono-0-fg); }
  .mono-1 { background: var(--mono-1-bg); color: var(--mono-1-fg); }
  .mono-2 { background: var(--mono-2-bg); color: var(--mono-2-fg); }
  .mono-3 { background: var(--mono-3-bg); color: var(--mono-3-fg); }
  .mono-4 { background: var(--mono-4-bg); color: var(--mono-4-fg); }
  .mono-5 { background: var(--mono-5-bg); color: var(--mono-5-fg); }
  .icon:has(img) {
    background: var(--surface-raised);
  }
  img {
    width: 20px;
    height: 20px;
    border-radius: 4px;
  }
  .name {
    max-width: 100%;
    overflow: hidden;
    font-size: var(--text-sm);
    white-space: nowrap;
    text-overflow: ellipsis;
  }
</style>
