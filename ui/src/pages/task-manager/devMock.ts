// Development stand-in for the commands veyra://task-manager/ uses (`npm run dev` only; lazily imported, never
// loaded inside CEF): a browser with a GPU process, utilities, the sidebar, three tabs (one with a subframe of
// another site), an extension and a spare renderer. CPU wanders a little on every snapshot.
const MB = 1024 * 1024;
let ended = new Set<number>();
const jitter = (base: number) => Math.max(0, base + (Math.random() - 0.5) * base);
const tab = (title: string, tabId: number, active = false) => ({
  kind: 'tab', title, favicon: '', tabId, windowId: 1, private: false, active,
});

function rows() {
  const all = [
    { pid: 4120, kind: 'browser', label: 'Veyra', memBytes: 212 * MB, cpu: jitter(1.2), canEnd: false, tasks: [] },
    { pid: 4188, kind: 'gpu', label: 'GPU process', memBytes: 148 * MB, cpu: jitter(0.8), canEnd: true, tasks: [] },
    { pid: 4196, kind: 'network', label: 'Utility: Network service', memBytes: 24 * MB, cpu: jitter(0.1), canEnd: true, tasks: [] },
    { pid: 4204, kind: 'storage', label: 'Utility: Storage service', memBytes: 9 * MB, cpu: 0, canEnd: true, tasks: [] },
    { pid: 4240, kind: 'ui', label: 'Sidebar', memBytes: 61 * MB, cpu: jitter(0.3), canEnd: false, tasks: [{ kind: 'ui', title: 'Sidebar', favicon: '', tabId: 0, windowId: 1, private: false, active: false }] },
    { pid: 5012, kind: 'tab', label: 'YouTube', memBytes: 486 * MB, cpu: jitter(6), canEnd: true, tasks: [tab('YouTube', 3, true)] },
    { pid: 5090, kind: 'tab', label: 'The Verge', memBytes: 173 * MB, cpu: jitter(0.6), canEnd: true, tasks: [tab('The Verge', 4), tab('The Verge – Tech', 5)] },
    { pid: 5133, kind: 'subframe', label: 'Subframe: https://ads.example', memBytes: 38 * MB, cpu: jitter(0.2), canEnd: true, tasks: [{ kind: 'subframe', title: 'Subframe: https://ads.example', favicon: '', tabId: 4, windowId: 1, private: false, active: false }] },
    { pid: 5170, kind: 'extension', label: 'Extension', memBytes: 31 * MB, cpu: 0, canEnd: true, tasks: [] },
    { pid: 5201, kind: 'renderer', label: 'Spare renderer', memBytes: 14 * MB, cpu: null, canEnd: true, tasks: [] },
  ].filter((r) => !ended.has(r.pid));
  return all.map((r) => ({ ...r, startId: String(r.pid * 1000) }));
}

export async function devMock(cmd: string, args: Record<string, unknown> = {}): Promise<unknown> {
  await new Promise((r) => setTimeout(r, 40));
  if (cmd === 'taskmanager.snapshot') {
    const list = rows();
    return {
      rows: list,
      totalMem: list.reduce((s, r) => s + r.memBytes, 0),
      totalCpu: list.reduce((s, r) => s + (r.cpu ?? 0), 0),
      cpuScale: navigator.platform.startsWith('Mac') ? 'core' : 'machine',
      cores: 8,
      systemMem: 16 * 1024 * MB,
      platform: navigator.platform.startsWith('Mac') ? 'mac' : 'windows',
    };
  }
  if (cmd === 'taskmanager.endProcess') {
    if (args.pid === 4120) throw Object.assign(new Error('this process cannot be ended'), { code: 403 });
    ended = new Set([...ended, Number(args.pid)]);
    return { ok: true };
  }
  if (cmd === 'taskmanager.activate') return { ok: true };
  throw new Error(`no mock for ${cmd}`);
}
