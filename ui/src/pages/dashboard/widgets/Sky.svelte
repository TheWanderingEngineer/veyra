<script lang="ts">
  // A small drawn sky (weather widget): sun / moon, clouds, rain, snow, fog, a storm's bolt. Lines in currentColor
  // with the sun in a warm tone; no pictures fetched.
  import type { Sky } from '../services';
  let { sky, day = true, size = 24 }: { sky: Sky; day?: boolean; size?: number } = $props();
  const cloud = 'M7 18h9.5a3.5 3.5 0 0 0 .4-7 5 5 0 0 0-9.6 1.2A3 3 0 0 0 7 18z';
</script>

<svg class="sky" width={size} height={size} viewBox="0 0 24 24" aria-hidden="true" fill="none" stroke="currentColor" stroke-width="1.6" stroke-linecap="round" stroke-linejoin="round">
  {#if sky === 'clear'}
    {#if day}
      <g class="sun"><circle cx="12" cy="12" r="4.2" /><path d="M12 2.5v2M12 19.5v2M2.5 12h2M19.5 12h2M5.3 5.3l1.4 1.4M17.3 17.3l1.4 1.4M5.3 18.7l1.4-1.4M17.3 6.7l1.4-1.4" /></g>
    {:else}
      <path class="moon" d="M19 14.5A7.5 7.5 0 0 1 9.5 5a7.5 7.5 0 1 0 9.5 9.5z" />
    {/if}
  {:else if sky === 'partly'}
    {#if day}
      <g class="sun"><circle cx="9" cy="9" r="3.2" /><path d="M9 2.5v1.5M2.5 9H4M4.4 4.4l1 1M13.6 4.4l-1 1" /></g>
    {:else}
      <path class="moon" d="M13.5 9.5A5 5 0 0 1 7.5 3.5a5 5 0 1 0 6 6z" />
    {/if}
    <path d={cloud} class="fillbg" transform="translate(1.5 1.5)" />
  {:else}
    <path d={cloud} transform={sky === 'cloudy' ? '' : 'translate(0 -3)'} />
    {#if sky === 'fog'}
      <path d="M5 19.5h14M7 22h10" transform="translate(0 -1)" />
    {:else if sky === 'drizzle'}
      <path d="M9 18.5l-.5 1.5M13 18.5l-.5 1.5M17 18.5l-.5 1.5" />
    {:else if sky === 'rain'}
      <path class="drops" d="M8.5 18l-1 3M12.5 18l-1 3M16.5 18l-1 3" />
    {:else if sky === 'snow'}
      <path d="M8 19.5h.01M12 21h.01M16 19.5h.01M10 22.5h.01M14 22.5h.01" stroke-width="2.4" />
    {:else if sky === 'storm'}
      <path class="bolt" d="M12.5 16l-2 3.5h3l-2 3.5" />
    {/if}
  {/if}
</svg>

<style>
  .sky {
    flex: none;
    overflow: visible;
  }
  .sun {
    color: var(--warning, #e8a23a);
  }
  .moon {
    color: var(--text-secondary);
  }
  .fillbg {
    fill: var(--surface);
  }
  .drops {
    color: var(--accent);
  }
  .bolt {
    color: var(--warning, #e8a23a);
  }
</style>
