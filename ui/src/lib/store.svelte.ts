// Single reactive store for the sidebar. The browser process is the source of truth: every `state`
// event replaces the whole snapshot; the UI never mutates tabs locally.
import { tick } from 'svelte';
import { connect, type Bridge } from './bridge';
import { enableMotion } from './motion';
import type { CommandArgs, CommandName, Extension, NavState, PanelLayout, ProfileInfo, Tab, TabGroup } from './types';

class UiState {
  /** True once the first snapshot has arrived. */
  connected = $state(false);
  mock = $state(false);
  /** Replaced wholesale by every snapshot, so no deep reactivity is needed ($state.raw). */
  tabs: Tab[] = $state.raw([]);
  /** Tab groups of this window, strip order (GRP-001). */
  groups: TabGroup[] = $state.raw([]);
  activeId: number | null = $state(null);
  nav: NavState = $state.raw({ canGoBack: false, canGoForward: false, loading: false, url: '', secure: false });
  /** Installed extensions from the latest `extensions` event (replaced wholesale). */
  extensions: Extension[] = $state.raw([]);
  /** Private window (INC-003). Mirrored to `<html data-private>` for styles/private.css. */
  private = $state(false);
  /** The window's profile (PRF-003); null until a snapshot carries it. */
  profile: ProfileInfo | null = $state.raw(null);
  profileCount = $state(1);
  /** Tab panel layout (VT-002) from the `layout` event. */
  layout: PanelLayout = $state.raw({ collapsed: false, peek: false, expandOnHover: false, width: 264, inset: 0 });
  /** Icon-only rail: collapsed and not peeking. Mirrored to `<html data-rail>` for styles/rail.css. */
  rail = $derived(this.layout.collapsed && !this.layout.peek && !this.layout.zen);
}

export const ui = new UiState();

let bridge: Bridge | null = null;
const focusAddressListeners = new Set<() => void>();

/** Sends a command. Never rejects: resolves false (and logs) on failure; the next snapshot shows the real state. */
export function send<K extends CommandName>(cmd: K, args: CommandArgs[K]): Promise<boolean> {
  if (!bridge) return Promise.resolve(false);
  return bridge.send(cmd, args).then(
    () => true,
    (err: unknown) => {
      console.warn('[veyra]', err);
      return false;
    },
  );
}

/**
 * Calls a feature command that returns data (see docs/bridge/*.md). Rejects on failure (unlike `send`), so the
 * caller can show an error or fall back. The reply is untrusted input: validate its shape.
 */
export function call(cmd: string, args: Record<string, unknown> = {}): Promise<unknown> {
  if (!bridge) return Promise.reject(new Error('bridge not connected'));
  return bridge.call(cmd, args);
}

const featureListeners = new Map<string, Set<(data: Record<string, unknown>) => void>>();

/** Listens for one feature event ("history.changed", ...). Returns the unsubscribe function. */
export function onFeatureEvent(name: string, listener: (data: Record<string, unknown>) => void): () => void {
  let set = featureListeners.get(name);
  if (!set) featureListeners.set(name, (set = new Set()));
  set.add(listener);
  return () => set.delete(listener);
}

export function onFocusAddress(listener: () => void): () => void {
  focusAddressListeners.add(listener);
  return () => focusAddressListeners.delete(listener);
}

export async function start(): Promise<void> {
  bridge = await connect();
  ui.mock = bridge.mock;
  bridge.subscribe((e) => {
    if (e.event === 'state') {
      ui.tabs = e.data.tabs;
      ui.groups = e.data.groups;
      ui.activeId = e.data.activeId;
      ui.nav = e.data.nav;
      if (ui.private !== e.data.private) {
        ui.private = e.data.private;
        document.documentElement.toggleAttribute('data-private', ui.private);
      }
      ui.profile = e.data.profile;
      ui.profileCount = e.data.profileCount;
      // Profile tint (styles/profiles.css) only while several profiles exist; private.css still wins over it.
      const tint = e.data.profileCount > 1 ? e.data.profile?.color : undefined;
      const root = document.documentElement;
      if (root.dataset.profileColor !== tint) {
        if (tint) root.dataset.profileColor = tint;
        else delete root.dataset.profileColor;
      }
      if (!ui.connected) {
        ui.connected = true;
        // Skip enter animations for the initial snapshot.
        void tick().then(enableMotion);
      }
    } else if (e.event === 'extensions') {
      ui.extensions = e.data.items;
    } else if (e.event === 'focusAddress') {
      for (const listener of focusAddressListeners) listener();
    } else if (e.event === 'layout') {
      ui.layout = e.data;
      document.documentElement.toggleAttribute('data-rail', ui.rail);
      // The rail styles are a lazy chunk: most people never collapse the panel.
      if (ui.rail) void import('../styles/rail.css');
      // macOS window chrome (the traffic lights' room): never needed on Windows.
      if (ui.layout.inset) void import('../styles/mac.css');
    }
  }, (name, data) => {
    for (const listener of featureListeners.get(name) ?? []) listener(data);
  });
  send('ui.ready', {});
  // The router handles one frame's queries in order, so this arrives after ui.ready.
  send('extensions.refresh', {});
}
