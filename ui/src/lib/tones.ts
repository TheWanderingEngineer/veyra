// Color tones of the workspace pages (Kanban cards and columns, mind map branches): '' follows the theme, a preset
// name uses styles/tones.css (a sticky-note fill and a stroke color per theme), or a custom '#rrggbb'.

export const TONES = ['yellow', 'orange', 'pink', 'purple', 'blue', 'teal', 'green', 'grey'] as const;
export type ToneName = (typeof TONES)[number];

const HEX = /^#[0-9a-f]{6}$/;

/** A stored tone value: '' | preset | '#rrggbb' (anything else becomes ''). */
export function parseTone(v: unknown): string {
  if (typeof v !== 'string') return '';
  const s = v.toLowerCase();
  return (TONES as readonly string[]).includes(s) || HEX.test(s) ? s : '';
}

export const isCustomTone = (t: string) => HEX.test(t);

/** Relative luminance (WCAG) of '#rrggbb'. */
export function luminance(hex: string): number {
  const c = [1, 3, 5].map((i) => {
    const v = parseInt(hex.slice(i, i + 2), 16) / 255;
    return v <= 0.04045 ? v / 12.92 : ((v + 0.055) / 1.055) ** 2.4;
  });
  return 0.2126 * c[0]! + 0.7152 * c[1]! + 0.0722 * c[2]!;
}

/** Text color on a custom fill: the dark or light ink, whichever contrasts more. */
export const inkFor = (hex: string) => (luminance(hex) > 0.22 ? '#1b1a24' : '#f7f7fa');

/** Class and inline variables for an element painted in tone `t` (styles/tones.css). */
export function toneStyle(t: string): { cls: string; fill: string | null; ink: string | null } {
  if (isCustomTone(t)) return { cls: 'tone tone-custom', fill: t, ink: inkFor(t) };
  if (t) return { cls: `tone tone-${t}`, fill: null, ink: null };
  return { cls: '', fill: null, ink: null };
}
