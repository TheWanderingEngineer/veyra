// Reports what the page itself sees, so the test can tell "the page asked for dark" from "the browser
// drew it dark": its computed colors and the color-scheme media query. "adopted" is the number of
// adopted style sheets (Veyra's canvas fallback adds one in the dark theme, none in the light one).
function report(label) {
  const body = getComputedStyle(document.body);
  const root = getComputedStyle(document.documentElement);
  console.log(
    'VEYRA_POPUP_TEST ' + label +
      ' body-bg=' + body.backgroundColor.replace(/ /g, '') +
      ' root-bg=' + root.backgroundColor.replace(/ /g, '') +
      ' color=' + body.color.replace(/ /g, '') +
      ' color-scheme=' + (root.colorScheme || 'normal').replace(/ /g, '_') +
      ' prefers-dark=' + matchMedia('(prefers-color-scheme: dark)').matches +
      ' adopted=' + document.adoptedStyleSheets.length
  );
}

const nextFrame = () => new Promise((resolve) => requestAnimationFrame(() => resolve()));

// Micro-benchmark: toggle a class on <body> 1000 times, reading the computed style after each toggle
// (a forced style recalc, the worst case for a page that toggles classes on scroll), then let
// mutation observers and the next two frames run. "with" runs in this document (Veyra's canvas
// script is installed in main frames); "without" runs the same loop in a same-origin iframe with the
// same content (scripts are injected in main frames only). Rounds alternate; medians are reported.
async function bench(rounds, label = 'bench') {
  const frame = document.createElement('iframe');
  frame.style.cssText = 'position:absolute;left:-10000px;top:0;width:300px;height:400px;border:0';
  document.documentElement.appendChild(frame);
  const fdoc = frame.contentDocument;
  fdoc.open();
  fdoc.write('<!doctype html><html><head><link rel="stylesheet" href="' +
      new URL('popup.css', location.href).href + '"></head><body>' + document.body.innerHTML.replace(/<script[\s\S]*?<\/script>/g, '') +
      '</body></html>');
  fdoc.close();
  await new Promise((r) => setTimeout(r, 200));
  const loop = async (doc, win) => {
    const t0 = performance.now();
    for (let i = 0; i < 1000; i++) {
      doc.body.classList.toggle('veyra-bench');
      void win.getComputedStyle(doc.body).color;
    }
    await Promise.resolve();
    const sync = performance.now() - t0;
    await nextFrame();
    await nextFrame();
    return sync;
  };
  const withMs = [];
  const withoutMs = [];
  for (let r = 0; r < rounds; r++) {
    withMs.push(await loop(document, window));
    withoutMs.push(await loop(fdoc, frame.contentWindow));
  }
  frame.remove();
  const median = (a) => a.slice().sort((x, y) => x - y)[Math.floor(a.length / 2)];
  console.log('VEYRA_POPUP_TEST ' + label + ' with=' + median(withMs).toFixed(2) + ' without=' +
      median(withoutMs).toFixed(2) + ' rounds=' + rounds);
}

// A page that keeps replacing adoptedStyleSheets: Veyra must not fight it forever.
async function replaceSheets(times) {
  const history = [];
  for (let i = 0; i < times; i++) {
    document.adoptedStyleSheets = [];
    document.body.classList.toggle('veyra-replace');  // Prompts a re-check.
    await nextFrame();
    await nextFrame();
    history.push(document.adoptedStyleSheets.length);
  }
  console.log('VEYRA_POPUP_TEST replaced times=' + times + ' adopted=' + document.adoptedStyleSheets.length +
      ' history=' + history.join(','));
}

window.veyraReport = report;
window.veyraBench = bench;
window.veyraReplaceSheets = replaceSheets;
window.addEventListener('load', () => setTimeout(() => report('plain'), 0));
