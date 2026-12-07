<script lang="ts">
  // An extension button's menu (EXT-011), a lazy chunk (hook.ts, open.ts): the extension's name, "Options" (when it
  // has an options page), which sites it may read and change (Chromium's own site access, when it asks for any),
  // "Manage extension" (its chrome://extensions details page) and "Remove from Veyra…" (Chromium's own "Remove?"
  // dialog confirms, then Chromium uninstalls it). No pinning: every enabled extension has its button. Bridge:
  // docs/bridge/extensions.md. WAI-ARIA menu pattern like the tab menu: Up/Down/Home/End move, Enter/Space activate,
  // Esc closes and returns focus to the button, Tab or a press elsewhere closes (lib/dismiss.ts outside the sidebar).
  import { onMount, tick } from 'svelte';
  import Favicon from '../Favicon.svelte';
  import { dismissible } from '../../lib/dismiss';
  import { call, send } from '../../lib/store.svelte';
  import { toast } from '../../lib/toast';
  import type { Extension } from '../../lib/types';
  import { choiceLabel, parseSiteAccess, siteChoices, type SiteAccess, type SiteChoice } from './model';

  let { ext, button, onClose }: { ext: Extension; button: HTMLElement; onClose: (returnFocus: boolean) => void } = $props();

  let menu: HTMLDivElement | undefined = $state();
  // undefined: asking; null: not available (macOS, a private window, no answer).
  let site = $state.raw<SiteAccess | null | undefined>(undefined);
  let busy = $state(false);
  const choices = $derived(siteChoices(site ?? null));

  const items = () => [...(menu?.querySelectorAll<HTMLElement>('[role^="menuitem"]:not([aria-disabled="true"])') ?? [])];

  function place() {
    const el = menu;
    if (!el) return;
    const r = button.getBoundingClientRect();
    const w = el.offsetWidth;
    const h = el.offsetHeight;
    const up = r.bottom + 4 + h > innerHeight - 4 && r.top - 4 - h >= 4;
    const left = Math.max(4, Math.min(r.left, innerWidth - w - 4));
    el.style.left = `${left}px`;
    el.style.top = `${up ? r.top - 4 - h : r.bottom + 4}px`;
    el.style.transformOrigin = `${Math.min(w, Math.max(0, r.left + r.width / 2 - left))}px ${up ? '100%' : '0'}`;
    el.style.setProperty('--pop-from', up ? '4px' : '-4px');
  }

  async function load() {
    try {
      site = parseSiteAccess(await call('extensions.siteAccess', { id: ext.id }));
    } catch {
      site = null;
    }
  }

  onMount(() => {
    place();
    items()[0]?.focus();
    void load().then(tick).then(place);
    return dismissible(() => onClose(false));
  });

  function options() {
    void call('extensions.options', { id: ext.id }).catch((e: unknown) => console.warn('[veyra]', e));
    onClose(false);
  }

  function manage() {
    void send('extensions.manage', { id: ext.id });
    onClose(false);
  }

  async function choose(c: SiteChoice) {
    if (busy || !choices || c === choices.checked) return;
    busy = true;
    const host = site?.host ?? '';
    try {
      await call('extensions.setSiteAccess', { id: ext.id, access: c });
      await load();
      // Chromium applies it to pages loaded from now on (its own toolbar asks to reload; Veyra has none).
      const what = c === 'click' ? 'runs only when you click it' : `can read and change ${c === 'all' ? 'all sites' : host}`;
      toast(`${ext.name} ${what}. Reload the page to apply.`, {
        key: `ext-site-${ext.id}`,
        action: { label: 'Reload', run: () => void send('nav.reload', {}) },
      });
    } catch (e) {
      console.warn('[veyra]', e);
      toast(`Could not change site access for ${ext.name}`, { kind: 'error' });
    } finally {
      busy = false;
    }
  }

  async function remove() {
    onClose(false);
    // Chromium asks first ("Remove …?", its own dialog); the reply comes after the choice.
    try {
      const r = (await call('extensions.remove', { id: ext.id })) as { removed?: unknown } | null;
      if (r?.removed === true) toast(`Removed ${ext.name}`);
    } catch (e) {
      console.warn('[veyra]', e);
      toast(`Could not remove ${ext.name}`, { kind: 'error' });
    }
  }

  function onKeydown(e: KeyboardEvent) {
    const all = items();
    const i = all.indexOf(document.activeElement as HTMLElement);
    let next = -1;
    switch (e.key) {
      case 'ArrowDown':
        next = (i + 1) % all.length;
        break;
      case 'ArrowUp':
        next = (i - 1 + all.length) % all.length;
        break;
      case 'Home':
        next = 0;
        break;
      case 'End':
        next = all.length - 1;
        break;
      case 'Escape':
        e.preventDefault();
        onClose(true);
        return;
      case 'Tab':
        onClose(false);
        return;
      default:
        return;
    }
    e.preventDefault();
    all[next]?.focus();
  }

  function onPointerDown(e: PointerEvent) {
    if (!menu?.contains(e.target as Node)) onClose(false);
  }
</script>

<svelte:window onpointerdown={onPointerDown} onblur={() => onClose(false)} onresize={place} />

<div
  bind:this={menu}
  class="menu"
  role="menu"
  tabindex="-1"
  aria-label={`${ext.name} extension`}
  data-extension-menu
  onkeydown={onKeydown}
>
  <div class="head" role="none">
    <Favicon tab={{ id: 0, title: ext.name, url: '', loading: false, favicon: ext.icon }} />
    <span title={ext.name}>{ext.name}</span>
  </div>
  <hr />
  {#if ext.hasOptions}
    <button type="button" role="menuitem" tabindex="-1" data-act="options" onclick={options}><span>Options</span></button>
  {/if}
  {#if choices && site}
    <div class="group" role="group" aria-labelledby="ext-site-label">
      <p class="label" id="ext-site-label">Can read and change site data</p>
      {#each choices.rows as c (c)}
        <button
          type="button"
          role="menuitemradio"
          tabindex="-1"
          aria-checked={choices.checked === c}
          aria-disabled={busy ? 'true' : undefined}
          data-site={c}
          onclick={() => choose(c)}
        >
          <svg class="icon check" width="14" height="14" viewBox="0 0 24 24" aria-hidden="true"><path d="M5 12.5l4.5 4.5L19 7.5" /></svg>
          <span>{choiceLabel(c, site.host)}</span>
        </button>
      {/each}
    </div>
  {:else if site === undefined}
    <p class="label wait" aria-live="polite">Checking site access…</p>
  {/if}
  <button type="button" role="menuitem" tabindex="-1" data-act="manage" onclick={manage}><span>Manage extension</span></button>
  {#if site?.canRemove !== false}
    <hr />
    <button type="button" role="menuitem" tabindex="-1" class="danger" data-act="remove" onclick={remove}>
      <span>Remove from Veyra…</span>
    </button>
  {/if}
</div>

<style>
  /* A raised sheet like the tab menu (docs/design/REDESIGN.md, "Menus"), under its button, growing from it. */
  .menu {
    position: fixed;
    left: 0;
    top: 0;
    z-index: 10;
    width: min(240px, calc(100vw - 8px));
    max-height: calc(100vh - 8px);
    overflow-y: auto;
    padding: var(--space-1);
    border: var(--border-w) solid var(--border);
    border-radius: var(--radius-lg);
    background: var(--surface-raised);
    box-shadow: var(--rim), var(--shadow-popover);
    scrollbar-width: thin;
    scrollbar-color: var(--border-strong) transparent;
  }
  .menu:focus-visible {
    outline: none;
  }
  .head {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    min-height: 32px;
    padding: 4px 10px;
    font-weight: var(--weight-medium);
  }
  .head > span,
  button > span {
    flex: 1;
    min-width: 0;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .label {
    margin: 6px 10px 2px;
    color: var(--text-secondary);
    font-size: var(--text-sm);
  }
  .wait {
    margin-bottom: 6px;
  }
  button {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    width: 100%;
    min-height: 30px;
    padding: 5px 10px;
    line-height: 1.3;
    border-radius: var(--radius-md);
    color: var(--text-primary);
    text-align: left;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  button:hover,
  button:focus-visible {
    background: var(--surface-hover);
    transition-duration: var(--motion-instant), var(--motion-standard);
  }
  button:active:not([aria-disabled='true']) {
    background: var(--surface-pressed);
    scale: 0.985;
  }
  button:focus-visible {
    outline: none;
    box-shadow: inset 0 0 0 var(--focus-w) var(--focus-ring);
  }
  .check {
    flex: none;
    visibility: hidden;
    color: var(--accent);
  }
  [aria-checked='true'] .check {
    visibility: visible;
  }
  [aria-disabled='true'] {
    color: var(--text-disabled);
  }
  .danger {
    color: var(--danger);
  }
  .danger:is(:hover, :focus-visible) {
    background: color-mix(in oklab, var(--danger) 10%, transparent);
  }
  hr {
    height: 1px;
    margin: var(--space-1) 10px;
    border: 0;
    background: var(--border);
  }
  @media (prefers-reduced-motion: reduce) {
    button {
      transition: none;
    }
  }
  @media (forced-colors: active) {
    button:focus-visible,
    button:hover {
      outline: 2px solid Highlight;
    }
    [aria-checked='true'] .check {
      color: Highlight;
    }
  }
</style>
