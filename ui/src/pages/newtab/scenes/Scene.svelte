<script lang="ts">
  // The animated background's canvas (lazy chunk with runner.ts). Fades in over the static poster once the scene
  // has drawn its first frame; a new canvas per scene (the parent keys it), released when it goes away.
  import { onMount } from 'svelte';
  import type { AnimatedBackground } from '../config';
  import { startScene, type SceneHandle } from './runner';

  let { id, speed }: { id: AnimatedBackground; speed: number } = $props();

  let canvas: HTMLCanvasElement;
  let live = $state(false);
  let handle: SceneHandle | null = null;

  onMount(() => {
    handle = startScene(canvas, id, speed, () => (live = true));
    return () => handle?.destroy();
  });

  $effect(() => {
    handle?.setSpeed(speed);
  });
</script>

<canvas bind:this={canvas} class:live aria-hidden="true"></canvas>

<style>
  canvas {
    position: absolute;
    inset: 0;
    display: block;
    width: 100%;
    height: 100%;
    opacity: 0;
    transition: opacity 1.2s var(--ease-standard);
  }
  canvas.live {
    opacity: 1;
  }
  @media (prefers-reduced-motion: reduce) {
    canvas {
      transition: none;
    }
  }
</style>
