<script lang="ts">
  // Left navigation of veyra://vault/ (VAULT_SPEC §12.1): the Vault mark, Home, All files, Stash (count),
  // Collections, Recent, Trash; at the bottom the storage meter ("24 GB of 586 GB", usable space: decision D-1), the
  // connection line and Settings. "All files" takes dragged items (move to the root), Trash takes them too
  // (move to Trash). Icons only below 900 px; a top bar below 600 px (the page's grid places it).
  import FIcon from './FIcon.svelte';
  import type { FrameIconName } from './frameIcons';
  import { api } from './api';
  import { connectionLine, storageLine, type View } from './core';
  import { go, vault } from './store.svelte';

  const NAV: { view: View; label: string; icon: FrameIconName }[] = [
    { view: 'home', label: 'Home', icon: 'home' },
    { view: 'files', label: 'All files', icon: 'folder' },
    { view: 'stash', label: 'Stash', icon: 'stash' },
    { view: 'collections', label: 'Collections', icon: 'collections' },
    { view: 'recent', label: 'Recent', icon: 'recent' },
    { view: 'trash', label: 'Trash', icon: 'trash' },
  ];

  const line = $derived(vault.status ? connectionLine(vault.status) : null);
  const meter = $derived(storageLine(vault.status?.usage ?? null));
  let over = $state('');

  const count = (v: View) => (v === 'stash' ? (vault.status?.stashCount ?? 0) : v === 'trash' ? (vault.status?.trashCount ?? 0) : 0);
  // Drops on All files / Trash: ./frame.ts (lazy, loaded with the views).
  let fx = $state.raw<typeof import("./frame") | null>(null);
  void import('./frame').then((m) => (fx = m));
</script>

<nav class="nav" aria-label="Vault">
  <a class="brand" href="#/" aria-label="Vault home">
    <svg class="mark" viewBox="0 -5 177 150" width="22" height="19" aria-hidden="true">
      <path class="fb" d="M125.5-5h50.6l-58.4 139.4-25.2-60.4z" />
      <path class="ff" d="M0-5h50.5l62.8 150H62.8z" />
    </svg>
    <span class="word">Vault</span>
  </a>

  <ul>
    {#each NAV as n (n.view)}
      {@const current = vault.route.view === n.view && !(n.view === 'files' && vault.searching)}
      {@const c = count(n.view)}
      <li>
        <a
          href={n.view === 'home' ? '#/' : `#/${n.view}`}
          class="item"
          class:current
          class:over={over === n.view}
          aria-current={current ? 'page' : undefined}
          title={n.label}
          ondragover={(e) => fx?.navOver(e, n.view) && (over = n.view)}
          ondragleave={() => (over = '')}
          ondrop={(e) => ((over = ''), fx?.navDrop(e, n.view))}
          onclick={(e) => {
            if (vault.query || vault.tagFilters.length) {
              vault.query = '';
              vault.tagFilters = [];
            }
            if (current) {
              e.preventDefault();
              go({ view: n.view, folderId: '' });
            }
          }}
        >
          <FIcon name={n.icon} size={18} />
          <span class="label">{n.label}</span>
          {#if c}<span class="count" aria-label="{c} items">{c > 999 ? '999+' : c}</span>{/if}
        </a>
      </li>
    {/each}
  </ul>

  <div class="foot">
    {#if vault.status?.usage}
      <div class="meter" title={meter.hint}>
        <div class="bar" class:warn={meter.warn} role="meter" aria-label="Server storage used" aria-valuemin="0" aria-valuemax="100" aria-valuenow={Math.round(meter.ratio * 100)} aria-valuetext={meter.text}>
          <span style:width="{Math.max(2, meter.ratio * 100)}%"></span>
        </div>
        <span class="mtext">{meter.text}</span>
      </div>
    {/if}
    {#if line}
      <p class="conn {line.tone}" role="status" title={vault.status?.serverHost ? `Server: ${vault.status.serverHost}` : undefined}>
        <span class="dot" aria-hidden="true"></span><span class="ctext">{line.text}</span>
      </p>
    {/if}
    <button class="item settings" type="button" title="Vault settings" onclick={() => api.openSettings().catch(() => {})}>
      <FIcon name="settings" size={18} />
      <span class="label">Settings</span>
    </button>
  </div>
</nav>

<style>
  .nav {
    display: flex;
    flex-direction: column;
    gap: var(--space-1);
    width: var(--nav-w);
    height: 100%;
    padding: var(--space-4) var(--space-3) var(--space-3);
    border-right: var(--border-w) solid var(--border);
    background: var(--veil);
    overflow-y: auto;
  }
  .brand {
    display: flex;
    align-items: center;
    gap: 10px;
    height: 36px;
    margin: 0 0 var(--space-3);
    padding: 0 var(--space-2);
    border-radius: var(--radius-md);
    color: var(--wordmark);
    text-decoration: none;
  }
  .fb {
    fill: var(--fold-back);
  }
  .ff {
    fill: var(--fold-front);
  }
  .word {
    font-size: var(--text-xl);
    font-weight: var(--weight-semibold);
    letter-spacing: -0.01em;
  }
  ul {
    display: flex;
    flex-direction: column;
    gap: 2px;
    margin: 0;
    padding: 0;
    list-style: none;
  }
  .item {
    display: flex;
    align-items: center;
    gap: var(--space-3);
    width: 100%;
    height: 36px;
    padding: 0 var(--space-3);
    border: 0;
    border-radius: var(--radius-md);
    background: none;
    color: var(--text-secondary);
    font-size: var(--text-md);
    font-weight: var(--weight-medium);
    text-align: left;
    text-decoration: none;
    cursor: pointer;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      color var(--motion-micro) var(--ease-standard);
  }
  .item:hover {
    background: var(--surface-hover);
    color: var(--text-primary);
  }
  .item.current {
    background: var(--tab-active);
    color: var(--accent);
    background-image: var(--sheen, none);
  }
  .item.over {
    background: color-mix(in oklab, var(--accent) 16%, transparent);
    box-shadow: inset 0 0 0 1.5px var(--accent);
    color: var(--accent);
  }
  .label {
    flex: 1;
    min-width: 0;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .count {
    min-width: 20px;
    padding: 0 6px;
    border-radius: var(--radius-full);
    background: var(--surface-hover);
    color: var(--text-secondary);
    font-size: var(--text-2xs);
    font-weight: var(--weight-semibold);
    line-height: 18px;
    text-align: center;
    font-variant-numeric: tabular-nums;
  }
  .current .count {
    background: color-mix(in oklab, var(--accent) 16%, transparent);
    color: var(--accent);
  }
  .foot {
    display: flex;
    flex-direction: column;
    gap: var(--space-2);
    margin-top: auto;
    padding-top: var(--space-4);
  }
  .meter {
    display: flex;
    flex-direction: column;
    gap: 6px;
    padding: 0 var(--space-3);
  }
  .bar {
    height: 6px;
    border-radius: var(--radius-full);
    background: var(--skeleton);
    overflow: hidden;
  }
  .bar span {
    display: block;
    height: 100%;
    border-radius: inherit;
    background: linear-gradient(90deg, color-mix(in oklab, var(--accent) 75%, var(--fold-back)), var(--accent));
    transition: width var(--motion-emphasis) var(--ease-standard);
  }
  .bar.warn span {
    background: var(--warning);
  }
  .mtext {
    color: var(--text-secondary);
    font-size: var(--text-xs);
    font-variant-numeric: tabular-nums;
  }
  .conn {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    margin: 0;
    padding: 0 var(--space-3);
    color: var(--text-secondary);
    font-size: var(--text-xs);
  }
  .ctext {
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .dot {
    flex: none;
    width: 7px;
    height: 7px;
    border-radius: var(--radius-full);
    background: var(--group-green);
    box-shadow: 0 0 0 3px color-mix(in oklab, var(--group-green) 18%, transparent);
  }
  .busy .dot {
    background: var(--accent);
    box-shadow: 0 0 0 3px color-mix(in oklab, var(--accent) 20%, transparent);
    animation: breathe 1.6s var(--ease-standard) infinite;
  }
  .off .dot {
    background: transparent;
    box-shadow: inset 0 0 0 1.5px var(--text-secondary);
  }
  .warn .dot {
    background: var(--warning);
    box-shadow: 0 0 0 3px color-mix(in oklab, var(--warning) 20%, transparent);
  }
  .conn.warn {
    color: var(--warning);
  }
  @keyframes breathe {
    50% {
      opacity: 0.45;
    }
  }
  .settings {
    margin-top: var(--space-1);
  }

  /* Narrow windows: icons only, then a top bar. */
  @media (max-width: 900px) {
    .nav {
      width: 60px;
      padding-inline: var(--space-2);
    }
    .word,
    .label,
    .count,
    .mtext,
    .ctext {
      display: none;
    }
    .brand,
    .item {
      justify-content: center;
      padding: 0;
    }
    .conn {
      justify-content: center;
      padding: 0;
    }
    .meter {
      padding: 0 var(--space-1);
    }
  }
  @media (max-width: 600px) {
    .nav {
      flex-direction: row;
      align-items: center;
      width: 100%;
      height: auto;
      padding: var(--space-2) var(--space-3);
      border-right: 0;
      border-bottom: var(--border-w) solid var(--border);
      overflow-x: auto;
    }
    .brand {
      margin: 0;
    }
    ul {
      flex-direction: row;
    }
    .item {
      width: 40px;
    }
    .foot {
      flex-direction: row;
      align-items: center;
      margin: 0 0 0 auto;
      padding: 0;
    }
    .meter {
      display: none;
    }
  }
  @media (forced-colors: active) {
    .item.current {
      outline: 2px solid Highlight;
    }
    .bar {
      border: 1px solid CanvasText;
    }
    .bar span,
    .dot {
      forced-color-adjust: none;
      background: Highlight;
    }
  }
</style>
