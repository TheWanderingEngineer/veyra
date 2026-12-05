// A tiny local site for design screenshots (tools/design/shots.ps1): pages with realistic titles and favicons so
// the sidebar's tab list looks like real use. Loopback only, no network.  node demo_server.mjs <port file>
import { createServer } from 'node:http';
import { writeFileSync } from 'node:fs';

const SITES = {
  mail: ['Inbox (3) - Fernmail', '#d93025', 'M'],
  docs: ['Q4 planning notes - Docs', '#1a73e8', 'D'],
  code: ['veyra/ui: tab list motion by moy - Pull Request #212', '#24292f', 'G'],
  video: ['Lo-fi beats to focus to - StreamTube', '#ff0033', 'S'],
  news: ['Morning briefing: the stories that matter today', '#0b6e4f', 'N'],
  maps: ['Lisbon to Porto - Directions', '#34a853', 'L'],
  shop: ['Mechanical keyboards - Keywerk', '#f59e0b', 'K'],
  wiki: ['Aurora - Encyclopedia', '#6b7280', 'W'],
  music: ['Discover Weekly - Tunely', '#1db954', 'T'],
  chat: ['#design - Slate', '#7c3aed', 'S'],
  cal: ['Calendar - Week 49', '#ea4335', 'C'],
  read: ['How compositors schedule frames - Longform', '#111827', 'L'],
};

const icon = (color, letter) =>
  `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 32 32"><rect width="32" height="32" rx="8" fill="${color}"/>` +
  `<text x="16" y="23" font-family="Arial,sans-serif" font-size="20" font-weight="700" text-anchor="middle" fill="#fff">${letter}</text></svg>`;

const page = (title, color) => `<!doctype html><html><head><meta charset="utf-8"><title>${title}</title>
<link rel="icon" type="image/svg+xml" href="favicon.svg">
<style>body{margin:0;font:16px/1.6 system-ui,sans-serif;color:#1f2330;background:#fafafa}
header{height:64px;background:${color};opacity:.92}main{max-width:720px;margin:48px auto;padding:0 24px}
h1{font-size:32px;line-height:1.2}p{color:#4b5163}a{color:${color}}</style></head>
<body><header></header><main><h1>${title}</h1>
<p>A local page for Veyra's design screenshots. Nothing here is loaded from the network.</p>
<p><a href="../docs/">A link to another page</a> · <a href="../wiki/" target="_blank">A link that opens a new tab</a></p>
<p>${'Lorem ipsum dolor sit amet, consectetur adipiscing elit. '.repeat(30)}</p></main></body></html>`;

const server = createServer((req, res) => {
  const [, name, file] = req.url.split('?')[0].split('/');
  const site = SITES[name];
  if (!site) {
    res.writeHead(404).end('not found');
  } else if (file === 'favicon.svg') {
    res.writeHead(200, { 'content-type': 'image/svg+xml', 'cache-control': 'no-store' }).end(icon(site[1], site[2]));
  } else if (file === 'slow') {
    // Never finishes: a tab that keeps loading (spinner).
    res.writeHead(200, { 'content-type': 'text/html' });
    res.write(`<!doctype html><title>${site[0]}</title><p>loading`);
  } else {
    res.writeHead(200, { 'content-type': 'text/html; charset=utf-8', 'cache-control': 'no-store' }).end(page(site[0], site[1]));
  }
});
server.listen(0, '127.0.0.1', () => {
  const port = server.address().port;
  if (process.argv[2]) writeFileSync(process.argv[2], String(port));
  console.log(`demo server on http://127.0.0.1:${port}/ (${Object.keys(SITES).join(', ')})`);
});
