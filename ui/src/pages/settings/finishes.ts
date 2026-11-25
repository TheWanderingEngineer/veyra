// What the settings page says about each finish (THM-013) and its adjustments. The parameters themselves (names,
// ranges, defaults) come from the browser (settings.getAll: the prefs appearance.<finish>.<param>, 0..100,
// app/features/settings/core/settings_schema.h); this only labels them. A parameter without an entry here is shown
// with its name.
import type { FinishName, FinishParams } from '../../lib/theme';
import type { Pref } from './api';

export interface ParamInfo {
  label: string;
  /** Words at the two ends of the slider. */
  low: string;
  high: string;
}

export interface FinishInfo {
  label: string;
  desc: string;
  params: Record<string, ParamInfo>;
}

const corners: ParamInfo = { label: 'Corners', low: 'Square', high: 'Round' };
const grain: ParamInfo = { label: 'Grain', low: 'Smooth', high: 'Textured' };
const depth: ParamInfo = { label: 'Depth', low: 'Flat', high: 'Deep' };
const glass: ParamInfo = { label: 'Glass', low: 'Solid', high: 'Clear' };

export const FINISH_INFO: Record<FinishName, FinishInfo> = {
  matte: {
    label: 'Matte',
    desc: 'Flat, calm, a fine grain',
    params: {
      grain,
      tint: { label: 'Tint', low: 'Neutral', high: 'Accent' },
      edges: { label: 'Edges', low: 'Soft', high: 'Crisp' },
      corners,
    },
  },
  glossy: {
    label: 'Glossy',
    desc: 'Glass, depth and sheen',
    params: {
      sheen: { label: 'Sheen', low: 'Subtle', high: 'Brilliant' },
      depth,
      glass,
      blur: { label: 'Blur', low: 'Sharp', high: 'Soft' },
      corners,
    },
  },
  frosted: {
    label: 'Frosted',
    desc: 'Milky acrylic over soft color',
    params: {
      frost: { label: 'Frost', low: 'Light', high: 'Heavy' },
      clarity: { label: 'Clarity', low: 'Milky', high: 'Clear' },
      tint: { label: 'Color', low: 'Neutral', high: 'Vivid' },
      grain,
      corners,
    },
  },
  satin: {
    label: 'Satin',
    desc: 'Soft luster, pearl undertone',
    params: {
      luster: { label: 'Luster', low: 'Soft', high: 'Bright' },
      depth,
      pearl: { label: 'Pearl', low: 'None', high: 'Iridescent' },
      corners,
    },
  },
  paper: {
    label: 'Paper',
    desc: 'Warm stock, lifted sheets',
    params: {
      grain: { label: 'Grain', low: 'Smooth', high: 'Rough' },
      warmth: { label: 'Warmth', low: 'Cool', high: 'Warm' },
      lift: { label: 'Lift', low: 'Flat', high: 'Raised' },
      corners,
    },
  },
  aurora: {
    label: 'Aurora',
    desc: 'Luminous color under glass',
    params: {
      glow: { label: 'Glow', low: 'Faint', high: 'Vivid' },
      hue: { label: 'Hue', low: 'Shift left', high: 'Shift right' },
      glass,
      corners,
    },
  },
};

import { paramPrefix } from './finishValues';

export { paramPrefix };

/** The adjustable parameters of |finish| among |prefs| (integer prefs appearance.<finish>.<param>), in order. */
export function paramPrefs(prefs: Map<string, Pref>, finish: FinishName): Pref[] {
  const prefix = paramPrefix(finish);
  const known = Object.keys(FINISH_INFO[finish].params);
  const order = (key: string) => {
    const i = known.indexOf(key.slice(prefix.length));
    return i < 0 ? known.length : i;
  };
  return [...prefs.values()]
    .filter((p) => p.key.startsWith(prefix) && p.type === 'int' && /^[a-z]{1,16}$/.test(p.key.slice(prefix.length)))
    .sort((a, b) => order(a.key) - order(b.key) || a.key.localeCompare(b.key));
}


/** data-fx-* attributes for a preview of |params|. */
export const previewAttrs = (params: FinishParams): Record<string, string> =>
  Object.fromEntries(Object.entries(params).map(([k, v]) => [`data-fx-${k}`, String(v)]));
