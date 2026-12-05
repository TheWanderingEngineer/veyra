<script lang="ts">
  // Centered search box (NTP-003 style 1). Never autofocused: NTP-002 puts focus in the sidebar address field.
  // The browser decides whether the text is a URL or a search (nav.go, same resolution as the address bar).
  import { call, errorText } from './api';
  import type { SearchBoxStyle } from './config';
  import Glyph from './Glyph.svelte';

  let { variant = 'solid' }: { variant?: SearchBoxStyle } = $props();

  let text = $state('');
  let error = $state('');

  async function submit(event: SubmitEvent) {
    event.preventDefault();
    const value = text.trim();
    if (!value) return;
    error = '';
    try {
      await call('nav.go', { text: value.slice(0, 8192) });
    } catch (e) {
      error = errorText(e);
    }
  }
</script>

<form class="search {variant}" role="search" onsubmit={submit}>
  <span class="lead"><Glyph name="search" size={18} /></span>
  <input
    bind:value={text}
    type="search"
    name="q"
    placeholder="Search the web or enter an address"
    aria-label="Search the web or enter an address"
    autocomplete="off"
    spellcheck="false"
    enterkeyhint="go"
    maxlength="8192"
    oninput={() => (error = '')}
  />
</form>
{#if error}<p class="error" role="alert">Could not open that: {error}</p>{/if}

<style>
  /* A sheet on the window (solid: 14 px corners), a frosted pill (glass) or a line (outline); over a background the
     fill and ring come from the page's ink variables (NewTab.svelte). Above it, a quiet Fold mark drawn in CSS (the
     bars of FoldMark.svelte as two clipped layers). The ambient shadow sits on the form: the finishes replace the
     field's own. */
  .search {
    --r: var(--radius-xl);
    position: relative;
    width: min(616px, 100%);
    margin-top: 50px;
    border-radius: var(--r);
  }
  .search::before,
  .search::after {
    content: '';
    position: absolute;
    bottom: calc(100% + 22px);
    left: calc(50% - 15px);
    width: 30px;
    height: 26px;
    background: var(--fold-front);
    clip-path: polygon(0 0, 28.7% 0, 64.3% 100%, 35.6% 100%);
  }
  .search::after {
    background: var(--fold-back);
    clip-path: polygon(71.3% 0, 100% 0, 66.9% 93%, 52.5% 52.7%);
  }
  .solid {
    box-shadow: 0 8px 24px -10px light-dark(rgb(19 18 26 / 0.16), rgb(0 0 0 / 0.5));
  }
  .glass {
    --r: var(--radius-full);
  }
  .lead {
    position: absolute;
    z-index: 1;
    inset: 0 auto 0 18px;
    display: grid;
    place-items: center;
    color: var(--ink-2);
    pointer-events: none;
    transition: color var(--t);
  }
  .search:focus-within .lead {
    color: var(--ink);
  }
  input {
    width: 100%;
    height: 52px;
    padding: 0 var(--space-5) 0 48px;
    border: var(--border-w) solid var(--field-border);
    border-radius: var(--r);
    background: var(--field-bg);
    color: inherit;
    font-size: var(--text-lg);
    box-shadow: var(--rim), 0 1px 2px light-dark(rgb(19 18 26 / 0.06), rgb(0 0 0 / 0.3));
    transition:
      border-color var(--t),
      box-shadow var(--t);
  }
  .glass input {
    background: var(--field-bg, color-mix(in oklab, var(--surface) 60%, transparent));
    backdrop-filter: blur(18px) saturate(1.4);
    box-shadow: inset 0 1px 0 rgb(255 255 255 / 0.14), 0 10px 32px -12px rgb(0 0 0 / 0.3);
  }
  .outline input {
    border: 1.5px solid var(--field-hover);
    background: transparent;
    box-shadow: none;
  }
  input::placeholder {
    color: var(--ink-2);
  }
  input:hover {
    border-color: var(--field-hover);
  }
  /* Focus: the accent ring (1.5 px) and a soft halo. */
  input:focus-visible {
    outline: none;
    border-color: var(--ring);
    box-shadow:
      0 0 0 0.5px var(--ring),
      0 0 0 4px color-mix(in oklab, var(--ring) 24%, transparent);
  }
  input::-webkit-search-cancel-button {
    width: 16px;
    height: 16px;
    margin-left: var(--space-2);
    background: var(--ink-2);
    mask: url("data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 16 16'%3E%3Cpath d='M4.5 4.5l7 7m0-7-7 7' stroke='%23000' stroke-width='1.75' stroke-linecap='round'/%3E%3C/svg%3E");
    appearance: none;
    cursor: pointer;
  }
  .error {
    margin: var(--space-2) 0 0;
    color: var(--ink-warn, var(--warning));
    font-size: var(--text-sm);
  }
</style>
