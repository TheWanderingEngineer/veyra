// Pure part of veyra://task-manager/ (MEM-007, docs/bridge/taskmanager.md): validates taskmanager.snapshot replies,
// sorts rows and formats numbers. No imports, so tests/taskmanager.test.mjs loads it as is. Every reply is untrusted
// input: a malformed reply throws, a malformed row or task is dropped.

export type Kind =
  | 'browser' | 'gpu' | 'network' | 'storage' | 'audio' | 'utility' | 'renderer' | 'tab' | 'subframe' | 'extension'
  | 'ui' | 'crashpad' | 'helper';

export interface TaskItem {
  kind: 'tab' | 'subframe' | 'ui';
  title: string;
  favicon: string;
  tabId: number;
  windowId: number;
  private: boolean;
  active: boolean;
}

export interface Row {
  pid: number;
  startId: string;
  kind: Kind;
  label: string;
  memBytes: number;
  /** Percent (see Snapshot.cpuScale); null for a process seen for the first time. */
  cpu: number | null;
  canEnd: boolean;
  tasks: TaskItem[];
}

export interface Snapshot {
  rows: Row[];
  totalMem: number;
  totalCpu: number;
  /** "machine": percent of the whole computer (Windows Task Manager); "core": percent of one core (Activity Monitor). */
  cpuScale: 'machine' | 'core';
  cores: number;
  systemMem: number;
  platform: 'windows' | 'mac';
}

/** 'none': the browser's order (Veyra, GPU, utilities, Veyra's pages, then pages by memory). */
export type SortKey = 'none' | 'task' | 'memory' | 'cpu' | 'pid';
export interface Sort {
  key: SortKey;
  /** Memory and CPU start descending (biggest first), task and pid ascending. */
  desc: boolean;
}

const KINDS: readonly Kind[] = [
  'browser', 'gpu', 'network', 'storage', 'audio', 'utility', 'renderer', 'tab', 'subframe', 'extension', 'ui',
  'crashpad', 'helper',
];
type Obj = Record<string, unknown>;
const isObj = (v: unknown): v is Obj => typeof v === 'object' && v !== null && !Array.isArray(v);
const num = (v: unknown): number => (typeof v === 'number' && Number.isFinite(v) && v >= 0 ? v : 0);
const int = (v: unknown): number => (typeof v === 'number' && Number.isSafeInteger(v) && v >= 0 ? v : 0);
const str = (v: unknown, max: number): string => (typeof v === 'string' ? v.slice(0, max) : '');

function parseTask(v: unknown): TaskItem | null {
  if (!isObj(v) || (v.kind !== 'tab' && v.kind !== 'subframe' && v.kind !== 'ui')) return null;
  const favicon = str(v.favicon, 65536);
  return {
    kind: v.kind,
    title: str(v.title, 300),
    // Only small images: anything else is not shown.
    favicon: /^data:image\/(png|x-icon|vnd\.microsoft\.icon|gif|jpeg|webp|svg\+xml);base64,/.test(favicon) ? favicon : '',
    tabId: int(v.tabId),
    windowId: int(v.windowId),
    private: v.private === true,
    active: v.active === true,
  };
}

function parseRow(v: unknown): Row | null {
  if (!isObj(v) || !Number.isSafeInteger(v.pid) || (v.pid as number) <= 0) return null;
  if (typeof v.kind !== 'string' || !KINDS.includes(v.kind as Kind)) return null;
  const tasks = Array.isArray(v.tasks) ? v.tasks.map(parseTask).filter((t): t is TaskItem => t !== null) : [];
  return {
    pid: v.pid as number,
    startId: typeof v.startId === 'string' && /^\d{1,20}$/.test(v.startId) ? v.startId : '0',
    kind: v.kind as Kind,
    label: str(v.label, 300) || 'Process',
    memBytes: num(v.memBytes),
    cpu: typeof v.cpu === 'number' && Number.isFinite(v.cpu) && v.cpu >= 0 ? v.cpu : null,
    canEnd: v.canEnd === true && v.kind !== 'browser' && v.kind !== 'ui',
    tasks,
  };
}

export function parseSnapshot(v: unknown): Snapshot {
  if (!isObj(v) || !Array.isArray(v.rows)) throw new Error('malformed task manager snapshot');
  const seen = new Set<number>();
  const rows: Row[] = [];
  for (const item of v.rows) {
    const r = parseRow(item);
    if (r && !seen.has(r.pid)) {
      seen.add(r.pid);
      rows.push(r);
    }
  }
  return {
    rows,
    totalMem: num(v.totalMem),
    totalCpu: num(v.totalCpu),
    cpuScale: v.cpuScale === 'core' ? 'core' : 'machine',
    cores: Math.max(1, int(v.cores)),
    systemMem: num(v.systemMem),
    platform: v.platform === 'mac' ? 'mac' : 'windows',
  };
}

/** Clicking a column: the same column flips direction, another one starts in its natural direction. */
export function nextSort(current: Sort, key: SortKey): Sort {
  if (current.key === key) return { key, desc: !current.desc };
  return { key, desc: key === 'memory' || key === 'cpu' };
}

/** The rows in |sort| order; ties keep the browser's order. */
export function sortRows(rows: readonly Row[], sort: Sort): Row[] {
  const indexed = rows.map((r, i) => ({ r, i }));
  const dir = sort.desc ? -1 : 1;
  indexed.sort((a, b) => {
    let d = 0;
    if (sort.key === 'memory') d = a.r.memBytes - b.r.memBytes;
    else if (sort.key === 'cpu') d = (a.r.cpu ?? -1) - (b.r.cpu ?? -1);
    else if (sort.key === 'pid') d = a.r.pid - b.r.pid;
    else if (sort.key === 'task') d = a.r.label.localeCompare(b.r.label, undefined, { sensitivity: 'base' });
    return d !== 0 ? d * dir : a.i - b.i;
  });
  return indexed.map((x) => x.r);
}

/** "512 KB", "84.2 MB", "1.25 GB" (binary units, as both task managers count). */
export function formatBytes(bytes: number): string {
  const kb = bytes / 1024;
  if (kb < 1024) return `${Math.round(kb).toLocaleString('en-US')} KB`;
  const mb = kb / 1024;
  if (mb < 1024) return `${mb < 100 ? mb.toFixed(1) : Math.round(mb).toLocaleString('en-US')} MB`;
  return `${(mb / 1024).toFixed(2)} GB`;
}

/** "0", "0.4", "12", "103" (one decimal below 10, as Task Manager and Activity Monitor show). */
export function formatCpu(cpu: number | null): string {
  if (cpu === null) return '–';
  if (cpu < 0.05) return '0';
  return cpu < 10 ? cpu.toFixed(1) : Math.round(cpu).toString();
}

/** What a row's kind is called next to its name. */
export function kindLabel(kind: Kind): string {
  switch (kind) {
    case 'browser': return 'Browser';
    case 'gpu': return 'GPU';
    case 'network': case 'storage': case 'audio': case 'utility': return 'Utility';
    case 'tab': return 'Tab';
    case 'subframe': return 'Subframe';
    case 'extension': return 'Extension';
    case 'ui': return 'Veyra';
    case 'crashpad': return 'Crash reporter';
    case 'helper': return 'Helper';
    default: return 'Renderer';
  }
}

/** The text a screen reader reads for a row. */
export function rowSummary(r: Row, scale: 'machine' | 'core'): string {
  const cpu = r.cpu === null ? 'CPU not measured yet' : `CPU ${formatCpu(r.cpu)} percent${scale === 'core' ? ' of one core' : ''}`;
  const more = r.tasks.length > 1 ? `, and ${r.tasks.length - 1} more` : '';
  return `${kindLabel(r.kind)}: ${r.label}${more}. Memory ${formatBytes(r.memBytes)}. ${cpu}. Process ID ${r.pid}.`;
}
