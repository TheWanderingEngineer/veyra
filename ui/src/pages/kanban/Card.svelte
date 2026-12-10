<script lang="ts" module>
  // Priority icons: one to three signal bars (Low, Medium, High; the rest dimmed), a warning sign for Urgent.
  const [b1, b2, b3] = ['M1 7h2.2v3H1z', 'M4.6 4h2.2v6H4.6z', 'M8.2 1h2.2v9H8.2z'];
  const PI = [['', ''], [b1, b2 + b3], [b1 + b2, b3], [b1 + b2 + b3, ''], ['M6 .8 11.2 10.4H.8z', 'M6 4.3v2.9M6 8.6v.1']];
</script>

<script lang="ts">
  // One card on the board: labels, the title (inline editor while `editing`), a meta row (priority chip, due date,
  // description, checklist progress with its expand chevron) and, when expanded, the checklist (./Checklist.svelte, a
  // lazy chunk handed in by the board). Pointer, click and key handling is the board's (event delegation, data-act).
  //
  // The class is "kc", not "card": public/finish.css paints every ".card" of the internal pages with the finish's
  // surface (specificity 0,4,0), which hid the sticky-note colors. Plain cards take the finish tokens themselves.
  import { dueLabel, dueState, progress, PRIORITIES, type Card, type Label } from './board';
  import { toneStyle } from '../../lib/tones';
  import type { Component } from 'svelte';
  import { P } from './icons';
  import I from './I.svelte';

  type ChecklistProps = { card: Card; instant: boolean };
  let {
    card,
    labels,
    editing,
    Editor,
    Checklist,
    instant,
    onsave,
  }: {
    card: Card;
    labels: Map<string, Label>;
    editing: boolean;
    /** ./TitleEdit.svelte, loaded with the interactions. */
    Editor: Component<{ value: string; onsave: (title: string | null) => void }> | null;
    /** ./Checklist.svelte (lazy): drawn when the card is expanded. */
    Checklist: Component<ChecklistProps> | null;
    /** Expand without the height animation (the first paint). */
    instant: boolean;
    onsave: (id: string, title: string | null) => void;
  } = $props();

  const tone = $derived(toneStyle(card.color));
  const prog = $derived(progress(card));
  const due = $derived(dueState(card.due));
  const prio = $derived(PRIORITIES[card.prio] ?? 'None');

</script>

<!-- svelte-ignore a11y_no_noninteractive_tabindex (a card takes focus: arrows, Shift+arrows, Enter; Kanban.svelte) -->
<li
  class="kc {tone.cls}"
  class:editing
  class:expanded={card.open}
  data-id={card.id}
  tabindex="0"
  aria-roledescription="card"
  aria-label={card.title + (card.prio ? `, ${prio} priority` : '') + (prog.total ? `, checklist ${prog.done} of ${prog.total}` : '')}
  style:--tone-fill={tone.fill}
  style:--tone-ink={tone.ink}
>
  {#if card.labels.length}
    <div class="labels">
      {#each card.labels as l (l)}
        {@const label = labels.get(l)}
        {#if label}<span class="lb tone-{label.color}" dir="auto">{label.name}</span>{/if}
      {/each}
    </div>
  {/if}
  {#if editing && Editor}
    <Editor value={card.title} onsave={(t) => onsave(card.id, t)} />
  {:else}
    <p class="title" dir="auto">{card.title}</p>
  {/if}
  <button type="button" class="more" data-act="menu" tabindex="-1" aria-label="Card options" title="Card options"><I d={P.more} size={16} /></button>
  {#if card.prio || card.due || card.desc || prog.total}
    <div class="meta">
      {#if card.prio}
        <span class="chip prio p{card.prio}" title="{prio} priority">
          <svg class="pi" width="12" height="12" viewBox="0 0 12 12" aria-hidden="true">
            <path d={PI[card.prio]![0]} /><path class:cut={card.prio === 4} class:dim={card.prio !== 4} d={PI[card.prio]![1]} />
          </svg>{prio}
        </span>
      {/if}
      {#if card.due}<span class="chip due {due}" title={due === 'overdue' ? 'Overdue' : 'Due date'}><I d={P.calendar} size={12} />{dueLabel(card.due)}</span>{/if}
      {#if card.desc}<span class="ic" title="Has a description"><I d={P.text} size={13} /><span class="sr">Has a description</span></span>{/if}
      {#if prog.total}
        <button
          type="button"
          class="chip prog"
          class:all={prog.done === prog.total}
          data-act="checks"
          tabindex="-1"
          aria-expanded={card.open}
          title={card.open ? 'Hide the checklist' : 'Show the checklist'}
        >
          <I d={P.check} size={12} /><span class="n">{prog.done}/{prog.total}</span>
          <span class="bar" aria-hidden="true"><span style:scale="{prog.done / prog.total} 1"></span></span>
          <svg class="chev" width="12" height="12" viewBox="0 0 24 24" aria-hidden="true"><path d="M8 10l4 4 4-4" /></svg>
        </button>
      {/if}
    </div>
  {/if}
  {#if card.open && Checklist}<Checklist {card} {instant} />{/if}
</li>

<style>
  .kc {
    position: relative;
    display: flex;
    flex: none;
    flex-direction: column;
    gap: 7px;
    padding: 11px 12px 11px;
    border-radius: var(--radius-lg);
    background-color: var(--fx-surface, var(--surface));
    background-image: var(--fx-surface-image, none);
    box-shadow:
      var(--fx-edge, var(--rim)),
      inset 0 0 0 var(--border-w) var(--border),
      0 1px 2px light-dark(rgb(19 18 26 / 0.05), rgb(0 0 0 / 0.28)),
      0 2px 6px -3px light-dark(rgb(19 18 26 / 0.08), rgb(0 0 0 / 0.3));
    color: var(--text-primary);
    cursor: grab;
    /* Off-screen cards of a big board skip rendering; the last size they had stands in. */
    content-visibility: auto;
    contain-intrinsic-size: auto 60px;
    user-select: none;
    transition:
      translate var(--motion-standard) var(--ease-spring),
      scale var(--motion-standard) var(--ease-spring),
      box-shadow var(--motion-micro) var(--ease-standard);
  }
  .kc:hover {
    translate: 0 -1px;
    box-shadow:
      var(--fx-edge, var(--rim)),
      inset 0 0 0 var(--border-w) var(--border-strong),
      0 2px 4px light-dark(rgb(19 18 26 / 0.05), rgb(0 0 0 / 0.3)),
      0 10px 22px -10px light-dark(rgb(19 18 26 / 0.22), rgb(0 0 0 / 0.6));
  }
  .kc:active:not(.editing, .expanded) {
    scale: 0.985;
    transition-duration: var(--motion-instant);
  }
  .kc:focus-visible {
    outline: var(--focus-w) solid var(--focus-ring);
    outline-offset: 2px;
  }
  /* A sticky note: the tone's paper, light catching the top, a soft tinted shadow under it. */
  .kc.tone {
    background-color: var(--tone-fill);
    background-image: linear-gradient(180deg, light-dark(rgb(255 255 255 / 0.32), rgb(255 255 255 / 0.05)), transparent 46px);
    box-shadow:
      inset 0 0 0 var(--border-w) color-mix(in oklab, var(--tone) 22%, transparent),
      inset 0 0.5px 0 light-dark(rgb(255 255 255 / 0.6), rgb(255 255 255 / 0.08)),
      0 1px 2px color-mix(in oklab, var(--tone) 18%, light-dark(rgb(19 18 26 / 0.06), rgb(0 0 0 / 0.3))),
      0 4px 10px -6px color-mix(in oklab, var(--tone) 40%, transparent);
    color: var(--tone-ink);
  }
  .kc.tone:hover {
    box-shadow:
      inset 0 0 0 var(--border-w) color-mix(in oklab, var(--tone) 34%, transparent),
      inset 0 0.5px 0 light-dark(rgb(255 255 255 / 0.6), rgb(255 255 255 / 0.08)),
      0 2px 4px color-mix(in oklab, var(--tone) 20%, light-dark(rgb(19 18 26 / 0.06), rgb(0 0 0 / 0.3))),
      0 12px 24px -12px color-mix(in oklab, var(--tone) 60%, light-dark(rgb(19 18 26 / 0.2), rgb(0 0 0 / 0.5)));
  }
  .kc.editing {
    cursor: auto;
  }
  .title {
    display: -webkit-box;
    margin: 0;
    padding-inline-end: 20px;
    overflow: hidden;
    font-size: var(--text-md);
    font-weight: var(--weight-medium);
    line-height: 1.45;
    overflow-wrap: anywhere;
    white-space: pre-wrap;
    -webkit-box-orient: vertical;
    -webkit-line-clamp: 8;
    line-clamp: 8;
  }
  .more {
    position: absolute;
    top: 7px;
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
    transition:
      opacity var(--motion-micro) var(--ease-standard),
      background-color var(--motion-micro) var(--ease-standard);
  }
  .kc:hover .more,
  .kc:focus-visible .more {
    opacity: 0.55;
  }
  .more:hover {
    background: color-mix(in oklab, currentColor 10%, transparent);
    opacity: 1 !important;
  }
  .labels {
    display: flex;
    flex-wrap: wrap;
    gap: 4px;
    padding-inline-end: 20px;
  }
  /* A label: its color as a dot, the name in the card's own ink (readable on any paper). */
  .lb {
    display: inline-flex;
    align-items: center;
    gap: 5px;
    max-width: 100%;
    height: 18px;
    padding: 0 7px 0 6px;
    overflow: hidden;
    border-radius: var(--radius-full);
    background: color-mix(in oklab, var(--tone) 13%, transparent);
    color: color-mix(in oklab, var(--tone) 55%, currentColor);
    font-size: var(--text-xs);
    font-weight: var(--weight-medium);
    line-height: 18px;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .lb::before {
    content: '';
    flex: none;
    width: 6px;
    height: 6px;
    border-radius: 50%;
    background: var(--tone);
  }
  .meta {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: 5px;
    color: color-mix(in oklab, currentColor 64%, transparent);
    font-size: var(--text-xs);
    font-variant-numeric: tabular-nums;
  }
  .chip {
    --c: currentColor;
    display: inline-flex;
    align-items: center;
    gap: 4px;
    height: 20px;
    padding: 0 6px;
    border: 0;
    border-radius: var(--radius-sm);
    background: color-mix(in oklab, var(--c) 11%, transparent);
    color: var(--c);
    font: inherit;
    font-weight: var(--weight-medium);
    line-height: 20px;
    white-space: nowrap;
  }
  /* Priority: a labeled chip in its own color (bars for Low..High, a warning sign for Urgent). */
  .prio.p1 {
    --c: light-dark(#5b6478, #a3acc2);
  }
  .prio.p2 {
    --c: light-dark(#946200, #f0c35a);
  }
  .prio.p3 {
    --c: light-dark(#c2410c, #ffa86b);
  }
  .prio.p4 {
    --c: var(--danger);
    background: color-mix(in oklab, var(--danger) 15%, transparent);
  }
  .kc.tone .chip {
    background: color-mix(in oklab, var(--c) 14%, light-dark(rgb(255 255 255 / 0.5), rgb(0 0 0 / 0.18)));
  }
  .kc.tone .prio {
    color: color-mix(in oklab, var(--c) 82%, var(--tone-ink));
  }
  /* A custom color can be any lightness: the chips take the card's own ink (the words carry the meaning). */
  .kc.tone-custom .chip {
    --c: var(--tone-ink);
    background: color-mix(in oklab, var(--tone-ink) 14%, transparent);
    color: var(--tone-ink);
  }
  .pi {
    flex: none;
    fill: currentColor;
  }
  .pi .dim {
    opacity: 0.28;
  }
  .pi .cut {
    fill: none;
    stroke: var(--surface);
    stroke-width: 1.5;
    stroke-linecap: round;
  }
  .kc.tone .pi .cut {
    stroke: var(--tone-fill);
  }
  .due {
    color: color-mix(in oklab, currentColor 90%, transparent);
  }
  .due.today,
  .due.soon {
    --c: var(--warning);
  }
  .due.overdue {
    --c: var(--danger);
  }
  .ic {
    display: inline-flex;
    padding: 0 2px;
  }
  .prog {
    cursor: pointer;
    transition: background-color var(--motion-micro) var(--ease-standard);
  }
  .prog:hover {
    background: color-mix(in oklab, var(--c) 18%, transparent);
  }
  .prog.all {
    --c: var(--success);
  }
  .bar {
    position: relative;
    width: 26px;
    height: 3px;
    overflow: hidden;
    border-radius: var(--radius-full);
    background: color-mix(in oklab, currentColor 22%, transparent);
  }
  .bar span {
    position: absolute;
    inset: 0;
    border-radius: inherit;
    background: currentColor;
    transform-origin: 0 50%;
    transition: scale var(--motion-emphasis) var(--ease-spring);
  }
  :global([dir='rtl']) .bar span {
    transform-origin: 100% 50%;
  }
  .chev {
    flex: none;
    margin-inline-start: -1px;
    fill: none;
    stroke: currentColor;
    stroke-width: 2;
    stroke-linecap: round;
    stroke-linejoin: round;
    transition: rotate var(--motion-standard) var(--ease-spring);
  }
  .kc.expanded .chev {
    rotate: 180deg;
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
