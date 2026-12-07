<script lang="ts">
  // "Best matches" on top of the Settings search results (UI-023, lazy: searchPlus.ts): what intent search found for
  // the query in plain words ("make text bigger", "الوضع الليلي"). A row jumps to its setting (veyra://settings/#<row>:
  // the section opens, the row scrolls into view and flashes); an action runs (commands.runPage, docs/bridge/settings.md).
  import { api } from './api';
  import { say } from './say';
  import { SECTIONS } from './sections';
  import type { Hit } from '../../lib/intent/engine';

  let { hits, onJump }: { hits: Hit[]; onJump: () => void } = $props();

  const iconOf = (h: Hit) => {
    const id = h.target.slice(h.target.indexOf(':') + 1);
    return SECTIONS.find((s) => s.id === id || s.entries?.some((e) => e.id === id))?.icon ?? 'M13 3L5 14h6l-1 7 8-11h-6l1-7z';
  };
  const isAction = (h: Hit) => h.target.startsWith('cmd:');

  async function go(h: Hit) {
    const id = h.target.slice(h.target.indexOf(':') + 1);
    if (isAction(h)) {
      try {
        await api.call('commands.runPage', { id });
      } catch (e) {
        say(`Could not run “${h.label}”: ${e instanceof Error ? e.message : String(e)}`, true);
      }
      return;
    }
    onJump();
    // The same row again: hashchange does not fire, so the page is told (it scrolls and flashes the row again).
    if (location.hash === `#${id}`) dispatchEvent(new HashChangeEvent('hashchange'));
    else location.hash = id;
  }
</script>

{#if hits.length}
  <section class="best" aria-labelledby="best-title">
    <h3 id="best-title">Best matches</h3>
    <div class="card">
      {#each hits as h (h.target)}
        <button class="row hit" type="button" data-target={h.target} onclick={() => go(h)}>
          <span class="mark" aria-hidden="true">
            <svg class="icon" width="16" height="16" viewBox="0 0 24 24" focusable="false"><path d={iconOf(h)} /></svg>
          </span>
          <span class="text">
            <span class="label">{isAction(h) && h.detail === 'Pages' ? `Open ${h.label}` : h.label}</span>
            <span class="hint">{isAction(h) ? `Action · ${h.detail}` : h.detail}</span>
          </span>
          <span class="go" aria-hidden="true">{isAction(h) ? 'Run' : 'Go to'}</span>
        </button>
      {/each}
    </div>
  </section>
{/if}

<style>
  .best {
    margin-bottom: 40px;
  }
  .best h3 {
    margin-top: 0;
  }
  .hit {
    width: 100%;
    min-height: 52px;
    border: 0;
    background-color: transparent;
    color: inherit;
    text-align: start;
    cursor: pointer;
    transition: background-color var(--motion-micro) var(--ease-out);
  }
  .hit:hover {
    background-color: var(--surface-hover);
  }
  .hit:focus-visible {
    outline: none;
    box-shadow: inset 0 0 0 var(--focus-w) var(--focus-ring);
  }
  .mark {
    display: grid;
    flex: none;
    place-items: center;
    width: 28px;
    height: 28px;
    border-radius: var(--radius-md);
    background: var(--tab-active);
    box-shadow: var(--rim), var(--shadow-1);
    color: var(--accent);
  }
  .go {
    flex: none;
    color: var(--accent);
    font-size: var(--text-sm);
    font-weight: var(--weight-medium);
  }
  @media (prefers-reduced-motion: reduce) {
    .hit {
      transition: none;
    }
  }
  @media (forced-colors: active) {
    .hit:focus-visible {
      outline: 2px solid Highlight;
    }
  }
</style>
