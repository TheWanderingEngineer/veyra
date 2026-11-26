import { mount } from 'svelte';
import './app.css';
import App from './App.svelte';
import { initSounds } from './lib/sounds';
import { call, onFeatureEvent } from './lib/store.svelte';
import { initSidebarTheme } from './lib/theme';

const target = document.getElementById('app');
if (!target) throw new Error('#app missing');

const app = mount(App, { target });
initSidebarTheme(call, onFeatureEvent);
initSounds();

// A click on the sidebar (or a field getting focus) must also move the OS keyboard focus here: after the user
// clicked into a page, the tab's native window keeps it otherwise and typed keys go to the page (ui.focus).
const claimKeys = () => void call('ui.focus').catch(() => {});
window.addEventListener('pointerdown', claimKeys, true);
// When the sidebar itself gets the OS focus back, Blink focuses the window and then its focused field again
// (focusin, same task). The keys are already here then, so that is no request for them. (macOS: when the window
// becomes key again, Views focuses the sidebar for a moment even if a page had the keys, and the page gets them
// back right after; claiming them here took them from the page.)
let regainingFocus = false;
window.addEventListener('focus', (e) => {
  if (e.target !== window) return;
  regainingFocus = true;
  setTimeout(() => (regainingFocus = false), 0);
}, true);
window.addEventListener('focusin', (e) => {
  if (regainingFocus) return;
  if (e.target instanceof Element && e.target.matches('input, textarea, select, [contenteditable]')) claimKeys();
}, true);

export default app;
