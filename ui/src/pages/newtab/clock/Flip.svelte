<script lang="ts">
  // One card of the flip clock (NTP-009): two digits on a split card. A change flips the old top half down over the
  // new one, then the new bottom half falls into place (two 3D transforms on their own layers, 0.6 s; nothing is laid
  // out again; transforms only, so the compositor runs it). Without |animate| (reduced motion, previews) the digits just change.
  import { untrack } from 'svelte';

  let { value, animate }: { value: string; animate: boolean } = $props();

  // The digits before the last change and how many changes so far (a new number restarts the flip animation).
  // Plain variables kept by the derivation: it runs once per new value.
  let last = untrack(() => value);
  let before = last;
  let count = 0;
  const flip = $derived.by(() => {
    if (value !== last) {
      before = last;
      last = value;
      count++;
    }
    return { shown: value, prev: before, flips: count };
  });
  const shown = $derived(flip.shown);
  const prev = $derived(flip.prev);
  const flips = $derived(flip.flips);
</script>

<span class="card" aria-hidden="true">
  <span class="half top"><span>{shown}</span></span>
  <span class="half bottom"><span>{animate && flips ? prev : shown}</span></span>
  {#if animate && flips}
    {#key flips}
      <span class="half top flap out"><span>{prev}</span></span>
      <span class="half bottom flap in"><span>{shown}</span></span>
    {/key}
  {/if}
</span>

<style>
  /* A card: two halves of the same box (each shows half of the digits), a hairline hinge between them. */
  .card {
    position: relative;
    display: inline-block;
    width: 1.32em;
    height: 1.18em;
    border-radius: 0.1em;
    background: linear-gradient(#25232f, #1b1a23);
    box-shadow:
      0 0.04em 0 rgb(0 0 0 / 0.35),
      0 0.12em 0.3em -0.06em rgb(0 0 0 / 0.45),
      inset 0 1px 0 rgb(255 255 255 / 0.07);
    color: #f4f3fa;
    perspective: 3.2em;
  }
  .card::after {
    content: '';
    position: absolute;
    z-index: 3;
    inset: calc(50% - 0.012em) 0 auto;
    height: 0.024em;
    background: rgb(0 0 0 / 0.55);
  }
  .half {
    position: absolute;
    left: 0;
    right: 0;
    height: 50%;
    overflow: hidden;
    border-radius: inherit;
    backface-visibility: hidden;
  }
  .half > span {
    position: absolute;
    left: 0;
    right: 0;
    height: 200%;
    display: grid;
    place-items: center;
    line-height: 1;
  }
  .top {
    top: 0;
    border-bottom-left-radius: 0;
    border-bottom-right-radius: 0;
    background: linear-gradient(#272531, #211f2a);
  }
  .top > span {
    top: 0;
  }
  .bottom {
    bottom: 0;
    border-top-left-radius: 0;
    border-top-right-radius: 0;
    background: linear-gradient(#1e1d26, #1a1922);
  }
  .bottom > span {
    bottom: 0;
  }
  .flap {
    z-index: 2;
    will-change: transform;
  }
  .out {
    transform-origin: 50% 100%;
    animation: fold-out 0.3s cubic-bezier(0.55, 0, 0.9, 0.45) both;
  }
  .in {
    transform-origin: 50% 0;
    animation: fold-in 0.32s 0.29s cubic-bezier(0.2, 0.8, 0.35, 1.08) both;
  }
  @keyframes fold-out {
    from {
      transform: rotateX(0deg);
    }
    to {
      transform: rotateX(-90deg);
    }
  }
  @keyframes fold-in {
    from {
      transform: rotateX(90deg);
    }
    to {
      transform: rotateX(0deg);
    }
  }
</style>
