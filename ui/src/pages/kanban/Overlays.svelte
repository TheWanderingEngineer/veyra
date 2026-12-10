<script lang="ts" module>
  /** What the board shows over itself: one at a time (Kanban.svelte `overlay`). */
  export type Overlay =
    | { kind: 'details'; id: string }
    | { kind: 'archive' }
    | { kind: 'help' }
    | { kind: 'col'; col: string; x: number; y: number }
    | { kind: 'card'; id: string; x: number; y: number }
    | { kind: 'filter'; x: number; y: number };

  export interface OverlayApi {
    edit(fn: (b: Board) => Board, key?: string): void;
    glide(change: () => void): Promise<void>;
    notify(text: string): unknown;
    archive(id: string): void;
    toggle(id: string): void;
    setFilter(f: Filter): void;
    rename(colId: string): void;
    editTitle(id: string): void;
    collapse(colId: string): void;
    show(o: Overlay | null): void;
    /** Closes `o` if it is still the one shown (a menu closing after it opened the card sheet leaves the sheet). */
    closed(o: Overlay): void;
    focusCard(id: string): void;
  }
  import type { Board, Card, Filter } from './board';
</script>

<script lang="ts">
  // Every overlay of the board in one lazy chunk (the page budget): the card sheet, the archive, the keyboard
  // shortcuts, the column menu, the card menu and the filter. Loaded when the page is idle, before the first use.
  import '../../styles/kit.css';
  import type { Component } from 'svelte';
  import CardDetails from './CardDetails.svelte';
  import Archive from './Archive.svelte';
  import Help from './Help.svelte';
  import ColumnMenu from './ColumnMenu.svelte';
  import CardMenu from './CardMenu.svelte';
  import FilterMenu from './FilterMenu.svelte';

  let {
    overlay,
    board,
    filter,
    Checklist,
    api,
  }: { overlay: Overlay; board: Board; filter: Filter; Checklist: Component<{ card: Card; inSheet?: boolean }> | null; api: OverlayApi } = $props();
</script>

{#if overlay.kind === 'details'}
  {@const o = overlay}
  {#if board.cards[o.id]}
    <CardDetails
      {board}
      id={o.id}
      edit={api.edit}
      {Checklist}
      onarchive={(id) => {
        api.show(null);
        api.archive(id);
      }}
      onclose={() => {
        api.closed(o);
        api.focusCard(o.id);
      }}
    />
  {/if}
{:else if overlay.kind === 'archive'}
  {@const o = overlay}
  <Archive {board} edit={api.edit} onclose={() => api.closed(o)} />
{:else if overlay.kind === 'help'}
  {@const o = overlay}
  <Help onclose={() => api.closed(o)} />
{:else if overlay.kind === 'col'}
  {@const o = overlay}
  <ColumnMenu
    {board}
    colId={o.col}
    x={o.x}
    y={o.y}
    edit={api.edit}
    glide={api.glide}
    notify={api.notify}
    onrename={() => api.rename(o.col)}
    oncollapse={() => api.collapse(o.col)}
    onclose={() => api.closed(o)}
  />
{:else if overlay.kind === 'card'}
  {@const o = overlay}
  {#if board.cards[o.id]}
    <CardMenu
      {board}
      id={o.id}
      x={o.x}
      y={o.y}
      edit={api.edit}
      glide={api.glide}
      onopen={() => api.show({ kind: 'details', id: o.id })}
      onrename={() => api.editTitle(o.id)}
      onchecklist={() => api.toggle(o.id)}
      onarchive={() => api.archive(o.id)}
      onclose={() => {
        api.closed(o);
        if (document.activeElement === document.body) api.focusCard(o.id);
      }}
    />
  {/if}
{:else if overlay.kind === 'filter'}
  {@const o = overlay}
  <FilterMenu {board} {filter} x={o.x} y={o.y} onchange={api.setFilter} onclose={() => api.closed(o)} />
{/if}
