// Development only (npm run dev): a sample ring on a plain background, the pointer driving the selection
// (veyra://wheel/ is normally driven by the browser). ?demo=dark|light&n=8&labels=0&compact=1&sel=2&finish=glossy
import { WHEEL_ICONS } from './icons';

const SAMPLE = [
  { id: 'newTab', label: 'New tab', icon: 'plus' },
  { id: 'screenshot', label: 'Screenshot', icon: 'camera' },
  { id: 'vaultPage', label: 'Vault', icon: 'vault' },
  { id: 'sendPage', label: 'Send', icon: 'send' },
  { id: 'stashPage', label: 'Stash', icon: 'stash' },
  { id: 'reopenClosed', label: 'Reopen', icon: 'reopen' },
  { id: 'back', label: 'Back', icon: 'back' },
  { id: 'commandCenter', label: 'Command', icon: 'command' },
];

export function runDemo(open: (s: never) => void, select: (i: number) => void): void {
  const q = new URLSearchParams(location.search);
  const n = Math.max(2, Math.min(8, Number(q.get('n') ?? 8)));
  const compact = q.get('compact') === '1';
  const outer = compact ? 116 : 146;
  const inner = compact ? 38 : 47;
  const surface = Math.ceil(2 * (outer + 40));
  document.body.style.setProperty('background', q.get('bg') ?? (q.get('demo') === 'light' ? '#f3f2f7' : '#15141c'), 'important');
  const wedges =
    q.get('all') === '1'
      ? Object.keys(WHEEL_ICONS).slice(Number(q.get('from') ?? 0), Number(q.get('from') ?? 0) + n).map((k) => ({ id: k, label: k, icon: k }))
      : SAMPLE.slice(0, n);
  open({
    wedges,
    outer,
    inner,
    surface,
    compact,
    labels: q.get('labels') !== '0',
    theme: q.get('demo') === 'light' ? 'light' : 'dark',
    finish: q.get('finish') ?? 'matte',
    selected: Number(q.get('sel') ?? -1),
  } as never);
  addEventListener('pointermove', (e) => {
    const dx = e.clientX - innerWidth / 2;
    const dy = e.clientY - innerHeight / 2;
    if (Math.hypot(dx, dy) < 24) return select(-1);
    const deg = (Math.atan2(dx, -dy) * 180) / Math.PI;
    const span = 360 / wedges.length;
    select(Math.floor((((deg + 360) % 360) + span / 2) / span) % wedges.length);
  });
}
