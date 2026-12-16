// The welcome page's content as data (ONB-001): its steps, the themes it offers and the tips. The theme list comes
// from the color palettes (lib/palette.ts PRESETS); when a richer theme list exists, only THEMES changes here.

import { DEFAULT_ID, PRESETS, decodePalette, encodePalette, gradientCss, presetSource } from '../../lib/palette';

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

export const THEMES: readonly WelcomeTheme[] = PRESETS.map((p) => ({
  id: p.id,
  name: p.name,
  swatch: p.stops ? gradientCss(p.stops, p.angle ?? 135) : `linear-gradient(135deg, ${p.light} 50%, ${p.dark} 50%)`,
  palette: encodePalette(presetSource(p)),
}));

/** The id of the theme an appearance.palette value selects (a custom palette selects none). */
export function themeIdOf(palette: string): string {
  if (!palette) return DEFAULT_ID;
  return decodePalette(palette)?.id ?? '';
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
