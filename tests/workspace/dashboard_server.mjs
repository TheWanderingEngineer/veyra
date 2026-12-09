// Loopback server of the Dashboard end-to-end test (WRK-005; dashboard_e2e.ps1 / dashboard_e2e_mac.sh):
//   node dashboard_server.mjs <port file> <log file>
// Pages whose content the test changes (/set?price=…&items=…&count=…), so the widgets' change detection can be
// checked offline:
//   /shop.html        a product page: the price in <span id="price">, the stock line in <p class="stock">
//   /blog.html        a page that names its feed (<link rel="alternate" type="application/rss+xml">)
//   /feed.xml         RSS 2.0, the newest |items| posts
//   /data.json        {"data": {"count": <count>, "items": [...]}}
//   /pic.png          a 1x1 PNG; /favicon.ico the same
//   /big.txt          3 MiB of text (over the 2 MiB cap)
//   /slow             answers after 20 s (over the 15 s timeout)
//   /cookie           sets a cookie; every request logs whether a Cookie header came with it
//   /redirect         302 to /data.json; /loop redirects to itself
//   /to-local         302 to http://127.0.0.1:<port>/data.json (used through a public-looking *.test name)
//   /binary           application/octet-stream
// Every request is logged as one JSON line {path, host, cookie, ua}.
import { createServer } from 'node:http';
import { appendFileSync, writeFileSync } from 'node:fs';

const [portFile, logFile] = process.argv.slice(2);
const state = { price: '$120.00', stock: 'Sold out', items: 3, count: 5 };
const PNG = Buffer.from('iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mP8z8BQDwAEhQGAhKmMIQAAAABJRU5ErkJggg==', 'base64');

function feed() {
  const items = [];
  for (let i = state.items; i >= 1; i--) {
    items.push(`<item><title>Post number ${i}</title><link>/posts/${i}</link><pubDate>${new Date(Date.UTC(2026, 11, i, 9)).toUTCString()}</pubDate><description>&lt;p&gt;Text of post ${i}&lt;/p&gt;</description></item>`);
  }
  return `<?xml version="1.0" encoding="UTF-8"?><rss version="2.0"><channel><title>Fixture blog</title><link>/blog.html</link>${items.join('')}</channel></rss>`;
}

const server = createServer((req, res) => {
  const url = new URL(req.url, 'http://x');
  appendFileSync(logFile, `${JSON.stringify({ path: url.pathname + url.search, host: req.headers.host, cookie: req.headers.cookie ?? '', ua: req.headers['user-agent'] ?? '' })}\n`);
  const send = (code, type, body, extra = {}) => {
    res.writeHead(code, { 'content-type': type, 'cache-control': 'no-store', ...extra });
    res.end(body);
  };
  switch (url.pathname) {
    case '/set':
      for (const k of ['price', 'stock']) if (url.searchParams.has(k)) state[k] = url.searchParams.get(k);
      for (const k of ['items', 'count']) if (url.searchParams.has(k)) state[k] = Number(url.searchParams.get(k));
      return send(200, 'application/json', JSON.stringify(state));
    case '/shop.html':
      return send(200, 'text/html; charset=utf-8', `<!doctype html><html><head><title>Fixture shop</title><script>document.title = 'ran'</script></head>
<body><header class="top"><a href="/">Shop</a></header><main id="main"><article class="product"><h1>Kettle</h1>
<div class="buy"><span class="label">Price</span> <span id="price" class="amount">${state.price}</span></div>
<p class="stock">${state.stock}</p><img class="photo" src="/pic.png" alt="Kettle"></article></main></body></html>`);
    case '/blog.html':
      return send(200, 'text/html; charset=utf-8', `<!doctype html><html><head><title>Fixture blog</title>
<link rel="alternate" type="application/rss+xml" title="Posts" href="/feed.xml"></head><body><h1>Blog</h1></body></html>`);
    case '/feed.xml':
      return send(200, 'application/rss+xml; charset=utf-8', feed());
    case '/data.json':
      return send(200, 'application/json', JSON.stringify({ data: { count: state.count, items: [{ name: 'a' }, { name: 'b' }] } }));
    case '/pic.png':
    case '/favicon.ico':
      return send(200, 'image/png', PNG);
    case '/big.txt':
      return send(200, 'text/plain', 'x'.repeat(3 * 1024 * 1024));
    case '/slow':
      return void setTimeout(() => send(200, 'text/plain', 'late'), 20000);
    case '/cookie':
      return send(200, 'text/plain', 'cookie set', { 'set-cookie': 'veyra_dash_test=1; Path=/; Max-Age=3600' });
    case '/echo':
      return send(200, 'application/json', JSON.stringify({ cookie: req.headers.cookie ?? '' }));
    case '/redirect':
      return send(302, 'text/plain', '', { location: '/data.json' });
    case '/loop':
      return send(302, 'text/plain', '', { location: `/loop?n=${Number(url.searchParams.get('n') ?? 0) + 1}` });
    case '/to-local':
      return send(302, 'text/plain', '', { location: `http://127.0.0.1:${server.address().port}/data.json` });
    case '/binary':
      return send(200, 'application/octet-stream', Buffer.alloc(64, 1));
    default:
      return send(404, 'text/plain', 'not found');
  }
});
server.listen(0, '127.0.0.1', () => writeFileSync(portFile, String(server.address().port)));
