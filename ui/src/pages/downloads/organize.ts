// Smart Downloads (DL-008, DL-009): categories, date or site sections and search over the download list, for
// veyra://downloads/ (its lazy list chunk, DownloadList.svelte). Pure: unit tested (ui/tests/downloads-organize.test.mjs).
// The category of a download comes from the browser process (docs/bridge/downloads.md): `fileKind` (the file's own
// first bytes) when there is one, else `kind` (its name and MIME type). Files are never moved or renamed.
import type { Download, Kind } from '../../components/downloads/model';
import { KINDS } from '../../components/downloads/model';
import { fold } from '../../lib/intent/text';

export { KINDS };

export const KIND_LABEL: Record<Kind, string> = {
  documents: 'Documents',
  images: 'Images',
  video: 'Video',
  audio: 'Audio',
  archives: 'Archives',
  apps: 'Apps & installers',
  code: 'Code & data',
  other: 'Other',
};

// More words a search finds each category by (English and Arabic).
const KIND_WORDS: Record<Kind, string> = {
  documents: 'document docs doc text word sheet spreadsheet slides presentation ebook مستند مستندات وثيقه وثائق ملف ملفات نص كتاب',
  images: 'image picture photo pic screenshot graphic صوره صور لقطه رسم',
  video: 'videos movie film clip فيديو فيديوهات مقطع فيلم',
  audio: 'music sound song podcast voice صوت صوتي موسيقي اغنيه تسجيل',
  archives: 'archive compressed disk مضغوط ارشيف',
  apps: 'app application installer program setup software تطبيق تطبيقات برنامج برامج تثبيت',
  code: 'code data script source json csv database كود بيانات برمجه سكربت',
  other: 'other misc اخري اخرى',
};

export const kindOf = (d: Download): Kind => d.fileKind ?? d.kind;
export { fold };

/** Search words: folded, and an Arabic "ال" (the) in front of a longer word dropped ("الصور" finds "صور"). */
export function queryWords(query: string): string[] {
  return fold(query)
    .split(/[\s,،]+/)
    .filter(Boolean)
    .map((w) => (w.length >= 4 && w.startsWith('ال') ? w.slice(2) : w));
}

export function hostOf(url: string): string {
  const m = /^https?:\/\/(?:[^@/?#]*@)?([^/:?#]+)/i.exec(url);
  return m ? m[1].toLowerCase().replace(/^www\./, '') : '';
}

const extensionOf = (name: string) => {
  const dot = name.lastIndexOf('.');
  return dot > 0 ? name.slice(dot + 1) : '';
};

const hay = new WeakMap<Download, string>();
function haystack(d: Download): string {
  let h = hay.get(d);
  if (h === undefined) {
    const k = kindOf(d);
    h = fold([d.fileName, hostOf(d.url), d.url, d.mime, extensionOf(d.fileName), KIND_LABEL[k], KIND_WORDS[k]].join(' '));
    hay.set(d, h);
  }
  return h;
}

/** The downloads every search word is found in (name, site, address, MIME type, extension, category). */
export function search(items: Download[], query: string): Download[] {
  const words = queryWords(query);
  return words.length ? items.filter((d) => words.every((w) => haystack(d).includes(w))) : items;
}

/** How many of |items| are in each category, and in all. */
export function countKinds(items: Download[]): Record<Kind | 'all', number> {
  const out = { all: items.length } as Record<Kind | 'all', number>;
  for (const k of KINDS) out[k] = 0;
  for (const d of items) out[kindOf(d)]++;
  return out;
}

export const ofKind = (items: Download[], kind: Kind | 'all'): Download[] =>
  kind === 'all' ? items : items.filter((d) => kindOf(d) === kind);

export interface Section {
  key: string;
  label: string;
  items: Download[];
}

const startOfDay = (ms: number) => {
  const d = new Date(ms);
  return new Date(d.getFullYear(), d.getMonth(), d.getDate()).getTime();
};

/** Today, Yesterday, This week (the 5 days before), Earlier; newest first, empty sections left out. */
export function byDate(items: Download[], now = Date.now()): Section[] {
  const today = startOfDay(now);
  const yesterday = startOfDay(today - 1);
  const week = startOfDay(today - 6 * 86_400_000 + 3_600_000 * 12); // Midday 6 days ago, then its midnight (DST-safe).
  const sections: Section[] = [
    { key: 'today', label: 'Today', items: [] },
    { key: 'yesterday', label: 'Yesterday', items: [] },
    { key: 'week', label: 'This week', items: [] },
    { key: 'earlier', label: 'Earlier', items: [] },
  ];
  for (const d of items) {
    const t = d.startTime;
    sections[t >= today ? 0 : t >= yesterday ? 1 : t >= week ? 2 : 3].items.push(d);
  }
  return sections.filter((s) => s.items.length);
}

/** One section per site, the site with the newest download first; files from no website last. */
export function bySite(items: Download[]): Section[] {
  const map = new Map<string, Section>();
  for (const d of items) {
    const host = hostOf(d.url);
    let s = map.get(host);
    if (!s) map.set(host, (s = { key: `site:${host}`, label: host || 'Other sources', items: [] }));
    s.items.push(d);
  }
  const out = [...map.values()];
  const none = out.findIndex((s) => s.key === 'site:');
  if (none >= 0) out.push(...out.splice(none, 1));
  return out;
}
