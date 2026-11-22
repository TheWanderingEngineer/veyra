<!-- The "Offline" badge of the sidebar footer (UI-042, UI-009): a lazy chunk mounted by OfflineBadge.svelte. -->
<span class="badge" title="Windows reports no internet connection">
  <svg width="12" height="12" viewBox="0 0 24 24" aria-hidden="true">
    <path d="M2 8.8a15 15 0 0 1 4.2-2.6M9.6 5.2A15 15 0 0 1 22 8.8M5 12.9a10 10 0 0 1 5.2-2.6M8.5 16.4a5 5 0 0 1 7 0M12 20h.01M3 3l18 18" />
  </svg>
  Offline
</span>

<style>
  .badge {
    display: inline-flex;
    align-items: center;
    gap: 4px;
    height: 20px;
    padding: 0 var(--space-2);
    border-radius: var(--radius-full);
    background: color-mix(in oklab, var(--warning) 14%, transparent);
    color: var(--warning);
    font-size: var(--text-xs);
    font-weight: var(--weight-semibold);
    white-space: nowrap;
  }
  svg {
    fill: none;
    stroke: currentColor;
    stroke-width: 2;
    stroke-linecap: round;
    stroke-linejoin: round;
  }
  @media (forced-colors: active) {
    .badge {
      border: 1px solid CanvasText;
    }
  }
</style>
