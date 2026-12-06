// The translation state of one tab (translate.tabState / translate.state, docs/bridge/translate.md). Untrusted input:
// validated here.
export type PageStatus = 'unavailable' | 'idle' | 'offer' | 'downloading' | 'translating' | 'done' | 'error';

export interface PageState {
  tabId: number;
  status: PageStatus;
  lang: string;
  langName: string;
  target: string;
  targetName: string;
  always: boolean;
  active: boolean;
  from: string;
  to: string;
  fromName: string;
  toName: string;
  engine: '' | 'local' | 'ai';
  engineName: string;
  remote: boolean;
  total: number;
  done: number;
  failed: number;
  progress: number;
  error: string;
  private: boolean;
}

const STATUSES: readonly PageStatus[] = ['unavailable', 'idle', 'offer', 'downloading', 'translating', 'done', 'error'];
const str = (v: unknown, max: number): string => (typeof v === 'string' ? v.slice(0, max) : '');
const int = (v: unknown): number => (typeof v === 'number' && Number.isFinite(v) && v >= 0 ? Math.floor(v) : 0);
const code = (v: unknown): string => (typeof v === 'string' && /^[a-z]{2,3}$/.test(v) ? v : '');

export function parseState(v: unknown): PageState | null {
  if (typeof v !== 'object' || v === null) return null;
  const o = v as Record<string, unknown>;
  if (typeof o.tabId !== 'number') return null;
  const engine = o.engine === 'local' || o.engine === 'ai' ? o.engine : '';
  return {
    tabId: o.tabId,
    status: STATUSES.includes(o.status as PageStatus) ? (o.status as PageStatus) : 'idle',
    lang: code(o.lang),
    langName: str(o.langName, 40),
    target: code(o.target),
    targetName: str(o.targetName, 40),
    always: o.always === true,
    active: o.active === true,
    from: code(o.from),
    to: code(o.to),
    fromName: str(o.fromName, 40),
    toName: str(o.toName, 40),
    engine,
    engineName: str(o.engineName, 40),
    remote: o.remote === true,
    total: int(o.total),
    done: int(o.done),
    failed: int(o.failed),
    progress: typeof o.progress === 'number' && o.progress >= 0 && o.progress <= 1 ? o.progress : 0,
    error: str(o.error, 300),
    private: o.private === true,
  };
}
