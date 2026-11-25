// Toasts (UI-031): the one queue for non-blocking notices ("Link copied", "Deleted 3 items" with Undo, "Could not
// save the setting"), shown by components/feedback/Toaster.svelte at the bottom right of a page or the sidebar.
// A toast never takes focus, disappears by itself, and its timer stops while the pointer or keyboard focus is on
// a toast or the document is hidden. The queue is plain TypeScript without Svelte, so tests/toast.test.mjs can drive
// createToasts() with a fake clock; toast() also loads and mounts the Toaster on first use.

export type ToastKind = 'info' | 'error';

export interface ToastAction {
  label: string;
  run: () => unknown;
}

export interface ToastOptions {
  kind?: ToastKind;
  /** One button, e.g. Undo. Pressing it runs `run` and dismisses the toast. */
  action?: ToastAction;
  /** A shown toast with the same key is replaced instead of stacked. Default: the text. */
  key?: string;
  /** Milliseconds before it goes away. Default: durationFor(). */
  duration?: number;
}

export interface Toast {
  readonly id: number;
  readonly key: string;
  readonly text: string;
  readonly kind: ToastKind;
  readonly action?: ToastAction;
  readonly duration: number;
}

/** At most this many toasts are shown; a new one pushes out the oldest. */
export const MAX_TOASTS = 3;

/** 4 s for a plain notice, 8 s for errors and toasts with a button (Undo), plus reading time for long texts. */
export function durationFor(text: string, kind: ToastKind = 'info', hasAction = false): number {
  const base = kind === 'error' || hasAction ? 8000 : 4000;
  return Math.min(base + Math.max(0, text.length - 60) * 50, 15000);
}

export interface Clock {
  set(fn: () => void, ms: number): unknown;
  clear(handle: unknown): void;
  now(): number;
}

const realClock: Clock = {
  set: (fn, ms) => setTimeout(fn, ms),
  clear: (handle) => clearTimeout(handle as ReturnType<typeof setTimeout>),
  now: () => Date.now(),
};

type Listener = (list: readonly Toast[]) => void;

export function createToasts(clock: Clock = realClock) {
  let list: readonly Toast[] = [];
  let nextId = 1;
  const listeners = new Set<Listener>();
  /** Time left per toast; `handle` is set while its timer runs. */
  const timers = new Map<number, { left: number; since: number; handle?: unknown }>();
  /** Why the timers are stopped: 'hover', 'focus', 'hidden'. They run while this is empty. */
  const holds = new Set<string>();

  const emit = () => listeners.forEach((fn) => fn(list));

  function start(id: number): void {
    const t = timers.get(id);
    if (!t || t.handle !== undefined || holds.size) return;
    t.since = clock.now();
    t.handle = clock.set(() => dismiss(id), t.left);
  }

  function stop(id: number): void {
    const t = timers.get(id);
    if (!t || t.handle === undefined) return;
    clock.clear(t.handle);
    t.handle = undefined;
    t.left = Math.max(0, t.left - (clock.now() - t.since));
  }

  function forget(id: number): void {
    stop(id);
    timers.delete(id);
  }

  /** Shows a toast and returns its id. */
  function show(text: string, options: ToastOptions = {}): number {
    const kind = options.kind ?? 'info';
    const key = options.key ?? text;
    const toast: Toast = {
      id: nextId++,
      key,
      text,
      kind,
      action: options.action,
      duration: options.duration ?? durationFor(text, kind, !!options.action),
    };
    let next = list.filter((t) => {
      if (t.key !== key) return true;
      forget(t.id);
      return false;
    });
    next = [...next, toast];
    while (next.length > MAX_TOASTS) {
      forget(next[0]!.id);
      next = next.slice(1);
    }
    list = next;
    timers.set(toast.id, { left: toast.duration, since: 0 });
    start(toast.id);
    emit();
    return toast.id;
  }

  function dismiss(id: number): void {
    if (!list.some((t) => t.id === id)) return;
    forget(id);
    list = list.filter((t) => t.id !== id);
    emit();
  }

  /** Runs the toast's button action (once) and dismisses it. False if the toast is gone. */
  function act(id: number): boolean {
    const action = list.find((t) => t.id === id)?.action;
    dismiss(id);
    if (!action) return false;
    void action.run();
    return true;
  }

  function hold(reason: string): void {
    if (holds.has(reason)) return;
    holds.add(reason);
    for (const t of list) stop(t.id);
  }

  function release(reason: string): void {
    if (!holds.delete(reason)) return;
    for (const t of list) start(t.id);
  }

  function subscribe(fn: Listener): () => void {
    listeners.add(fn);
    fn(list);
    return () => listeners.delete(fn);
  }

  return {
    show,
    dismiss,
    act,
    hold,
    release,
    subscribe,
    has: (id: number) => list.some((t) => t.id === id),
    get list() {
      return list;
    },
  };
}

export type Toasts = ReturnType<typeof createToasts>;

/** The page's (or the sidebar's) queue. */
export const toasts = createToasts();

let mounted: Promise<unknown> | null = null;
let raised = false;

/** The new tab page: toasts sit above its Customize button (bottom right). Call before the first toast. */
export function raiseToasts(): void {
  raised = true;
}

/**
 * Shows a toast; returns its id (for toasts.dismiss / toasts.act). The Toaster is a lazy chunk on every page and in
 * the sidebar (page budgets, PERF-013): the first toast mounts it into <body>; the queue already holds the toast.
 */
export function toast(text: string, options?: ToastOptions): number {
  mounted ??= import('../components/feedback/mountToaster').then((m) => m.default(raised));
  // The sidebar's UI sounds (lib/sounds.ts) mark error notices; nobody listens on other pages.
  if (options?.kind === 'error') globalThis.document?.dispatchEvent(new Event('veyra:error-toast'));
  return toasts.show(text, options);
}
