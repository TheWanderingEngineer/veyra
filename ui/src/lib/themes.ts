// Built-in themes (THM-007): curated looks for the sidebar, the window frame, menus and every Veyra page, each with
// a light and a dark face. Pure data, no imports: the settings page's theme picker, the welcome screen's theme step
// and the tests read it; lib/palette.ts turns a theme (plus the accent the user chose) into the attributes the browser
// serves every page with (public/palette.css maps them to the tokens of styles/tokens.css). docs/bridge/themes.md.
//
// A theme owns the neutrals and the ink: the window (bg), sheets (surface), raised sheets (menus, dialogs), the active
// tab's sheet, three text strengths, its own accent with the text on it, and how strong hairlines are. Hover and press
// washes, hairlines, disabled text and skeletons are the theme's own ink at low strength (palette.css). Danger,
// success and warning are Veyra's, moved in lightness until they read on the theme (palette.ts).
//
// Every pair is WCAG AA (ui/tests/themes.test.mjs checks them all): primary, secondary AND tertiary text at least
// 4.5:1 on the window, sheets, raised sheets and the active tab; the accent 4.5:1 with its text and as text; the
// focus ring 3:1 on the window. The values were designed in OKLCH (the comments) and stored as sRGB.

export interface ThemeFace {
  /** The window: sidebar, page canvas (--bg). */
  bg: string;
  /** Sheets on the window: cards, fields (--surface). */
  surface: string;
  /** Menus, popovers, dialogs (--surface-raised). */
  raised: string;
  /** The active tab's sheet (--tab-active). */
  tab: string;
  /** Text: primary, secondary, tertiary. The primary also inks hover washes and hairlines. */
  text: string;
  text2: string;
  text3: string;
  /** The theme's own accent (when the user keeps "Theme accent") and the text on accent fills. */
  accent: string;
  on: string;
}

export interface Theme {
  id: string;
  name: string;
  /** One line for the picker. */
  blurb: string;
  light: ThemeFace;
  dark: ThemeFace;
  /** Hairline strength, 50 = Veyra's (border 9 % / strong 15 % of the ink); up to 300. */
  borders: number;
}

/** Veyra's own look (tokens.css as it is): the default, stored as no attributes at all. */
export const DEFAULT_THEME = 'veyra';

export const THEMES: readonly Theme[] = [
  {
    id: 'veyra',
    name: 'Veyra',
    blurb: 'Ink and paper with a breath of indigo.',
    light: { bg: '#f4f4f8', surface: '#ffffff', raised: '#ffffff', tab: '#ffffff', text: '#14131b', text2: '#5d5c6c', text3: '#6f6e7e', accent: '#4b3fd1', on: '#ffffff' },
    dark: { bg: '#111016', surface: '#1b1a24', raised: '#24232f', tab: '#2a2936', text: '#f1f1f6', text2: '#a3a2b3', text3: '#908fa0', accent: '#a49bff', on: '#13121a' },
    borders: 50,
  },
  {
    // Gallery white and graphite, a cobalt accent. Light oklch(0.972 0.004 250) window, white sheets; dark a cool
    // charcoal oklch(0.178 0.005 258) with lifted sheets.
    id: 'porcelain',
    name: 'Porcelain',
    blurb: 'Gallery white, graphite ink, a cobalt accent.',
    light: { bg: '#f4f6f8', surface: '#ffffff', raised: '#ffffff', tab: '#ffffff', text: '#14171d', text2: '#535860', text3: '#6c7178', accent: '#2055ca', on: '#ffffff' },
    dark: { bg: '#101113', surface: '#181a1c', raised: '#202226', tab: '#24272b', text: '#eef0f3', text2: '#afb3b9', text3: '#898e94', accent: '#84b2fd', on: '#0f1217' },
    borders: 50,
  },
  {
    // Northern cool: blue-grey snow light oklch(0.952 0.011 245), a slate night oklch(0.245 0.022 262) that stays
    // soft, a glacier accent (hue 220-232).
    id: 'fjord',
    name: 'Fjord',
    blurb: 'Cool blue-grey, slate nights, a glacier accent.',
    light: { bg: '#e9f0f6', surface: '#f8fbfe', raised: '#fbfdff', tab: '#fbfdff', text: '#222c3a', text2: '#505c6c', text3: '#626d7a', accent: '#076c92', on: '#ffffff' },
    dark: { bg: '#1b212b', surface: '#222935', raised: '#2a323f', tab: '#2f3745', text: '#e3ebf1', text2: '#b0bcc7', text3: '#96a2ae', accent: '#7ccbe4', on: '#1d2330' },
    borders: 50,
  },
  {
    // Warm linen oklch(0.952 0.013 78) and espresso ink; at night a warm umber oklch(0.198 0.011 62) with cream text.
    // A terracotta accent (hue 42-52).
    id: 'sandstone',
    name: 'Sandstone',
    blurb: 'Warm linen, espresso ink, terracotta.',
    light: { bg: '#f4eee6', surface: '#fdfbf6', raised: '#fffdf8', tab: '#fffdf8', text: '#291e16', text2: '#67574c', text3: '#796a5e', accent: '#a7491f', on: '#ffffff' },
    dark: { bg: '#191511', surface: '#231e19', raised: '#2c2520', tab: '#332c25', text: '#f2ece3', text2: '#c3b9ab', text3: '#9d9286', accent: '#eca071', on: '#1f1913' },
    borders: 50,
  },
  {
    // A muted green-grey oklch(0.956 0.011 150), deep forest ink, a eucalyptus accent (hue 162-166).
    id: 'sage',
    name: 'Sage',
    blurb: 'Soft green-grey, forest ink, eucalyptus.',
    light: { bg: '#ecf3ed', surface: '#f9fcf9', raised: '#fbfefb', tab: '#fbfefb', text: '#19251f', text2: '#4f5f57', text3: '#627168', accent: '#1a7457', on: '#ffffff' },
    dark: { bg: '#111714', surface: '#19211d', raised: '#212925', tab: '#27302b', text: '#e6eee7', text2: '#afbdb3', text3: '#8b9890', accent: '#80cea8', on: '#121a16' },
    borders: 50,
  },
  {
    // Ink-blue night oklch(0.168 0.03 268) with a starlight gold accent oklch(0.84 0.115 84); by day a pale blue-grey
    // with navy ink and brass.
    id: 'nightfall',
    name: 'Nightfall',
    blurb: 'Ink-blue night with a touch of starlight gold.',
    light: { bg: '#eceff6', surface: '#fafbff', raised: '#fcfdff', tab: '#fcfdff', text: '#141d36', text2: '#4c5670', text3: '#646d82', accent: '#8b5500', on: '#ffffff' },
    dark: { bg: '#090e1c', surface: '#111727', raised: '#1a2033', tab: '#1f2639', text: '#e7ebf3', text2: '#aab5c8', text3: '#8691a7', accent: '#eec46e', on: '#141a2b' },
    borders: 50,
  },
  {
    // Pure neutrals (no tint at all) and an ink accent: black on white by day, white on black at night.
    id: 'onyx',
    name: 'Onyx',
    blurb: 'Monochrome: true greys and an ink accent.',
    light: { bg: '#f4f4f4', surface: '#ffffff', raised: '#ffffff', tab: '#ffffff', text: '#141414', text2: '#555555', text3: '#707070', accent: '#1e1e1e', on: '#ffffff' },
    dark: { bg: '#0d0d0d', surface: '#161616', raised: '#1f1f1f', tab: '#242424', text: '#f0f0f0', text2: '#b4b4b4', text3: '#8c8c8c', accent: '#ebebeb', on: '#141414' },
    borders: 60,
  },
  {
    // High contrast: black on white (and white on black), every text step 7:1 or more, firm hairlines, a deep blue
    // (dark: a bright azure) accent.
    id: 'contrast',
    name: 'Contrast',
    blurb: 'Maximum legibility: firm lines, 7:1 text.',
    light: { bg: '#ffffff', surface: '#ffffff', raised: '#ffffff', tab: '#eeeeee', text: '#000000', text2: '#353535', text3: '#484848', accent: '#003eb4', on: '#ffffff' },
    dark: { bg: '#000000', surface: '#0b0b0b', raised: '#141414', tab: '#222222', text: '#ffffff', text2: '#dedede', text3: '#c4c4c4', accent: '#94dcff', on: '#000000' },
    borders: 220,
  },
];

export function themeById(id: unknown): Theme | undefined {
  return THEMES.find((t) => t.id === id);
}
