// Local article fixtures for tests/readinglist/readinglist_e2e.ps1 (RL-001..003, PG-006). Never a real site.
//
//   /en      a long English article inside site chrome (navigation, a "subscribe" box, a footer, a page script,
//            an inline image as a data: PNG, an image on an https loopback port that never answers, a code
//            block, a table, a quote, links)
//   /ar      the same kind of page in Arabic (lang="ar" dir="rtl")
//   /plain   a short page with no article (not readerable)
//
// Every request is appended to --log as one JSON line {path, time}, so the driver can tell that the offline phase
// asked nothing of this server. Usage: node readinglist_server.mjs --log <file> --port-file <file>
import { appendFileSync, writeFileSync } from 'node:fs';
import { createServer } from 'node:http';
import { deflateSync } from 'node:zlib';

const arg = (name) => {
  const i = process.argv.indexOf(name);
  return i > 0 ? process.argv[i + 1] : undefined;
};
const logFile = arg('--log');
const portFile = arg('--port-file');
if (!logFile || !portFile) {
  console.error('usage: node readinglist_server.mjs --log <file> --port-file <file>');
  process.exit(2);
}

// A small PNG (a warm gradient with a soft circle), made here so the fixture needs no files.
function png(w, h) {
  const crcTable = Array.from({ length: 256 }, (_, n) => {
    let c = n;
    for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
    return c >>> 0;
  });
  const crc = (buf) => {
    let c = 0xffffffff;
    for (const b of buf) c = crcTable[(c ^ b) & 0xff] ^ (c >>> 8);
    return (c ^ 0xffffffff) >>> 0;
  };
  const chunk = (type, data) => {
    const len = Buffer.alloc(4);
    len.writeUInt32BE(data.length);
    const td = Buffer.concat([Buffer.from(type, 'ascii'), data]);
    const c = Buffer.alloc(4);
    c.writeUInt32BE(crc(td));
    return Buffer.concat([len, td, c]);
  };
  const raw = Buffer.alloc((w * 3 + 1) * h);
  for (let y = 0; y < h; y++) {
    raw[y * (w * 3 + 1)] = 0;
    for (let x = 0; x < w; x++) {
      const o = y * (w * 3 + 1) + 1 + x * 3;
      const d = Math.hypot(x - w * 0.62, y - h * 0.45) / (h * 0.32);
      const sun = d < 1 ? 1 - d * d : 0;
      raw[o] = Math.min(255, 70 + (x / w) * 120 + sun * 90);
      raw[o + 1] = Math.min(255, 60 + (y / h) * 70 + sun * 70);
      raw[o + 2] = Math.min(255, 90 + ((w - x) / w) * 80 + sun * 20);
    }
  }
  const ihdr = Buffer.alloc(13);
  ihdr.writeUInt32BE(w, 0);
  ihdr.writeUInt32BE(h, 4);
  ihdr[8] = 8;
  ihdr[9] = 2;
  return Buffer.concat([
    Buffer.from([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a]),
    chunk('IHDR', ihdr),
    chunk('IDAT', deflateSync(raw)),
    chunk('IEND', Buffer.alloc(0)),
  ]);
}
const dataImage = `data:image/png;base64,${png(320, 180).toString('base64')}`;

const chrome = (lang, dir, title, site, description, body) => `<!doctype html>
<html lang="${lang}" dir="${dir}"><head><meta charset="utf-8">
<title>${title} | ${site}</title>
<meta property="og:site_name" content="${site}">
<meta name="description" content="${description}">
<style>body{font:15px sans-serif;margin:0} nav,aside,footer{background:#eee;padding:8px}</style>
<script>window.__fixtureScriptRan = true;</script>
</head><body>
<nav><a href="/">Home</a> · <a href="/plain">Topics</a> · <a href="/plain">Sign in</a></nav>
<aside class="promo">Subscribe now for unlimited fixture articles. Special offer.</aside>
<main><article>${body}</article></main>
<footer>Fixture footer · Privacy · Terms</footer>
<script>document.body.dataset.scripted = '1';</script>
</body></html>`;

const en = () => {
  const p = [
    'Most mornings start the same way: the kettle ticks as it warms, the window is still grey, and the cat has already claimed the chair nearest the radiator. Nothing about it is remarkable, which is exactly the point. A small ritual repeated every day becomes a kind of anchor, something steady to hold before the noise of the day arrives.',
    'The first cup is rarely about the coffee itself. It is about the pause it asks for. You cannot hurry water to the right temperature, and you cannot make the grounds bloom faster by staring at them. For three or four minutes the only sensible thing to do is wait, and waiting turns out to be a skill most of us have forgotten.',
    'People who keep a reading habit often describe the same feeling. A book read in short, regular sittings tends to stay with you longer than one swallowed in a single weekend. The mind needs gaps to settle what it took in; the pauses are part of the reading, not interruptions of it.',
    'There is a practical side as well. A quiet half hour before work is one of the few stretches of the day that nobody else has claimed. Messages can wait until the cup is empty. The rest of the world will still be there, a little louder than before, once the last page of the chapter is turned.',
    'None of this needs special equipment. A plain mug, a chair that does not wobble, and a lamp that does not glare are enough. The details matter less than the regularity: the same corner, the same hour, the same small set of motions that tell your attention it is safe to slow down.',
  ];
  const paras = (n) =>
    Array.from({ length: n }, (_, i) => `<p>${p[i % p.length]} <a href="/plain?from=${i}">Notes on section ${i + 1}</a>.</p>`).join('\n');
  return chrome(
    'en',
    'ltr',
    'The Quiet Art of the Morning Cup',
    'Fixture Journal',
    'Why a slow first cup of the day is worth the wait.',
    `<h1>The Quiet Art of the Morning Cup</h1>
<p class="byline">By A. Fixture</p>
${paras(4)}
<figure><img src="${dataImage}" alt="A warm sunrise gradient" width="320" height="180"><figcaption>Morning light over the kettle.</figcaption></figure>
<h2>Keeping the ritual simple</h2>
${paras(5)}
<blockquote><p>Waiting is not wasted time; it is time you finally get to notice.</p></blockquote>
<h2>A note for the curious</h2>
<p>If you track your brewing times, a tiny script is all it takes:</p>
<pre><code>const steep = (grams, ml) =&gt; Math.round((ml / grams) * 10) / 10;
console.log('ratio', steep(18, 300)); // 16.7
</code></pre>
<table><thead><tr><th>Method</th><th>Ratio</th><th>Minutes</th></tr></thead>
<tbody><tr><td>French press</td><td>1:15</td><td>4</td></tr><tr><td>Pour over</td><td>1:16</td><td>3</td></tr><tr><td>Cold brew</td><td>1:8</td><td>720</td></tr></tbody></table>
<p><img src="https://127.0.0.1:1/fixture-photo.png" alt="A photo from the web" width="300" height="200"></p>
${paras(6)}
<h2>Closing the book</h2>
${paras(4)}`,
  );
};

const ar = () => {
  const p = [
    'تبدأ معظم الصباحات بالطريقة نفسها: يغلي الماء ببطء، والنافذة ما زالت رمادية، والقطة قد سبقتنا إلى الكرسي الأقرب إلى المدفأة. لا شيء استثنائي في ذلك، وهذا بالضبط ما يمنحه قيمته. فالعادة الصغيرة التي تتكرر كل يوم تصبح مرساة نتمسك بها قبل أن يبدأ ضجيج النهار.',
    'الفنجان الأول لا يتعلق بالقهوة نفسها بقدر ما يتعلق بالتمهل الذي يطلبه منا. لا يمكنك أن تستعجل الماء حتى يبلغ حرارته المناسبة، ولا أن تجعل البن يتفتح أسرع بالتحديق فيه. لبضع دقائق يكون الانتظار هو الشيء المعقول الوحيد، والانتظار مهارة نسيها كثير منا.',
    'يصف من اعتادوا القراءة كل يوم الشعور ذاته. فالكتاب الذي يُقرأ على جلسات قصيرة منتظمة يبقى في الذاكرة أطول من كتاب يُلتهم في عطلة واحدة. يحتاج العقل إلى فسحات كي يستقر فيه ما قرأه، والوقفات جزء من القراءة لا انقطاع عنها.',
    'وللأمر جانب عملي أيضاً. فنصف الساعة الهادئة قبل العمل من الأوقات القليلة في اليوم التي لم يطالب بها أحد بعد. يمكن للرسائل أن تنتظر حتى يفرغ الفنجان، وسيبقى العالم في مكانه، أعلى صوتاً بقليل، حين تُطوى الصفحة الأخيرة من الفصل.',
    'لا يحتاج شيء من هذا إلى أدوات خاصة. يكفي كوب بسيط، وكرسي ثابت، ومصباح لا يبهر العين. التفاصيل أقل أهمية من الانتظام: الركن نفسه، والساعة نفسها، والحركات الصغيرة ذاتها التي تخبر انتباهك بأن الوقت قد حان كي يهدأ.',
  ];
  const paras = (n) => Array.from({ length: n }, (_, i) => `<p>${p[i % p.length]}</p>`).join('\n');
  return chrome(
    'ar',
    'rtl',
    'فن الفنجان الصباحي الهادئ',
    'مجلة الاختبار',
    'لماذا يستحق الفنجان الأول في الصباح أن ننتظره.',
    `<h1>فن الفنجان الصباحي الهادئ</h1>
${paras(4)}
<h2>بساطة العادة</h2>
${paras(5)}
<blockquote><p>الانتظار ليس وقتاً ضائعاً، بل وقت تنتبه فيه أخيراً.</p></blockquote>
<h2>خاتمة</h2>
${paras(5)}`,
  );
};

const plain = () => `<!doctype html><html lang="en"><head><meta charset="utf-8"><title>Fixture topics</title></head>
<body><nav><a href="/en">English article</a> · <a href="/ar">Arabic article</a></nav><p>Short page.</p></body></html>`;

const server = createServer((req, res) => {
  const url = new URL(req.url ?? '/', 'http://127.0.0.1');
  appendFileSync(logFile, `${JSON.stringify({ path: url.pathname, time: Date.now() })}\n`);
  const body = url.pathname === '/en' ? en() : url.pathname === '/ar' ? ar() : url.pathname === '/plain' ? plain() : null;
  if (body === null) {
    res.writeHead(404, { 'content-type': 'text/plain' });
    res.end('not found');
    return;
  }
  res.writeHead(200, { 'content-type': 'text/html; charset=utf-8', 'cache-control': 'no-store' });
  res.end(body);
});
server.listen(0, '127.0.0.1', () => {
  writeFileSync(portFile, String(server.address().port));
  console.log(`readinglist fixtures on 127.0.0.1:${server.address().port}`);
});
