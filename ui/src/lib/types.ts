// Types for the veyra://ui sidebar <-> browser-process bridge. See ui/BRIDGE.md.

export interface Tab {
  id: number;
  title: string;
  url: string;
  loading: boolean;
  /** A `data:image/...` URL, or null. Anything else is ignored and the letter placeholder is shown. */
  favicon: string | null;
}

export interface NavState {
  canGoBack: boolean;
  canGoForward: boolean;
  loading: boolean;
  /** Text for the address field. Empty string for the new tab page (the placeholder shows). */
  url: string;
  secure: boolean;
}

/** The window's profile (PRF-003, docs/bridge/profiles.md). */
export interface ProfileInfo {
  id: number;
  name: string;
  /** A palette id (ColorId in lib/profiles.ts). Unknown ids (a newer palette) show as indigo. */
  color: string;
  /** "" (initials of the name) or one emoji. */
  avatar: string;
}

export interface StateSnapshot {
  tabs: Tab[];
  activeId: number | null;
  nav: NavState;
  /** This window is a private window (INC-003): show the private tint and label. Absent means false. */
  private: boolean;
  /** The window's profile. Absent in snapshots from older builds (null): no profile button. */
  profile: ProfileInfo | null;
  /** Number of profiles. Absent means 1. More than one: the sidebar gets the profile tint. */
  profileCount: number;
}

/** An installed extension as listed by the `extensions` event (EXT-003). */
export interface Extension {
  /** Chromium extension id: 32 characters a-p. */
  id: string;
  name: string;
  /** A `data:image/png;base64,...` URL, or null (letter placeholder). */
  icon: string | null;
  /** false: the button is shown de-emphasized and does not send `extensions.open`. */
  hasPopup: boolean;
  enabled: boolean;
}

export type BridgeEvent =
  | { event: 'state'; data: StateSnapshot }
  | { event: 'extensions'; data: { items: Extension[] } }
  | { event: 'focusAddress'; data: Record<string, never> };

type NoArgs = Record<string, never>;

/** Every command the sidebar may send, with its argument shape. */
export interface CommandArgs {
  'ui.ready': NoArgs;
  'nav.go': { text: string };
  'nav.back': NoArgs;
  'nav.forward': NoArgs;
  'nav.reload': NoArgs;
  'nav.stop': NoArgs;
  'tabs.new': { url?: string };
  'tabs.activate': { id: number };
  'tabs.close': { id: number };
  /** Active tab: one Chrome zoom step in (1) or out (-1), or back to 100 %. */
  'tabs.zoom': { delta: 1 | -1 } | { reset: true };
  'tabs.print': NoArgs;
  /** Opens the active tab's find bar. Fails (409) where there is none. */
  'tabs.find': NoArgs;
  'window.new': NoArgs;
  'window.newPrivate': NoArgs;
  /** Closes every window (unload handlers run, the session is saved), then the app exits. */
  'app.quit': NoArgs;
  'extensions.open': { id: string };
  'extensions.manage': NoArgs;
  'extensions.refresh': NoArgs;
  /** Opens the command palette over this window (KEY-003): "tabs" = tab search (TAB-009), "keys" = shortcut list. */
  'palette.open': { mode?: 'all' | 'tabs' | 'keys' };
  /** Runs a registered command by id (ARC-006, docs/bridge/palette.md). */
  'commands.run': { id: string };
}

export type CommandName = keyof CommandArgs;

/** Shape of a request envelope: `{"v":1,"cmd":"...","args":{...}}`. */
export interface Envelope {
  v: 1;
  /** Core commands (typed above) or a feature command "<feature>.<command>" (docs/bridge/*.md). */
  cmd: CommandName | 'events.subscribe' | (string & {});
  args: object;
}

/** CEF message router (CefMessageRouterRendererSide) JS binding. */
export interface CefQueryRequest {
  request: string;
  persistent?: boolean;
  onSuccess: (response: string) => void;
  onFailure: (errorCode: number, errorMessage: string) => void;
}

export type CefQueryFn = (request: CefQueryRequest) => number;

declare global {
  interface Window {
    cefQuery?: CefQueryFn;
    cefQueryCancel?: (id: number) => void;
  }
}
