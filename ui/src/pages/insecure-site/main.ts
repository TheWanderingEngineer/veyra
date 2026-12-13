// veyra://insecure-site/ (SEC-020): "Always use secure connections" is on and the site the tab was going to did not
// answer over https. "Continue to site" asks the browser to remember the site (httpsonly.allow,
// docs/bridge/httpsonly.md), then loads its http:// address in place of this page; "Go back" returns to the page
// before (or the new tab page when there is none: httpsonly.leave). Everything from the page URL is text only.
//
// Plain DOM, no Svelte: a page this small does not need it, and leaving the shared Svelte chunks alone keeps the other
// pages' bundles (and their size budgets) as they are.
import '../../styles/page.css';
import '../../styles/kit.css';
import './insecure-site.css';
import { connectPage } from '../../lib/page-bridge';
import { initPageTheme } from '../../lib/theme';
import { COPY, parseInsecureSite } from './model';

initPageTheme();

const info = parseInsecureSite(location.search);
const isPrivate = document.documentElement.hasAttribute('data-private');
const bridge = connectPage(() => ({ ok: true }));
document.title = COPY.title;

function el<K extends keyof HTMLElementTagNameMap>(tag: K, cls: string, text = ''): HTMLElementTagNameMap[K] {
  const e = document.createElement(tag);
  if (cls) e.className = cls;
  if (text) e.textContent = text;
  return e;
}

const main = el('main', '');
const icon = el('div', 'icon');
icon.setAttribute('aria-hidden', 'true');
const svg = document.createElementNS('http://www.w3.org/2000/svg', 'svg');
svg.setAttribute('viewBox', '0 0 24 24');
svg.setAttribute('width', '28');
svg.setAttribute('height', '28');
for (const [tag, attrs] of [
  ['rect', { x: '4', y: '11', width: '16', height: '10', rx: '2' }],
  ['path', { d: 'M8 11V7a4 4 0 0 1 7.5-2M12 14.5v3' }],
] as const) {
  const shape = document.createElementNS('http://www.w3.org/2000/svg', tag);
  for (const [k, v] of Object.entries(attrs)) shape.setAttribute(k, v);
  svg.append(shape);
}
icon.append(svg);
main.append(icon, el('h1', '', COPY.heading));
if (info.host) main.append(el('p', 'site', info.host));
main.append(el('p', 'explanation', COPY.explanation), el('p', 'hint', isPrivate ? COPY.hintPrivate : COPY.hint));

const actions = el('div', 'actions');
const back = el('button', 'button primary', COPY.back);
back.id = 'go-back';
back.type = 'button';
back.addEventListener('click', () => {
  if (history.length > 1) history.back();
  else bridge.call('httpsonly.leave').catch(() => {});
});
actions.append(back);
const failure = el('p', 'hint');
failure.setAttribute('role', 'alert');
if (info.url) {
  const proceed = el('button', 'button', COPY.proceed);
  proceed.id = 'proceed';
  proceed.type = 'button';
  proceed.addEventListener('click', () => {
    if (proceed.disabled) return;
    proceed.disabled = true;
    failure.textContent = '';
    bridge.call('httpsonly.allow', { url: info.url }).then(
      () => location.replace(info.url),
      (e: unknown) => {
        proceed.disabled = false;
        failure.textContent = `Could not continue: ${e instanceof Error ? e.message : String(e)}`;
      },
    );
  });
  actions.append(proceed);
}
main.append(actions, failure);
if (info.url) main.append(el('p', 'url mono', info.url));
(document.getElementById('app') ?? document.body).append(main);
back.focus();
