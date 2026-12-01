<script lang="ts">
  // Back / Forward history menu (PG-001), a lazy chunk NavBar loads on a right click (or the context menu key) or
  // a press and hold on its Back / Forward button. The pages in that direction, nearest first (up to 15, with
  // their favicons where the tab saw one), then "Show full history" (veyra://history/ in a new tab). Choosing a
  // page jumps straight there (nav.goToOffset, one navigation; ui/BRIDGE.md). WAI-ARIA menu pattern like the main
  // menu: Up/Down/Home/End move, Enter/Space activate, Esc closes and returns focus to the button, Tab or a press
  // anywhere else closes (lib/dismiss.ts for presses outside the sidebar). A sleeping tab has no history
  // (docs/KNOWN_GAPS.md #9): the menu says so.
  import { onMount, tick } from 'svelte';
  import Favicon from './Favicon.svelte';
  import { dismissible } from '../lib/dismiss';
  import { call, send } from '../lib/store.svelte';

  let {
    forward,
    button,
    onClose,
  }: { forward: boolean; button?: HTMLElement; onClose: (returnFocus: boolean) => void } = $props();

  interface Step {
    offset: number;
    url: string;
    display: string;
    title: string;
    favicon: string | null;
  }

  let menu: HTMLDivElement | undefined = $state();
  let steps: Step[] | null = $state.raw(null);
  let sleeping = $state(false);
  // Under the button that opened it, as far left as it is.
  const left = $derived(button ? button.offsetLeft : 0);

  const str = (v: unknown, max = 8192) => (typeof v === 'string' && v.length <= max ? v : null);

  /** The bridge reply is untrusted input: keep only well-formed entries. */
  function parse(reply: unknown): Step[] {
    const raw = (reply as { entries?: unknown } | null)?.entries;
    if (!Array.isArray(raw)) return [];
    const out: Step[] = [];
    for (const e of raw.slice(0, 50)) {
      const offset = (e as Step)?.offset;
      const url = str((e as Step)?.url);
      if (!Number.isInteger(offset) || offset === 0 || !url) continue;
      const icon = str((e as Step).favicon, 16384);
      out.push({
        offset,
        url,
        display: str((e as Step).display) ?? url,
        title: str((e as Step).title, 512)?.trim() ?? '',
        favicon: icon?.startsWith('data:image/') ? icon : null,
      });
    }
    return out;
  }

  const items = () => [...(menu?.querySelectorAll<HTMLElement>('[role="menuitem"]:not([aria-disabled="true"])') ?? [])];

  onMount(() => {
    menu?.focus();
    call('nav.history', { forward }).then(
      (reply) => {
        steps = parse(reply);
        sleeping = (reply as { sleeping?: unknown } | null)?.sleeping === true;
      },
      () => (steps = []),
    ).then(() => tick()).then(() => {
      // Keyboard focus moves into the list once it is there (unless the user moved on).
      if (menu && (document.activeElement === menu || menu.contains(document.activeElement))) items()[0]?.focus();
    });
    return dismissible(() => onClose(false));
  });

  function choose(s: Step) {
    void call('nav.goToOffset', { offset: s.offset, url: s.url }).catch((e: unknown) => console.warn('[veyra]', e));
    onClose(false);
  }

  function showAll() {
    void send('tabs.new', { url: 'veyra://history/' });
    onClose(false);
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
    const target = e.target as Node;
    if (!menu?.contains(target) && !button?.contains(target)) onClose(false);
  }
</script>

<svelte:window onpointerdown={onPointerDown} onblur={() => onClose(false)} />

<div
  bind:this={menu}
  id="history-menu"
  class="menu"
  role="menu"
  aria-label={forward ? 'Forward history' : 'Back history'}
  aria-busy={steps === null}
  tabindex="-1"
  style:--left="{left}px"
  onkeydown={onKeydown}
>
  {#if steps && steps.length}
    {#each steps as s (s.offset)}
      <button type="button" role="menuitem" tabindex="-1" title={s.display} onclick={() => choose(s)}>
        <Favicon tab={{ id: s.offset, title: s.title, url: s.display, loading: false, favicon: s.favicon }} />
        <span>{s.title || s.display}</span>
      </button>
    {/each}
  {:else if steps}
    <div class="empty" role="menuitem" aria-disabled="true">
      {sleeping ? 'This tab is asleep: its history was cleared' : forward ? 'No pages forward' : 'No pages back'}
    </div>
  {/if}
  {#if steps}
    <hr />
    <button type="button" role="menuitem" tabindex="-1" class="all" onclick={showAll}>
      <span>Show full history</span>
    </button>
  {/if}
</div>

<style>
  /* A raised sheet like the main menu, anchored on the navigation row with its left edge under the button (never
     past the sidebar) and growing from that button. Rows like tab rows: favicon and title. */
  .menu {
    position: absolute;
    z-index: 10;
    top: calc(100% + var(--space-1));
    left: min(var(--left), 40%);
    right: var(--space-2);
    max-width: 320px;
    max-height: calc(100vh - 48px);
    overflow-y: auto;
    padding: var(--space-1);
    border: var(--border-w) solid var(--border);
    border-radius: var(--radius-lg);
    background: var(--surface-raised);
    box-shadow: var(--rim), var(--shadow-popover);
    transform-origin: 14px 0;
    scrollbar-width: thin;
    scrollbar-color: var(--border-strong) transparent;
  }
  .menu:focus-visible {
    outline: none;
  }
  button,
  .empty {
    display: flex;
    align-items: center;
    gap: 10px;
    width: 100%;
    height: var(--row-h);
    padding: 0 10px 0 var(--space-2);
    border-radius: var(--radius-md);
    color: var(--text-primary);
    text-align: left;
  }
  button {
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  .empty {
    height: auto;
    min-height: var(--row-h);
    padding: 6px 10px;
    color: var(--text-secondary);
    font-size: var(--text-sm);
  }
  button:hover,
  button:focus-visible {
    background: var(--surface-hover);
    transition-duration: var(--motion-instant), var(--motion-standard);
  }
  button:active {
    background: var(--surface-pressed);
    scale: 0.985;
  }
  button:focus-visible {
    outline: none;
    box-shadow: inset 0 0 0 var(--focus-w) var(--focus-ring);
  }
  .all {
    padding-left: 10px;
    color: var(--text-secondary);
  }
  .all:is(:hover, :focus-visible) {
    color: var(--text-primary);
  }
  span {
    flex: 1;
    min-width: 0;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  hr {
    height: 1px;
    margin: var(--space-1) 10px;
    border: 0;
    background: var(--border);
  }
  @media (forced-colors: active) {
    button:focus-visible,
    button:hover {
      outline: 2px solid Highlight;
    }
  }
</style>