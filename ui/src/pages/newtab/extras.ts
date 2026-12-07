// The new tab page's reading list and usage meters widgets (Extras.svelte, a further lazy chunk with its CSS) mounted
// at the end of the page's stage, so the eager chunk only imports this tiny module (NTP-001: its size stays put).
// Never loaded in private windows (NewTab.svelte).
import { mount } from 'svelte';

void import('./Extras.svelte').then(({ default: Extras }) => {
  const start = (tries: number): void => {
    const stage = document.querySelector('.stage');
    if (stage) mount(Extras, { target: stage });
    else if (tries < 100) requestAnimationFrame(() => start(tries + 1));
  };
  start(0);
});
