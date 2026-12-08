<script lang="ts">
  // What a widget shows before it has what it needs (an address, a city): one line and a button to its settings.
  import KIcon from '../KIcon.svelte';
  import type { WidgetType } from '../model';
  let { icon, text, action = 'Set up', onclick }: { icon: WidgetType; text: string; action?: string; onclick: () => void } = $props();
</script>

<div class="setup">
  <span class="glyph"><KIcon name={icon} size={22} /></span>
  <p>{text}</p>
  <button type="button" class="button small" {onclick}>{action}</button>
</div>

<style>
  .setup {
    display: flex;
    flex: 1;
    flex-direction: column;
    align-items: center;
    justify-content: center;
    gap: var(--space-2);
    min-height: 0;
    padding: var(--space-3) var(--space-4);
    text-align: center;
  }
  .glyph {
    display: grid;
    place-items: center;
    width: 40px;
    height: 40px;
    border-radius: 12px;
    background: color-mix(in oklab, var(--accent) 12%, transparent);
    color: var(--accent);
  }
  p {
    max-width: 30ch;
    margin: 0;
    color: var(--text-secondary);
    font-size: var(--text-sm);
  }
  @container (max-height: 150px) {
    .glyph {
      display: none;
    }
  }
</style>
