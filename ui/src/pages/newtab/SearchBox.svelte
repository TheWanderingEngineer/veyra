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
  .search {
    position: relative;
    width: min(600px, 100%);
  }
  .lead {
    position: absolute;
    z-index: 1;
    inset: 0 auto 0 var(--space-4);
    display: grid;
    place-items: center;
    color: var(--ink-2, var(--text-secondary));
    pointer-events: none;
  }
  input {
    width: 100%;
    height: 48px;
    padding: 0 var(--space-4) 0 46px;
    border: var(--border-w) solid var(--field-border, var(--border-strong));
    border-radius: var(--radius-full);
    background: var(--field-bg, var(--surface));
    color: inherit;
    font-size: var(--text-lg);
    box-shadow: 0 1px 2px rgb(19 18 26 / 0.04), 0 4px 16px rgb(19 18 26 / 0.04);
    transition:
      border-color var(--motion-micro) var(--ease-standard),
      box-shadow var(--motion-standard) var(--ease-standard);
  }
  /* Glass: frosted and translucent over any background. Outline: no fill, a clear border only. */
  .glass input {
    border-color: var(--field-border, color-mix(in oklab, var(--border-strong) 70%, transparent));
    background: var(--field-bg, color-mix(in oklab, var(--surface) 55%, transparent));
    backdrop-filter: blur(18px) saturate(1.4);
    box-shadow: 0 8px 32px rgb(19 18 26 / 0.12), inset 0 1px 0 rgb(255 255 255 / 0.12);
  }
  .outline input {
    border-width: 1.5px;
    border-color: var(--field-hover, var(--border-strong));
    background: transparent;
    box-shadow: none;
  }
  input::placeholder {
    color: var(--ink-2, var(--text-secondary));
  }
  input:hover {
    border-color: var(--field-hover, color-mix(in oklab, var(--accent) 35%, var(--border-strong)));
  }
  input:focus-visible {
    outline: none;
    border-color: var(--field-focus, var(--accent));
    box-shadow: 0 0 0 var(--focus-w) var(--focus-ring);
  }
  input::-webkit-search-cancel-button {
    cursor: pointer;
  }
  .error {
    margin: var(--space-2) 0 0;
    color: var(--ink-warn, var(--warning));
    font-size: var(--text-sm);
  }
</style>
