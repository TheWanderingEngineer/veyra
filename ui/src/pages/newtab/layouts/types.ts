// What NewTab.svelte hands every layout of the layouts/ chunk (NTP-008): the configuration, local data and the page's
// own pieces as snippets (the clock, the search box, the shortcut tiles and the widgets), so a layout only arranges.
import type { Snippet } from 'svelte';
import type { ClockSize, Config, ConfigPatch, Site, Style } from '../api';

export interface LayoutProps {
  style: Style;
  config: Config;
  /** Most visited sites (history.topSites), null when unavailable. */
  sites: Site[] | null;
  isPrivate: boolean;
  onChange: (patch: ConfigPatch) => void;
  onOpen: (url: string, background: boolean) => void;
  /** The clock in the chosen face (size, with the greeting); the date follows clockDate. */
  clock: Snippet<[ClockSize, boolean]>;
  search: Snippet;
  /** The shortcut tiles (nothing when the layout's shortcuts are off). */
  tiles: Snippet;
  /** Today's focus (always in the Focus layout, else when its widget is on). */
  focus: Snippet;
  closed: Snippet;
  quote: Snippet;
  /** The private window's explainer and the session restore offer. */
  intro: Snippet;
}
