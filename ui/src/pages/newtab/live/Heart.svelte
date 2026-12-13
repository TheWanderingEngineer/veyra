<script lang="ts">
  // The favorite toggle of a live background (NTP-010): an outlined heart, filled when the clip is a favorite. It
  // flips at once (the browser keeps the list, syncs it and tells the other new tab pages); |onError| hears a failure.
  import { isFavorite, setFavorite } from './store.svelte';

  let {
    id,
    name,
    size = 16,
    tabindex,
    onError,
  }: { id: string; name: string; size?: number; tabindex?: number; onError?: (text: string) => void } = $props();

  const on = $derived(isFavorite(id));
  let pop = $state(0);

  async function toggle(event: MouseEvent) {
    event.stopPropagation();
    const next = !on;
    if (next) pop++;
    try {
      await setFavorite(id, next);
    } catch {
      onError?.(`Could not ${next ? 'add' : 'remove'} “${name}” ${next ? 'to' : 'from'} favorites.`);
    }
  }
</script>

<button
  type="button"
  class="heart"
  class:on
  {tabindex}
  aria-pressed={on}
  aria-label={on ? `Remove ${name} from favorites` : `Add ${name} to favorites`}
  title={on ? 'Remove from favorites' : 'Add to favorites'}
  onclick={toggle}
>
  {#key pop}
    <svg class:pop={pop > 0 && on} viewBox="0 0 24 24" width={size} height={size} aria-hidden="true">
      <path
        d="M12 20.3s-7.6-4.6-9.3-9.2C1.6 8 3.4 4.6 6.9 4.2c2.1-.2 3.9.9 5.1 2.6 1.2-1.7 3-2.8 5.1-2.6 3.5.4 5.3 3.8 4.2 6.9-1.7 4.6-9.3 9.2-9.3 9.2z"
      />
    </svg>
  {/key}
</button>

<style>
  .heart {
    display: grid;
    place-items: center;
    width: 30px;
    height: 30px;
    padding: 0;
    border: 0;
    border-radius: var(--radius-full);
    background: rgb(0 0 0 / 0.45);
    color: #fff;
    cursor: pointer;
    backdrop-filter: blur(8px);
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      scale var(--motion-micro) var(--ease-standard);
  }
  .heart:hover {
    background: rgb(0 0 0 / 0.62);
  }
  .heart:active {
    scale: 0.9;
  }
  .heart:focus-visible {
    outline: 2px solid var(--focus-ring);
    outline-offset: 2px;
  }
  path {
    fill: transparent;
    stroke: currentColor;
    stroke-width: 2;
    stroke-linejoin: round;
    transition:
      fill var(--motion-micro) var(--ease-standard),
      stroke var(--motion-micro) var(--ease-standard);
  }
  .on path {
    fill: #ff5a7a;
    stroke: #ff5a7a;
  }
  .pop {
    animation: pop 0.36s var(--ease-spring, ease-out);
  }
  @keyframes pop {
    40% {
      scale: 1.28;
    }
  }
  @media (prefers-reduced-motion: reduce) {
    .pop {
      animation: none;
    }
  }
</style>
