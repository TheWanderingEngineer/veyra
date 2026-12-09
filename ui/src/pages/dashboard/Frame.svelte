<script lang="ts">
  // One widget's card (WRK-005): loads the kind's component (a lazy chunk) behind a skeleton of the same size, so
  // nothing jumps. View mode: the widget works as usual and a settings button shows on hover / focus. Edit mode: the
  // content is inert, the whole card drags, the corner resizes, the bar has Settings and Remove.
  import type { Component } from 'svelte';
  import WIcon from './WIcon.svelte';
  import { isWidgetType, SPECS, type Cfg, type Widget } from './model';
  import { loadWidget, type WidgetProps } from './widgets';

  let {
    widget,
    editing,
    narrow,
    ondown,
    onresize,
    onkey,
    onremove,
    onsettings,
    update,
    setCache,
  }: {
    widget: Widget;
    editing: boolean;
    narrow: boolean;
    ondown: (e: PointerEvent) => void;
    onresize: (e: PointerEvent) => void;
    onkey: (e: KeyboardEvent) => void;
    onremove: () => void;
    onsettings: () => void;
    update: (patch: Cfg, undo?: boolean) => void;
    setCache: (patch: Cfg) => void;
  } = $props();

  const known = $derived(isWidgetType(widget.type));
  const name = $derived(isWidgetType(widget.type) ? SPECS[widget.type].name : 'Widget');
  const label = $derived(widget.title || name);
  let View = $state.raw<Component<WidgetProps> | null>(null);
  let failed = $state(false);

  $effect(() => {
    const t = widget.type;
    if (!isWidgetType(t)) return;
    let live = true;
    loadWidget(t)
      .then((c) => live && (View = c))
      .catch(() => live && (failed = true));
    return () => (live = false);
  });

  // The edit-mode controls (EditBar.svelte, lazy): loaded the first time edit mode starts.
  let Bar = $state.raw<Component<any> | null>(barLoaded); // eslint-disable-line @typescript-eslint/no-explicit-any
  $effect(() => {
    if (editing && !Bar) void loadBar().then((c) => (Bar = c));
  });
</script>

<script lang="ts" module>
  import type { Component as C } from 'svelte';
  let barLoaded: C<any> | null = null; // eslint-disable-line @typescript-eslint/no-explicit-any
  let barPromise: Promise<C<any>> | null = null; // eslint-disable-line @typescript-eslint/no-explicit-any
  function loadBar() {
    barPromise ??= import('./EditBar.svelte').then((m) => (barLoaded = m.default));
    return barPromise;
  }
</script>

<!-- svelte-ignore a11y_no_noninteractive_tabindex, a11y_no_noninteractive_element_interactions -->
<article
  class="card lg frame"
  class:editing
  tabindex={editing ? 0 : -1}
  aria-label={editing ? `${label}. Arrow keys move, Shift and arrow keys resize, Delete removes, Enter opens its settings` : label}
  aria-roledescription="widget"
  onpointerdown={ondown}
  onkeydown={onkey}
>
  <div class="body" inert={editing}>
    {#if !known}
      <div class="note">This widget needs a newer version of Veyra.</div>
    {:else if failed}
      <div class="note">This widget could not load. Reload the page to try again.</div>
    {:else if View}
      <View {widget} {editing} {update} {setCache} openSettings={onsettings} />
    {:else}
      <div class="skeleton" aria-hidden="true"><span></span><span></span><span></span></div>
    {/if}
  </div>
  {#if editing}
    {#if Bar}<Bar {label} {known} {narrow} {onsettings} {onremove} {onresize} />{/if}
  {:else if known}
    <button type="button" class="tool gear" aria-label="Settings for {label}" title="Settings" onclick={onsettings}><WIcon name="settings" size={15} /></button>
  {/if}
</article>

<style>
  .frame {
    position: relative;
    display: flex;
    flex-direction: column;
    width: 100%;
    height: 100%;
    overflow: hidden;
    container-type: size;
    transition:
      box-shadow var(--motion-standard) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  .body {
    flex: 1;
    min-height: 0;
    display: flex;
    flex-direction: column;
  }
  .note {
    margin: auto;
    padding: var(--space-4);
    color: var(--text-secondary);
    font-size: var(--text-sm);
    text-align: center;
  }
  .skeleton {
    display: grid;
    gap: 10px;
    padding: var(--space-4);
  }
  .skeleton span {
    height: 12px;
    border-radius: 6px;
    background: var(--skeleton);
    animation: shimmer 1.4s ease-in-out infinite;
  }
  .skeleton span:first-child {
    width: 40%;
  }
  .skeleton span:last-child {
    width: 70%;
  }
  @keyframes shimmer {
    50% {
      opacity: 0.45;
    }
  }

  /* Edit mode: a quiet dashed rim, the whole card is the handle. */
  .editing {
    cursor: grab;
    box-shadow:
      var(--rim),
      inset 0 0 0 1.5px color-mix(in oklab, var(--accent) 38%, var(--border)),
      0 1px 2px light-dark(rgb(19 18 26 / 0.04), rgb(0 0 0 / 0.2));
  }
  .editing .body {
    opacity: 0.72;
    filter: saturate(0.85);
  }
  :global(.cell.own) .frame {
    cursor: grabbing;
    scale: 1.015;
    box-shadow: var(--rim), inset 0 0 0 1.5px var(--accent), var(--shadow-popover);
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
      color var(--motion-micro) var(--ease-standard),
      opacity var(--motion-micro) var(--ease-standard);
  }
  .tool:hover {
    background: var(--surface-hover);
    color: var(--text-primary);
  }
  /* View mode: the settings button appears on hover or when the card has the focus. */
  .gear {
    position: absolute;
    top: 8px;
    inset-inline-end: 8px;
    opacity: 0;
  }
  .frame:hover .gear,
  .frame:focus-within .gear {
    opacity: 1;
  }
  @media (prefers-reduced-motion: reduce) {
    .skeleton span {
      animation: none;
    }
  }
</style>
