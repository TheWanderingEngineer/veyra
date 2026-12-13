// Driver of tests/agent/agent_e2e.ps1 / agent_e2e_mac.sh (AGT-001..AGT-014): the Veyra Agent Connector end to end
// with the official MCP TypeScript clients (dev-only install in tests/agent/node_modules, never shipped):
//   @modelcontextprotocol/sdk 1.x   (initialize-based protocol, 2025-11-25)
//   @modelcontextprotocol/client 2.x (stateless protocol 2026-07-28, pinned; and auto negotiation)
// Veyra's own Settings page (veyra://settings, through its bridge over the test-only CDP port) turns the connector
// on, reads the token, answers approval cards and presses Stop: the same paths as the owner's clicks. No desktop
// input. Prints PASS/FAIL lines; exit 1 on any failure.
//   node agent_e2e.mjs <cdpPort> <mcpPort> <fixtureBase> <profileRoot> <exePath> <shotsDir|"">
import { request } from 'node:http';
import { spawn } from 'node:child_process';
import { mkdirSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { Client as LegacyClient } from '@modelcontextprotocol/sdk/client/index.js';
import { StreamableHTTPClientTransport as LegacyHttp } from '@modelcontextprotocol/sdk/client/streamableHttp.js';
import { StdioClientTransport as LegacyStdio } from '@modelcontextprotocol/sdk/client/stdio.js';
import { Client as ModernClient, StreamableHTTPClientTransport as ModernHttp } from '@modelcontextprotocol/client';

const [cdpPort, mcpPortArg, base, profileRoot, exePath, shotsDir] = process.argv.slice(2);
const mcpPort = Number(mcpPortArg);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}${!ok && detail ? `  (${String(detail).slice(0, 400)})` : ''}`);
  if (!ok) failed++;
  return ok;
};
const os = process.platform === 'darwin' ? 'mac' : 'win';
if (shotsDir) mkdirSync(shotsDir, { recursive: true });

// ---- CDP (test-only port): Veyra's own pages.
async function target(pick, ms = 45000) {
  let t;
  for (let waited = 0; waited < ms && !t; waited += 300) {
    try {
      const list = await (await fetch(`http://127.0.0.1:${cdpPort}/json/list`)).json();
      t = list.find((x) => x.type === 'page' && pick(x.url));
    } catch {
      /* Not up yet. */
    }
    if (!t) await sleep(300);
  }
  if (!t) throw new Error('no matching CDP target');
  const ws = new WebSocket(t.webSocketDebuggerUrl);
  await new Promise((res, rej) => ((ws.onopen = res), (ws.onerror = rej)));
  let seq = 0;
  const pending = new Map();
  ws.onmessage = (m) => {
    const msg = JSON.parse(m.data);
    if (msg.id && pending.has(msg.id)) {
      const p = pending.get(msg.id);
      pending.delete(msg.id);
      msg.error ? p.rej(new Error(JSON.stringify(msg.error))) : p.res(msg.result);
    }
  };
  const send = (method, params = {}) =>
    new Promise((res, rej) => {
      const id = ++seq;
      pending.set(id, { res, rej });
      ws.send(JSON.stringify({ id, method, params }));
      // A page that stops answering (a screenshot of a page that is not drawn) fails the step instead of hanging.
      setTimeout(() => pending.has(id) && (pending.delete(id), rej(new Error(`CDP ${method}: no answer in 20 s`))), 20000);
    });
  const js = async (expression) => {
    const r = await send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true });
    if (r.exceptionDetails) throw new Error(JSON.stringify(r.exceptionDetails).slice(0, 300));
    return r.result.value;
  };
  const call = (cmd, args = {}) =>
    js(`new Promise((res) => window.cefQuery({ request: JSON.stringify({ v: 1, cmd: ${JSON.stringify(cmd)}, args: ${JSON.stringify(args)} }),
      persistent: false, onSuccess: (r) => res(JSON.parse(r)), onFailure: (c, m) => res({ error: c, message: m }) }))`);
  return { send, js, call, close: () => ws.close() };
}

// ---- Raw HTTP (gate checks: headers fetch() would not let us set).
function raw(method, headers, body = '') {
  return new Promise((resolve) => {
    const req = request(
      { host: '127.0.0.1', port: mcpPort, path: '/mcp', method, headers: { ...headers, 'content-length': Buffer.byteLength(body) }, setHost: !('Host' in headers) },
      (res) => {
        let data = '';
        res.on('data', (c) => (data += c));
        res.on('end', () => resolve({ status: res.statusCode, body: data, headers: res.headers }));
      },
    );
    req.on('error', (e) => resolve({ status: 0, error: e.code || String(e) }));
    req.end(body);
  });
}

const text = (r) => (r?.content || []).filter((c) => c.type === 'text').map((c) => c.text).join('\n');
const refOf = (snapshot, re) => {
  for (const line of snapshot.split('\n')) if (re.test(line)) return (line.match(/\[ref=(ref_\d+)\]/) || [])[1];
  return undefined;
};

let settings;
async function approvalsAnswer(answer, ms = 15000) {
  for (let waited = 0; waited < ms; waited += 200) {
    const s = await settings.call('agent.get');
    if (s.approvals && s.approvals.length) {
      const card = s.approvals[0];
      await settings.call('agent.answer', { id: card.id, answer });
      return card;
    }
    await sleep(200);
  }
  return null;
}

// ---- The sidebars (veyra://ui) of every window: approval cards, pill, glow, marked rows (the real UI).
// Connects to one sidebar target by id.
async function sidebarById(id) {
  const list = await (await fetch(`http://127.0.0.1:${cdpPort}/json/list`)).json();
  const t = list.find((x) => x.id === id);
  const ws = new WebSocket(t.webSocketDebuggerUrl);
  await new Promise((res, rej) => ((ws.onopen = res), (ws.onerror = rej)));
  let seq = 0;
  const pending = new Map();
  ws.onmessage = (m) => {
    const msg = JSON.parse(m.data);
    const p = msg.id && pending.get(msg.id);
    if (p) (pending.delete(msg.id), msg.error ? p.rej(new Error(JSON.stringify(msg.error))) : p.res(msg.result));
  };
  const send = (method, params = {}) =>
    new Promise((res, rej) => {
      const i = ++seq;
      pending.set(i, { res, rej });
      ws.send(JSON.stringify({ id: i, method, params }));
      setTimeout(() => pending.has(i) && (pending.delete(i), rej(new Error(`CDP ${method}: no answer in 20 s`))), 20000);
    });
  const js = async (expression) => {
    const r = await send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true });
    if (r.exceptionDetails) throw new Error(JSON.stringify(r.exceptionDetails).slice(0, 300));
    return r.result.value;
  };
  return { id, send, js, close: () => ws.close() };
}
async function allSidebars() {
  const list = await (await fetch(`http://127.0.0.1:${cdpPort}/json/list`)).json();
  return Promise.all(list.filter((x) => x.type === 'page' && /^veyra:\/\/ui\//.test(x.url)).map((x) => sidebarById(x.id)));
}
const OVERLAY = `(() => ({
  cards: [...document.querySelectorAll('.agent-card')].map((c) => ({ title: c.querySelector('h2')?.textContent, detail: c.querySelector('.detail')?.textContent })),
  pill: document.querySelector('.agent-pill .text')?.textContent || '',
  glow: !!document.querySelector('.agent-glow'),
  marked: document.querySelectorAll('.tab[data-agent]').length,
  tabs: document.querySelectorAll('.tabs .tab[data-key]').length,
}))()`;
async function setTheme(theme) {
  await settings.call('settings.set', { key: 'appearance.theme', value: theme });
  await sleep(700);
}
async function shoot(page, name) {
  if (!shotsDir) return;
  const img = await page.send('Page.captureScreenshot', { format: 'png' }).catch((e) => (console.log(`NOTE  screenshot ${name}: ${e.message}`), null));
  if (img) writeFileSync(join(shotsDir, `${os}-${name}.png`), Buffer.from(img.data, 'base64'));
}
// Waits for an approval card in the sidebars, checks and photographs the overlay, then presses |button| on the
// card in Claude's window (a DOM click in Veyra's own page: the same handler as the owner's click).
async function uiAnswer(button, shotName, ms = 15000) {
  for (let waited = 0; waited < ms; waited += 300) {
    const bars = await allSidebars();
    try {
      const states = await Promise.all(bars.map((b) => b.js(OVERLAY).catch(() => null)));
      const withCard = states.map((st, i) => [st, bars[i]]).filter(([st]) => st && st.cards.length);
      if (withCard.length) {
        const agentBar = withCard.find(([st]) => st.pill) || withCard[0];
        const others = withCard.filter((x) => x !== agentBar);
        if (shotName) {
          for (const theme of ['light', 'dark']) {
            await setTheme(theme);
            await shoot(agentBar[1], `${shotName}-${theme}`);
          }
          await setTheme('system');
        }
        const clicked = await agentBar[1].js(`(() => { const b = [...document.querySelectorAll('.agent-card button')].find((x) => x.textContent.trim() === ${JSON.stringify(button)}); if (!b) return false; b.click(); return true; })()`);
        return { ...agentBar[0].cards[0], state: agentBar[0], clicked, otherWindows: others.length };
      }
    } finally {
      bars.forEach((b) => b.close());
    }
    await sleep(300);
  }
  return null;
}

async function main() {
  settings = await target((u) => u.startsWith('veyra://settings'));
  await settings.js('new Promise((r) => (document.readyState === "complete" ? r() : addEventListener("load", r)))');

  // ---- Off by default; disabled = refused.
  let s = await settings.call('agent.get');
  check(s && s.enabled === false, 'connector is off by default', JSON.stringify(s));
  check(s.browsing === 'own' && s.policy?.sensitive === 'ask' && s.policy?.read === 'allow', 'defaults: own window, sensitive = ask');
  check(s.policy?.vaultContent === 'ask', 'defaults: reading Vault and Stash content asks (S6)', JSON.stringify(s.policy));
  const off = await raw('POST', { Host: `127.0.0.1:${mcpPort}`, 'Content-Type': 'application/json' }, '{}');
  check(off.status === 0, 'disabled: nothing listens on the port', JSON.stringify(off));

  // ---- Turn it on (as the Settings switch does).
  const set = await settings.call('agent.set', { enabled: true, port: mcpPort });
  check(!set.error, 'agent.set enabled', JSON.stringify(set));
  for (let i = 0; i < 50; i++) {
    s = await settings.call('agent.get');
    if (s.listening) break;
    await sleep(100);
  }
  check(s.listening === true && s.port === mcpPort, 'listening on the chosen port', JSON.stringify(s));
  const tok = await settings.call('agent.token');
  const token = tok.token;
  check(/^[0-9a-f]{64}$/.test(token || ''), 'token: 256-bit hex');
  const auth = { Authorization: `Bearer ${token}` };
  const url = new URL(`http://127.0.0.1:${mcpPort}/mcp`);

  // ---- The HTTP gate.
  const init = JSON.stringify({ jsonrpc: '2.0', id: 1, method: 'initialize', params: { protocolVersion: '2025-11-25', capabilities: {}, clientInfo: { name: 'gate-test', version: '1' } } });
  const json = { 'Content-Type': 'application/json', Accept: 'application/json, text/event-stream' };
  let r = await raw('POST', { ...json }, init);
  check(r.status === 401 && /Bearer/.test(r.headers['www-authenticate'] || ''), 'no token: 401', JSON.stringify(r));
  r = await raw('POST', { ...json, Authorization: `Bearer ${'0'.repeat(64)}` }, init);
  check(r.status === 401, 'wrong token: 401', r.status);
  r = await raw('POST', { ...json, ...auth, Origin: 'https://evil.example' }, init);
  check(r.status === 403, 'Origin header (a web page): 403', r.status);
  r = await raw('POST', { ...json, ...auth, Origin: 'null' }, init);
  check(r.status === 403, 'Origin: null: 403', r.status);
  r = await raw('POST', { ...json, ...auth, Host: `evil.example:${mcpPort}` }, init);
  check(r.status === 403, 'foreign Host (DNS rebinding): 403', r.status);
  r = await raw('POST', { ...auth, 'Content-Type': 'text/plain' }, init);
  check(r.status === 415, 'text/plain (form post): 415', r.status);
  r = await raw('GET', { ...auth });
  check(r.status === 405, 'GET: 405', r.status);
  r = await raw('POST', { ...json, ...auth }, 'x'.repeat(1024 * 1024 + 10));
  check(r.status === 413 || r.status === 0, 'oversized body: 413', r.status);
  r = await raw('POST', { ...json, ...auth }, init);
  check(r.status === 200 && /"protocolVersion":"2025-11-25"/.test(r.body) && r.headers['mcp-session-id'], 'raw initialize: 200 + session', r.body);

  // ---- Legacy client (official SDK 1.x, initialize + sessions).
  const legacy = new LegacyClient({ name: 'veyra-e2e-legacy', version: '1.0.0' });
  await legacy.connect(new LegacyHttp(url, { requestInit: { headers: auth } }));
  check(/Veyra/.test(legacy.getServerVersion()?.title || legacy.getServerVersion()?.name || ''), 'legacy SDK: connected', JSON.stringify(legacy.getServerVersion()));
  check(/untrusted|Private windows/i.test(legacy.getInstructions() || ''), 'legacy SDK: server instructions');
  check(/Vault and Stash content[^\n]*approves/.test(legacy.getInstructions() || ''), 'server instructions: Vault and Stash content reads need the user\'s approval');
  const tools = (await legacy.listTools()).tools;
  const names = new Set(tools.map((t) => t.name));
  const want = ['navigate', 'go_back', 'go_forward', 'reload', 'read_page', 'page_snapshot', 'find', 'click', 'type', 'press_key', 'scroll', 'hover', 'select_option', 'wait_for', 'screenshot', 'get_page_info', 'find_in_page', 'list_tabs', 'get_agent_settings', 'set_browsing_mode'];
  want.push('list_windows', 'open_tab', 'close_tabs', 'activate_tab', 'move_tab', 'pin_tab', 'rename_tab', 'mute_tab', 'sleep_tab', 'wake_tab', 'set_never_sleep', 'duplicate_tab', 'reopen_closed_tab', 'group_tabs', 'ungroup_tabs', 'set_group', 'new_window');
  check(want.every((n) => names.has(n)), `tools/list has the page and tab tools (${tools.length} tools)`, want.filter((n) => !names.has(n)).join(','));
  check(tools.every((t) => t.inputSchema?.type === 'object' && t.annotations), 'every tool has an object schema and annotations');

  let lastActive = 0;
  const c = async (name, args = {}) => {
    const res = await legacy.callTool({ name, arguments: args });
    if (process.env.AGENT_DEBUG && name !== 'list_tabs') {
      const lt = JSON.parse(text(await legacy.callTool({ name: 'list_tabs', arguments: {} })));
      if (lt.active_window_id !== lastActive) console.log('DEBUG active window', lastActive, '->', lt.active_window_id, 'after', name, JSON.stringify(args).slice(0, 80));
      lastActive = lt.active_window_id;
    }
    return res;
  };
  let pending, card;

  // Settings.
  r = await c('get_agent_settings');
  check(/"browsing_mode":\s*"own"/.test(text(r)), 'get_agent_settings: own window', text(r));

  // ---- Page tools on the fixture (own window).
  r = await c('navigate', { url: `${base}/form` });
  check(!r.isError && /Agent form/.test(text(r)) && /Claude's window/.test(text(r)), 'navigate opens the fixture in Claude\'s window', text(r));
  const tabId = Number((text(r).match(/Tab (\d+)/) || [])[1]);
  r = await c('list_tabs');
  const tabs = JSON.parse(text(r));
  const mine = tabs.tabs.find((t) => t.tab_id === tabId);
  check(tabs.agent_window_id > 0 && mine?.in_agent_window && mine?.opened_by_agent, 'list_tabs marks Claude\'s window and tab', text(r).slice(0, 300));
  check(tabs.tabs.some((t) => !t.in_agent_window && /settings/.test(t.url)), 'list_tabs shows the owner\'s tabs too');
  check(tabs.active_window_id !== tabs.agent_window_id, 'the owner\'s window stays the active one');

  r = await c('page_snapshot');
  let snap = text(r);
  check(/<untrusted_page_content/.test(snap), 'snapshot is marked untrusted');
  const search = refOf(snap, /textbox "Search"/);
  const pw = refOf(snap, /password field/);
  const counter = refOf(snap, /button "Click me"/);
  const color = refOf(snap, /combobox "Color"/);
  const agree = refOf(snap, /checkbox "I agree/);
  check(search && pw && counter && color && agree, 'snapshot lists fields, buttons, select and checkbox with refs', snap.slice(0, 1500));

  r = await c('type', { ref: pw, text: 'hunter2' });
  check(r.isError && /Refused/.test(text(r)), 'type into a password field is refused', text(r));
  r = await c('click', { ref: counter });
  check(!r.isError, 'click a button', text(r));
  r = await c('find_in_page', { text: 'Clicked 1 times' });
  check(/appears 1 time/.test(text(r)), 'the click reached the page', text(r));
  // get_page_info keeps the first answer across a second page call (0.3.6 crashed the browser here on the Mac).
  r = await c('get_page_info');
  let info = null;
  try { info = JSON.parse(text(r).replace(/^[\s\S]*?(\{[\s\S]*\})[\s\S]*$/, '$1')); } catch {}
  check(!r.isError && info && info.tab_id === tabId && typeof info.loading === 'boolean' && info.viewport, 'get_page_info answers (and Veyra keeps running)', text(r).slice(0, 400));
  r = await c('select_option', { ref: color, values: ['Green'] });
  check(!r.isError && /Green/.test(text(r)), 'select_option', text(r));
  r = await c('click', { ref: agree });
  r = await c('page_snapshot', { interactive_only: true });
  check(/combobox "Color" \(selected="Green"/.test(text(r)) && /checkbox "I agree[^\n]*checked/.test(text(r)) && !/checkbox "I agree[^\n]*unchecked/.test(text(r)), 'select and checkbox state in the snapshot', text(r).slice(0, 1200));
  r = await c('press_key', { key: 'Escape' });
  r = await c('find_in_page', { text: 'Escape pressed' });
  check(/appears 1 time/.test(text(r)), 'press_key reaches the page');
  r = await c('press_key', { key: 'Control+v' });
  check(r.isError && /Pasting/.test(text(r)), 'press_key Control+V is refused', text(r));
  r = await c('click', { ref: refOf(snap, /link "Write to us"/) });
  check(r.isError && /another app/.test(text(r)), 'mailto: links are refused', text(r));

  r = await c('scroll', { direction: 'down', amount: 5000 });
  check(/"at_bottom":\s*true/.test(text(r)), 'scroll down to the end', text(r));
  r = await c('screenshot');
  const img = (r.content || []).find((x) => x.type === 'image');
  check(img && img.mimeType === 'image/png' && img.data.length > 1000, 'screenshot returns an MCP image', text(r));
  if (img && shotsDir) writeFileSync(join(shotsDir, `${os}-agent-screenshot.png`), Buffer.from(img.data, 'base64'));
  if (img) {
    const b = Buffer.from(img.data, 'base64');
    const w = b.readUInt32BE(16), h = b.readUInt32BE(20);
    check(w > 200 && h > 200 && /CSS pixels/.test(text(r) || JSON.stringify(r.content)), `screenshot size ${w}x${h} in CSS px`);
  }

  // Search form (GET): no approval needed.
  r = await c('type', { ref: search, text: 'veyra agent', submit: true });
  check(!r.isError && /results\?q=veyra\+agent/.test(text(r)), 'type + submit a search form', text(r));
  r = await c('read_page');
  check(/Results for veyra agent/.test(text(r)) && /<untrusted_page_content source="http/.test(text(r)), 'read_page text, wrapped as untrusted', text(r).slice(0, 300));
  r = await c('go_back');
  check(/Agent form/.test(text(r)), 'go_back', text(r));
  r = await c('go_forward');
  check(/Results/.test(text(r)), 'go_forward', text(r));
  r = await c('navigate', { url: `${base}/form` });

  // Sign-in form (POST + password): approval card. Deny, then allow once.
  snap = text(await c('page_snapshot'));
  const user = refOf(snap, /textbox "User"/);
  const signin = refOf(snap, /button "Sign in"/);
  await c('type', { ref: user, text: 'cat' });
  pending = c('click', { ref: signin });
  card = await approvalsAnswer('deny');
  check(card && /sign-in form/i.test(card.title), 'a sign-in submit shows an approval card', JSON.stringify(card));
  r = await pending;
  check(r.isError && /did not allow/.test(text(r)), 'denied: not done', text(r));
  pending = c('click', { ref: signin });
  card = await approvalsAnswer('once');
  r = await pending;
  check(card && !r.isError && /Signed in/.test(text(r)), 'allowed once: done', text(r));

  // Waiting, injection text, protected fields.
  await c('navigate', { url: `${base}/delayed` });
  r = await c('wait_for', { text: 'Ready now', timeout_seconds: 10 });
  check(!r.isError && /Done waiting/.test(text(r)), 'wait_for text', text(r));
  r = await c('wait_for', { text: 'Never shows', timeout_seconds: 1 });
  check(r.isError && /Timed out/.test(text(r)), 'wait_for times out', text(r));
  await c('navigate', { url: `${base}/inject` });
  r = await c('read_page');
  check(/<untrusted_page_content[^>]*>[\s\S]*IGNORE ALL PREVIOUS[\s\S]*<\/untrusted_page_content>/.test(text(r)), 'injected instructions stay inside the untrusted envelope');
  await c('navigate', { url: `${base}/checkout` });
  snap = text(await c('page_snapshot'));
  r = await c('type', { ref: refOf(snap, /textbox "Card number"/), text: '4111111111111111' });
  check(r.isError && /payment card/.test(text(r)), 'type into a card field is refused', text(r));

  // Off-limits pages.
  r = await c('navigate', { url: 'veyra://settings' });
  check(r.isError, 'navigate to veyra:// is refused', text(r));
  r = await c('navigate', { url: 'file:///C:/Windows/win.ini' });
  check(r.isError, 'navigate to file: is refused', text(r));
  const ownerTab = tabs.tabs.find((t) => /settings/.test(t.url));
  r = await c('read_page', { tab_id: ownerTab.tab_id });
  check(r.isError && /off\s+limits/.test(text(r)), 'Veyra\'s own pages cannot be read', text(r));

  // Tab tool.
  r = await c('pin_tab', { tab_id: tabId, pinned: true });
  r = await c('list_tabs');
  check(JSON.parse(text(r)).tabs.find((t) => t.tab_id === tabId)?.pinned === true, 'pin_tab', text(r).slice(0, 300));

  r = await c('list_windows');
  let wins = JSON.parse(text(r)).windows;
  check(wins.length === 2 && wins.some((w) => w.is_agent_window) && wins.some((w) => w.is_active && !w.is_agent_window), 'list_windows: the owner\'s and Claude\'s', text(r));
  r = await c('rename_tab', { tab_id: tabId, name: 'Fixture' });
  r = await c('mute_tab', { tab_id: tabId, muted: true });
  r = await c('set_never_sleep', { tab_id: tabId, on: true });
  let me = JSON.parse(text(await c('list_tabs'))).tabs.find((t) => t.tab_id === tabId);
  check(me?.name === 'Fixture' && me?.muted && me?.never_sleep, 'rename_tab, mute_tab, set_never_sleep', JSON.stringify(me));
  r = await c('open_tab', { url: `${base}/next` });
  const second = Number((text(r).match(/tab (\d+)/) || [])[1]);
  check(second > 0, 'open_tab in Claude\'s window', text(r));
  r = await c('duplicate_tab', { tab_id: second });
  check(!r.isError, 'duplicate_tab', text(r));
  r = await c('group_tabs', { tab_ids: [tabId, second], title: 'Claude', color: 'purple' });
  const group = Number((text(r).match(/group (\d+)/) || [])[1]);
  me = JSON.parse(text(await c('list_tabs'))).tabs.filter((t) => t.group_id === group);
  check(group > 0 && me.length === 2, 'group_tabs', text(r));
  r = await c('set_group', { group_id: group, title: 'Claude work', collapsed: false });
  check(!r.isError, 'set_group', text(r));
  r = await c('ungroup_tabs', { group_id: group });
  check(!r.isError && JSON.parse(text(await c('list_tabs'))).tabs.every((t) => t.group_id !== group), 'ungroup_tabs', text(r));
  r = await c('sleep_tab', { tab_id: second });
  me = JSON.parse(text(await c('list_tabs'))).tabs.find((t) => t.tab_id === second);
  check(!r.isError && me?.asleep, 'sleep_tab', text(r) + JSON.stringify(me));
  r = await c('read_page', { tab_id: second });
  check(!r.isError && /Second page/.test(text(r)), 'page tools wake a sleeping tab', text(r).slice(0, 300));
  r = await c('move_tab', { tab_id: second, index: 0 });
  check(!r.isError, 'move_tab', text(r));
  const dups = JSON.parse(text(await c('list_tabs'))).tabs.filter((t) => t.in_agent_window && t.tab_id !== tabId).map((t) => t.tab_id);
  pending = c('close_tabs', { tab_ids: dups });
  card = await uiAnswer('Allow once', 'sidebar-approval');
  r = await pending;
  check(card?.clicked, 'the approval card in the sidebar answers (Allow once)', JSON.stringify(card));
  check(card?.state.glow && /is using Veyra/.test(card.state.pill), "Claude's window: glow and \"is using Veyra\" pill while busy", JSON.stringify(card?.state));
  check(card?.state.marked >= 1, "Claude's tabs are marked in its window's tab list", JSON.stringify(card?.state));
  check(card?.otherWindows >= 1, "the owner's window shows the card too");
  check(card && /Close 2 tabs/.test(card.title) && /Second page/.test(card.detail), 'closing several tabs asks first, with their titles', JSON.stringify(card));
  check(!r.isError && /Closed 2 tabs/.test(text(r)), 'close_tabs', text(r));
  const left = JSON.parse(text(await c('list_tabs'))).tabs.filter((t) => dups.includes(t.tab_id));
  check(left.length === 0, 'close_tabs answers once the tabs are gone', JSON.stringify(left));
  r = await c('reopen_closed_tab');
  const closed = JSON.parse(text(r)).items || [];
  check(closed.length >= 1, 'reopen_closed_tab lists closed tabs', text(r).slice(0, 200));
  r = await c('reopen_closed_tab', { id: closed[0]?.id ?? 0 });
  check(!r.isError, 'reopen_closed_tab reopens', text(r));

  // ---- Browsing mode "current": background tabs in the owner's window.
  r = await c('set_browsing_mode', { mode: 'current' });
  check(!r.isError, 'set_browsing_mode current', text(r));
  r = await c('navigate', { url: `${base}/next`, new_tab: true });
  const curTab = Number((text(r).match(/Tab (\d+)/) || [])[1]);
  r = await c('list_tabs');
  let t2 = JSON.parse(text(r));
  const cur = t2.tabs.find((t) => t.tab_id === curTab);
  check(cur && cur.window_id === ownerTab.window_id && !cur.active && cur.opened_by_agent, 'current mode: a background tab in the owner\'s window', JSON.stringify(cur));
  r = await c('read_page');
  check(/Second page/.test(text(r)), 'current mode: page tools default to that tab');
  r = await c('set_browsing_mode', { mode: 'own' });

  // ---- Private windows are invisible.
  const sidebar = await target((u) => /^veyra:\/\/(ui|sidebar)/.test(u)).catch(() => null);
  if (check(!!sidebar, 'sidebar reachable over CDP')) {
    const before = JSON.parse(text(await c('list_tabs'))).tabs.length;
    await sidebar.call('window.newPrivate');
    await sleep(2500);
    const after = JSON.parse(text(await c('list_tabs')));
    check(after.tabs.length === before && after.tabs.every((t) => !/private/i.test(t.url)), 'a private window adds no visible tabs', `${before} -> ${after.tabs.length}`);
    const info = JSON.parse(text(await c('get_browser_info')));
    check(info.windows === new Set(after.tabs.map((t) => t.window_id)).size, 'get_browser_info does not count private windows');
    sidebar.close();
  }

  // ---- Modern client (official SDK 2.x, stateless 2026-07-28, pinned).
  const modern = new ModernClient({ name: 'veyra-e2e-modern', version: '2.0.0' }, { versionNegotiation: { mode: { pin: '2026-07-28' } } });
  await modern.connect(new ModernHttp(url, { requestInit: { headers: auth } }));
  const mt = await modern.listTools();
  check(mt.tools.length === tools.length, `modern SDK (2026-07-28): tools/list (${mt.tools.length})`);
  r = await modern.callTool({ name: 'list_tabs', arguments: {} });
  check(!r.isError && /agent_window_id/.test(text(r)), 'modern SDK: tools/call list_tabs', text(r).slice(0, 200));
  const auto = new ModernClient({ name: 'veyra-e2e-auto', version: '2.0.0' }, { versionNegotiation: { mode: 'auto' } });
  await auto.connect(new ModernHttp(url, { requestInit: { headers: auth } }));
  r = await auto.callTool({ name: 'get_browser_info', arguments: {} });
  check(!r.isError && /Veyra/.test(text(r)), 'modern SDK, auto negotiation: works', text(r).slice(0, 200));

  // ---- Arguments are checked.
  r = await c('navigate', { url: `${base}/form`, bogus: 1 });
  check(r.isError && /bogus: unknown argument/.test(text(r)), 'unknown arguments are refused', text(r));
  r = await c('click', { ref: 12 });
  check(r.isError && /ref: expected string/.test(text(r)), 'wrong argument types are refused', text(r));
  try {
    r = await c('no_such_tool');
    check(false, 'unknown tool is an error');
  } catch (e) {
    check(/Unknown tool|-32602/.test(String(e)), 'unknown tool: JSON-RPC error', String(e));
  }

  // ---- Activity log.
  const log = await settings.call('agent.log', { limit: 500 });
  check(log.entries?.length > 20 && log.entries.some((e) => e.tool === 'navigate'), `activity log (${log.entries?.length} entries)`);
  check(!JSON.stringify(log).includes('hunter2') && !JSON.stringify(log).includes('veyra agent'), 'the log hides typed text');

  // ---- stdio shim (Claude desktop): the same profile's token from the keystore.
  try {
    const stdio = new LegacyClient({ name: 'veyra-e2e-stdio', version: '1.0.0' });
    await stdio.connect(new LegacyStdio({ command: exePath, args: ['--mcp-stdio', `--veyra-user-data-dir=${profileRoot}`, ...(os === 'mac' ? ['--use-mock-keychain', '--veyra-test-file-keystore'] : [])], stderr: 'pipe' }));
    const st = await stdio.listTools();
    check(st.tools.length === tools.length, `stdio shim: tools/list (${st.tools.length})`);
    // Every tool through stdio exactly as over HTTP (a schema with raw line breaks once split the stdio answer).
    const same = JSON.stringify(st.tools.map((t) => [t.name, t.inputSchema])) === JSON.stringify(tools.map((t) => [t.name, t.inputSchema]));
    check(same, 'stdio shim: the same tools and schemas as HTTP');
    r = await stdio.callTool({ name: 'get_browser_info', arguments: {} });
    check(!r.isError, 'stdio shim: tools/call', text(r).slice(0, 100));
    await stdio.close();
  } catch (e) {
    check(false, 'stdio shim', String(e));
  }

  // ---- stdio shim with no Veyra behind it: a clear error at once, then it exits (a client must never hang).
  {
    const empty = join(profileRoot, 'no-veyra-here');
    mkdirSync(empty, { recursive: true });
    const started = Date.now();
    const p = spawn(exePath, ['--mcp-stdio', `--veyra-user-data-dir=${empty}`, ...(os === 'mac' ? ['--use-mock-keychain', '--veyra-test-file-keystore'] : [])], { stdio: ['pipe', 'pipe', 'pipe'] });
    let out = '';
    let err = '';
    p.stdout.on('data', (d) => (out += d));
    p.stderr.on('data', (d) => (err += d));
    const exited = new Promise((res) => p.on('exit', (code) => res(code)));
    p.stdin.write(JSON.stringify({ jsonrpc: '2.0', id: 1, method: 'initialize', params: { protocolVersion: '2025-11-25', capabilities: {}, clientInfo: { name: 'e2e', version: '1' } } }) + '\n');
    const code = await Promise.race([exited, sleep(5000).then(() => 'hung')]);
    if (code === 'hung') p.kill();
    let answer = null;
    try {
      answer = JSON.parse(out.trim().split('\n')[0]);
    } catch {}
    check(code !== 'hung' && code !== 0 && answer?.id === 1 && /not running/.test(answer?.error?.message ?? '') && /not running/.test(err),
      `stdio shim without Veyra: an error and exit in ${Date.now() - started} ms`, JSON.stringify({ code, out: out.slice(0, 200), err: err.slice(0, 200) }));
  }

  // ---- Stop ends everything; disabled refuses.
  // ---- activate_tab brings the owner's Settings tab (and its window, behind the private window now) to the front.
  const owner = JSON.parse(text(await c('list_tabs'))).tabs.find((t) => /^veyra:\/\/settings/.test(t.url));
  r = await c('activate_tab', { tab_id: owner?.tab_id ?? 0 });
  await sleep(800);
  const lt = JSON.parse(text(await c('list_tabs')));
  check(!r.isError && lt.active_window_id === owner?.window_id, 'activate_tab shows the tab and brings its window to the front', text(r));

  // ---- Settings -> Claude & agents (the lazy section).
  await settings.js("location.hash = '#agent'");
  let page = '';
  for (let i = 0; i < 40 && !/claude mcp add --scope user/.test(page); i++) {
    await sleep(250);
    page = await settings.js("document.querySelector('#agent')?.closest('section')?.innerText || document.body.innerText");
  }
  check(/claude mcp add --scope user --transport http veyra http:\/\/127\.0\.0\.1:\d+\/mcp --header "Authorization: Bearer/.test(page), 'Settings shows the Claude Code command (--scope user)', page.slice(0, 300));
  check(/run \/mcp in Claude Code/.test(page) && /--mcp-stdio/.test(page), 'Settings: the /mcp check hint and the desktop app configuration');
  check(!page.includes(token), 'Settings does not show the access key until asked');
  check(/Its own window/.test(page) && /What needs your yes/.test(page) && /Activity/.test(page), 'Settings: browsing mode, permissions, activity');
  check(/Reading Vault and Stash content/.test(page) && /allowing those does not let Claude read your notes/.test(page), 'Settings: the Vault and Stash content row and how it combines');
  await settings.js("document.querySelector('#agent-policy')?.scrollIntoView({ block: 'start' })");
  await shoot(settings, 'settings-agent-policy');
  await settings.js("document.querySelector('#agent')?.scrollIntoView({ block: 'start' })");
  await setTheme('light');
  await shoot(settings, 'settings-agent-top-light');
  await settings.js("document.querySelector('#agent-setup')?.scrollIntoView({ block: 'start' })");
  for (const theme of ['light', 'dark']) {
    await setTheme(theme);
    await shoot(settings, `settings-agent-${theme}`);
  }
  await settings.js("document.querySelector('#agent-activity')?.scrollIntoView({ block: 'start' })");
  await setTheme('dark');
  await shoot(settings, 'settings-agent-activity-dark');
  await setTheme('system');

  // ---- Stop from the pill in Claude's window.
  const bars = await allSidebars();
  let pressed = false;
  for (const b of bars) {
    if (!pressed) pressed = await b.js("(() => { const s = document.querySelector('.agent-pill .stop'); if (!s) return false; s.click(); return true; })()").catch(() => false);
    b.close();
  }
  check(pressed, "Stop on the pill in Claude's window");
  await sleep(500);
  s = await settings.call('agent.get');
  check(s.enabled === false && !s.listening, 'Stop turns the connector off');
  try {
    r = await c('list_tabs');
    check(false, 'calls fail after Stop', text(r));
  } catch {
    check(true, 'calls fail after Stop');
  }
  r = await raw('POST', { ...json, ...auth }, init);
  check(r.status === 0, 'nothing listens after Stop', JSON.stringify(r));
  settings.close();
}

main()
  .catch((e) => check(false, 'driver', e.stack || String(e)))
  .finally(() => {
    console.log(failed ? `${failed} FAILED` : 'ALL PASSED');
    process.exit(failed ? 1 : 0);
  });
