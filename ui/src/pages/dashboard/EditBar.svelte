<script lang="ts">
  // A widget's controls in edit mode (WRK-005): the grip, its name, Settings, Remove and the resize corner. A lazy
  // chunk, loaded with edit mode.
  import WIcon from './WIcon.svelte';

  let {
    label,
    known,
    narrow,
    onsettings,
    onremove,
    onresize,
  }: { label: string; known: boolean; narrow: boolean; onsettings: () => void; onremove: () => void; onresize: (e: PointerEvent) => void } = $props();
</script>

<div class="bar">
  {#if !narrow}<span class="grip" aria-hidden="true"><WIcon name="grip" size={16} /></span>{/if}
  <span class="name" dir="auto">{label}</span>
  {#if known}
    <button type="button" class="tool" aria-label="Settings for {label}" title="Settings" onclick={onsettings}><WIcon name="settings" size={16} /></button>
  {/if}
  <button type="button" class="tool danger" aria-label="Remove {label}" title="Remove" onclick={onremove}><WIcon name="close" size={16} /></button>
</div>
{#if !narrow}
  <div class="resize" aria-hidden="true" data-nodrag onpointerdown={onresize}></div>
{/if}

<style>
  .bar {
    position: absolute;
    inset: 0 0 auto;
    display: flex;
    align-items: center;
    gap: var(--space-1);
    padding-block: 6px;
    padding-inline: 10px 6px;
    background: linear-gradient(to bottom, var(--surface) 55%, transparent);
  }
  .grip {
    color: var(--text-tertiary);
  }
  .name {
    flex: 1;
    min-width: 0;
    overflow: hidden;
    font-size: var(--text-sm);
    font-weight: var(--weight-medium);
    white-space: nowrap;
    text-overflow: ellipsis;
  }
  .tool {
    display: grid;
    place-items: center;
    width: 28px;
    height: 28px;
    padding: 0;
    border: 0;
    border-radius: var(--radius-md);
    background: var(--surface-raised);
    box-shadow: inset 0 0 0 var(--border-w) var(--border);
    color: var(--text-secondary);
    cursor: pointer;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      color var(--motion-micro) var(--ease-standard);
  }
  .tool:hover {
    background: var(--surface-hover);
    color: var(--text-primary);
  }
  .tool.danger:hover {
    color: var(--danger);
  }
  .resize {
    position: absolute;
    inset-inline-end: 0;
    bottom: 0;
    width: 22px;
    height: 22px;
    cursor: nwse-resize;
    touch-action: none;
  }
  :global([dir='rtl']) .resize {
    cursor: nesw-resize;
  }
  .resize::after {
    content: '';
    position: absolute;
    inset-inline-end: 6px;
    bottom: 6px;
    width: 8px;
    height: 8px;
    border-inline-end: 2px solid color-mix(in oklab, var(--accent) 70%, var(--text-tertiary));
    border-bottom: 2px solid color-mix(in oklab, var(--accent) 70%, var(--text-tertiary));
    border-end-end-radius: 3px;
  }
</style>
