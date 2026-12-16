// Covers: MEM-007 UI data layer (docs/bridge/taskmanager.md): validation of taskmanager.snapshot replies, the column
// sort and the number formats of veyra://task-manager/ (src/pages/task-manager/model.ts), and the page's refresh rule
// (only while visible).
//
// Run with `npm test` (the TypeScript sources are transpiled in memory with the typescript package).
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { test } from 'node:test';
import ts from 'typescript';

const load = async (path) => {
  const source = readFileSync(new URL(path, import.meta.url), 'utf8');
  const js = ts.transpileModule(source, {
    compilerOptions: { module: ts.ModuleKind.ESNext, target: ts.ScriptTarget.ES2022, verbatimModuleSyntax: true },
  }).outputText;
  return import(`data:text/javascript;base64,${Buffer.from(js).toString('base64')}`);
};

const m = await load('../src/pages/task-manager/model.ts');
const MB = 1024 * 1024;

const row = (o = {}) => ({
  pid: 100, startId: '123', kind: 'tab', label: 'Tab', memBytes: 10 * MB, cpu: 1.5, canEnd: true, tasks: [], ...o,
});

test('snapshot: validated, malformed rows and tasks dropped', () => {
  const s = m.parseSnapshot({
    rows: [
      row({ pid: 1, kind: 'browser', label: 'Veyra', canEnd: true }), // the browser can never be ended
      row({ pid: 2, tasks: [{ kind: 'tab', title: 'News', favicon: 'data:image/png;base64,AAAA', tabId: 7, windowId: 1, private: true, active: true }, { kind: 'evil' }, null] }),
      row({ pid: 2 }), // duplicate pid
      row({ pid: -4 }),
      row({ pid: 1.5 }),
      row({ pid: 5, kind: 'rootkit' }),
      row({ pid: 6, kind: 'ui', canEnd: true }), // Veyra's own pages are never ended either
      row({ pid: 7, cpu: null, startId: 'x1', tasks: [{ kind: 'tab', title: 'T', favicon: 'javascript:alert(1)' }] }),
      'nope',
    ],
    totalMem: 3 * MB, totalCpu: 2, cpuScale: 'core', cores: 8, systemMem: 16 * 1024 * MB, platform: 'mac',
  });
  assert.deepEqual(s.rows.map((r) => r.pid), [1, 2, 6, 7]);
  assert.equal(s.rows[0].canEnd, false);
  assert.equal(s.rows[2].canEnd, false);
  assert.equal(s.rows[1].tasks.length, 1);
  assert.deepEqual(s.rows[1].tasks[0], { kind: 'tab', title: 'News', favicon: 'data:image/png;base64,AAAA', tabId: 7, windowId: 1, private: true, active: true });
  assert.equal(s.rows[3].cpu, null);
  assert.equal(s.rows[3].startId, '0', 'a start id must be digits');
  assert.equal(s.rows[3].tasks[0].favicon, '', 'only data: images');
  assert.equal(s.cpuScale, 'core');
  assert.equal(s.platform, 'mac');
  const d = m.parseSnapshot({ rows: [] });
  assert.equal(d.cpuScale, 'machine');
  assert.equal(d.cores, 1);
  assert.equal(d.platform, 'windows');
  for (const bad of [null, [], {}, { rows: 'x' }, 'rows']) assert.throws(() => m.parseSnapshot(bad));
});

test('sort: columns, directions and the browser order as tie-breaker', () => {
  const rows = [
    row({ pid: 30, label: 'veyra', memBytes: 5, cpu: 0 }),
    row({ pid: 10, label: 'Banana', memBytes: 50, cpu: null }),
    row({ pid: 20, label: 'apple', memBytes: 50, cpu: 9 }),
  ];
  const pids = (sort) => m.sortRows(rows, sort).map((r) => r.pid);
  assert.deepEqual(pids({ key: 'none', desc: false }), [30, 10, 20], 'as the browser sent them');
  assert.deepEqual(pids({ key: 'memory', desc: true }), [10, 20, 30], 'ties keep the browser order');
  assert.deepEqual(pids({ key: 'memory', desc: false }), [30, 10, 20]);
  assert.deepEqual(pids({ key: 'cpu', desc: true }), [20, 30, 10], 'not measured yet sorts last');
  assert.deepEqual(pids({ key: 'pid', desc: false }), [10, 20, 30]);
  assert.deepEqual(pids({ key: 'task', desc: false }), [20, 10, 30], 'case-insensitive');
  assert.deepEqual(pids({ key: 'task', desc: true }), [30, 10, 20]);
  assert.deepEqual(m.nextSort({ key: 'none', desc: false }, 'memory'), { key: 'memory', desc: true });
  assert.deepEqual(m.nextSort({ key: 'memory', desc: true }, 'memory'), { key: 'memory', desc: false });
  assert.deepEqual(m.nextSort({ key: 'memory', desc: true }, 'pid'), { key: 'pid', desc: false });
  assert.deepEqual(m.nextSort({ key: 'pid', desc: false }, 'cpu'), { key: 'cpu', desc: true });
});

test('formats', () => {
  assert.equal(m.formatBytes(512 * 1024), '512 KB');
  assert.equal(m.formatBytes(84.25 * MB), '84.3 MB');
  assert.equal(m.formatBytes(486 * MB), '486 MB');
  assert.equal(m.formatBytes(1.25 * 1024 * MB), '1.25 GB');
  assert.equal(m.formatCpu(null), '–');
  assert.equal(m.formatCpu(0.01), '0');
  assert.equal(m.formatCpu(3.14), '3.1');
  assert.equal(m.formatCpu(103.4), '103');
  assert.equal(m.kindLabel('network'), 'Utility');
  assert.equal(m.kindLabel('ui'), 'Veyra');
  const r = m.parseSnapshot({ rows: [row({ tasks: [{ kind: 'tab', title: 'A' }, { kind: 'tab', title: 'B' }] })] }).rows[0];
  assert.equal(m.rowSummary(r, 'core'), 'Tab: Tab, and 1 more. Memory 10.0 MB. CPU 1.5 percent of one core. Process ID 100.');
});

test('page: refreshes only while visible, stops when hidden', () => {
  const page = readFileSync(new URL('../src/pages/task-manager/TaskManager.svelte', import.meta.url), 'utf8');
  assert.match(page, /const REFRESH_MS = 2000;/);
  assert.match(page, /if \(document\.visibilityState === 'visible'\) timer = setTimeout\(refresh, REFRESH_MS\);/);
  assert.match(page, /else clearTimeout\(timer\);/);
  assert.match(page, /clearTimeout\(timer\);\s*document\.removeEventListener\('visibilitychange'/);
});
