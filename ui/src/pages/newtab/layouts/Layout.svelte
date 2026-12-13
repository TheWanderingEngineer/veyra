<script lang="ts">
  // The layouts of NTP-008 in one lazy chunk (NewTab.svelte loads it when one is shown): Focus ("pomodoro"),
  // Dashboard, Zen, Split, Agenda and Cinema. Each places the page's pieces (types.ts) as direct children of the page's
  // .stage, so the optional widgets the page mounts there later (the reading list and meters, Extras.svelte) take part
  // in the layout's grid too. Local data only: nothing here fetches anything.
  import type { LayoutProps } from './types';
  import Agenda from './Agenda.svelte';
  import Cinema from './Cinema.svelte';
  import Dashboard from './Dashboard.svelte';
  import FocusLayout from './FocusLayout.svelte';
  import Split from './Split.svelte';
  import Zen from './Zen.svelte';

  // Passed on by name: spreading props would pull Svelte's props-spreading helpers into the runtime chunk every page
  // shares (its size budget).
  let { style, config, sites, isPrivate, onChange, onOpen, clock, search, tiles, focus, closed, quote, intro }: LayoutProps = $props();
</script>

{#if style === 'pomodoro'}
  <FocusLayout {style} {config} {sites} {isPrivate} {onChange} {onOpen} {clock} {search} {tiles} {focus} {closed} {quote} {intro} />
{:else if style === 'dashboard'}
  <Dashboard {style} {config} {sites} {isPrivate} {onChange} {onOpen} {clock} {search} {tiles} {focus} {closed} {quote} {intro} />
{:else if style === 'zen'}
  <Zen {style} {config} {sites} {isPrivate} {onChange} {onOpen} {clock} {search} {tiles} {focus} {closed} {quote} {intro} />
{:else if style === 'split'}
  <Split {style} {config} {sites} {isPrivate} {onChange} {onOpen} {clock} {search} {tiles} {focus} {closed} {quote} {intro} />
{:else if style === 'agenda'}
  <Agenda {style} {config} {sites} {isPrivate} {onChange} {onOpen} {clock} {search} {tiles} {focus} {closed} {quote} {intro} />
{:else if style === 'cinema'}
  <Cinema {style} {config} {sites} {isPrivate} {onChange} {onOpen} {clock} {search} {tiles} {focus} {closed} {quote} {intro} />
{/if}
