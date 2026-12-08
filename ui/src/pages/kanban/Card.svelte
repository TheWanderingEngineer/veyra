<script lang="ts">
  // One card on the board: label bars, the title (inline editor while `editing`), and a quiet meta row (due date,
  // checklist progress, description, priority). Pointer, click and key handling is the board's (event delegation).
  import { dueLabel, dueState, progress, PRIORITIES, type Card, type Label } from './board';
  import { toneStyle } from '../../lib/tones';
  import type { Component } from 'svelte';
  import { P } from './icons';
  import I from './I.svelte';

  let {
    card,
    labels,
    editing,
    Editor,
    onsave,
  }: {
    card: Card;
    labels: Map<string, Label>;
    editing: boolean;
    /** ./TitleEdit.svelte, loaded with the interactions. */
    Editor: Component<{ value: string; onsave: (title: string | null) => void }> | null;
    onsave: (id: string, title: string | null) => void;
  } = $props();

  const tone = $derived(toneStyle(card.color));
  const prog = $derived(progress(card));
  const due = $derived(dueState(card.due));
</script>

<!-- svelte-ignore a11y_no_noninteractive_tabindex (a card takes focus: arrows, Shift+arrows, Enter; Kanban.svelte) -->
<li
  class="card {tone.cls}"
  class:editing
  data-id={card.id}
  tabindex="0"
  aria-roledescription="card"
  style:--tone-fill={tone.fill}
  style:--tone-ink={tone.ink}
>
  {#if card.labels.length}
    <div class="labels">
      {#each card.labels as l (l)}
        {@const label = labels.get(l)}
        {#if label}<span class="lb tone tone-{label.color}" title={label.name}><span class="sr">{label.name}</span></span>{/if}
      {/each}
    </div>
  {/if}
  {#if editing && Editor}
    <Editor value={card.title} onsave={(t) => onsave(card.id, t)} />
  {:else}
    <p class="title" dir="auto">{card.title}</p>
    <button type="button" class="pen" data-act="edit" tabindex="-1" aria-label="Edit title"><I d={P.pencil} size={14} /></button>
  {/if}
  {#if card.due || prog.total || card.desc || card.prio}
    <div class="meta">
      {#if card.prio}<span class="prio p{card.prio}" title="{PRIORITIES[card.prio]} priority"><I d={P.flag} size={13} /><span class="sr">{PRIORITIES[card.prio]} priority</span></span>{/if}
      {#if card.due}<span class="chip due {due}" title={due === 'overdue' ? 'Overdue' : 'Due'}><I d={P.calendar} size={13} />{dueLabel(card.due)}</span>{/if}
      {#if prog.total}
        <span class="chip" class:all={prog.done === prog.total} title="Checklist"><I d={P.check} size={13} />{prog.done}/{prog.total}</span>
      {/if}
      {#if card.desc}<span class="chip" title="Has a description"><I d={P.text} size={13} /><span class="sr">Has a description</span></span>{/if}
    </div>
  {/if}
</li>

<style>
  .card {
    position: relative;
    display: flex;
    flex-direction: column;
    gap: 6px;
    padding: 10px 12px;
    border-radius: var(--radius-lg);
    background-color: var(--surface);
    background-image: var(--sheen, none);
    box-shadow:
      var(--rim),
      inset 0 0 0 var(--border-w) var(--border),
      0 1px 2px light-dark(rgb(19 18 26 / 0.06), rgb(0 0 0 / 0.3));
    color: var(--text-primary);
    cursor: grab;
    content-visibility: auto;
    contain-intrinsic-size: auto 44px;
    user-select: none;
    transition:
      translate var(--motion-standard) var(--ease-spring),
      box-shadow var(--motion-micro) var(--ease-standard);
  }
  .card:hover {
    translate: 0 -1px;
    box-shadow:
      var(--rim),
      inset 0 0 0 var(--border-w) var(--border-strong),
      0 6px 16px -6px light-dark(rgb(19 18 26 / 0.18), rgb(0 0 0 / 0.55));
  }
  .card:focus-visible {
    outline: var(--focus-w) solid var(--focus-ring);
    outline-offset: 2px;
  }
  /* A sticky note: the tone's paper, square-ish corners, light catching the top and a lifted lower edge. */
  .card.tone {
    border-radius: var(--radius-sm);
    background-color: var(--tone-fill);
    background-image: linear-gradient(180deg, rgb(255 255 255 / 0.22), transparent 38%);
    box-shadow:
      inset 0 0 0 0.5px rgb(0 0 0 / 0.06),
      0 1px 1px rgb(0 0 0 / 0.08),
      0 10px 14px -12px rgb(0 0 0 / 0.55);
    color: var(--tone-ink);
  }
  .card.tone:hover {
    box-shadow:
      inset 0 0 0 0.5px rgb(0 0 0 / 0.08),
      0 2px 3px rgb(0 0 0 / 0.1),
      0 16px 22px -14px rgb(0 0 0 / 0.6);
  }
  .card.editing {
    cursor: auto;
  }
  .title {
    margin: 0;
    padding-inline-end: 18px;
    font-size: var(--text-md);
    line-height: 1.45;
    overflow-wrap: anywhere;
    white-space: pre-wrap;
  }
  .pen {
    position: absolute;
    top: 6px;
    inset-inline-end: 6px;
    display: grid;
    place-items: center;
    width: 24px;
    height: 24px;
    padding: 0;
    border: 0;
    border-radius: var(--radius-sm);
    background: transparent;
    color: inherit;
    opacity: 0;
    cursor: pointer;
    transition: opacity var(--motion-micro) var(--ease-standard);
  }
  .card:hover .pen,
  .card:focus-visible .pen {
    opacity: 0.6;
  }
  .pen:hover {
    background: color-mix(in oklab, currentColor 10%, transparent);
    opacity: 1 !important;
  }
  .labels {
    display: flex;
    flex-wrap: wrap;
    gap: 4px;
  }
  .lb {
    width: 30px;
    height: 6px;
    border-radius: var(--radius-full);
    background: var(--tone);
  }
  .meta {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: 4px 10px;
    color: color-mix(in oklab, currentColor 62%, transparent);
    font-size: var(--text-xs);
    font-variant-numeric: tabular-nums;
  }
  .chip,
  .prio {
    display: inline-flex;
    align-items: center;
    gap: 3px;
  }
  .chip.all {
    color: var(--success);
  }
  .due.soon,
  .due.today {
    color: var(--warning);
  }
  .due.overdue {
    margin-inline: -4px;
    padding: 1px 5px;
    border-radius: var(--radius-sm);
    background: color-mix(in oklab, var(--danger) 14%, transparent);
    color: var(--danger);
  }
  .prio.p1 {
    color: var(--text-tertiary);
  }
  .prio.p2 {
    color: light-dark(#2a6fd6, #8ab8ff);
  }
  .prio.p3 {
    color: light-dark(#cc5f12, #ffae6e);
  }
  .prio.p4 {
    color: var(--danger);
  }
  .sr {
    position: absolute;
    width: 1px;
    height: 1px;
    overflow: hidden;
    clip-path: inset(50%);
    white-space: nowrap;
  }
</style>
