// A clock for the layouts' own small time and date lines: the current time, renewed on the wall clock's minute (or
// |step|) while the page is visible, not at all while it is hidden. Call from a component's script (it registers an
// effect).
export function liveNow(step = 60_000): { readonly now: Date } {
  const state = $state({ now: new Date() });
  $effect(() => {
    let timer = 0;
    const tick = () => {
      state.now = new Date();
      clearTimeout(timer);
      if (document.visibilityState === 'visible') timer = window.setTimeout(tick, step - (Date.now() % step) + 20);
    };
    tick();
    document.addEventListener('visibilitychange', tick);
    return () => {
      clearTimeout(timer);
      document.removeEventListener('visibilitychange', tick);
    };
  });
  return state;
}
