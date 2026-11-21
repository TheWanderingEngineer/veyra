<script lang="ts">
  import Icon from './Icon.svelte';
  import { onFocusAddress, send, ui } from '../lib/store.svelte';
  import { isHttp, splitUrl } from '../lib/url';
  import type { IconName } from '../lib/icons';

  let input: HTMLInputElement;
  let focused = $state(false);
  /** True while the field holds user edits that differ from the page URL. */
  let dirty = $state(false);
  let draft = $state('');

  const url = $derived(ui.nav.url);
  const value = $derived(dirty ? draft : url);
  const parts = $derived(splitUrl(url));
  /** Unfocused and unedited: show the formatted URL (host emphasized) over a transparent input. */
  const formatted = $derived(!focused && !dirty && url !== '');

  const security: { icon: IconName; label: string; tone: string } = $derived.by(() => {
    if (url === '') return { icon: 'search', label: '', tone: 'neutral' };
    if (ui.nav.secure) return { icon: 'lock', label: 'Connection is secure', tone: 'neutral' };
    if (isHttp(url)) return { icon: 'info', label: 'Not secure', tone: 'warning' };
    return { icon: 'info', label: 'Page info', tone: 'neutral' };
  });

  // Edits belong to the tab they were typed in; switching tabs discards them.
  let lastActiveId = ui.activeId;
  $effect(() => {
    if (ui.activeId !== lastActiveId) {
      lastActiveId = ui.activeId;
      dirty = false;
    }
  });

  export function focus(): void {
    input.focus();
    input.select();
  }

  $effect(() => onFocusAddress(focus));

  function onGlobalKeydown(e: KeyboardEvent): void {
    const key = e.key.toLowerCase();
    // Ctrl/Cmd+L (and Alt+D on Windows). When a web page has focus, the native side sends focusAddress instead.
    if ((key === 'l' && (e.ctrlKey || e.metaKey) && !e.altKey && !e.shiftKey) || (key === 'd' && e.altKey && !e.ctrlKey && !e.metaKey)) {
      e.preventDefault();
      focus();
    }
  }

  function onKeydown(e: KeyboardEvent): void {
    if (e.isComposing) return;
    if (e.key === 'Enter') {
      e.preventDefault();
      const text = input.value;
      if (text.trim() === '') return;
      // Raw text: the browser process decides between URL and search (OMN-001/OMN-015).
      send('nav.go', { text });
      dirty = false;
      input.blur();
    } else if (e.key === 'Escape') {
      e.preventDefault();
      if (dirty || input.value !== url) {
        dirty = false;
        input.value = url;
        input.select();
      } else {
        input.blur();
      }
    }
  }

  function onMousedown(e: MouseEvent): void {
    // First click selects everything (like other browsers); later clicks place the caret.
    if (!focused && e.button === 0) {
      e.preventDefault();
      focus();
    }
  }
</script>

<svelte:window onkeydown={onGlobalKeydown} />

<div class="field" class:focused>
  <span class="security {security.tone}" role={security.label ? 'img' : undefined} aria-label={security.label || undefined} title={security.label || undefined}>
    <Icon name={security.icon} size={14} />
  </span>
  <div class="text">
    <input
      bind:this={input}
      class:masked={formatted}
      type="text"
      {value}
      placeholder="Search or enter address"
      aria-label="Address and search bar"
      autocomplete="off"
      autocapitalize="off"
      spellcheck="false"
      enterkeyhint="go"
      onfocus={() => {
        focused = true;
        input.select();
      }}
      onblur={() => (focused = false)}
      onmousedown={onMousedown}
      oninput={() => {
        draft = input.value;
        dirty = true;
      }}
      onkeydown={onKeydown}
    />
    {#if formatted}
      <div class="display" aria-hidden="true">
        {#if parts.host}<span class="host">{parts.host}</span><span class="rest">{parts.rest}</span>{:else}<span class="host">{parts.rest}</span>{/if}
      </div>
    {/if}
  </div>
</div>

<style>
  .field {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    height: var(--control-h);
    margin: 0 var(--space-2) var(--space-2);
    padding: 0 var(--space-2) 0 10px;
    border-radius: var(--radius-lg);
    background: var(--surface-hover);
    box-shadow: inset 0 0 0 var(--border-w) transparent;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      box-shadow var(--motion-micro) var(--ease-standard);
  }
  .field:hover:not(.focused) {
    background: var(--surface-pressed);
  }
  .field.focused {
    background: var(--surface);
    box-shadow:
      inset 0 0 0 var(--border-w) var(--border-strong),
      0 0 0 var(--focus-w) var(--focus-ring);
  }

  .security {
    display: grid;
    place-items: center;
    flex: none;
    color: var(--text-secondary);
  }
  .security.warning {
    color: var(--warning);
  }

  .text {
    position: relative;
    flex: 1;
    min-width: 0;
    height: 100%;
  }

  input {
    width: 100%;
    height: 100%;
    padding: 0;
    border: 0;
    outline: none;
    background: transparent;
    font-size: var(--text-md);
    user-select: text;
    cursor: text;
  }
  input::placeholder {
    color: var(--text-secondary);
    opacity: 1;
  }
  input::selection {
    background: color-mix(in oklab, var(--accent) 28%, transparent);
  }
  input.masked {
    color: transparent;
  }

  .display {
    position: absolute;
    inset: 0;
    display: flex;
    align-items: center;
    pointer-events: none;
    white-space: nowrap;
    overflow: hidden;
    font-size: var(--text-md);
  }
  .display .host {
    flex: none;
    max-width: 100%;
    overflow: hidden;
    text-overflow: ellipsis;
    color: var(--text-primary);
  }
  .display .rest {
    min-width: 0;
    overflow: hidden;
    text-overflow: ellipsis;
    color: var(--text-secondary);
  }
</style>
