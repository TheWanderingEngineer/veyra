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

export interface StateSnapshot {
  tabs: Tab[];
  activeId: number | null;
  nav: NavState;
}

export type BridgeEvent =
  | { event: 'state'; data: StateSnapshot }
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
}

export type CommandName = keyof CommandArgs;

/** Shape of a request envelope: `{"v":1,"cmd":"...","args":{...}}`. */
export interface Envelope {
  v: 1;
  cmd: CommandName | 'events.subscribe';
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
