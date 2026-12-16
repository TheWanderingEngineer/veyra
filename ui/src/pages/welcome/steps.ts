// The welcome page's content as data (ONB-001): its steps, the themes it offers and the tips. The themes are the
// built-in ones (lib/themes.ts), each written with its own accent (lib/palette.ts themePref).

import { decodePalette, themePref } from '../../lib/palette';
import { DEFAULT_THEME, THEMES as BUILT_IN } from '../../lib/themes';

export const STEPS = ['welcome', 'import', 'theme', 'privacy', 'sync', 'tips'] as const;
export type StepId = (typeof STEPS)[number];

export const STEP_TITLES: Record<StepId, string> = {
  welcome: 'Welcome',
  import: 'Import',
  theme: 'Theme',
  privacy: 'Privacy',
  sync: 'Sync',
  tips: 'Tips',
};

export interface WelcomeTheme {
  id: string;
  name: string;
  /** CSS background of its swatch (data from the palette, not a page color). */
  swatch: string;
  /** The appearance.palette value that selects it ("" = Veyra's default). */
  palette: string;
}

// The built-in themes (THM-007, lib/themes.ts), each with its own accent; the swatch shows its light and dark face.
export const THEMES: readonly WelcomeTheme[] = BUILT_IN.map((t) => ({
  id: t.id,
  name: t.name,
  swatch: `linear-gradient(135deg, ${t.light.bg} 0 34%, ${t.light.accent} 34% 50%, ${t.dark.accent} 50% 66%, ${t.dark.bg} 66%)`,
  palette: t.id === DEFAULT_THEME ? '' : themePref(t.id),
}));

/** The id of the theme an appearance.palette value selects ('' for a value that does not parse). */
export function themeIdOf(palette: string): string {
  if (!palette) return DEFAULT_THEME;
  const src = decodePalette(palette);
  if (!src) return '';
  // The theme owns the neutrals; the accent on it (its own, a preset, custom) does not change which theme it is.
  return src.theme ?? DEFAULT_THEME;
}

export const MODES = [
  ['system', 'System'],
  ['light', 'Light'],
  ['dark', 'Dark'],
] as const;

export interface Tip {
  title: string;
  text: string;
}

/** The quick tips (text only). |mac| picks the Mac's keys and gestures. */
export function tips(mac: boolean): Tip[] {
  return [
    {
      title: 'Quick Wheel',
      text: mac
        ? 'Hold the right mouse button, or rest two fingers on the trackpad, for a ring of quick actions.'
        : 'Hold the right mouse button on a page for a ring of quick actions.',
    },
    {
      title: 'Command palette',
      text: `Press ${mac ? '⇧⌘P' : 'Ctrl+Shift+P'} to find any command, setting or open tab by typing.`,
    },
    {
      title: 'Address bar commands',
      text: 'The address bar does more than search: type what you want to do and pick the command.',
    },
    {
      title: 'Split view',
      text: 'Shift+click a link to preview it next to the page you are reading.',
    },
    {
      title: 'Spaces',
      text: 'Keep sets of tabs apart, for example work and home, and switch between them in the sidebar.',
    },
  ];
}

export interface WelcomeState {
  theme: string;
  palette: string;
  shields: string;
  dns: { mode: string; provider: string } | null;
  mac: boolean;
}

export function parseState(v: unknown): WelcomeState {
  const o = (typeof v === 'object' && v !== null ? v : {}) as Record<string, unknown>;
  const s = (x: unknown) => (typeof x === 'string' ? x : '');
  const dns = typeof o.dns === 'object' && o.dns !== null ? (o.dns as Record<string, unknown>) : null;
  return {
    theme: ['system', 'light', 'dark'].includes(s(o.theme)) ? s(o.theme) : 'system',
    palette: s(o.palette),
    shields: s(o.shields),
    dns: dns ? { mode: s(dns.mode), provider: s(dns.provider) } : null,
    mac: o.mac === true,
  };
}

/** One line about secure DNS, from privacy.getSettings' dns.mode. */
export function dnsText(dns: WelcomeState['dns']): string {
  if (!dns) return 'Secure DNS: see Settings → Privacy.';
  if (dns.mode === 'secure') return `Secure DNS is on${dns.provider ? ` (${dns.provider})` : ''}: the sites you visit are looked up privately.`;
  if (dns.mode === 'off') return 'Secure DNS is off: sites are looked up through your network’s DNS.';
  return 'Secure DNS is automatic: it is used whenever your network’s DNS supports it.';
}
