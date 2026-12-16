<script lang="ts">
  // veyra://preview/ (WS-001): the link preview's card. The browser lays this page over the whole page area
  // (app/core/link_preview.h): the page as it was when the preview opened, dimmed; the card with its header (site,
  // title, "Open as tab", "Open in split view", Close); the previewed page itself is a browser window the browser
  // places over the card's body once the card has arrived (preview.revealed). Esc, a click on the dimmed page and
  // Close end the preview; the card leaves and says preview.closed. Only transform and opacity animate.
  import { onMount } from 'svelte';
  import { connectPage } from '../../lib/page-bridge';
  import { applyFinish, applyTheme } from '../../lib/theme';
  import { closesOnKey, headerTitle, outsideCard, parseState, type PreviewState } from './model';

  // `npm run dev`: a stand-in browser that answers (lazy, never loaded in CEF).
  const bridge = connectPage(() => ({ ok: true }));

  let current = $state.raw<PreviewState | null>(null);
  let card: HTMLElement | undefined = $state();
  let lastSeq = 0;
  let revealed = false;
  let closedSent = false;

  const reducedMotion = () => window.matchMedia('(prefers-reduced-motion: reduce)').matches;
  const send = (cmd: string, args: Record<string, unknown> = {}) =>
    bridge.call(cmd, args).catch((e: unknown) => console.warn(String(e)));

  function apply(next: PreviewState): void {
    if (next.seq <= lastSeq) return; // An older event overtaken by a newer one.
    lastSeq = next.seq;
    applyTheme(next.theme);
    applyFinish(next.finish, next.params);
    const root = document.documentElement;
    if (next.private && !root.hasAttribute('data-private')) {
      root.setAttribute('data-private', '');
      void import('../../styles/private.css');
    }
    current = next;
    if (next.phase === 'opening' && reducedMotion()) reveal();
    if (next.phase === 'closing' && reducedMotion()) closed();
  }

  // The card has arrived: the browser shows the page over its body, with the card's inner corners.
  function reveal(): void {
    if (revealed) return;
    revealed = true;
    const radius = card ? parseFloat(getComputedStyle(card).borderBottomLeftRadius) - 1 : 13;
    void send('preview.revealed', { radius: Number.isFinite(radius) ? Math.max(0, radius) : 13 });
  }

  function closed(): void {
    if (closedSent) return;
    closedSent = true;
    void send('preview.closed');
  }

  function onanimationend(e: AnimationEvent): void {
    if (e.target !== card) return;
    if (current?.phase === 'opening' || current?.phase === 'open') reveal();
    else if (current?.phase === 'closing') closed();
  }

  const close = () => void send('preview.close');

  function onpointerdown(e: PointerEvent): void {
    if (e.button !== 0 || !current || current.phase === 'closing') return;
    if (outsideCard(current.card, e.clientX, e.clientY)) {
      e.preventDefault();
      close();
    }
  }

  function onkeydown(e: KeyboardEvent): void {
    if (closesOnKey(e)) {
      e.preventDefault();
      close();
    }
  }

  onMount(() => {
    bridge.subscribe((e) => {
      if (e.event !== 'preview.state') return;
      const next = parseState(e.data);
      if (next) apply(next);
    });
    if (bridge.mock) {
      apply({
        seq: 1,
        phase: 'opening',
        url: 'https://example.com/article',
        site: 'example.com',
        title: 'An example article',
        loading: true,
        snapshot: '',
        card: { x: 120, y: 48, width: Math.round(innerWidth * 0.75), height: Math.round(innerHeight * 0.86), header: 48 },
        canSplit: true,
        theme: 'system',
        finish: 'matte',
        params: {},
        private: false,
      });
    }
  });
</script>

<svelte:window {onkeydown} />

{#if current && current.phase !== 'loading'}
  {@const c = current.card}
  <!-- The dimmed page: a click on it closes the preview (Esc does too; the card's Close button is the keyboard way). -->
  <div class="backdrop" class:leaving={current.phase === 'closing'} {onpointerdown} role="presentation">
    {#if current.snapshot}<img class="snapshot" src={current.snapshot} alt="" draggable="false" />{/if}
    <div class="scrim"></div>
  </div>
  <section
    bind:this={card}
    class="card"
    class:leaving={current.phase === 'closing'}
    style:left="{c.x}px"
    style:top="{c.y}px"
    style:width="{c.width}px"
    style:height="{c.height}px"
    style:--header="{c.header}px"
    aria-label="Link preview"
    {onanimationend}
  >
    <header>
      <div class="what">
        <span class="title" title={current.url}>{headerTitle(current)}</span>
        <span class="site">
          {#if current.loading}<span class="dot" aria-hidden="true"></span>{/if}
          <span dir="auto">{current.site || current.url}</span>
        </span>
      </div>
      <button type="button" class="text" onclick={() => void send('preview.openTab')}>
        <svg class="icon" width="16" height="16" viewBox="0 0 24 24" aria-hidden="true"><path d="M14 4h6v6M20 4l-8 8M18 14v4a2 2 0 0 1-2 2H6a2 2 0 0 1-2-2V8a2 2 0 0 1 2-2h4" /></svg>
        Open as tab
      </button>
      {#if current.canSplit}
        <button type="button" class="text" onclick={() => void send('preview.openSplit')}>
          <svg class="icon" width="16" height="16" viewBox="0 0 24 24" aria-hidden="true"><rect x="3.5" y="5" width="17" height="14" rx="2" /><path d="M12 5v14" /></svg>
          Open in split view
        </button>
      {/if}
      <button type="button" class="close" title="Close (Esc)" aria-label="Close preview" onclick={close}>
        <svg class="icon" width="16" height="16" viewBox="0 0 24 24" aria-hidden="true"><path d="M7.5 7.5l9 9" /><path d="M16.5 7.5l-9 9" /></svg>
      </button>
    </header>
    <div class="body" aria-hidden="true"></div>
  </section>
{/if}

<style>
  :global(html.preview-page),
  :global(html.preview-page body) {
    height: 100%;
    min-height: 0;
    overflow: hidden;
    background: var(--bg);
  }
  .backdrop {
    position: fixed;
    inset: 0;
    animation: fade-in var(--motion-standard) var(--ease-out) both;
  }
  .backdrop.leaving {
    animation: fade-out var(--motion-micro) var(--ease-exit) both;
  }
  .snapshot {
    position: absolute;
    inset: 0;
    width: 100%;
    height: 100%;
    object-fit: cover;
    user-select: none;
  }
  /* The page behind steps back: a soft veil of the window's own ink. */
  .scrim {
    position: absolute;
    inset: 0;
    background: light-dark(
      color-mix(in srgb, var(--text-primary) 24%, transparent),
      color-mix(in srgb, var(--bg) 58%, transparent)
    );
  }
  .card {
    position: fixed;
    display: flex;
    flex-direction: column;
    border-radius: var(--radius-xl);
    background-color: var(--glass, var(--surface));
    background-image: var(--sheen, none);
    box-shadow: var(--edge-highlight, 0 0 #0000), var(--shadow-3), var(--rim);
    overflow: hidden;
    transform-origin: 50% 60%;
    animation: arrive var(--motion-emphasis) var(--ease-spring) both;
    will-change: transform, opacity;
  }
  .card.leaving {
    animation: leave var(--motion-standard) var(--ease-exit) both;
  }
  header {
    display: flex;
    flex: none;
    align-items: center;
    gap: var(--space-1);
    height: var(--header);
    padding-inline: var(--space-4) var(--space-2);
    border-bottom: var(--border-w) solid var(--border);
    user-select: none;
  }
  .what {
    display: flex;
    flex: 1;
    flex-direction: column;
    min-width: 0;
    line-height: 1.25;
  }
  .title {
    overflow: hidden;
    color: var(--text-primary);
    font-size: var(--text-md);
    font-weight: var(--weight-medium);
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .site {
    display: flex;
    align-items: center;
    gap: 6px;
    overflow: hidden;
    color: var(--text-secondary);
    font-size: var(--text-sm);
    white-space: nowrap;
  }
  .site > span:last-child {
    overflow: hidden;
    text-overflow: ellipsis;
  }
  /* Loading: a quiet pulsing dot before the site. */
  .dot {
    flex: none;
    width: 6px;
    height: 6px;
    border-radius: var(--radius-full);
    background: var(--accent);
    animation: pulse 1s var(--ease-standard) infinite alternate;
  }
  button {
    display: inline-flex;
    flex: none;
    align-items: center;
    justify-content: center;
    gap: 6px;
    height: var(--icon-button);
    padding: 0;
    border: 0;
    border-radius: var(--radius-md);
    background: transparent;
    color: var(--text-secondary);
    font-size: var(--text-sm);
    font-weight: var(--weight-medium);
    white-space: nowrap;
    transition:
      background-color var(--motion-micro) var(--ease-out),
      color var(--motion-micro) var(--ease-out),
      scale var(--motion-standard) var(--ease-spring);
  }
  button.text {
    padding-inline: var(--space-2) 10px;
  }
  button.close {
    width: var(--icon-button);
    margin-inline-start: var(--space-1);
  }
  button:hover {
    background: var(--surface-hover);
    color: var(--text-primary);
    transition-duration: var(--motion-instant), var(--motion-instant), var(--motion-standard);
  }
  button:active {
    background: var(--surface-pressed);
    scale: 0.96;
  }
  button:focus-visible {
    outline-offset: -2px;
  }
  .icon {
    flex: none;
    fill: none;
    stroke: currentColor;
    stroke-width: 1.75;
    stroke-linecap: round;
    stroke-linejoin: round;
  }
  /* Where the page goes (the browser's window covers it once the card has arrived). */
  .body {
    flex: 1;
    min-height: 0;
    background: var(--surface);
  }
  @keyframes fade-in {
    from {
      opacity: 0;
    }
  }
  @keyframes fade-out {
    to {
      opacity: 0;
    }
  }
  @keyframes arrive {
    from {
      opacity: 0;
      transform: translateY(12px) scale(0.94);
    }
  }
  @keyframes leave {
    to {
      opacity: 0;
      transform: translateY(8px) scale(0.96);
    }
  }
  @keyframes pulse {
    from {
      opacity: 0.35;
    }
  }
  @media (prefers-reduced-motion: reduce) {
    .backdrop,
    .card,
    .dot {
      animation: none !important;
    }
  }
  @media (forced-colors: active) {
    .card {
      border: 1px solid CanvasText;
    }
  }
</style>
