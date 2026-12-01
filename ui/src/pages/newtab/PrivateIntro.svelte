<script lang="ts">
  // "Private window" explainer on the new tab page of private windows (INC-001, INC-003). Loaded only there (lazy
  // chunk), together with the private tint: the page is private when the browser served it with
  // <html data-private> (app/core/ui_scheme.cc).
  import '../../styles/private.css';
</script>

<section class="private-intro" aria-labelledby="private-intro-title">
  <h2 id="private-intro-title">
    <svg width="18" height="18" viewBox="0 0 24 24" aria-hidden="true">
      <path d="M3 10h18M6.5 10l1.6-5h7.8l1.6 5" />
      <circle cx="7.5" cy="16" r="3" />
      <circle cx="16.5" cy="16" r="3" />
      <path d="M10.5 16h3" />
    </svg>
    Private window
  </h2>
  <p>
    Veyra does not save the pages you visit here to history. Cookies and site data stay in memory and are deleted
    when you close the last private window.
  </p>
  <p class="note">
    Downloads and bookmarks you create are kept. Sites, your network and your internet provider can still see your
    activity.
  </p>
</section>

<style>
  /* A sheet on the (tinted) window: title in the accent with the private glyph, then the two short paragraphs. */
  .private-intro {
    max-width: 520px;
    padding: var(--space-4) var(--space-5) var(--space-5);
    border: var(--border-w) solid var(--border);
    border-radius: var(--radius-xl);
    background: var(--surface);
    box-shadow: var(--rim), var(--shadow-1);
    color: var(--text-primary);
    font-size: var(--text-md);
    line-height: 1.55;
  }
  h2 {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    margin: 0 0 var(--space-2);
    color: var(--accent);
    font-size: var(--text-lg);
    font-weight: var(--weight-semibold);
    letter-spacing: -0.01em;
  }
  svg {
    fill: none;
    stroke: currentColor;
    stroke-width: 1.75;
    stroke-linecap: round;
    stroke-linejoin: round;
  }
  p {
    margin: 0;
  }
  .note {
    margin-top: var(--space-2);
    color: var(--text-secondary);
  }
</style>
