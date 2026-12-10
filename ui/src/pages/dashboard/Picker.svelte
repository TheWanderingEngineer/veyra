<script lang="ts">
  // "Add widget" (WRK-005): every kind as a card with a small preview, grouped, searchable, plus a few ready-made
  // ideas. Widgets that talk to a fixed web service name it on the card. A modal dialog (Esc closes, focus stays in).
  import { onMount } from 'svelte';
  import WIcon from './WIcon.svelte';
  import './icons-more';
  import KIcon from './KIcon.svelte';
  import { SPECS, TYPES, type Cfg, type WidgetType } from './model';
  import { ABOUT, type Category } from './about';
  import { FEEDS } from './starters';

  let { onadd, onclose }: { onadd: (type: WidgetType, cfg?: Cfg) => void; onclose: () => void } = $props();

  let dialog: HTMLDialogElement;
  let query = $state('');
  const GROUPS: { id: Category; name: string }[] = [
    { id: 'time', name: 'Time' },
    { id: 'tools', name: 'Notes and tasks' },
    { id: 'web', name: 'Live from the web' },
    { id: 'veyra', name: 'From Veyra' },
  ];
  const IDEAS: { name: string; blurb: string; type: WidgetType; cfg?: Cfg; icon: WidgetType }[] = [
    { name: 'Hacker News', blurb: 'The front page, refreshed every half hour', type: 'feed', cfg: { url: FEEDS.hackernews }, icon: 'feed' },
    { name: 'A price to watch', blurb: 'Pick the price on a shop page; get a notice when it drops', type: 'watch', cfg: { mode: 'number', notify: 'below' }, icon: 'watch' },
    { name: 'A subreddit, a channel, a repository', blurb: "Top posts of a subreddit, a YouTube channel's videos, a GitHub project's releases", type: 'feed', icon: 'feed' },
    { name: 'Bitcoin and Ether', blurb: 'Spot prices in your currency, display only', type: 'crypto', cfg: { coins: ['BTC', 'ETH'] }, icon: 'crypto' },
  ];

  const match = (...texts: string[]) => {
    const q = query.trim().toLowerCase();
    return !q || texts.some((t) => t.toLowerCase().includes(q));
  };
  const visible = $derived(TYPES.filter((t) => match(SPECS[t].name, ABOUT[t].blurb, t)));
  const ideas = $derived(IDEAS.filter((i) => match(i.name, i.blurb)));

  onMount(() => {
    dialog.showModal();
  });
</script>

<dialog bind:this={dialog} class="picker" aria-labelledby="picker-title" onclose={onclose} onclick={(e) => e.target === dialog && dialog.close()}>
  <div class="inner">
    <div class="phead">
      <h1 id="picker-title">Add a widget</h1>
      <label class="search">
        <WIcon name="search" size={16} />
        <input class="field" type="search" placeholder="Search widgets" aria-label="Search widgets" bind:value={query} />
      </label>
      <button type="button" class="button ghost square" aria-label="Close" onclick={() => dialog.close()}><WIcon name="close" size={18} /></button>
    </div>
    <div class="scroll">
      {#each GROUPS as g (g.id)}
        {@const items = visible.filter((t) => ABOUT[t].category === g.id)}
        {#if items.length}
          <section>
            <h2>{g.name}</h2>
            <div class="cards">
              {#each items as t (t)}
                {@const s = SPECS[t]}
                <button type="button" class="pick" data-type={t} onclick={() => onadd(t)}>
                  <span class="preview p-{t}" aria-hidden="true">
                    <span class="ic"><KIcon name={t} size={22} /></span>
                    <span class="mock"><i></i><i></i><i></i></span>
                  </span>
                  <span class="text">
                    <strong>{s.name}</strong>
                    <span>{ABOUT[t].blurb}</span>
                    {#if ABOUT[t].hosts}<small>Connects to {ABOUT[t].hosts!.filter((h) => !h.startsWith('geocoding')).join(', ')}</small>{/if}
                  </span>
                </button>
              {/each}
            </div>
          </section>
        {/if}
      {/each}
      {#if ideas.length}
        <section>
          <h2>Ideas</h2>
          <div class="ideas">
            {#each ideas as i (i.name)}
              <button type="button" class="idea" onclick={() => onadd(i.type, i.cfg)}>
                <span class="ic small"><KIcon name={i.icon} size={18} /></span>
                <span class="text"><strong>{i.name}</strong><span>{i.blurb}</span></span>
              </button>
            {/each}
          </div>
        </section>
      {/if}
      {#if !visible.length && !ideas.length}
        <p class="none">No widget matches "{query}".</p>
      {/if}
      <p class="privacy">
        Live widgets are fetched by Veyra itself, only from the addresses you give them (and the weather, currency and
        crypto services named above), without cookies. Everything else stays on this device.
      </p>
    </div>
  </div>
</dialog>

<style>
  .picker {
    width: min(860px, calc(100vw - 32px));
    max-height: min(760px, calc(100vh - 48px));
    padding: 0;
    border: 0;
  }
  .inner {
    display: flex;
    flex-direction: column;
    max-height: min(760px, calc(100vh - 48px));
  }
  .phead {
    display: flex;
    align-items: center;
    gap: var(--space-3);
    padding: 18px 18px 14px 24px;
    border-bottom: var(--border-w) solid var(--border);
  }
  h1 {
    flex: 1;
    margin: 0;
    font-size: var(--text-xl);
  }
  .search {
    position: relative;
    display: flex;
    align-items: center;
    color: var(--text-tertiary);
  }
  .search :global(.wicon) {
    position: absolute;
    inset-inline-start: 10px;
    pointer-events: none;
  }
  .search input {
    width: 220px;
    padding-inline-start: 34px;
  }
  .square {
    width: var(--control-h);
    padding: 0;
  }
  .scroll {
    overflow-y: auto;
    padding: 6px 24px 22px;
  }
  h2 {
    margin: 18px 0 10px;
    color: var(--text-secondary);
    font-size: var(--text-sm);
    font-weight: var(--weight-medium);
  }
  .cards {
    display: grid;
    grid-template-columns: repeat(auto-fill, minmax(240px, 1fr));
    gap: 12px;
  }
  .pick,
  .idea {
    display: flex;
    gap: 12px;
    padding: 10px;
    border: 0;
    border-radius: var(--radius-lg);
    background: var(--surface);
    box-shadow: inset 0 0 0 var(--border-w) var(--border);
    color: inherit;
    text-align: start;
    cursor: pointer;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      box-shadow var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  .pick:hover,
  .idea:hover {
    background: var(--surface-hover);
    box-shadow: inset 0 0 0 var(--border-w) color-mix(in oklab, var(--accent) 40%, var(--border));
  }
  .pick:active,
  .idea:active {
    scale: 0.98;
  }
  .preview {
    position: relative;
    display: grid;
    place-items: center;
    flex: none;
    width: 84px;
    height: 72px;
    overflow: hidden;
    border-radius: 10px;
    background: linear-gradient(150deg, color-mix(in oklab, var(--accent) 16%, var(--surface-raised)), var(--surface-raised));
    box-shadow: inset 0 0 0 var(--border-w) var(--border);
    color: var(--accent);
  }
  .ic {
    position: relative;
    z-index: 1;
    display: grid;
    place-items: center;
    width: 38px;
    height: 38px;
    border-radius: 11px;
    background: var(--surface-raised);
    box-shadow: var(--rim), 0 2px 8px color-mix(in oklab, var(--accent) 22%, transparent);
  }
  .ic.small {
    width: 34px;
    height: 34px;
    color: var(--accent);
  }
  /* Faint content lines behind the icon: each kind's own rhythm. */
  .mock {
    position: absolute;
    inset: 8px;
    display: grid;
    align-content: end;
    gap: 4px;
    opacity: 0.5;
  }
  .mock i {
    height: 4px;
    border-radius: 2px;
    background: color-mix(in oklab, var(--accent) 35%, transparent);
  }
  .mock i:nth-child(2) {
    width: 70%;
  }
  .mock i:nth-child(3) {
    width: 45%;
  }
  .p-clock .mock,
  .p-countdown .mock,
  .p-json .mock,
  .p-watch .mock {
    align-content: start;
  }
  .p-calendar .mock {
    grid-template-columns: repeat(3, 1fr);
  }
  .p-calendar .mock i {
    width: auto !important;
  }
  .text {
    display: grid;
    align-content: center;
    gap: 2px;
    min-width: 0;
  }
  .text strong {
    font-weight: var(--weight-semibold);
  }
  .text span {
    color: var(--text-secondary);
    font-size: var(--text-sm);
    line-height: 1.35;
  }
  .text small {
    color: var(--text-tertiary);
    font-size: var(--text-xs);
  }
  .ideas {
    display: grid;
    grid-template-columns: repeat(auto-fill, minmax(320px, 1fr));
    gap: 10px;
  }
  .idea {
    align-items: center;
  }
  .none {
    color: var(--text-secondary);
  }
  .privacy {
    margin: 22px 0 0;
    color: var(--text-tertiary);
    font-size: var(--text-xs);
  }
</style>
