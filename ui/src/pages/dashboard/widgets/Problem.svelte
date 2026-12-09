<script lang="ts">
  // A live widget's trouble (offline, the site answered 404, blocked by Shields) with Try again. Shown instead of the
  // content only when there is nothing older to show; otherwise the header's status says it quietly.
  import WIcon from '../WIcon.svelte';
  let { text, offline = false, onretry }: { text: string; offline?: boolean; onretry?: () => void } = $props();
</script>

<div class="problem" role="status">
  <WIcon name={offline ? 'offline' : 'refresh'} size={20} />
  <p dir="auto">{offline ? 'You are offline. This updates when the connection is back.' : text}</p>
  {#if onretry && !offline}<button type="button" class="link-button" onclick={onretry}>Try again</button>{/if}
</div>

<style>
  .problem {
    display: flex;
    flex: 1;
    flex-direction: column;
    align-items: center;
    justify-content: center;
    gap: var(--space-2);
    padding: var(--space-3) var(--space-4);
    color: var(--text-tertiary);
    text-align: center;
  }
  p {
    max-width: 34ch;
    margin: 0;
    color: var(--text-secondary);
    font-size: var(--text-sm);
    overflow-wrap: anywhere;
  }
</style>
