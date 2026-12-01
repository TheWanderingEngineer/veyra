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
  /* The navigation column: window tone, no line beside it; rows like the settings navigation (and the sidebar's tabs). */
  .nav {
    display: flex;
    flex-direction: column;
    gap: var(--space-1);
    width: var(--nav-w);
    height: 100%;
    padding: 18px var(--space-3) var(--space-3);
    overflow-y: auto;
  }
  .brand {
    display: flex;
    align-items: center;
    gap: 10px;
    height: 36px;
    margin: 0 0 var(--space-3);
    padding: 0 10px;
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
    font-size: var(--text-2xl);
    font-weight: var(--weight-semibold);
    letter-spacing: -0.015em;
  }
  ul {
    display: flex;
    flex-direction: column;
    gap: 2px;
    margin: 0;
    padding: 0;
    list-style: none;
  }
  /* Hover answers at once and lets go slowly; a press squeezes the row a little. */
  .item {
    position: relative;
    display: flex;
    align-items: center;
    gap: 10px;
    width: 100%;
    height: var(--row-h);
    padding: 0 10px;
    border: 0;
    border-radius: var(--radius-md);
    background: none;
    color: var(--text-primary);
    font-size: var(--text-md);
    text-align: left;
    text-decoration: none;
    cursor: pointer;
    transition:
      background-color var(--motion-micro) var(--ease-out),
      scale var(--motion-standard) var(--ease-spring);
  }
  .item > :global(.vi) {
    color: var(--text-secondary);
  }
  .item:hover {
    background: var(--surface-hover);
    transition-duration: var(--motion-instant), var(--motion-standard);
  }
  .item:hover > :global(.vi),
  .current > :global(.vi) {
    color: var(--text-primary);
  }
  .item:active {
    background: var(--surface-pressed);
    scale: 0.985;
  }
  /* Where you are: a sheet lifted off the window, with the accent marker springing in. */
  .item.current {
    background: var(--tab-active);
    background-image: var(--sheen, none);
    box-shadow: var(--rim), var(--shadow-1);
    font-weight: var(--weight-medium);
  }
  .item::before {
    content: '';
    position: absolute;
    inset: 9px auto 9px 0;
    width: 3px;
    border-radius: var(--radius-full);
    background: var(--accent);
    opacity: 0;
    scale: 1 0.2;
    transition:
      opacity var(--motion-micro) var(--ease-standard),
      scale var(--motion-emphasis) var(--ease-spring);
  }
  .item.current::before {
    opacity: 1;
    scale: 1;
  }
  .item.over {
    background: var(--accent-soft);
    box-shadow: inset 0 0 0 1.5px var(--accent);
  }
  .label {
    flex: 1;
    min-width: 0;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .count {
    color: var(--text-secondary);
    font-size: var(--text-xs);
    font-weight: var(--weight-medium);
    font-variant-numeric: tabular-nums;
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
    padding: 0 10px;
  }
  .bar {
    height: 4px;
    border-radius: var(--radius-full);
    background: var(--skeleton);
    overflow: hidden;
  }
  .bar span {
    display: block;
    height: 100%;
    border-radius: inherit;
    background: var(--accent);
  }
  .bar.warn span {
    background: var(--warning);
  }
  .mtext,
  .conn {
    color: var(--text-secondary);
    font-size: var(--text-xs);
    font-variant-numeric: tabular-nums;
  }
  .conn {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    margin: 0;
    padding: 0 10px;
  }
  .ctext {
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  /* The connection: a still dot (busy is a ring, nothing pulses). */
  .dot {
    flex: none;
    width: 7px;
    height: 7px;
    border-radius: var(--radius-full);
    background: var(--success);
  }
  .busy .dot {
    background: none;
    box-shadow: inset 0 0 0 2px var(--accent);
  }
  .off .dot {
    background: none;
    box-shadow: inset 0 0 0 1.5px var(--text-secondary);
  }
  .warn .dot {
    background: var(--warning);
  }
  .conn.warn {
    color: var(--warning);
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
    .item,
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
      box-shadow: inset 0 -1px var(--border);
      overflow-x: auto;
    }
    .brand {
      margin: 0;
    }
    ul {
      flex-direction: row;
    }
    .item {
      width: 36px;
    }
    .item::before {
      inset: auto 11px 2px;
      width: auto;
      height: 2px;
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
