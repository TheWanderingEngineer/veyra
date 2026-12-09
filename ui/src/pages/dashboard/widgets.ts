// The widget components of the Dashboard (WRK-005), each a lazy chunk: the page loads only the kinds it shows. The
// table of chunks is itself a small lazy chunk (registry.ts), so the page's first script stays small.
import type { Component } from 'svelte';
import type { Cfg, Widget, WidgetType } from './model';

export interface WidgetProps {
  widget: Widget;
  /** Edit mode: the content is not interactive (the card is dragged). */
  editing: boolean;
  /** Changes settings / content (merged into cfg). |undo| false for typing (the field has its own undo). */
  update: (patch: Cfg, undo?: boolean) => void;
  /** Stores what a live widget shows now (merged into cache; never undone). */
  setCache: (patch: Cfg) => void;
  /** Opens this widget's settings. */
  openSettings: () => void;
}

const loaded = new Map<string, Promise<Component<WidgetProps>>>();
/** The component of |type| (loaded once). */
export function loadWidget(type: WidgetType): Promise<Component<WidgetProps>> {
  let p = loaded.get(type);
  if (!p) {
    p = import('./registry').then((r) => r.LOADERS[type]()).then((m) => m.default);
    p.catch(() => loaded.delete(type));
    loaded.set(type, p);
  }
  return p;
}
