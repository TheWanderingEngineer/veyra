// Types for the veyra://ui sidebar <-> browser-process bridge. See ui/BRIDGE.md.

export interface Tab {
  id: number;
  /** What to show: the tab's custom name (TAB-014) if it was renamed, else the page title. */
  title: string;
  /** TAB-014: the user named the tab; `title` is that name and `pageTitle` the page's own title. */
  renamed?: boolean;
  /** The page's own title (equals `title` unless renamed). */
  pageTitle?: string;
  url: string;
  loading: boolean;
  /** A `data:image/...` URL, or null. Anything else is ignored and the letter placeholder is shown. */
  favicon: string | null;
  /** PIN-001: shown as an icon tile at the top (pinned tabs come first in `tabs`). */
  pinned: boolean;
  /** Its group's id (TabGroup.id), or null. */
  group: number | null;
  /** Playing sound (TAB-004). Always false until CEF reports it. */
  audible: boolean;
  /** Muted (TAB-005). */
  muted: boolean;
  /** Restored placeholder that loads on activation (MEM-006); shown dimmed. */
  sleeping: boolean;
  /** TAB-008: the number of the tab's hover card picture (0 or absent: none yet; tabs.preview fetches it). */
  thumb?: number;
  /** TAB-017 ghost tab: when it closes if it stays unused (wall ms); 0 or absent: not a ghost. */
  ghost?: number;
  /** MEM-009: "Never sleep this tab" (tabs.keepAwake); absent: may sleep. */
  keepAwake?: boolean;
}

/** Group colors (GRP-001): --group-<id> tokens in styles/tokens.css. A group may also have a custom color, "#rrggbb"
 *  (lib/groupColor.ts adapts it to the theme). */
export const GROUP_COLORS = ['grey', 'blue', 'red', 'yellow', 'green', 'pink', 'purple', 'cyan', 'orange'] as const;
export type GroupColor = (typeof GROUP_COLORS)[number] | `#${string}`;

/** A tab group of this window (GRP-001). */
export interface TabGroup {
  id: number;
  /** May be empty (the group shows its color only). */
  title: string;
  /** A GroupColor (palette id or "#rrggbb"); unknown ids show as grey. */
  color: string;
  collapsed: boolean;
  /** Mirrored on all devices of the sync account (docs/bridge/sharedgroups.md). Absent means false. */
  mirrored?: boolean;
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
  /** "" or the profile picture as a data URL (shown instead of the avatar, except in private windows). */
  picture?: string;
}

export interface StateSnapshot {
  tabs: Tab[];
  /** Groups of this window in strip order. Absent means none. */
  groups: TabGroup[];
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
  /** It has an options page (EXT-011: "Options" in its menu). */
  hasOptions?: boolean;
  enabled: boolean;
}

/** The tab panel's layout (VT-002, ui/BRIDGE.md 4.4). */
export interface PanelLayout {
  /** Collapsed to the icon rail. */
  collapsed: boolean;
  /** Collapsed but shown at full width over the page (hover, address field focused). */
  peek: boolean;
  /** Hovering the rail opens it (peek). */
  expandOnHover: boolean;
  /** Width when expanded, DIP (200..480). */
  width: number;
  /** Space the OS window buttons need at the top-left (macOS traffic lights), DIP. */
  inset: number;
  /** WIN-007 focus mode: the panel is a thin edge (peek opens it over the page). Absent means false. */
  zen?: boolean;
  /** VT-006 auto-hiding panel: it slides in at the window's edge (natively); absent means off. */
  autoHide?: boolean;
  /** VT-006: the auto-hiding panel is in (or sliding in). */
  autoHideShown?: boolean;
}

export type BridgeEvent =
  | { event: 'state'; data: StateSnapshot }
  | { event: 'extensions'; data: { items: Extension[] } }
  | { event: 'focusAddress'; data: Record<string, never> }
  | { event: 'layout'; data: PanelLayout };

type NoArgs = Record<string, never>;

/** Every command the sidebar may send, with its argument shape. */
export interface CommandArgs {
  'ui.ready': NoArgs;
  'nav.go': { text: string; search?: boolean };
  'nav.back': NoArgs;
  'nav.forward': NoArgs;
  'nav.reload': NoArgs;
  'nav.stop': NoArgs;
  'tabs.new': { url?: string; search?: boolean };
  'tabs.activate': { id: number };
  'tabs.close': { id: number };
  /** Active tab: one Chrome zoom step in (1) or out (-1), or back to 100 %. */
  'tabs.zoom': { delta: 1 | -1 } | { reset: true };
  'tabs.print': NoArgs;
  /** Opens the active tab's find bar. Fails (409) where there is none. */
  'tabs.find': NoArgs;
  // Tab strip (ui/BRIDGE.md 3.1). Indices count every tab of the window, pinned ones included.
  'tabs.pin': { id: number; pinned: boolean };
  'tabs.mute': { id: number; muted: boolean };
  'tabs.reload': { id: number };
  'tabs.duplicate': { id: number };
  'tabs.newBelow': { id: number };
  'tabs.move': { id: number; index: number; group?: number | null; pinned?: boolean };
  'tabs.closeOthers': { id: number };
  'tabs.closeBelow': { id: number };
  'tabs.closeDuplicates': { id: number };
  /** TAB-014: names the tab (trimmed, at most 100 characters); "" goes back to the page title. */
  'tabs.rename': { id: number; name: string };
  'tabs.moveToNewWindow': { ids: number[] };
  /** MEM-004: puts the tab to sleep (an active tab hands over to its neighbour first). 409 if it cannot sleep. */
  'tabs.sleep': { id: number };
  /** MEM-004: every other tab of the window except pinned tabs and never-sleep sites. */
  'tabs.sleepOthers': { id: number };
  'tabs.keepAwake': { id: number; on: boolean };
  // Tabs pack (ui/BRIDGE.md 3.1): several selected tabs (TAB-011), "Close tabs above", hover card pictures
  // (TAB-008; tabs.preview is a call()), the duplicate notice's Switch (TAB-012), focus mode (WIN-007).
  'tabs.closeMany': { ids: number[] };
  'tabs.pinMany': { ids: number[]; pinned: boolean };
  'tabs.muteMany': { ids: number[]; muted: boolean };
  'tabs.sleepMany': { ids: number[] };
  /** Like tabs.move for several tabs: they end up together, the first at |index| of the list without them. */
  'tabs.moveMany': { ids: number[]; index: number; group?: number | null; pinned?: boolean };
  'tabs.closeAbove': { id: number };
  /** The pointer entered the tab list: the tab on screen gets a fresh picture unless it has a recent one. */
  'tabs.thumbHint': NoArgs;
  'tabs.switchToDuplicate': { id: number; other: number };
  'tabs.focusMode': { on?: boolean };
  // Tabs pack 2 (ui/BRIDGE.md 3.1): undo the last tab change (TAB-016; tabs.undoState is a call()), ghost tabs (TAB-017).
  'tabs.undo': NoArgs;
  'tabs.newGhost': NoArgs;
  /** minutes: one of the ghost durations, or 0 / absent for the profile's setting. */
  'tabs.setGhost': { id: number; ghost: boolean; minutes?: number };
  // WS-001 split view (docs/bridge/splitview.md; split.dragOver is a call()). Link preview: closes it.
  'split.open': { id: number; with?: number };
  'split.separate': { id: number };
  'split.swap': { id: number };
  'split.orientation': { id: number; vertical: boolean };
  'split.dragEnd': { id: number; drop: boolean };
  'split.colors': { accent: string };
  'linkPreview.close': NoArgs;
  'groups.create': { ids: number[]; title?: string; color?: GroupColor };
  'groups.update': { id: number; title?: string; color?: GroupColor; collapsed?: boolean };
  'groups.addTabs': { id: number; ids: number[] };
  'groups.removeTabs': { ids: number[] };
  'groups.move': { id: number; index: number };
  'groups.ungroup': { id: number };
  'groups.close': { id: number };
  'groups.newTab': { id: number };
  'groups.moveToNewWindow': { id: number };
  'window.new': NoArgs;
  'window.newPrivate': NoArgs;
  /** Closes every window (unload handlers run, the session is saved), then the app exits. */
  'app.quit': NoArgs;
  /** anchor: the button's rect (CSS px in the sidebar); the popup floats next to it (EXT-009). */
  'extensions.open': { id: string; anchor?: { x: number; y: number; width: number; height: number } };
  /** chrome://extensions, or with |id| that extension's details page (EXT-011). */
  'extensions.manage': { id?: string };
  'extensions.refresh': NoArgs;
  /** Opens the command palette over this window (KEY-003): "tabs" = tab search (TAB-009), "keys" = shortcut list. */
  'palette.open': { mode?: 'all' | 'tabs' | 'keys' };
  /** Runs a registered command by id (ARC-006, docs/bridge/palette.md). */
  'commands.run': { id: string };
  // Tab panel and title area (VT-002, OSW-001; ui/BRIDGE.md 3.2).
  /** Expanded width while dragging the edge (200..480); `commit` on release stores it for the profile. */
  'sidebar.setWidth': { width: number; commit?: boolean };
  'sidebar.setCollapsed': { collapsed: boolean };
  /** Collapsed panel only: show it over the page (or back to the rail); `focus` also focuses the address field. */
  'sidebar.peek': { open: boolean; focus?: boolean };
  /** A sidebar menu or popover is open (lib/dismiss.ts): presses outside the sidebar then send `sidebar.dismiss`. */
  'sidebar.popup': { open: boolean };
  'sidebar.autoHideHold': { on: boolean };
  /** The sidebar's computed background and text colors, for the native title strip. */
  'frame.colors': { background: string; text: string };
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
