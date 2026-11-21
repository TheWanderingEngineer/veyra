<script lang="ts">
  // Centered search box (NTP-003 style 1). Never autofocused: NTP-002 puts focus in the sidebar address field.
  // The browser decides whether the text is a URL or a search (nav.go, same resolution as the address bar).
  import { call, errorText } from './api';
  import Glyph from './Glyph.svelte';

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

<form class="search" role="search" onsubmit={submit}>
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
    font-size: 15px;
    box-shadow: 0 1px 2px rgb(19 18 26 / 0.04), 0 4px 16px rgb(19 18 26 / 0.04);
    transition:
      border-color var(--motion-micro) var(--ease-standard),
      box-shadow var(--motion-standard) var(--ease-standard);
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
    box-shadow: 0 0 0 3px color-mix(in oklab, var(--focus-ring) 28%, transparent);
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
