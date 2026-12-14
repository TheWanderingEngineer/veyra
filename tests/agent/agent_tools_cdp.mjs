// Agent Connector: the Veyra-feature tool groups end to end (AGT-030..AGT-034), driven like a real MCP client.
// Not run directly: agent_tools_e2e.ps1 (Windows) / agent_tools_e2e_mac.sh start Veyra on a fresh profile with the
// test-only CDP port; this script
//   1. turns the connector on from the sidebar (agent.set: a free port, sensitive calls ask) and reads the token,
//   2. talks MCP over HTTP to it (initialize, tools/list, tools/call) like Claude would,
//   3. calls every tool group against the profile and checks results, side effects (through the features' own
//      bridge commands and pages), approval cards (their text, Allow / Deny) and that secrets never show.
// Optional: a THROWAWAY veyra-sync server (argv[4]) for the Vault, Stash and sync success paths: a veyratest-*
// account is registered (argv[5] names it, default veyratest-<random>) and deleted at the end. Without it those tools
// must say "sign in".
//
//   node agent_tools_cdp.mjs <cdpPort> <win|mac> [syncServer [username]]
import http from 'node:http';
import { cdp, check, failures, info, sleep, until } from '../workspace/ws_cdp_lib.mjs';

const cdpPort = Number(process.argv[2]);
const platform = process.argv[3];
const server = process.argv[4] || '';
const mac = platform === 'mac';

// ---------------------------------------------------------------- a local web server for test pages
const ARTICLE = `<!doctype html><html><head><title>Agenttools Article</title></head><body><article><h1>Quiet harbors</h1>
${Array.from({ length: 14 }, (_, i) => `<p>Paragraph ${i + 1}: the harbor at dawn is quiet; boats rest on still water while gulls
circle above the old stone pier, and the town slowly wakes to the smell of bread and coffee from the bakery.</p>`).join('\n')}
</article></body></html>`;
const PAGE = `<!doctype html><html><head><title>Agenttools Page</title></head><body><h1>Agenttools page</h1>
<p id="sel">Selected agent text about lighthouses</p><p>Other text.</p></body></html>`;
const web = http.createServer((req, res) => {
  const body = req.url.startsWith('/article') ? ARTICLE : PAGE;
  res.writeHead(200, { 'content-type': 'text/html; charset=utf-8' });
  res.end(body);
});
await new Promise((r) => web.listen(0, '127.0.0.1', r));
const base = `http://127.0.0.1:${web.address().port}`;
info(`test pages at ${base}`);

// ---------------------------------------------------------------- Veyra pages over CDP
const C = cdp(cdpPort, mac);
let sidebar = null;
check(await until(async () => (sidebar = (await C.pageTargets('veyra://ui/'))[0]), 30000), 'the sidebar page is up');
const ui = await C.connect(sidebar);
await sleep(1000);

// ---------------------------------------------------------------- MCP client
const mcpPort = 20000 + Math.floor(Math.random() * 20000);
const set = await ui.call('agent.set', { enabled: true, port: mcpPort, policy: { read: 'allow', act: 'allow', sensitive: 'ask' } });
check(!set.error && set.enabled, 'agent.set turns the connector on', JSON.stringify(set).slice(0, 200));
check(await until(async () => (await ui.call('agent.get')).listening, 10000), 'the connector listens');
const { token } = await ui.call('agent.token');
check(typeof token === 'string' && token.length >= 32, 'the sidebar reads the token');

let session = '';
let rpcId = 0;
async function rpc(method, params = {}, notify = false) {
  const headers = {
    authorization: `Bearer ${token}`,
    'content-type': 'application/json',
    accept: 'application/json, text/event-stream',
  };
  if (session) {
    headers['mcp-session-id'] = session;
    headers['mcp-protocol-version'] = '2025-06-18';
  }
  const body = notify ? { jsonrpc: '2.0', method, params } : { jsonrpc: '2.0', id: ++rpcId, method, params };
  const r = await fetch(`http://127.0.0.1:${mcpPort}/mcp`, { method: 'POST', headers, body: JSON.stringify(body) });
  if (r.headers.get('mcp-session-id')) session = r.headers.get('mcp-session-id');
  if (notify) return null;
  const text = await r.text();
  if ((r.headers.get('content-type') || '').includes('text/event-stream')) {
    const data = text.split('\n').filter((l) => l.startsWith('data:')).map((l) => l.slice(5).trim());
    return JSON.parse(data[data.length - 1]);
  }
  return JSON.parse(text);
}

const init = await rpc('initialize', { protocolVersion: '2025-06-18', capabilities: {}, clientInfo: { name: 'agent-tools-e2e', version: '1' } });
check(init.result?.serverInfo?.name === 'veyra' && session, 'initialize: a session', JSON.stringify(init).slice(0, 200));
await rpc('notifications/initialized', {}, true);
const listed = (await rpc('tools/list')).result?.tools ?? [];
const byName = Object.fromEntries(listed.map((t) => [t.name, t]));

/** tools/call; {isError, text, json} (json: the first JSON object in the text, untrusted wrapper or not). */
async function tool(name, args = {}) {
  let r = await rpc('tools/call', { name, arguments: args });
  // Back off like a real client when the connector's rate limit (about 20 calls per second) answers.
  for (let i = 0; i < 10 && /Too many calls/.test(JSON.stringify(r)); i++) {
    await sleep(1000);
    r = await rpc('tools/call', { name, arguments: args });
  }
  if (r.error) return { isError: true, text: r.error.message, json: null, rpcError: r.error };
  const res = r.result ?? {};
  const text = (res.content ?? []).filter((c) => c.type === 'text').map((c) => c.text).join('\n');
  let json = res.structuredContent ?? null;
  if (!json) {
    const at = text.search(/[{[]/);
    try {
      json = at >= 0 ? JSON.parse(text.slice(at, text.lastIndexOf(text[at] === '{' ? '}' : ']') + 1)) : null;
    } catch {
      json = null;
    }
  }
  return { isError: !!res.isError, text, json };
}

/** A sensitive call: waits for its approval card, checks its text, answers, then returns the call's result. */
async function approved(name, args, answer, expectInDetail = []) {
  const pending = tool(name, args);
  let card = null;
  const shown = await until(async () => {
    const s = await ui.call('agent.get');
    card = (s.approvals ?? []).find((a) => a.tool === name);
    return !!card;
  }, 15000);
  check(shown, `${name}: an approval card is shown`);
  if (card) {
    for (const want of expectInDetail) {
      check(card.detail.includes(want) || card.title.includes(want), `${name}: the card says "${want}"`, `${card.title} | ${card.detail}`);
    }
    await ui.call('agent.answer', { id: card.id, answer });
  }
  return pending;
}

// ---------------------------------------------------------------- tool list and annotations
const expected = {
  list_bookmarks: 'read', search_bookmarks: 'read', find_bookmark_for_url: 'read', add_bookmark: 'act',
  create_bookmark_folder: 'act', edit_bookmark: 'act', move_bookmarks: 'act', delete_bookmarks: 'sensitive',
  restore_bookmarks: 'act', list_deleted_bookmarks: 'read', open_bookmarks: 'act',
  search_history: 'read', recent_history: 'read', top_sites: 'read', delete_history: 'sensitive',
  list_downloads: 'read', pause_download: 'act', resume_download: 'act', cancel_download: 'act', remove_download: 'act',
  retry_download: 'sensitive',
  list_reading_list: 'read', add_to_reading_list: 'act', mark_reading_list_item: 'act', open_reading_list_item: 'act',
  remove_from_reading_list: 'sensitive',
  vault_status: 'read', list_vault: 'read', search_vault: 'read', list_vault_folders: 'read', get_vault_item: 'read',
  save_to_vault: 'act', create_vault_folder: 'act', rename_vault_item: 'act', move_vault_items: 'act',
  tag_vault_items: 'act', delete_vault_items: 'sensitive', restore_vault_items: 'act', open_vault_item: 'act',
  list_stash: 'read', add_to_stash: 'act', open_stash_item: 'act', move_stash_item_to_vault: 'act',
  remove_stash_item: 'sensitive',
  list_documents: 'read', read_document: 'read', open_document: 'act', create_document: 'act',
  delete_document: 'sensitive', restore_document: 'act', kanban_add_card: 'act', kanban_update_card: 'act',
  kanban_move_card: 'act', kanban_archive_card: 'act', kanban_add_checklist_item: 'act', kanban_check_item: 'act',
  mindmap_add_topic: 'act', dashboard_add_widget: 'act', pomodoro_status: 'read', pomodoro_control: 'act',
  get_settings: 'read', search_settings: 'read', set_setting: 'sensitive',
  shields_status: 'read', shields_settings: 'read', shields_set_site: 'sensitive', shields_set_list: 'act',
  sync_status: 'read', list_devices: 'read', list_other_devices_tabs: 'read', send_tab_to_device: 'sensitive',
  translate_page: 'act', translation_state: 'read', reader_view: 'act', ambient_status: 'read', play_ambient: 'act',
  pause_ambient: 'act', quick_wheel_config: 'read', list_palette_commands: 'read', run_palette_command: 'act',
};
const missing = Object.keys(expected).filter((n) => !byName[n]);
check(missing.length === 0, `tools/list has all ${Object.keys(expected).length} Veyra-feature tools`, missing.join(', '));
const badHints = Object.entries(expected).filter(([n, risk]) => {
  const a = byName[n]?.annotations ?? {};
  return byName[n] && (risk === 'read' ? a.readOnlyHint !== true : a.readOnlyHint === true);
});
check(badHints.length === 0, 'read-only hints match the risk classes', badHints.map(([n]) => n).join(', '));
const leaky = listed.filter((t) => /password|cookie|token|recovery|secret|autofill/i.test(t.name));
check(leaky.length === 0, 'no tool is about passwords, cookies, tokens, recovery or autofill', leaky.map((t) => t.name).join(', '));

// ---------------------------------------------------------------- test tabs
async function openTab(url) {
  await ui.call('tabs.new', { url });
  let t = null;
  await until(async () => (t = (await C.pageTargets(url))[0]), 15000);
  if (!t) return null;
  const page = await C.connect(t);
  await until(async () => (await page.js('document.readyState')) === 'complete', 10000);
  return page;
}
const pageUrl = `${base}/page.html`;
const articleUrl = `${base}/article.html`;
const article = await openTab(articleUrl);
check(!!article, 'the article tab opened');
await sleep(800);
const page = await openTab(pageUrl);
check(!!page, 'the test page tab opened (the active tab: the agent works there)');
await sleep(1500);
const tabs = await tool('list_tabs');
const tabList = tabs.json?.tabs ?? tabs.json ?? [];
const tabOf = (url) => (Array.isArray(tabList) ? tabList : []).find((t) => t.url === url)?.id ?? (Array.isArray(tabList) ? tabList : []).find((t) => t.url === url)?.tab_id;
const pageTab = tabOf(pageUrl);
const articleTab = tabOf(articleUrl);
check(pageTab && articleTab, 'list_tabs (core tool) shows both test tabs', tabs.text.slice(0, 300));

// ---------------------------------------------------------------- favorites
{
  const add = await tool('add_bookmark', { url: `${base}/fav-one`, title: 'Agent favorite one', folder_id: 2 });
  check(!add.isError && add.json?.id > 0, 'add_bookmark', add.text);
  const addTab = await tool('add_bookmark', { tab_id: pageTab, folder_id: 2 });
  check(!addTab.isError && addTab.json?.title === 'Agenttools Page', 'add_bookmark from a tab takes its title', addTab.text);
  const folder = await tool('create_bookmark_folder', { title: 'Agent folder', parent_id: 2 });
  check(!folder.isError && folder.json?.id > 0, 'create_bookmark_folder', folder.text);
  const edit = await tool('edit_bookmark', { bookmark_id: add.json?.id, title: 'Agent favorite renamed' });
  check(!edit.isError, 'edit_bookmark', edit.text);
  const move = await tool('move_bookmarks', { bookmark_ids: [add.json?.id], folder_id: folder.json?.id });
  check(!move.isError, 'move_bookmarks', move.text);
  const tree = await tool('list_bookmarks', { folder_id: folder.json?.id, depth: 1 });
  const kids = tree.json?.roots?.[0]?.children ?? [];
  check(kids.some((k) => k.title === 'Agent favorite renamed'), 'list_bookmarks shows the moved, renamed favorite', tree.text.slice(0, 300));
  const search = await tool('search_bookmarks', { query: 'renamed' });
  check(search.json?.items?.some((i) => i.id === add.json?.id), 'search_bookmarks finds it', search.text.slice(0, 200));
  const lookup = await tool('find_bookmark_for_url', { tab_id: pageTab });
  check(lookup.json?.bookmarked === true, 'find_bookmark_for_url: the test page is a favorite', lookup.text.slice(0, 200));
  const native = await ui.call('bookmarks.search', { query: 'renamed' });
  check(native.items?.length === 1, 'the favorites feature itself has the change');

  // Deleting asks; the card names the favorite (prepare); Deny keeps it, Allow deletes it.
  const denied = await approved('delete_bookmarks', { bookmark_ids: [add.json?.id] }, 'deny', ['Agent favorite renamed']);
  check(denied.isError, 'delete_bookmarks denied: an error for the agent', denied.text);
  check((await ui.call('bookmarks.search', { query: 'renamed' })).items?.length === 1, 'denied: the favorite is still there');
  const del = await approved('delete_bookmarks', { bookmark_ids: [folder.json?.id] }, 'once', ['Agent folder', '1 items']);
  check(!del.isError, 'delete_bookmarks allowed', del.text);
  check((await ui.call('bookmarks.search', { query: 'renamed' })).items?.length === 0, 'the folder and its favorite are gone');
  const deleted = await tool('list_deleted_bookmarks');
  check(deleted.json?.items?.some((i) => i.title === 'Agent folder'), 'list_deleted_bookmarks shows it', deleted.text.slice(0, 200));
  const restore = await tool('restore_bookmarks', { bookmark_ids: [folder.json?.id] });
  check(!restore.isError && (await ui.call('bookmarks.search', { query: 'renamed' })).items?.length === 1, 'restore_bookmarks brings it back', restore.text);
  const bad = await tool('add_bookmark', { url: `${base}/x`, folder_id: 999999 });
  check(bad.isError, 'add_bookmark into an unknown folder fails clearly', bad.text);
  const schema = await tool('delete_bookmarks', { bookmark_ids: 'all' });
  check(schema.isError, 'bad arguments are refused before anything runs', schema.text);
}

// ---------------------------------------------------------------- history
{
  const found = await until(async () => (await tool('search_history', { query: 'Agenttools' })).json?.items?.length >= 2, 15000);
  const s = await tool('search_history', { query: 'Agenttools' });
  check(found, 'search_history finds the test pages', s.text.slice(0, 300));
  check(s.json?.items?.every((i) => i.time && i.visit_id), 'visits carry visit_id and time');
  const recent = await tool('recent_history', { limit: 5, since_minutes: 60 });
  check(recent.json?.items?.length >= 1, 'recent_history', recent.text.slice(0, 200));
  const top = await tool('top_sites', { limit: 5 });
  check(!top.isError, 'top_sites', top.text.slice(0, 200));
  const del = await approved('delete_history', { url: articleUrl }, 'once', [articleUrl]);
  check(!del.isError, 'delete_history allowed', del.text);
  const after = await tool('search_history', { query: 'Agenttools Article' });
  check(!after.json?.items?.some((i) => i.url === articleUrl), 'the article is gone from history', after.text.slice(0, 200));
  const two = await tool('delete_history', { url: articleUrl, host: '127.0.0.1' });
  check(two.isError && /exactly one/.test(two.text), 'delete_history with two modes is refused', two.text);
  check(!((await ui.call('agent.get')).approvals ?? []).length, 'and without a card');
}

// ---------------------------------------------------------------- downloads
{
  const list = await tool('list_downloads');
  check(!list.isError && Array.isArray(list.json?.items), 'list_downloads', list.text.slice(0, 200));
  const bad = await tool('pause_download', { download_id: 987654 });
  check(bad.isError && /fail/i.test(bad.text), 'pause_download of an unknown id fails clearly', bad.text);
}

// ---------------------------------------------------------------- reading list and reader view
{
  const add = await tool('add_to_reading_list', { url: `${base}/later`, title: 'Agent later read' });
  check(!add.isError && add.json?.id, 'add_to_reading_list (address)', add.text);
  const addTab = await tool('add_to_reading_list', { tab_id: articleTab });
  check(!addTab.isError && addTab.json?.id, 'add_to_reading_list (tab)', addTab.text);
  const mark = await tool('mark_reading_list_item', { item_id: add.json?.id, read: true });
  check(!mark.isError, 'mark_reading_list_item', mark.text);
  const unread = await tool('list_reading_list', { unread_only: true });
  check(!unread.json?.items?.some((i) => i.id === add.json?.id), 'list_reading_list unread_only leaves the read one out');
  const all = await tool('list_reading_list');
  check(all.json?.items?.some((i) => i.id === add.json?.id && i.read === true), 'list_reading_list shows it read');
  const rm = await approved('remove_from_reading_list', { item_id: add.json?.id }, 'once', ['Agent later read']);
  check(!rm.isError, 'remove_from_reading_list allowed', rm.text);
  check(!(await ui.call('readinglist.list')).items?.some((i) => i.id === add.json?.id), 'the item is gone');

  const reader = await tool('reader_view', { tab_id: articleTab, on: true });
  check(!reader.isError, 'reader_view on the article', reader.text);
  const inReader = await until(async () => (await ui.call('readinglist.tabState', { tabId: articleTab })).reader === true, 10000);
  check(inReader, 'the article tab is in reader view');
  const again = await tool('reader_view', { tab_id: articleTab, on: true });
  check(/Already/.test(again.text), 'reader_view on again: nothing changes', again.text);
  const off = await tool('reader_view', { tab_id: articleTab, on: false });
  check(!off.isError, 'reader_view off', off.text);
}

// ---------------------------------------------------------------- workspace
let kanbanId = '';
{
  const k = await tool('create_document', { kind: 'kanban', title: 'Agent board' });
  kanbanId = k.json?.id;
  check(!k.isError && kanbanId?.length === 16, 'create_document kanban', k.text);
  const card = await tool('kanban_add_card', {
    document_id: kanbanId, column: 'Doing', title: 'Write the report', priority: 'high', due: '2026-12-24', labels: ['Work'],
  });
  check(!card.isError && card.json?.card_id, 'kanban_add_card', card.text);
  const cardId = card.json?.card_id;
  const item = await tool('kanban_add_checklist_item', { document_id: kanbanId, card_id: cardId, text: 'Outline' });
  check(!item.isError, 'kanban_add_checklist_item', item.text);
  const tick = await tool('kanban_check_item', { document_id: kanbanId, card_id: cardId, item: 'outline', done: true });
  check(!tick.isError, 'kanban_check_item', tick.text);
  const upd = await tool('kanban_update_card', { document_id: kanbanId, card_id: cardId, description: 'Q4 numbers' });
  check(!upd.isError, 'kanban_update_card', upd.text);
  let read = await tool('read_document', { document_id: kanbanId });
  const doing = read.json?.content?.columns?.find((c) => c.title === 'Doing');
  const c = doing?.cards?.[0];
  check(c?.title === 'Write the report' && c?.priority === 'high' && c?.due === '2026-12-24' && c?.labels?.[0] === 'Work' &&
        c?.done_checks === 1 && c?.desc === 'Q4 numbers', 'read_document shows the card as the agent made it', read.text.slice(0, 400));
  const mv = await tool('kanban_move_card', { document_id: kanbanId, card_id: cardId, column: 'Done' });
  check(!mv.isError, 'kanban_move_card', mv.text);
  const badCol = await tool('kanban_add_card', { document_id: kanbanId, column: 'Nowhere', title: 'x' });
  check(badCol.isError && /column/.test(badCol.text), 'kanban_add_card into an unknown column fails clearly', badCol.text);

  // The page shows the agent's edits, also while it is open.
  const open = await tool('open_document', { document_id: kanbanId });
  check(!open.isError, 'open_document', open.text);
  let kt = null;
  await until(async () => (kt = (await C.pageTargets(`veyra://kanban/?id=${kanbanId}`))[0]), 10000);
  const kp = kt ? await C.connect(kt) : null;
  check(kp && (await until(async () => (await kp.js('document.body.innerText')).includes('Write the report'), 10000)),
        'the Kanban page shows the card');
  await tool('kanban_add_card', { document_id: kanbanId, title: 'Added while open' });
  check(kp && (await until(async () => (await kp.js('document.body.innerText')).includes('Added while open'), 10000)),
        'the open Kanban page picks up a card the agent adds');
  kp?.close();
  const arch = await tool('kanban_archive_card', { document_id: kanbanId, card_id: cardId });
  check(!arch.isError, 'kanban_archive_card', arch.text);
  read = await tool('read_document', { document_id: kanbanId });
  check(read.json?.content?.archived?.some((a) => a.id === cardId), 'the card is in the archive');

  const m = await tool('create_document', { kind: 'mindmap', title: 'Agent trip' });
  const t1 = await tool('mindmap_add_topic', { document_id: m.json?.id, text: 'Packing' });
  const t2 = await tool('mindmap_add_topic', { document_id: m.json?.id, parent: 'Packing', text: 'Socks', note: 'wool' });
  check(!t1.isError && !t2.isError, 'mindmap_add_topic (root and by parent text)', t1.text + ' ' + t2.text);
  const mr = await tool('read_document', { document_id: m.json?.id });
  check(mr.json?.content?.root?.text === 'Agent trip' && mr.json?.content?.root?.children?.[0]?.children?.[0]?.text === 'Socks',
        'read_document shows the mind map tree', mr.text.slice(0, 300));

  const d = await tool('create_document', { kind: 'dashboard', title: 'Agent dash' });
  const w1 = await tool('dashboard_add_widget', { document_id: d.json?.id, type: 'notes', title: 'Ideas', text: 'Line <one>\n\nLine two' });
  const w2 = await tool('dashboard_add_widget', { document_id: d.json?.id, type: 'todo', items: ['Milk', 'Bread'] });
  const w3 = await tool('dashboard_add_widget', { document_id: d.json?.id, type: 'links', links: [{ url: 'https://example.com/', title: 'Example' }] });
  const w4 = await tool('dashboard_add_widget', { document_id: d.json?.id, type: 'links', links: [{ url: 'javascript:alert(1)' }] });
  check(!w1.isError && !w2.isError && !w3.isError, 'dashboard_add_widget notes, todo, links', [w1, w2, w3].map((x) => x.text).join(' | '));
  check(w4.isError, 'dashboard_add_widget refuses a non-web quick link', w4.text);
  const dr = await tool('read_document', { document_id: d.json?.id });
  const widgets = dr.json?.content?.widgets ?? [];
  check(widgets.length === 3 && widgets[0].config?.html?.includes('&lt;one&gt;') && widgets[1].config?.items?.length === 2 &&
        widgets[1].x === 4, 'read_document shows the widgets side by side', dr.text.slice(0, 400));

  const p = await tool('create_document', { kind: 'pomodoro', title: 'Agent focus' });
  const ps = await tool('pomodoro_status', { document_id: p.json?.id });
  check(ps.json?.timer?.state === 'idle', 'pomodoro_status: idle', ps.text.slice(0, 200));
  const start = await tool('pomodoro_control', { document_id: p.json?.id, action: 'start' });
  check(!start.isError, 'pomodoro_control start', start.text);
  const running = await until(async () => (await tool('pomodoro_status', { document_id: p.json?.id })).json?.timer?.state === 'running', 20000);
  check(running, 'the timer runs (its page applied start and saved)');
  const pause = await tool('pomodoro_control', { action: 'pause' });
  check(!pause.isError, 'pomodoro_control pause (the timer in use)', pause.text);
  check(await until(async () => (await tool('pomodoro_status')).json?.timer?.state === 'paused', 15000), 'the timer is paused');

  const docs = await tool('list_documents');
  check(['kanban', 'mindmap', 'dashboard', 'pomodoro'].every((k) => docs.json?.documents?.some((x) => x.kind === k)), 'list_documents lists every kind');
  const delDoc = await approved('delete_document', { document_id: m.json?.id }, 'once', ['Agent trip']);
  check(!delDoc.isError, 'delete_document allowed', delDoc.text);
  const gone = await tool('list_documents', { deleted: true });
  check(gone.json?.documents?.some((x) => x.id === m.json?.id), 'the mind map is in recently deleted');
  const back = await tool('restore_document', { document_id: m.json?.id });
  check(!back.isError, 'restore_document', back.text);
}

// ---------------------------------------------------------------- settings
{
  const g = await tool('get_settings', { section: 'appearance' });
  const theme = g.json?.settings?.find((s) => s.key === 'appearance.theme');
  check(theme && theme.value === 'system' && theme.allowed?.includes('dark') && theme.synced === true, 'get_settings: the theme with its value, choices, synced', JSON.stringify(theme));
  const all = await tool('get_settings');
  check(all.json?.settings?.length > 100, `get_settings: every setting (${all.json?.settings?.length})`);
  const unavailable = (all.json?.settings ?? []).filter((s) => s.unavailable);
  check(unavailable.length === 0, 'every setting has a value', unavailable.map((s) => `${s.key}: ${s.unavailable}`).join('; '));
  check(!/recoveryKey|kitText|apiKey|"token"|password"\s*:\s*"/i.test(all.text), 'no secrets in get_settings');
  check(!all.json?.settings?.some((s) => s.key.startsWith('agent.')), 'the connector\'s own settings are not there');
  const s = await tool('search_settings', { query: 'dark mode' });
  check(s.json?.settings?.[0]?.key === 'appearance.theme', 'search_settings "dark mode" finds the theme first', s.text.slice(0, 200));

  const set = await approved('set_setting', { key: 'appearance.theme', value: 'dark' }, 'once', ['Theme', 'dark']);
  check(!set.isError && set.json?.old_value === 'system' && set.json?.value === 'dark', 'set_setting theme -> dark', set.text);
  const native = await ui.call('settings.getAll');
  const nativeTheme = (native?.items ?? []).find((i) => i.key === 'appearance.theme');
  check(nativeTheme?.value === 'dark', 'the Settings page sees dark', JSON.stringify(nativeTheme));
  const bad = await tool('set_setting', { key: 'appearance.theme', value: 'purple' });
  check(bad.isError && /system|light|dark/.test(bad.text), 'a bad value is refused without a card', bad.text);
  const st = await ui.call('agent.get');
  check(!(st.approvals ?? []).length, 'no card for a refused call');
  const agentKey = await tool('set_setting', { key: 'agent.enabled', value: false });
  check(agentKey.isError, 'set_setting cannot touch the connector itself', agentKey.text);
  const ro = await tool('set_setting', { key: 'passwords.offerToSave', value: false });
  check(ro.isError, 'password settings are read only', ro.text);
  const sleepSet = await approved('set_setting', { key: 'memory.sleepAfter', value: '30' }, 'once', ['30']);
  const mem = await ui.call('memory.getSettings');
  check(!sleepSet.isError && mem.sleepAfter === '30', 'set_setting memory.sleepAfter goes through memory.setSettings', sleepSet.text + ' ' + JSON.stringify(mem).slice(0, 200));
  const weak = await approved('set_setting', { key: 'shields.level', value: 'off' }, 'deny', ['protection']);
  check(weak.isError, 'Shields off: the card warns, Deny refuses', weak.text);
  const dns = await tool('get_settings', { keys: ['privacy.dns', 'sync.meteredMode', 'agent.enabled'] });
  check(dns.json?.settings?.length === 2 && dns.json?.unknown_keys?.[0] === 'agent.enabled', 'get_settings by keys (getter-backed values, unknown keys listed)', dns.text.slice(0, 300));
}

// ---------------------------------------------------------------- Shields
{
  const st = await tool('shields_status', { tab_id: pageTab });
  check(st.json?.applicable === true && st.json?.host, 'shields_status on the test page', st.text);
  const se = await tool('shields_settings');
  check(se.json?.level && Array.isArray(se.json?.filter_lists), 'shields_settings', se.text.slice(0, 200));
  const off = await approved('shields_set_site', { host: 'agent-example.com', enabled: false }, 'once', ['agent-example.com', 'OFF']);
  check(!off.isError && off.json?.sites_with_shields_off?.includes('agent-example.com'), 'shields_set_site off (approved)', off.text.slice(0, 200));
  const on = await approved('shields_set_site', { host: 'agent-example.com', enabled: true }, 'once', []);
  check(!on.isError && !on.json?.sites_with_shields_off?.includes('agent-example.com'), 'shields_set_site on again', on.text.slice(0, 200));
  const listId = se.json?.filter_lists?.find((l) => l.enabled)?.id;
  if (listId) {
    const keep = await tool('shields_set_list', { list_id: listId, enabled: true });
    check(!keep.isError, 'shields_set_list on: no card (act)', keep.text.slice(0, 100));
  }
}

// ---------------------------------------------------------------- others
{
  const tr = await tool('translation_state', { tab_id: pageTab });
  check(!tr.isError, 'translation_state', tr.text.slice(0, 200));
  const amb = await tool('ambient_status');
  check(amb.json?.presets?.some((p) => p.id === 'focus'), 'ambient_status lists the presets', amb.text.slice(0, 200));
  const play = await tool('play_ambient', { preset: 'rainy-night', sleep_minutes: 30 });
  check(!play.isError && (play.json?.playing === true || play.json?.error), 'play_ambient (playing, or the audio error says why)', play.text.slice(0, 200));
  const pause = await tool('pause_ambient');
  check(!pause.isError && pause.json?.playing === false, 'pause_ambient', pause.text.slice(0, 200));
  const wheel = await tool('quick_wheel_config');
  check(!wheel.isError && /enabled/.test(wheel.text), 'quick_wheel_config', wheel.text.slice(0, 200));
  const cmds = await tool('list_palette_commands');
  check(cmds.json?.commands?.length >= 20 && !cmds.json.commands.some((c) => /quit|devtools|newPrivate/.test(c.id)), 'list_palette_commands (no quit, devtools, private window)');
  const zoom = await tool('run_palette_command', { id: 'page.zoomIn' });
  check(!zoom.isError && zoom.json?.ran !== undefined, 'run_palette_command page.zoomIn', zoom.text);
  await tool('run_palette_command', { id: 'page.zoomReset' });
  const quit = await tool('run_palette_command', { id: 'app.quit' });
  check(quit.isError, 'run_palette_command refuses app.quit', quit.text);
}

// ---------------------------------------------------------------- Vault and Stash content (security audit S6)
// Works signed out too: the card comes before the tool runs (allowed, the tool then fails on its own).
{
  const quick = (p, ms = 10000) => Promise.race([p, sleep(ms).then(() => null)]);
  const noCards = async () => !((await ui.call('agent.get')).approvals ?? []).length;
  const st = await ui.call('agent.get');
  check(st.policy?.vaultContent === 'ask', 'Vault and Stash content reads ask by default (agent.get)', JSON.stringify(st.policy));
  const as = await tool('get_agent_settings');
  check(as.json?.policy?.vault_content === 'ask', 'get_agent_settings tells Claude: vault_content ask', as.text.slice(0, 300));
  check(/approv/i.test(byName.get_vault_item?.description ?? '') && /approv|ask/i.test(byName.list_stash?.description ?? '') &&
        /ask/i.test(byName.search_vault?.description ?? ''), 'the tool descriptions say that reading content may need approval');
  const fakeId = 'AAAAAAAAAAAAAAAAAAAAAA';
  const denied = await approved('get_vault_item', { item_id: fakeId }, 'deny', ['Vault']);
  check(denied.isError && /denied/i.test(denied.text), 'get_vault_item asks first; Deny -> a tool error', denied.text);
  const once = await approved('get_vault_item', { item_id: fakeId }, 'once', ['Vault']);
  check(once.isError && !/denied|answered/i.test(once.text), 'get_vault_item: Allow once -> it runs (then fails on its own: signed out / no such item)', once.text);
  const stashText = await approved('list_stash', { include_text: true }, 'deny', ['Stash']);
  check(stashText.isError && /denied/i.test(stashText.text), 'list_stash include_text asks first; Deny -> a tool error', stashText.text);
  const noteSearch = await approved('search_vault', { query: 'pin code', search_note_text: true }, 'deny', ['pin code']);
  check(noteSearch.isError && /denied/i.test(noteSearch.text), 'search_vault search_note_text asks first (the card names the query)', noteSearch.text);
  // Names and details only: plain reads, no card.
  for (const [name, args] of [['list_vault', {}], ['list_stash', {}], ['search_vault', { query: 'pin' }], ['list_vault_folders', {}]]) {
    const r = await quick(tool(name, args));
    check(r && !/denied|answered/i.test(r.text) && (await noCards()), `${name} (names and details) needs no card`, r?.text?.slice(0, 200));
  }
  // Claude cannot change the setting itself.
  const self = await tool('set_setting', { key: 'agent.policy.vaultContent', value: 'allow' });
  check(self.isError && (await noCards()), 'set_setting cannot change agent.policy.vaultContent', self.text);
  const selfGet = await tool('get_settings', { keys: ['agent.policy.vaultContent'] });
  check(selfGet.json?.unknown_keys?.[0] === 'agent.policy.vaultContent', 'get_settings does not offer it either', selfGet.text.slice(0, 200));
  check((await ui.call('agent.get')).policy?.vaultContent === 'ask', 'the setting is unchanged');
  const bad = await ui.call('agent.set', { policy: { vaultContent: 'maybe' } });
  check(!!bad?.error, 'agent.set refuses a bad vaultContent value', JSON.stringify(bad).slice(0, 200));
  // "Allow": no card.
  const allow = await ui.call('agent.set', { policy: { vaultContent: 'allow' } });
  check(allow.policy?.vaultContent === 'allow' && (await tool('get_agent_settings')).json?.policy?.vault_content === 'allow',
        'Settings can set it to Allow', JSON.stringify(allow.policy));
  const free = await quick(tool('get_vault_item', { item_id: fakeId }));
  check(free && !/denied|answered/i.test(free.text) && (await noCards()), 'with Allow, get_vault_item runs without a card', free?.text);
  const freeStash = await quick(tool('list_stash', { include_text: true }));
  check(freeStash && (await noCards()), 'with Allow, list_stash include_text runs without a card', freeStash?.text);
  // "Sensitive actions: Allow" does not open Vault content (the stricter setting wins).
  await ui.call('agent.set', { policy: { vaultContent: 'ask', sensitive: 'allow' } });
  const strict = await approved('get_vault_item', { item_id: fakeId }, 'deny', ['Vault']);
  check(strict.isError && /denied/i.test(strict.text), 'sensitive Allow + Vault content Ask: still asks', strict.text);
  await ui.call('agent.set', { policy: { sensitive: 'ask' } });
}

// ---------------------------------------------------------------- sync, Vault, Stash
const sel = async () =>
  page.js(`(() => { const r = document.createRange(); r.selectNodeContents(document.getElementById('sel'));
    const s = getSelection(); s.removeAllRanges(); s.addRange(r); return s.toString(); })()`);
{
  const ss = await tool('sync_status');
  check(!ss.isError && typeof ss.json?.signed_in === 'boolean', 'sync_status', ss.text.slice(0, 200));
  check(!/flow|recoveryKey|kitText|accountId|sas|"code"/.test(ss.text), 'sync_status never carries the sign-in flow or keys', ss.text);
}

let settingsPage = null;
if (server) {
  let st = null;
  await until(async () => (st = (await C.pageTargets('veyra://settings'))[0]), 15000);
  settingsPage = st ? await C.connect(st) : null;
  check(!!settingsPage, 'the settings page is up (account setup)');
}
const username = process.argv[5] || 'veyratest-' + Math.random().toString(36).slice(2, 10);
const pw = 'quiet harbor 74 glows';
async function flowDone(what, ms = 120000) {
  let last = null;
  const ok = await until(async () => {
    last = await settingsPage.call('sync.status');
    return ['recovery_kit', 'done', 'error'].includes(last.flow?.step);
  }, ms);
  if (last?.flow?.step === 'recovery_kit') {
    await settingsPage.call('sync.confirmKit');
    last = await settingsPage.call('sync.status');
  }
  check(ok && last?.flow?.step === 'done', what, JSON.stringify(last?.flow ?? last).slice(0, 200));
  await settingsPage.call('sync.dismissFlow');
}

if (!server || !settingsPage) {
  info('no sync server: Vault and Stash must ask the user to sign in');
  const vs = await tool('vault_status');
  check(vs.json?.state === 'signed_out', 'vault_status: signed_out', vs.text.slice(0, 200));
  const lv = await tool('list_vault');
  check(lv.isError && /sign in/i.test(lv.text), 'list_vault while signed out tells the user to sign in', lv.text);
  const ls = await tool('list_stash');
  check(ls.isError && /sign in/i.test(ls.text), 'list_stash while signed out tells the user to sign in', ls.text);
  await sel();
  const sv = await tool('save_to_vault', { kind: 'note', selection: true, tab_id: pageTab });
  check(sv.isError && /sign in/i.test(sv.text), 'save_to_vault (selection) while signed out: sign in', sv.text);
  const dev = await tool('list_devices');
  check(dev.json?.signed_in === false || dev.isError, 'list_devices while signed out', dev.text.slice(0, 200));
  const send = await approved('send_tab_to_device', { device_id: 'nope', tab_id: pageTab }, 'once', [pageUrl]);
  check(send.isError, 'send_tab_to_device while signed out fails clearly', send.text);
} else {
  const reg = await settingsPage.call('sync.register', { server, username, password: pw, password2: pw });
  check(!reg.error, 'throwaway account registered', reg.message);
  await flowDone('account ready');
  check(await until(async () => (await tool('vault_status')).json?.state === 'ready', 60000), 'vault_status: ready');
  const ss = await tool('sync_status');
  check(ss.json?.signed_in === true && !/recoveryKey|kitText/.test(ss.text), 'sync_status: signed in, no keys', ss.text.slice(0, 200));

  const folder = await tool('create_vault_folder', { name: 'Agent folder' });
  const fid = folder.json?.id;
  check(!folder.isError && fid?.length === 22, 'create_vault_folder', folder.text);
  const link = await tool('save_to_vault', { kind: 'page', tab_id: pageTab, folder_id: fid });
  check(!link.isError && link.json?.kind === 'link' && link.json?.name?.includes('Agenttools'), 'save_to_vault page', link.text);
  const note = await tool('save_to_vault', { kind: 'note', title: 'Agent note', text: 'Hello from the agent' });
  check(!note.isError && note.json?.kind === 'note', 'save_to_vault note', note.text);
  await sel();
  const selNote = await tool('save_to_vault', { kind: 'note', selection: true, tab_id: pageTab, folder_id: fid });
  check(!selNote.isError && selNote.text.includes('untrusted_page_content'), 'save_to_vault selection: saved, marked untrusted', selNote.text.slice(0, 300));
  const selItem = await approved('get_vault_item', { item_id: selNote.json?.id }, 'once', ['From Agenttools Page']);
  check(selItem.json?.note_text?.includes('Selected agent text about lighthouses') && selItem.json?.note_text?.includes(pageUrl),
        'the selection note holds the selected text and the page address', selItem.text.slice(0, 300));
  const list = await tool('list_vault', { folder_id: fid });
  check(list.json?.items?.length === 2, 'list_vault shows the folder\'s two items', list.text.slice(0, 300));
  check(!list.json?.items?.some((i) => 'note_preview' in i) && !list.text.includes('lighthouses'), 'list_vault: no note previews while content reads ask', list.text.slice(0, 300));
  const byTitle = await tool('search_vault', { query: 'from agenttools' });
  check(byTitle.json?.items?.some((i) => i.id === selNote.json?.id) && byTitle.json?.note_text_searched === false, 'search_vault finds a note by its name (no card)', byTitle.text.slice(0, 300));
  const notText = await tool('search_vault', { query: 'lighthouses' });
  check(!notText.json?.items?.some((i) => i.id === selNote.json?.id) && notText.json?.total === notText.json?.items?.length, 'search_vault does not match note text while content reads ask', notText.text.slice(0, 300));
  const found = await approved('search_vault', { query: 'lighthouses', search_note_text: true }, 'once', ['lighthouses']);
  check(found.json?.items?.some((i) => i.id === selNote.json?.id) && found.json?.note_text_searched === true, 'search_vault search_note_text (approved) finds the note text', found.text.slice(0, 200));
  const folders = await tool('list_vault_folders');
  check(folders.json?.folders?.some((f) => f.id === fid), 'list_vault_folders');
  const ren = await tool('rename_vault_item', { item_id: note.json?.id, name: 'Agent note renamed' });
  check(!ren.isError, 'rename_vault_item', ren.text);
  const mv = await tool('move_vault_items', { item_ids: [note.json?.id], folder_id: fid });
  check(!mv.isError, 'move_vault_items', mv.text);
  const tag = await tool('tag_vault_items', { item_ids: [note.json?.id], add: ['agent'] });
  check(!tag.isError, 'tag_vault_items', tag.text);
  const del = await approved('delete_vault_items', { item_ids: [note.json?.id] }, 'once', ['Agent note renamed']);
  check(!del.isError, 'delete_vault_items (the card names the note)', del.text);
  const trash = await tool('list_vault', { trash: true });
  check(trash.json?.items?.some((i) => i.id === note.json?.id), 'the note is in the Vault Trash');
  const res = await tool('restore_vault_items', { item_ids: [note.json?.id] });
  check(!res.isError, 'restore_vault_items', res.text);

  const sText = await tool('add_to_stash', { kind: 'text', text: 'Agent stash text' });
  check(!sText.isError && sText.json?.id, 'add_to_stash text', sText.text);
  await sel();
  const sSel = await tool('add_to_stash', { kind: 'text', selection: true, tab_id: pageTab });
  check(!sSel.isError && sSel.text.includes('lighthouses') && sSel.text.includes('untrusted_page_content'), 'add_to_stash selection (untrusted)', sSel.text.slice(0, 300));
  const sPage = await tool('add_to_stash', { kind: 'page', tab_id: pageTab });
  check(!sPage.isError, 'add_to_stash page', sPage.text);
  const sl = await tool('list_stash');
  check(sl.json?.items?.length >= 3, 'list_stash', sl.text.slice(0, 300));
  check(!sl.text.includes('Agent stash text') && !sl.text.includes('lighthouses'), 'list_stash: no Stash text while content reads ask', sl.text.slice(0, 300));
  const slText = await approved('list_stash', { include_text: true }, 'once', ['Stash']);
  check(slText.text.includes('Agent stash text'), 'list_stash include_text (approved) has the text', slText.text.slice(0, 300));
  const rm = await approved('remove_stash_item', { item_id: sText.json?.id }, 'once', ['Agent stash text']);
  check(!rm.isError, 'remove_stash_item (the card names it)', rm.text);
  // A just-added item is on its way to the server (state pending): moving it needs it there.
  check(await until(async () => (await tool('list_stash')).json?.items?.find((i) => i.id === sPage.json?.id)?.state === 'ready', 20000),
        'the page in the Stash reaches the server (state ready)');
  const keep = await tool('move_stash_item_to_vault', { item_id: sPage.json?.id, folder_id: fid });
  check(!keep.isError, 'move_stash_item_to_vault', keep.text);
  const dev = await tool('list_devices');
  check(!dev.isError && dev.json?.signed_in === true, 'list_devices (no other device yet)', dev.text.slice(0, 200));
  const other = await tool('list_other_devices_tabs');
  check(!other.isError, 'list_other_devices_tabs', other.text.slice(0, 200));

  const delAcc = await settingsPage.call('sync.deleteAccount', { password: pw });
  check(!delAcc.error, 'throwaway account deleted', delAcc.message);
  await flowDone('account deletion finished');
}

// ---------------------------------------------------------------- the end: no cards left, turn off
const last = await ui.call('agent.get');
check(!(last.approvals ?? []).length, 'no approval card is left over');
info(`tools/list: ${listed.length} tools in all`);
await ui.call('agent.set', { enabled: false });
web.close();
ui.close();
console.log(`${failures() ? 'FAILED' : 'ALL PASSED'} (${failures()} failures)`);
process.exit(failures() ? 1 : 0);
