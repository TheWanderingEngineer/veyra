<script lang="ts" module>
  import type { Shortcut, Site } from './api';

  export type TileItem =
    | { kind: 'shortcut'; key: string; shortcut: Shortcut; index: number }
    | { kind: 'site'; key: string; site: Site }
    | { kind: 'add'; key: string };
</script>

<script lang="ts">
  // Tile grid: pinned shortcuts, then most-visited sites, then an "Add shortcut" tile. Letter placeholders
  // only (no favicons yet). Each tile is a real link for semantics, but opening goes through the bridge:
  // click = this tab, middle-click or Ctrl/Cmd+click = background tab. Shortcuts reorder by drag and drop or
  // with the tile menu (keyboard).
  import { tick } from 'svelte';
  import { label, monogram, tint } from './api';
  import Glyph, { type GlyphName } from './Glyph.svelte';

  let {
    tiles,
    density,
    shape = 'rounded',
    labels = true,
    shortcutCount,
    onOpen,
    onAdd,
    onEdit,
    onRemove,
    onMove,
    onPin,
  }: {
    tiles: TileItem[];
    density: 'comfortable' | 'compact';
    shape?: 'rounded' | 'square' | 'circle';
    labels?: boolean;
    shortcutCount: number;
    onOpen: (url: string, background: boolean) => void;
    onAdd: () => void;
    onEdit: (s: Shortcut) => void;
    onRemove: (s: Shortcut) => void;
    onMove: (s: Shortcut, index: number) => void;
    onPin: (s: Site) => void;
  } = $props();

  interface MenuItem {
    label: string;
    icon: GlyphName;
    run: () => void;
    disabled?: boolean;
  }

  let menuKey: string | null = $state(null);
  let menuEl: HTMLElement | undefined = $state();
  let dragKey: string | null = $state(null);
  let dropKey: string | null = $state(null);

  function itemsFor(t: TileItem): MenuItem[] {
    if (t.kind === 'shortcut') {
      const s = t.shortcut;
      return [
        { label: 'Edit…', icon: 'edit', run: () => onEdit(s) },
        { label: 'Move left', icon: 'left', run: () => onMove(s, t.index - 1), disabled: t.index === 0 },
        {
          label: 'Move right',
          icon: 'right',
          run: () => onMove(s, t.index + 1),
          disabled: t.index >= shortcutCount - 1,
        },
        { label: 'Remove', icon: 'remove', run: () => onRemove(s) },
      ];
    }
    if (t.kind === 'site') return [{ label: 'Pin as shortcut', icon: 'pin', run: () => onPin(t.site) }];
    return [];
  }

  async function openMenu(key: string) {
    menuKey = menuKey === key ? null : key;
    await tick();
    menuEl?.querySelector<HTMLButtonElement>('button:not(:disabled)')?.focus();
  }

  function closeMenu(refocus: boolean) {
    const key = menuKey;
    menuKey = null;
    if (refocus && key) document.getElementById(`more-${key}`)?.focus();
  }

  function menuKeydown(event: KeyboardEvent) {
    const buttons = [...(menuEl?.querySelectorAll<HTMLButtonElement>('button:not(:disabled)') ?? [])];
    const i = buttons.indexOf(document.activeElement as HTMLButtonElement);
    if (event.key === 'Escape') {
      event.preventDefault();
      closeMenu(true);
    } else if (event.key === 'ArrowDown' || event.key === 'ArrowUp') {
      event.preventDefault();
      const step = event.key === 'ArrowDown' ? 1 : -1;
      buttons[(i + step + buttons.length) % buttons.length]?.focus();
    } else if (event.key === 'Tab') {
      closeMenu(false);
    }
  }

  function menuFocusOut(event: FocusEvent) {
    const next = event.relatedTarget as Node | null;
    if (!next || !menuEl?.contains(next)) {
      // Clicking the trigger again toggles via openMenu; anything else closes.
      if (!(next instanceof HTMLElement && next.id === `more-${menuKey}`)) menuKey = null;
    }
  }

  function linkClick(event: MouseEvent, url: string) {
    event.preventDefault();
    onOpen(url, event.ctrlKey || event.metaKey || event.shiftKey);
  }

  function linkAuxClick(event: MouseEvent, url: string) {
    if (event.button !== 1) return;
    event.preventDefault();
    onOpen(url, true);
  }

  function dragStart(event: DragEvent, t: TileItem) {
    if (t.kind !== 'shortcut' || !event.dataTransfer) return;
    dragKey = t.key;
    event.dataTransfer.effectAllowed = 'move';
    // A private type: dropping a tile anywhere else (e.g. the address field) carries no URL text.
    event.dataTransfer.setData('application/x-veyra-tile', t.key);
  }

  function dragOver(event: DragEvent, t: TileItem) {
    if (!dragKey || t.kind !== 'shortcut') return;
    event.preventDefault();
    if (event.dataTransfer) event.dataTransfer.dropEffect = 'move';
    dropKey = t.key;
  }

  function drop(event: DragEvent, t: TileItem) {
    event.preventDefault();
    const from = tiles.find((x) => x.key === dragKey);
    if (from?.kind === 'shortcut' && t.kind === 'shortcut' && from.key !== t.key) onMove(from.shortcut, t.index);
    dragKey = dropKey = null;
  }
</script>

<svelte:window onpointerdown={(e) => menuKey && !menuEl?.contains(e.target as Node) && !(e.target as Element).closest?.('.more') && (menuKey = null)} />

<ul class="tiles {density} shape-{shape}" class:no-labels={!labels} aria-label="Shortcuts">
  {#each tiles as t (t.key)}
    <li
      class="tile"
      class:dragging={dragKey === t.key}
      class:drop={dropKey === t.key && dragKey !== t.key}
      ondragover={(e) => dragOver(e, t)}
      ondragleave={() => dropKey === t.key && (dropKey = null)}
      ondrop={(e) => drop(e, t)}
    >
      {#if t.kind === 'add'}
        <button type="button" class="link" onclick={onAdd}>
          <span class="chip add" aria-hidden="true"><Glyph name="plus" size={20} /></span>
          <span class="name">Add shortcut</span>
        </button>
      {:else}
        {@const item = t.kind === 'shortcut' ? t.shortcut : t.site}
        {@const text = label(item.title, item.url)}
        <a
          class="link"
          href={item.url}
          title={`${text}\n${item.url}`}
          draggable={t.kind === 'shortcut'}
          onclick={(e) => linkClick(e, item.url)}
          onauxclick={(e) => linkAuxClick(e, item.url)}
          onmousedown={(e) => e.button === 1 && e.preventDefault()}
          ondragstart={(e) => dragStart(e, t)}
          ondragend={() => (dragKey = dropKey = null)}
        >
          <span class="chip mono-{tint(item.url)}" aria-hidden="true">{monogram(item.title, item.url)}</span>
          <span class="name">{text}</span>
          {#if t.kind === 'site'}<span class="sr-only">(most visited)</span>{/if}
        </a>
        <button
          type="button"
          class="more"
          class:open={menuKey === t.key}
          id="more-{t.key}"
          aria-label="Options for {text}"
          aria-haspopup="menu"
          aria-expanded={menuKey === t.key}
          onclick={() => openMenu(t.key)}
        >
          <Glyph name="more" size={16} />
        </button>
        {#if menuKey === t.key}
          <div
            class="menu"
            role="menu"
            tabindex="-1"
            aria-label="Options for {text}"
            bind:this={menuEl}
            onkeydown={menuKeydown}
            onfocusout={menuFocusOut}
          >
            {#each itemsFor(t) as m (m.label)}
              <button
                type="button"
                role="menuitem"
                disabled={m.disabled}
                onclick={() => {
                  closeMenu(false);
                  m.run();
                }}
              >
                <Glyph name={m.icon} size={14} />{m.label}
              </button>
            {/each}
          </div>
        {/if}
      {/if}
    </li>
  {/each}
</ul>

<style>
  /* Icon chips with concentric corners: the tile's corner is the chip's plus the padding above it (capped, so a
     round chip keeps a soft tile). Hover: a wash at once and a 2 % lift; press: a small squeeze. */
  .tiles {
    --tile-w: 96px;
    --chip: 48px;
    --pad: 10px;
    --gap: var(--space-2);
    --per-row: 6;
    --chip-r: calc(var(--chip) * 0.27);
    display: flex;
    flex-wrap: wrap;
    justify-content: center;
    gap: var(--gap);
    width: min(100%, calc(var(--per-row) * (var(--tile-w) + var(--gap))));
    margin: 0;
    padding: 0;
    list-style: none;
  }
  .tiles.compact {
    --tile-w: 76px;
    --chip: 36px;
    --pad: 8px;
    --gap: var(--space-1);
    --per-row: 8;
  }
  .shape-square {
    --chip-r: calc(var(--chip) * 0.14);
  }
  .shape-circle {
    --chip-r: calc(var(--chip) / 2);
  }
  .tile {
    position: relative;
    width: var(--tile-w);
    border-radius: min(calc(var(--chip-r) + var(--pad)), 22px);
    transition:
      background-color var(--t),
      scale var(--s),
      opacity var(--t);
  }
  .tile:hover,
  .tile:focus-within {
    background-color: var(--tile-hover);
    transition-duration: var(--motion-instant), var(--motion-standard), var(--motion-micro);
  }
  .tile:hover:not(:has(.menu)) {
    scale: 1.02;
  }
  .tile:has(.link:active) {
    scale: 0.97;
  }
  /* Drag to reorder: the picked tile sinks back, the place it would land is ringed. */
  .tile.dragging {
    opacity: 0.4;
    scale: 0.94;
  }
  .tile.drop {
    background-color: var(--tile-hover, var(--accent-soft));
    box-shadow: inset 0 0 0 1.5px var(--ring, var(--accent));
    scale: 1.04;
  }
  .link {
    display: grid;
    justify-items: center;
    gap: 7px;
    width: 100%;
    padding: var(--pad) var(--space-1) var(--space-2);
    border: 0;
    border-radius: inherit;
    background: none;
    color: inherit;
    text-decoration: none;
    cursor: pointer;
  }
  .chip {
    display: grid;
    place-items: center;
    width: var(--chip);
    height: var(--chip);
    border-radius: var(--chip-r);
    font-size: calc(var(--chip) * 0.4);
    font-weight: var(--weight-semibold);
    line-height: 1;
    box-shadow: inset 0 0 0 1px var(--border), 0 1px 2px rgb(19 18 26 / 0.06);
  }
  /* Add shortcut: an empty slot, quiet until hovered. */
  .chip.add {
    color: var(--ink-2);
    box-shadow: inset 0 0 0 1px var(--field-border);
  }
  .name {
    max-width: 100%;
    overflow: hidden;
    color: var(--ink-2);
    font-size: var(--text-sm);
    white-space: nowrap;
    text-overflow: ellipsis;
    text-shadow: var(--ink-shadow, none);
    transition: color var(--t);
  }
  .tile:is(:hover, :focus-within) .name {
    color: inherit;
  }
  .compact .name {
    font-size: var(--text-xs);
  }
  /* Labels off: the name stays for screen readers (and in the tooltip), the tile shrinks to its icon. */
  .no-labels .name {
    position: absolute;
    width: 1px;
    height: 1px;
    clip-path: inset(50%);
  }
  .no-labels .link {
    padding-bottom: var(--pad);
  }
  /* 24 px in the tile's corner: it clears the centred icon (96 px tile, 48 px icon; compact 76 / 36). */
  .more {
    position: absolute;
    top: 3px;
    right: 3px;
    display: grid;
    place-items: center;
    width: 24px;
    height: 24px;
    padding: 0;
    border: 0;
    border-radius: var(--radius-full);
    background: none;
    color: var(--ink-2);
    cursor: pointer;
    opacity: 0;
    transition: opacity var(--t);
  }
  .tile:is(:hover, :focus-within) .more,
  .more.open {
    opacity: 1;
  }
  .more:hover,
  .more.open {
    background: var(--tile-hover);
    color: inherit;
  }
  .menu {
    position: absolute;
    z-index: 5;
    top: 30px;
    right: 0;
    min-width: 176px;
    padding: var(--space-1);
    border: var(--border-w) solid transparent;
    border-radius: var(--radius-lg);
    background: var(--surface-raised);
    color: var(--text-primary);
    box-shadow: var(--rim), var(--shadow-popover);
    transform-origin: 100% 0;
  }
  .menu button {
    display: flex;
    align-items: center;
    gap: 10px;
    width: 100%;
    height: 30px;
    padding: 0 var(--space-2);
    border: 0;
    border-radius: var(--radius-md);
    background: none;
    color: inherit;
    font-size: var(--text-md);
    text-align: left;
    cursor: pointer;
  }
  .menu button:not(:disabled) :global(svg) {
    color: var(--text-secondary);
  }
  .menu button:is(:hover, :focus-visible):not(:disabled) {
    background: var(--surface-hover);
  }
  .menu button:focus-visible {
    outline-offset: -2px;
  }
  .menu button:disabled {
    color: var(--text-disabled);
    cursor: default;
  }
</style>
