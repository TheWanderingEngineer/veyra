// Split view (WS-001) in the tab list, a lazy chunk that PanelChrome starts: the two rows of a pair get
// data-split="first" / "second" (styles/split.css, loaded with the first pair, joins them; screen readers hear
// "Split view, left pane"), and the browser learns the theme's accent for the focused pane's ring (split.colors).
// The pairs come in "split.state" events (and the split.state call at start), not in the tab list's state, so the
// sidebar's startup code stays as is. Rows the tab list creates later get their mark through the observer.
// docs/bridge/splitview.md.
import { hexColor, parsePairs, splitLabel, type SplitInfo } from './splitModel';
import { call, onFeatureEvent, send } from './store.svelte';

/** Starts the marks under |aside|; returns the stop function. */
export function startSplitMarks(aside: HTMLElement): () => void {
  let pairs = new Map<number, SplitInfo>();
  let lastAccent = '';

  const markRows = () => {
    for (const row of aside.querySelectorAll<HTMLElement>('.tabs .tab[data-key]')) {
      const key = row.dataset.key ?? '';
      const info = key[0] === 't' ? pairs.get(Number(key.slice(1))) : undefined;
      const side = info ? (info.first ? 'first' : 'second') : null;
      const label = info ? splitLabel(info) : null;
      if (row.getAttribute('data-split') === side && row.getAttribute('aria-roledescription') === label) continue;
      if (side && label) {
        row.setAttribute('data-split', side);
        row.setAttribute('aria-roledescription', label);
      } else {
        row.removeAttribute('data-split');
        row.removeAttribute('aria-roledescription');
      }
    }
  };

  const sendAccent = () => {
    if (!pairs.size) return;
    const probe = document.createElement('span');
    probe.style.cssText = 'position:absolute;width:0;height:0;color:var(--accent)';
    document.body.append(probe);
    const accent = hexColor(getComputedStyle(probe).color);
    probe.remove();
    if (!accent || accent === lastAccent) return;
    lastAccent = accent;
    void send('split.colors', { accent });
  };

  const apply = (data: unknown) => {
    pairs = parsePairs(data);
    if (pairs.size) void import('../styles/split.css');
    markRows();
    sendAccent();
  };

  const stopEvents = onFeatureEvent('split.state', apply);
  void call('split.state').then(apply, () => {});
  const rows = new MutationObserver(markRows);
  rows.observe(aside, { childList: true, subtree: true });
  // The accent follows the theme, the finish and the system's light / dark.
  const theme = new MutationObserver(sendAccent);
  theme.observe(document.documentElement, { attributes: true, attributeFilter: ['data-theme', 'data-finish', 'style'] });
  const scheme = window.matchMedia('(prefers-color-scheme: dark)');
  scheme.addEventListener('change', sendAccent);
  return () => {
    stopEvents();
    rows.disconnect();
    theme.disconnect();
    scheme.removeEventListener('change', sendAccent);
  };
}
