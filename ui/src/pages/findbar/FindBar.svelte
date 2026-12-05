<script lang="ts">
  // veyra://findbar/ (PG-002): the find bar of Alloy-style tabs (macOS), drawn by the browser in a small overlay at
  // the top right of the page area (app/core/find_bar.h). Typing searches as you type, Enter / Shift+Enter step to
  // the next / previous match, Esc closes (the browser handles Esc, so it works before this page has loaded); Cmd+G
  // and the other browser shortcuts reach the window. The browser keeps every tab's state and sends the active
  // tab's here; the field's text is this page's only state while the user types.
  import { onMount, tick } from 'svelte';
  import { connectPage } from '../../lib/page-bridge';
  import { applyFinish, applyTheme } from '../../lib/theme';
  import { buttonTitles, counterLabel, keyAction, parseState, takesText, type FindState } from './model';

  // `npm run dev`: a stand-in browser that answers and shows a sample state (lazy, never loaded in CEF).
  const bridge = connectPage((cmd) => (cmd === 'findbar.find' || cmd === 'findbar.close' ? { ok: true } : Promise.reject(new Error(cmd))));

  let current = $state.raw<FindState | null>(null);
  let text = $state('');
  let input: HTMLInputElement | undefined = $state();
  let shownTab: number | null = null;
  let lastSeq = 0;

  const titles = $derived(buttonTitles(current?.mac ?? true));
  const counter = $derived(current && text === current.text ? current.counter : '');
  const warn = $derived(!!current && text === current.text && current.warn);

  async function apply(next: FindState): Promise<void> {
    if (next.seq <= lastSeq) return; // An older event overtaken by a newer one.
    lastSeq = next.seq;
    applyTheme(next.theme);
    applyFinish(next.finish, next.params);
    const root = document.documentElement;
    if (next.private && !root.hasAttribute('data-private')) {
      root.setAttribute('data-private', '');
      void import('../../styles/private.css');
    }
    if (takesText(next, shownTab, document.activeElement === input)) text = next.text;
    shownTab = next.tab;
    current = next;
    if (next.focus) {
      await tick();
      input?.focus();
      input?.select();
    }
  }

  function find(step: boolean, forward = true): void {
    if (shownTab === null) return;
    bridge.call('findbar.find', { tab: shownTab, text, forward, step }).catch((e: unknown) => console.warn(String(e)));
  }

  function close(): void {
    bridge.call('findbar.close', { tab: shownTab ?? 0 }).catch((e: unknown) => console.warn(String(e)));
  }

  function onkeydown(e: KeyboardEvent): void {
    const action = keyAction(e);
    if (!action) return;
    e.preventDefault();
    find(true, action.forward);
  }

  // The buttons never take the keys from the field (as in Chrome's find bar).
  const keepFocus = (e: MouseEvent) => e.preventDefault();

  onMount(() => {
    bridge.subscribe((e) => {
      if (e.event !== 'findbar.state') return;
      const next = parseState(e.data);
      if (next) void apply(next);
    });
    if (bridge.mock) {
      void apply({ seq: 1, tab: 1, text: 'veyra', counter: '2/5', warn: false, focus: true, theme: 'system', finish: 'matte', params: {}, private: false, mac: true });
    }
  });
</script>

<div class="bar" role="search" aria-label="Find in page">
  <svg class="icon glass" width="16" height="16" viewBox="0 0 24 24" aria-hidden="true"><path d="M11 18a7 7 0 1 1 0-14 7 7 0 0 1 0 14zM20 20l-4-4" /></svg>
  <input
    bind:this={input}
    bind:value={text}
    type="text"
    aria-label="Find in page"
    placeholder="Find in page"
    autocomplete="off"
    spellcheck="false"
    oninput={() => find(false)}
    {onkeydown}
  />
  <output class="count" class:warn aria-live="polite" aria-label={counterLabel(counter)}>{counter}</output>
  <span class="sep" aria-hidden="true"></span>
  <button type="button" title={titles.previous} aria-label="Previous match" disabled={!text || warn} onmousedown={keepFocus} onclick={() => find(true, false)}>
    <svg class="icon" width="16" height="16" viewBox="0 0 24 24" aria-hidden="true"><path d="M6 15l6-6 6 6" /></svg>
  </button>
  <button type="button" title={titles.next} aria-label="Next match" disabled={!text || warn} onmousedown={keepFocus} onclick={() => find(true, true)}>
    <svg class="icon" width="16" height="16" viewBox="0 0 24 24" aria-hidden="true"><path d="M6 9l6 6 6-6" /></svg>
  </button>
  <button type="button" class="close" title={titles.close} aria-label="Close find bar" onmousedown={keepFocus} onclick={close}>
    <svg class="icon" width="16" height="16" viewBox="0 0 24 24" aria-hidden="true"><path d="M7.5 7.5l9 9" /><path d="M16.5 7.5l-9 9" /></svg>
  </button>
</div>

<style>
  :global(html.findbar-page),
  :global(html.findbar-page body) {
    height: 100%;
    min-height: 0;
    overflow: hidden;
    background: var(--surface);
  }
  /* A compact popover sheet. The browser draws its rounded frame (10 px), hairline and shadow around this page
     (app/platform/tab_host.h); the page fills it: a quiet field, the counter, icon buttons. */
  .bar {
    display: flex;
    align-items: center;
    gap: 2px;
    height: 100vh;
    padding: 0 6px 0 var(--space-3);
    border-radius: var(--radius-lg);
    background-color: var(--glass, var(--surface));
    background-image: var(--sheen, none);
    font-size: var(--text-md);
    user-select: none;
    animation: arrive var(--motion-standard) var(--ease-out);
  }
  @keyframes arrive {
    from {
      opacity: 0;
    }
  }
  .glass {
    margin-right: var(--space-2);
    color: var(--text-secondary);
  }
  input {
    flex: 1;
    min-width: 0;
    height: var(--control-h);
    padding: 0;
    border: 0;
    background: transparent;
    font-size: var(--text-md);
    user-select: text;
  }
  input::placeholder {
    color: var(--text-secondary);
  }
  input:focus-visible {
    outline: none;
  }
  .count {
    flex: none;
    padding: 0 var(--space-1);
    color: var(--text-secondary);
    font-size: var(--text-sm);
    font-variant-numeric: tabular-nums;
    white-space: nowrap;
  }
  .count.warn {
    color: var(--warning);
    font-weight: var(--weight-medium);
  }
  .sep {
    flex: none;
    width: var(--border-w);
    height: 18px;
    margin: 0 var(--space-1);
    background: var(--border);
  }
  /* Hover answers at once and lets go slowly; a press squeezes the button. */
  button {
    display: grid;
    flex: none;
    place-items: center;
    width: var(--icon-button);
    height: var(--icon-button);
    padding: 0;
    border: 0;
    border-radius: var(--radius-md);
    background: transparent;
    color: var(--text-secondary);
    transition:
      background-color var(--motion-micro) var(--ease-out),
      color var(--motion-micro) var(--ease-out),
      scale var(--motion-standard) var(--ease-spring);
  }
  button:hover:not(:disabled) {
    background: var(--surface-hover);
    color: var(--text-primary);
    transition-duration: var(--motion-instant), var(--motion-instant), var(--motion-standard);
  }
  button:active:not(:disabled) {
    background: var(--surface-pressed);
    scale: 0.92;
  }
  button:focus-visible {
    outline-offset: -2px;
  }
  button:disabled {
    color: var(--text-disabled);
  }
  .icon {
    flex: none;
    fill: none;
    stroke: currentColor;
    stroke-width: 1.75;
    stroke-linecap: round;
    stroke-linejoin: round;
  }
  @media (forced-colors: active) {
    .count.warn {
      color: Mark;
    }
  }
</style>
