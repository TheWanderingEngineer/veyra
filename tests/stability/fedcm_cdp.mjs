// Regression check for the 0.3.1 macOS browser crash on reddit.com (REL-012): a page asking for a FedCM sign-in
// ("Sign in with Google" one-tap, navigator.credentials.get({identity})) crashed the browser process on macOS
// (Alloy-style tabs have no FedCM account chooser; Chromium dereferenced the missing one). Veyra blocks the FedCM API
// for Alloy-style tabs (the macOS default, mode "mac"): the request is refused, the browser lives. Chrome-style
// tabs (Windows, mode "win"; macOS with --veyra-chrome-tabs, mode "chrome") have Chromium's own account chooser and keep
// FedCM on: the browser lives (and on the Mac, the request reached the identity provider's accounts).
//
//   node fedcm_cdp.mjs <cdpPort> <mac|chrome|win>
// Serves a relying party (127.0.0.1) and an identity provider (localhost) on loopback ports (no network), opens the
// relying party in a tab (bridge tabs.new), waits for the request to settle, and checks the browser process still
// answers. Prints PASS/FAIL lines; exits 1 on any failure.
import { createServer } from 'node:http';
import { alive, connect, reporter, sidebars, sleep, targets, untilFn } from './cdp_lib.mjs';

const [port, platform = "mac"] = process.argv.slice(2);
const mac = platform === "mac";  // Alloy-style tabs on macOS: FedCM blocked.
const macChrome = platform === "chrome";
const r = reporter();

let accountsFetched = 0;
let idpOrigin = '';
const json = (res, body) => {
  res.writeHead(200, { 'content-type': 'application/json', 'cache-control': 'no-store' });
  res.end(JSON.stringify(body));
};
const idp = createServer((req, res) => {
  const path = (req.url ?? '/').split('?')[0];
  if (path === '/.well-known/web-identity') return json(res, { provider_urls: [`${idpOrigin}/fedcm.json`] });
  if (path === '/fedcm.json') {
    return json(res, {
      accounts_endpoint: '/accounts',
      client_metadata_endpoint: '/client_metadata',
      id_assertion_endpoint: '/assert',
      login_url: '/login',
      branding: { background_color: '#336699', color: '#ffffff' },
    });
  }
  if (path === '/accounts') {
    accountsFetched++;
    return json(res, {
      accounts: [{ id: '1', email: 'test@example.invalid', name: 'Test User', given_name: 'Test', approved_clients: ['veyra-test'] }],
    });
  }
  if (path === '/client_metadata') return json(res, { privacy_policy_url: `${idpOrigin}/pp`, terms_of_service_url: `${idpOrigin}/tos` });
  if (path === '/assert') return json(res, { token: 'test-token' });
  res.writeHead(200, { 'content-type': 'text/html' });
  res.end('<!doctype html><title>IdP</title>');
});
await new Promise((ok) => idp.listen(0, '127.0.0.1', ok));
idpOrigin = `http://localhost:${idp.address().port}`;

const rp = createServer((req, res) => {
  res.writeHead(200, { 'content-type': 'text/html; charset=utf-8', 'cache-control': 'no-store' });
  res.end(`<!doctype html><title>FEDCM RP</title><body style="font:30px system-ui">relying party<script>
window.__fedcm = 'unsupported';
if (window.IdentityCredential) {
  window.__fedcm = 'pending';
  navigator.credentials.get({ identity: { providers: [{ configURL: '${idpOrigin}/fedcm.json', clientId: 'veyra-test' }] } })
    .then(() => { window.__fedcm = 'resolved'; }, (e) => { window.__fedcm = 'rejected: ' + (e && e.name) + ' ' + (e && e.message); });
}
</script>`);
});
await new Promise((ok) => rp.listen(0, '127.0.0.1', ok));
const rpUrl = `http://127.0.0.1:${rp.address().port}/rp`;

const done = (code) => {
  idp.close();
  rp.close();
  process.exit(code);
};

const [side] = await sidebars(port, 1, 30000);
if (!r.check(!!side, 'a window with its sidebar is up')) done(1);
await side.call('tabs.new', { url: rpUrl });
let page = null;
await untilFn(async () => {
  const t = (await targets(port)).find((x) => x.type === 'page' && x.url.startsWith(rpUrl));
  if (t) page = await connect(t);
  return !!page;
}, 15000);
r.check(!!page, 'the relying party page opened');
let state = '';
if (page) {
  await untilFn(async () => {
    state = await page.js('window.__fedcm');
    return state && state !== 'pending';
  }, mac ? 45000 : 12000); // Chromium delays a refusal by a random time (it must not tell why).
}
// The crash came right after the accounts arrived (the account chooser): give it time either way.
await sleep(4000);
if (page && state === 'pending') state = await page.js('window.__fedcm').catch(() => state);
r.info(`FedCM request: ${state || '(no answer)'}; accounts endpoint fetched ${accountsFetched} time(s)`);
r.check(await alive(port), 'the browser process is still running after the FedCM request');
if (mac) r.check(accountsFetched === 0, 'the FedCM request never reached the identity provider (the API is blocked)', `${accountsFetched}`);
if (mac) r.check(state === 'unsupported' || state.startsWith('rejected'), 'the page got a refusal, not a hang', state);
if (macChrome) r.check(accountsFetched > 0, 'Chrome-style tabs: the request reached the identity provider (FedCM on)', `${accountsFetched}`);
// The browser still works: a new tab opens and loads.
if (await alive(port)) {
  await side.call('tabs.new', { url: `${rpUrl}?again` }).catch(() => {});
  const again = await untilFn(async () => (await targets(port)).some((x) => x.type === 'page' && x.url.includes('?again')), 10000);
  r.check(again, 'a new tab still opens');
}
done(r.failed ? 1 : 0);
