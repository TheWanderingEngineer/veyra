<script lang="ts">
  // A tab group's header row and the look of its block (GRP-001/002), loaded by TabList once the window has a group
  // (lazy chunk: keeps the sidebar's eager JS and CSS within budget). The header is a tree item (level 1,
  // aria-expanded) with the collapse chevron, the name (or, after F2, an inline name field), the tab count in the
  // group color, a speaker while a collapsed group plays sound, and on hover or focus two actions: a new tab in the
  // group and the group menu. Clicks, the menu, Up/Down/Home/End and drag and drop are TabList's (delegated, by
  // data-key / data-act); the tree keys are here: Right expands (on an expanded header: to its first tab), Left
  // collapses, F2 renames (Enter or leaving the field keeps the name, Esc cancels).
  import { tick } from 'svelte';
  import Icon from './Icon.svelte';
  import { send, ui } from '../lib/store.svelte';
  import type { TabGroup } from '../lib/types';
  import { mirrorStatus } from './sharedgroups/mirror.svelte';
  import { NO_MIRROR, markText } from './sharedgroups/model';

  let { group, count, name, focusable }: { group: TabGroup; count: number; name: string; focusable: boolean } = $props();

  // Mirrored on all devices (docs/bridge/sharedgroups.md): a mark after the name, dimmed while sync is off for it.
  const mirror = $derived(group.mirrored ? mirrorStatus() : NO_MIRROR);
  const mirrorText = $derived(group.mirrored ? markText(mirror) : '');

  let el: HTMLDivElement | undefined = $state();
  let editing = $state(false);
  const tabsText = $derived(`${count} ${count === 1 ? 'tab' : 'tabs'}`);
  const audible = $derived(group.collapsed && ui.tabs.some((t) => t.group === group.id && t.audible && !t.muted));

  function onKeydown(e: KeyboardEvent): void {
    if (e.target !== el) return;
    if (e.key === 'F2') editing = true;
    else if (e.key === 'ArrowRight' && !group.collapsed) {
      el.closest('.row')?.nextElementSibling?.querySelector<HTMLElement>('[data-key^="t"]')?.focus();
    } else if (e.key === 'ArrowRight' || e.key === 'ArrowLeft') {
      if (group.collapsed === (e.key === 'ArrowRight')) send('groups.update', { id: group.id, collapsed: !group.collapsed });
    } else return;
    e.preventDefault();
  }

  // One answer per edit: Enter or a blur keep the text, Esc the old name; the focus goes back to the header.
  // (An effect, not an action: the action helper would land in the sidebar's eager chunk.)
  let input: HTMLInputElement | undefined = $state();
  $effect(() => {
    if (input) field(input);
  });
  function field(input: HTMLInputElement) {
    let done = false;
    const finish = (value: string | null) => {
      if (done) return;
      done = true;
      editing = false;
      if (value !== null && value.trim() !== group.title) send('groups.update', { id: group.id, title: value });
      void tick().then(() => el?.focus());
    };
    input.focus();
    input.select();
    input.onkeydown = (e) => {
      if (e.key !== 'Enter' && e.key !== 'Escape') return;
      e.preventDefault();
      finish(e.key === 'Enter' ? input.value : null);
    };
    input.onblur = () => finish(input.value);
  }
</script>

<div
  bind:this={el}
  class="tab head"
  role="treeitem"
  data-key="g{group.id}"
  aria-level="1"
  aria-selected="false"
  aria-expanded={!group.collapsed}
  aria-label="{name}, group, {tabsText}{mirrorText ? `, ${mirrorText}` : ''}"
  aria-keyshortcuts="F2"
  tabindex={focusable ? 0 : -1}
  onkeydown={onKeydown}
>
  <span class="chev"><Icon name="chevron" size={12} /></span>
  {#if editing}
    <input
      class="edit"
      type="text"
      maxlength="64"
      data-act="edit"
      aria-label="Rename group"
      placeholder="Name this group"
      value={group.title}
      bind:this={input}
    />
  {:else}
    <span class="name" class:unnamed={!group.title}>{group.title || tabsText}</span>
    {#if group.mirrored}
      <span class="mirror" class:paused={!mirror.syncing} title={mirrorText} data-mirror={mirror.syncing ? 'on' : 'paused'}>
        <svg class="icon" width="13" height="13" viewBox="0 0 24 24" aria-hidden="true" focusable="false">
          <path d="M4 9.5h10.5v10H4z" />
          <path d="M9.5 6.5V4.5H20v10h-2.5" />
        </svg>
      </span>
    {/if}
    {#if audible}<span class="aud" title="Playing sound"><Icon name="volume" size={14} /></span>{/if}
    <!-- An unnamed group shows the count as its name (the rail shows this one). -->
    <span class="count" class:solo={!group.title} aria-hidden="true">{count}</span>
    <span class="acts">
      <button
        class="act"
        type="button"
        tabindex="-1"
        data-act="gnew"
        aria-label="New tab in {name}"
        title="New tab in group"
        onclick={() => send('groups.newTab', { id: group.id })}
      >
        <Icon name="plus" size={14} />
      </button>
      <!-- The group menu: TabList opens it on a contextmenu event, here at the button. -->
      <button
        class="act"
        type="button"
        tabindex="-1"
        data-act="gmenu"
        aria-label="Options for {name}"
        title="Group options"
        onclick={(e) => {
          const r = e.currentTarget.getBoundingClientRect();
          el?.dispatchEvent(new MouseEvent('contextmenu', { bubbles: true, cancelable: true, clientX: r.left, clientY: r.bottom + 2 }));
        }}
      >
        <svg class="icon" width="14" height="14" viewBox="0 0 24 24" aria-hidden="true" focusable="false">
          <path d="M5.5 12h.01M12 12h.01M18.5 12h.01" />
        </svg>
      </button>
    </span>
  {/if}
</div>

<style>
  /* The group block. Header and tabs are sibling rows of the list grid (FLIP, drag and drop), so each row draws
     its slice: the tint of the group color (--gt), the rail (--rail: an inset shadow, so it follows the rounded
     corners), the corners of one rounded outline; a tab row also fills the 2 px grid gap above it. Rows keep the
     list's 32 px pitch (tabDrag.ts); their tab is an inset pill inside the band. --g: lib/groupColor.ts. */
  /* A custom color (--gx, lib/groupColor.ts): its hue, chroma capped, the theme's lightness (same formula as
     lib/groupColorCss.ts; at least 4.5:1 against --group-on like the palette). An inline --g (a preview) wins. */
  :global([data-gc^='#']) {
    --g: light-dark(
      oklch(from var(--gx) clamp(0.4, l, 0.52) min(c, 0.19) h),
      oklch(from var(--gx) clamp(0.8, l, 0.86) min(c, 0.13) h)
    );
  }
  :global(.row.grp) {
    --gt: light-dark(color-mix(in oklab, var(--g) 8%, transparent), color-mix(in oklab, var(--g) 12%, transparent));
    --rail: inset 3px 0 0 var(--g);
    border-radius: 0;
    background: var(--gt);
    box-shadow: var(--rail);
    transition: background-color var(--motion-standard) var(--ease-standard);
  }
  :global(.row.gh) {
    border-radius: var(--radius-lg) var(--radius-lg) 0 0;
  }
  :global(.row.grp:is(:last-child, :has(+ :not(.grp)), :has(+ .gh))) {
    border-bottom-left-radius: var(--radius-lg);
    border-bottom-right-radius: var(--radius-lg);
  }
  :global(.row.grp:not(.gh))::before {
    content: '';
    position: absolute;
    inset: -2px 0 auto;
    height: 2px;
    background: inherit;
    box-shadow: var(--rail);
  }
  /* A tab dragged over the group (it would join it). */
  :global(.row.grp.drop) {
    --gt: light-dark(color-mix(in oklab, var(--g) 22%, transparent), color-mix(in oklab, var(--g) 30%, transparent));
  }
  :global(.row.grp > .tab) {
    width: calc(100% - 8px);
    height: calc(var(--row-h) - 4px);
    margin: 2px 2px 2px 6px;
  }

  /* The header: a list row like TabList's .tab (that style is scoped there). */
  .head {
    position: relative;
    display: flex;
    align-items: center;
    gap: 6px;
    padding: 0 2px 0 4px;
    border-radius: var(--radius-md);
    color: var(--text-primary);
    /* The name's size and weight (Settings > Appearance > Tab groups; lib/theme.ts sets <html data-gts / data-gtw>):
       12 to 15 px, regular to bold, semibold 13 px by default. The row keeps its height: the name and the inline
       name field are one line that ellipsizes; chevron, count, speaker and actions keep their size. */
    --gn-weight: var(--weight-semibold);
    font-size: var(--text-md);
    transition: background-color var(--motion-micro) var(--ease-standard);
  }
  :global(:root[data-gts='small']) .head {
    font-size: var(--text-sm);
  }
  :global(:root[data-gts='large']) .head {
    font-size: var(--text-base);
  }
  :global(:root[data-gts='larger']) .head {
    font-size: var(--text-lg);
  }
  :global(:root[data-gtw='regular']) .head {
    --gn-weight: var(--weight-regular);
  }
  :global(:root[data-gtw='bold']) .head {
    --gn-weight: 700;
  }
  .head:hover {
    background: var(--surface-hover);
  }
  .head:active:not(:has(button:active)) {
    background: var(--surface-pressed);
  }
  .head:focus-visible {
    outline-offset: -2px;
  }
  .chev {
    display: grid;
    place-items: center;
    flex: none;
    width: 16px;
    height: 16px;
    color: var(--g);
    transition: transform var(--motion-standard) var(--ease-standard);
  }
  .chev :global(.icon) {
    stroke-width: 2.25;
  }
  [aria-expanded='true'] > .chev {
    transform: rotate(90deg);
  }
  .name {
    flex: 1;
    min-width: 0;
    overflow: hidden;
    font-weight: var(--gn-weight);
    white-space: nowrap;
    text-overflow: ellipsis;
  }
  .unnamed {
    color: var(--text-secondary);
    font-weight: var(--weight-regular);
  }
  .aud {
    display: grid;
    color: var(--text-secondary);
  }
  /* Mirrored on all devices: the mark in the group color; paused (sync off for it) in the muted text color. */
  .mirror {
    display: grid;
    flex: none;
    color: var(--g);
    transition: opacity var(--motion-standard) var(--ease-standard);
  }
  .mirror.paused {
    color: var(--text-secondary);
    opacity: 0.7;
  }
  .count {
    display: grid;
    place-items: center;
    flex: none;
    min-width: 18px;
    height: 18px;
    padding: 0 5px;
    border-radius: var(--radius-full);
    background: color-mix(in oklab, var(--g) 16%, transparent);
    color: var(--g);
    font-size: var(--text-xs);
    font-weight: var(--weight-semibold);
    font-variant-numeric: tabular-nums;
  }
  .acts {
    display: none;
    flex: none;
    margin-left: auto;
  }
  .head:is(:hover, :focus-visible) .acts {
    display: flex;
  }
  .head:is(:hover, :focus-visible) .count,
  .solo {
    display: none;
  }
  .act {
    display: grid;
    place-items: center;
    width: var(--hit-min);
    height: var(--hit-min);
    border-radius: var(--radius-sm);
    color: var(--text-secondary);
  }
  .act:hover {
    background: var(--surface-pressed);
    color: var(--text-primary);
  }
  .act path {
    stroke-width: 3;
  }
  .edit {
    flex: 1;
    min-width: 0;
    height: calc(1em + 10px); /* 22..25 px: inside the 28 px header at every size. */
    padding: 0 6px;
    border: var(--border-w) solid var(--focus-ring);
    border-radius: var(--radius-sm);
    outline: none;
    box-shadow: 0 0 0 1px var(--focus-ring);
    background: var(--surface);
    color: var(--text-primary);
    font: inherit;
    font-weight: var(--gn-weight);
    user-select: text;
  }

  /* Glossy (THM-013): the header is lit from above like the other raised rows. */
  :global(:root[data-finish='glossy'] .row.gh) {
    background-image: linear-gradient(180deg, light-dark(rgb(255 255 255 / 0.55), rgb(255 255 255 / 0.06)), transparent);
    box-shadow: var(--rail), var(--edge-highlight, 0 0 #0000);
  }

  @media (prefers-reduced-motion: reduce) {
    .chev {
      transition: none;
    }
  }
  @media (forced-colors: active) {
    :global(.row.grp) {
      border-left: 3px solid CanvasText;
    }
    .count {
      border: 1px solid CanvasText;
    }
  }
</style>
