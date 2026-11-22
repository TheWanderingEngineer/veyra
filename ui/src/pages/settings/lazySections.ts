// Sections Settings.svelte loads together, lazily, right after mount: one dynamic import (one chunk) for both keeps
// the settings page's own JS small (page JS budget).
export { default as Memory } from './MemorySection.svelte';
export { default as System } from './SystemSection.svelte';
