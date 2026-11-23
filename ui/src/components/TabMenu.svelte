<script lang="ts">
  // Tab context menu (TAB-006) and group menu with its name/color editor (GRP-001, GRP-005), loaded on first use
  // (lazy chunk). WAI-ARIA menu pattern like the main menu: Up/Down/Home/End move, Enter/Space activate, Esc closes
  // (or leaves the "Add to group" list), Tab or a click elsewhere closes. Every action is a core bridge command
  // (ui/BRIDGE.md 3.1); "Bookmark" uses bookmarks.add (docs/bridge/bookmarks.md). "Copy link" and "Bookmark" confirm
  // with a toast (UI-031; Bookmark with Undo).
  import { tick } from 'svelte';
  import { call, send, ui } from '../lib/store.svelte';
  import { paintGroupColors } from '../lib/groupColor';
  import { toast as notify } from '../lib/toast';
  import { hostOf } from '../lib/url';
  import { GROUP_COLORS, type GroupColor, type Tab, type TabGroup } from '../lib/types';

  let {
    kind,
    id,
    x,
    y,
    onClose,
  }: { kind: 'tab' | 'group'; id: number; x: number; y: number; onClose: (returnFocus: boolean) => void } = $props();

  interface Entry {
    label: string;
    run: () => unknown;
    disabled?: boolean;
    /** Keeps the menu open (it changes to another view). */
    keep?: boolean;
  }

  let menu: HTMLDivElement | undefined = $state();
  /** "groups": the "Add to group" list; "group": the group menu of |groupId|. */
  let view = $state<'tab' | 'groups' | 'group'>('tab');
  let groupId = $state(0);
  // The first view; again when TabList points an open menu at another tab or group.
  $effect.pre(() => {
    view = kind;
    groupId = kind === 'group' ? id : 0;
  });
  let nameInput: HTMLInputElement | undefined = $state();
  let focusName = false;

  const tab = $derived(kind === 'tab' ? ui.tabs.find((t) => t.id === id) : undefined);
  const group = $derived(ui.groups.find((g) => g.id === groupId));
  const label = (t: Tab) => t.title.trim() || hostOf(t.url) || t.url;
  const groupName = (g: TabGroup) => g.title || `Unnamed ${g.color} group`;

  /** "Add to new group" sent, the new group's id not known yet. */
  let pendingGroup = $state(false);

  // The tab or group went away (closed in another way): nothing to act on.
  $effect(() => {
    if ((view === 'group' ? !group : !tab) && !(view === 'group' && pendingGroup)) onClose(false);
  });

  async function addToNewGroup() {
    pendingGroup = true;
    view = 'group';
    try {
      const reply = (await call('groups.create', { ids: [id] })) as { id?: unknown };
      if (typeof reply?.id !== 'number') throw new Error('bad reply');
      groupId = reply.id;
      focusName = true;
    } catch (err) {
      console.warn('[veyra]', err);
      onClose(false);
    } finally {
      pendingGroup = false;
    }
  }

  async function copyLink(url: string) {
    try {
      await navigator.clipboard.writeText(url);
    } catch {
      // Fallback for a sidebar without clipboard permission: a temporary text field and the copy command.
      const field = document.createElement('textarea');
      field.value = url;
      document.body.append(field);
      field.select();
      document.execCommand('copy');
      field.remove();
    }
    notify('Link copied');
  }

  async function bookmark(t: Tab) {
    try {
      const bid = ((await call('bookmarks.add', { url: t.url, title: label(t) })) as { id?: unknown })?.id;
      const undo = () => call('bookmarks.remove', { ids: [bid] }).catch(() => {});
      notify('Bookmarked', { action: typeof bid === 'number' ? { label: 'Undo', run: undo } : undefined });
    } catch (e) {
      notify(`Could not bookmark the page (${e instanceof Error ? e.message : String(e)})`, { kind: 'error' });
    }
  }

  function showGroups(): void {
    view = 'groups';
  }

  function tabEntries(t: Tab): (Entry | null)[] {
    const others = ui.groups.filter((g) => g.id !== t.group);
    return [
      { label: 'New tab below', run: () => send('tabs.newBelow', { id }) },
      { label: 'Reload', run: () => send('tabs.reload', { id }) },
      { label: 'Duplicate', run: () => send('tabs.duplicate', { id }) },
      { label: t.pinned ? 'Unpin' : 'Pin', run: () => send('tabs.pin', { id, pinned: !t.pinned }) },
      { label: t.muted ? 'Unmute tab' : 'Mute tab', run: () => send('tabs.mute', { id, muted: !t.muted }) },
      null,
      { label: 'Add to new group', run: addToNewGroup, keep: true },
      ...(others.length ? [{ label: 'Add to group…', run: showGroups, keep: true }] : []),
      ...(t.group !== null ? [{ label: 'Remove from group', run: () => send('groups.removeTabs', { ids: [id] }) }] : []),
      { label: 'Move to new window', run: () => send('tabs.moveToNewWindow', { ids: [id] }), disabled: ui.tabs.length < 2 },
      null,
      // MEM-004: frees the tab's memory; it reloads when selected again.
      { label: 'Sleep tab', run: () => send('tabs.sleep', { id }), disabled: t.sleeping || ui.tabs.length < 2 },
      { label: 'Sleep other tabs', run: () => send('tabs.sleepOthers', { id }), disabled: ui.tabs.length < 2 },
      null,
      {
        label: 'Bookmark',
        run: () => bookmark(t),
        disabled: !/^https?:/i.test(t.url),
      },
      { label: 'Copy link', run: () => copyLink(t.url) },
      null,
      { label: 'Close', run: () => send('tabs.close', { id }) },
      { label: 'Close other tabs', run: () => send('tabs.closeOthers', { id }) },
      { label: 'Close tabs below', run: () => send('tabs.closeBelow', { id }) },
      { label: 'Close duplicate tabs', run: () => send('tabs.closeDuplicates', { id }) },
    ];
  }

  function groupEntries(g: TabGroup): (Entry | null)[] {
    const all = ui.tabs.every((t) => t.group === g.id);
    return [
      { label: 'New tab in group', run: () => send('groups.newTab', { id: g.id }) },
      { label: g.collapsed ? 'Expand group' : 'Collapse group', run: () => send('groups.update', { id: g.id, collapsed: !g.collapsed }) },
      { label: 'Ungroup', run: () => send('groups.ungroup', { id: g.id }) },
      { label: 'Move group to new window', run: () => send('groups.moveToNewWindow', { id: g.id }), disabled: all },
      null,
      { label: 'Close group', run: () => send('groups.close', { id: g.id }) },
    ];
  }

  const back = () => {
    view = 'tab';
  };
  const entries: (Entry | null)[] = $derived(
    view === 'tab' && tab
      ? tabEntries(tab)
      : view === 'groups' && tab
        ? [
            ...ui.groups
              .filter((g) => g.id !== tab.group)
              .map((g) => ({ label: groupName(g), run: () => send('groups.addTabs', { id: g.id, ids: [id] }) })),
            null,
            { label: 'Back', run: back, keep: true },
          ]
        : view === 'group' && group
          ? groupEntries(group)
          : [],
  );

  $effect(() => {
    void group;
    paintGroupColors(menu);
  });

  const items = () => [...(menu?.querySelectorAll<HTMLElement>('[role="menuitem"]:not([aria-disabled="true"])') ?? [])];

  // Place the menu at the pointer, inside the sidebar; focus the first item (or the name field) on every view.
  $effect(() => {
    void view;
    void group?.id;
    void x;
    void y;
    const el = menu;
    if (!el) return;
    void tick().then(() => {
      const w = el.offsetWidth;
      const h = el.offsetHeight;
      el.style.left = `${Math.max(4, Math.min(x, innerWidth - w - 4))}px`;
      el.style.top = `${y + h > innerHeight - 4 ? Math.max(4, y - h) : y}px`;
      if (focusName && nameInput) {
        focusName = false;
        nameInput.focus();
      } else if (!el.contains(document.activeElement)) {
        items()[0]?.focus();
      }
    });
  });

  function choose(entry: Entry) {
    if (entry.disabled) return;
    void entry.run();
    if (!entry.keep) onClose(false);
    else void tick().then(() => items()[0]?.focus());
  }

  function onKeydown(e: KeyboardEvent) {
    const inField = e.target instanceof HTMLInputElement;
    const all = items();
    const i = all.indexOf(document.activeElement as HTMLElement);
    let next = -1;
    switch (e.key) {
      case 'ArrowDown':
        next = (i + 1) % all.length;
        break;
      case 'ArrowUp':
        next = (i - 1 + all.length) % all.length;
        break;
      case 'Home':
        if (inField) return;
        next = 0;
        break;
      case 'End':
        if (inField) return;
        next = all.length - 1;
        break;
      case 'Escape':
        e.preventDefault();
        if (view === 'groups') {
          view = 'tab';
          return;
        }
        onClose(true);
        return;
      case 'Tab':
        onClose(false);
        return;
      default:
        return;
    }
    e.preventDefault();
    all[next]?.focus();
  }

  function onPointerDown(e: PointerEvent) {
    if (!menu?.contains(e.target as Node)) onClose(false);
  }

  function rename(g: TabGroup, value: string) {
    if (value !== g.title) send('groups.update', { id: g.id, title: value });
  }
  const recolor = (g: TabGroup, color: GroupColor) => send('groups.update', { id: g.id, color });
</script>

<svelte:window onpointerdown={onPointerDown} onblur={() => onClose(false)} />

<!-- svelte-ignore a11y_no_noninteractive_element_interactions -->
<div
  bind:this={menu}
  class="menu"
  role="menu"
  tabindex="-1"
  aria-label={view === 'group' ? `Group ${group ? groupName(group) : ''}` : tab ? `Tab ${label(tab)}` : 'Tab'}
  onkeydown={onKeydown}
>
  {#if view === 'group' && group}
    <div class="editor">
      <input
        bind:this={nameInput}
        type="text"
        maxlength="64"
        placeholder="Name this group"
        aria-label="Group name"
        value={group.title}
        onchange={(e) => rename(group, e.currentTarget.value)}
        onkeydown={(e) => {
          if (e.key === 'Enter') {
            rename(group, e.currentTarget.value);
            onClose(true);
          }
        }}
      />
      <div class="colors" role="radiogroup" aria-label="Group color">
        {#each GROUP_COLORS as color (color)}
          <button
            type="button"
            role="radio"
            class="swatch"
            data-gc={color}
            aria-checked={group.color === color}
            aria-label={color}
            title={color}
            onclick={() => recolor(group, color)}
          ></button>
        {/each}
      </div>
    </div>
    <hr />
  {:else if view === 'group'}
    <p class="wait">Creating group…</p>
  {/if}
  {#each entries as entry, i (entry ? entry.label : `sep${i}`)}
    {#if entry}
      <button
        type="button"
        role="menuitem"
        tabindex="-1"
        aria-disabled={entry.disabled ? 'true' : undefined}
        class:disabled={entry.disabled}
        onclick={() => choose(entry)}>{entry.label}</button
      >
    {:else}
      <hr />
    {/if}
  {/each}
</div>

<style>
  .menu {
    position: fixed;
    left: 0;
    top: 0;
    z-index: 10;
    width: 224px;
    max-height: calc(100vh - 8px);
    overflow-y: auto;
    padding: var(--space-1);
    border: var(--border-w) solid var(--border-strong);
    border-radius: var(--radius-lg);
    background: var(--surface);
    box-shadow: 0 8px 24px rgb(19 18 26 / 0.18);
  }
  button[role='menuitem'] {
    display: flex;
    align-items: center;
    width: 100%;
    height: 30px;
    padding: 0 var(--space-3);
    border-radius: var(--radius-md);
    color: var(--text-primary);
    text-align: left;
  }
  button[role='menuitem']:hover,
  button[role='menuitem']:focus-visible {
    background: var(--surface-hover);
  }
  button:focus-visible {
    outline-offset: -2px;
  }
  .disabled {
    color: var(--text-disabled);
  }
  hr {
    margin: var(--space-1) var(--space-2);
    border: 0;
    border-top: var(--border-w) solid var(--border);
  }
  .editor {
    padding: var(--space-1);
  }
  input {
    width: 100%;
    height: var(--control-h);
    padding: 0 var(--space-2);
    border: var(--border-w) solid var(--border-strong);
    border-radius: var(--radius-md);
    background: var(--bg);
    user-select: text;
  }
  input:focus-visible {
    outline: var(--focus-w) solid var(--focus-ring);
    outline-offset: -1px;
  }
  .colors {
    display: grid;
    grid-template-columns: repeat(9, 1fr);
    gap: 2px;
    margin-top: var(--space-2);
  }
  /* Each of the 9 cells is ~21 px wide: a 16 px dot plus a 2 px ring (20 px) fits without touching its neighbours.
     The selected ring is drawn half inside the dot (inset gap) so it never spills into the next cell. */
  .swatch {
    justify-self: center;
    width: 16px;
    height: 16px;
    border-radius: 50%;
    background: var(--g);
  }
  .swatch[aria-checked='true'] {
    box-shadow:
      inset 0 0 0 2px var(--surface),
      0 0 0 2px var(--g);
  }
  .swatch:focus-visible {
    outline-offset: 0;
  }
  .wait {
    margin: var(--space-2) var(--space-3);
    color: var(--text-secondary);
  }
  @media (forced-colors: active) {
    button[role='menuitem']:hover,
    button[role='menuitem']:focus-visible {
      outline: 2px solid Highlight;
    }
    .swatch {
      border: 1px solid CanvasText;
    }
  }
</style>
