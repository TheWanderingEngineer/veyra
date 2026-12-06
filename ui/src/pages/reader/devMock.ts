// `npm run dev` stand-in for the browser on veyra://reader/ (never used inside CEF).
let prefs: Record<string, unknown> = { theme: 'system', font: 'serif', size: 19, width: 1, spacing: 1, align: 'start' };

const ARTICLE = `<!doctype html><html lang="en"><head><title>The quiet art of reading slowly</title>
<meta property="og:site_name" content="Example Journal"></head><body><nav>Home · About</nav><article>
<h1>The quiet art of reading slowly</h1><p class="byline">By A. Writer</p>
${Array.from({ length: 14 }, (_, i) => `<p>Paragraph ${i + 1}. Reading slowly is not about speed but attention: the sentence, the turn of a phrase, the small pause before the next idea. <a href="https://example.com/more">A link</a> sits here, and <code>inline code</code> too.</p>`).join('')}
<h2>Code</h2><pre><code>function hello() {\n  return 'world';\n}</code></pre>
<blockquote>Quotes stand apart, quietly.</blockquote></article><footer>Footer</footer></body></html>`;

export function devMock(cmd: string, args: Record<string, unknown>): unknown {
  switch (cmd) {
    case 'readinglist.article':
      return {
        url: 'https://example.com/slow-reading',
        html: ARTICLE,
        title: 'The quiet art of reading slowly',
        site: 'Example Journal',
        lang: 'en',
        dir: '',
        private: false,
        offline: !!args.id,
        saved: true,
        item: { id: '0123456789abcdef0123456789abcdef', read: false, permille: 0, minutes: 3, title: '' },
      };
    case 'readinglist.prefs':
      return prefs;
    case 'readinglist.setPrefs':
      prefs = { ...prefs, ...args };
      return prefs;
    default:
      return { ok: true };
  }
}
