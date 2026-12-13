// Development stand-in for the downloads commands (`npm run dev` only; lazily imported, never loaded inside CEF).
// A fixed set of downloads in every state; the running one advances a little on each list call.
const MIN = 60_000;
const now = Date.now();

type Row = Record<string, unknown> & { id: number; state: string };

let rows: Row[] = [
  {
    id: 8, url: 'http://files.example.net/get/Setup.exe', fileName: 'Setup.exe', path: '', totalBytes: 3_100_000,
    receivedBytes: 3_100_000, speed: 0, state: 'in_progress', danger: 'dangerous', startTime: now - 0.1 * MIN, endTime: 0,
    live: true, held: 'insecure',
  },
  {
    id: 7, url: 'https://releases.example.org/tool/tool-2.4.1-x64.zip', fileName: 'tool-2.4.1-x64.zip',
    path: 'C:\\Users\\dev\\Downloads\\tool-2.4.1-x64.zip', totalBytes: 48_300_000, receivedBytes: 19_100_000,
    speed: 2_400_000, state: 'in_progress', danger: 'archive', startTime: now - 0.2 * MIN, endTime: 0, live: true,
  },
  {
    id: 6, url: 'https://cdn.example.net/video/talk.mp4', fileName: 'talk.mp4', path: 'C:\\Users\\dev\\Downloads\\talk.mp4',
    totalBytes: 812_000_000, receivedBytes: 301_000_000, speed: 0, state: 'paused', danger: 'safe',
    startTime: now - 6 * MIN, endTime: 0, live: true,
  },
  {
    id: 5, url: 'https://downloads.example.com/setup/VeyraSetup.exe', fileName: 'VeyraSetup.exe',
    path: 'C:\\Users\\dev\\Downloads\\VeyraSetup.exe', totalBytes: 92_000_000, receivedBytes: 92_000_000, speed: 0,
    state: 'complete', danger: 'dangerous', startTime: now - 25 * MIN, endTime: now - 24 * MIN, live: false, fileExists: true,
  },
  {
    id: 4, url: 'https://arxiv.example.org/pdf/2411.01234.pdf', fileName: '2411.01234.pdf',
    path: 'C:\\Users\\dev\\Downloads\\2411.01234.pdf', totalBytes: 1_250_000, receivedBytes: 1_250_000, speed: 0,
    state: 'complete', danger: 'safe', startTime: now - 70 * MIN, endTime: now - 70 * MIN, live: false, fileExists: true,
  },
  {
    id: 3, url: 'https://mirror.example.edu/iso/distro-24.10.iso', fileName: 'distro-24.10.iso',
    path: 'C:\\Users\\dev\\Downloads\\distro-24.10.iso', totalBytes: 5_900_000_000, receivedBytes: 1_100_000_000, speed: 0,
    state: 'interrupted', error: 'network', danger: 'archive', startTime: now - 26 * 60 * MIN, endTime: now - 25 * 60 * MIN, live: false,
  },
  {
    id: 9, url: 'https://example.com/tools/crack.zip', fileName: 'crack.zip', path: 'C:\\Users\\dev\\Downloads\\crack.zip',
    totalBytes: 68, receivedBytes: 0, speed: 0, state: 'interrupted', error: 'virus', danger: 'archive',
    startTime: now - 26 * 60 * MIN, endTime: now - 26 * 60 * MIN, live: true,
  },
  {
    id: 2, url: 'https://example.com/report-q3.xlsx', fileName: 'report-q3.xlsx', path: '', totalBytes: -1, receivedBytes: 0,
    speed: 0, state: 'cancelled', danger: 'safe', startTime: now - 27 * 60 * MIN, endTime: now - 27 * 60 * MIN, live: false,
  },
  {
    id: 1, url: 'https://example.com/old-notes.txt', fileName: 'old-notes.txt', path: 'C:\\Users\\dev\\Downloads\\old-notes.txt',
    totalBytes: 2_048, receivedBytes: 2_048, speed: 0, state: 'complete', danger: 'safe', startTime: now - 3 * 24 * 60 * MIN,
    endTime: now - 3 * 24 * 60 * MIN, live: false, fileExists: false,
  },
];

// The browser process sends each item's category (file_kind.h); a rough stand-in by extension.
const mockKind = (name: string) => {
  const ext = name.slice(name.lastIndexOf('.') + 1).toLowerCase();
  const table: Record<string, string> = { zip: 'archives', iso: 'archives', mp4: 'video', exe: 'apps', pdf: 'documents', xlsx: 'documents', txt: 'documents' };
  return table[ext] ?? 'other';
};

const delay = () => new Promise((r) => setTimeout(r, 60));
const find = (args: Record<string, unknown>) => {
  const row = rows.find((r) => r.id === args.id);
  if (!row) throw new Error('unknown download');
  return row;
};

export async function devMock(cmd: string, args: Record<string, unknown>): Promise<unknown> {
  await delay();
  switch (cmd) {
    case 'downloads.list':
      for (const r of rows) {
        if (r.state === 'in_progress') r.receivedBytes = Math.min(Number(r.totalBytes), Number(r.receivedBytes) + 1_200_000);
      }
      return { items: rows.map((r) => ({ kind: mockKind(String(r.fileName)), ...r })) };
    case 'downloads.pause':
      find(args).state = 'paused';
      return { ok: true };
    case 'downloads.resume':
      find(args).state = 'in_progress';
      return { ok: true };
    case 'downloads.cancel':
      Object.assign(find(args), { state: 'cancelled', speed: 0, live: false });
      return { ok: true };
    case 'downloads.retry':
      Object.assign(find(args), { state: 'in_progress', receivedBytes: 0, speed: 900_000, live: true });
      return { ok: true };
    case 'downloads.keep':
      Object.assign(find(args), { held: '', path: 'C:\\Users\\dev\\Downloads\\Setup.exe', state: 'complete', endTime: Date.now(), fileExists: true });
      return { ok: true };
    case 'downloads.discard':
      rows = rows.filter((r) => r.id !== args.id);
      return { ok: true };
    case 'downloads.remove':
      rows = rows.filter((r) => r.id !== args.id);
      return { ok: true };
    case 'downloads.clearFinished':
      rows = rows.filter((r) => r.state === 'in_progress' || r.state === 'paused');
      return { ok: true };
    case 'downloads.open': {
      const r = find(args);
      if (r.danger !== 'safe' && args.confirmDangerous !== true) throw new Error('confirmation required');
      console.info('[dev mock] open', r.path);
      return { ok: true };
    }
    case 'downloads.showInFolder':
    case 'tabs.new':
      console.info('[dev mock]', cmd, args);
      return { ok: true };
    default:
      throw new Error(`dev mock: unknown command ${cmd}`);
  }
}
