// A pointer drag from a pointerdown (workspace pages: Kanban cards and columns, mind map nodes and panning): start()
// once the pointer moved `threshold` px, move() on every pointer move and every animation frame (also while it
// rests, for edge scrolling; frames do not run in a hidden tab),
// end() on release, Escape (cancelled) or pointercancel. The click that ends a drag is swallowed.

export interface Handlers {
  start(): void;
  move(x: number, y: number): void;
  end(cancelled: boolean): void;
}

export function gesture(e: PointerEvent, h: Handlers, threshold = 5): void {
  let x = e.clientX;
  let y = e.clientY;
  let on = false;
  let raf = 0;
  const frame = () => {
    h.move(x, y);
    raf = requestAnimationFrame(frame);
  };
  const onMove = (ev: PointerEvent) => {
    if (ev.pointerId !== e.pointerId) return;
    // Released already (the handler loaded late): no drag.
    if (!ev.buttons) return stop(true);
    x = ev.clientX;
    y = ev.clientY;
    if (on) h.move(x, y);
    else if (Math.hypot(x - e.clientX, y - e.clientY) >= threshold) {
      on = true;
      h.start();
      frame();
    }
  };
  const stop = (cancelled: boolean) => {
    removeEventListener('pointermove', onMove);
    removeEventListener('pointerup', onUp);
    removeEventListener('pointercancel', onCancel);
    removeEventListener('keydown', onKey, true);
    cancelAnimationFrame(raf);
    if (!on) return;
    const eat = (ev: Event) => ev.stopPropagation();
    addEventListener('click', eat, { capture: true, once: true });
    setTimeout(() => removeEventListener('click', eat, { capture: true }), 0);
    h.end(cancelled);
  };
  const onUp = (ev: PointerEvent) => ev.pointerId === e.pointerId && stop(false);
  const onCancel = (ev: PointerEvent) => ev.pointerId === e.pointerId && stop(true);
  const onKey = (ev: KeyboardEvent) => {
    if (ev.key !== 'Escape' || !on) return;
    ev.preventDefault();
    ev.stopPropagation();
    stop(true);
  };
  addEventListener('pointermove', onMove);
  addEventListener('pointerup', onUp);
  addEventListener('pointercancel', onCancel);
  addEventListener('keydown', onKey, true);
}
