// The search extras of veyra://settings/, a lazy chunk loaded on the first search (page JS budget): the matched words
// highlighted in the results (CSS Custom Highlight API, no DOM changes in the sections) and intent search (UI-023,
// src/lib/intent/): "make text bigger", "الوضع الليلي" -> the best rows (BestMatches.svelte: jump and highlight) and
// the few browser actions this page may run (lexicon SETTINGS_ACTIONS: commands.runPage).
import { buildIndex, commandDocs, searchIntents, sectionDocs, type Hit, type Index } from '../../lib/intent/engine';
import { SETTINGS_ACTIONS } from '../../lib/intent/lexicon';
import { SECTIONS } from './sections';

export { default as Best } from './BestMatches.svelte';
export type { Hit };

let index: Index | null = null;

/** The best targets for |query| (none for an empty one). */
export function hits(query: string): Hit[] {
  if (!query.trim()) return [];
  index ??= buildIndex([...sectionDocs(SECTIONS), ...commandDocs(SETTINGS_ACTIONS)]);
  return searchIntents(index, query, 5);
}

/** |matched| (the literal search) plus the rows intent search found and their sections. */
export function union(matched: Set<string>, found: Hit[]): Set<string> {
  const out = new Set(matched);
  for (const h of found) {
    if (!h.target.startsWith('setting:')) continue;
    const id = h.target.slice(8);
    const s = SECTIONS.find((x) => x.id === id || x.entries?.some((e) => e.id === id));
    if (!s) continue;
    out.add(id);
    out.add(s.id);
  }
  return out;
}

/** Highlights |words| in the text under |root| while it changes; returns the stop function. */
export function highlight(root: HTMLElement, words: string[]): () => void {
  const list = words.filter((w) => w.length > 1);
  const registry = typeof CSS !== 'undefined' ? CSS.highlights : undefined;
  if (!registry || !list.length) return () => {};
  let frame = 0;
  const paint = () => {
    frame = 0;
    const ranges: Range[] = [];
    const walker = document.createTreeWalker(root, NodeFilter.SHOW_TEXT, {
      acceptNode: (n) =>
        n.parentElement?.closest('option, textarea, script, style, .results-head, .best') ? NodeFilter.FILTER_REJECT : NodeFilter.FILTER_ACCEPT,
    });
    for (let n = walker.nextNode(); n; n = walker.nextNode()) {
      const text = (n.nodeValue ?? '').toLowerCase();
      for (const w of list) {
        for (let i = text.indexOf(w); i >= 0; i = text.indexOf(w, i + w.length)) {
          const r = new Range();
          r.setStart(n, i);
          r.setEnd(n, i + w.length);
          ranges.push(r);
        }
      }
    }
    registry.set('st-match', new Highlight(...ranges));
  };
  paint();
  // Sections load and fill in after the search started.
  const observer = new MutationObserver(() => (frame ||= requestAnimationFrame(paint)));
  observer.observe(root, { childList: true, subtree: true, characterData: true });
  return () => {
    observer.disconnect();
    cancelAnimationFrame(frame);
    registry.delete('st-match');
  };
}
