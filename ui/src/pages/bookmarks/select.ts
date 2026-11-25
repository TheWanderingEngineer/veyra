// The shared dropdown (src/lib/controls/Select.svelte) as a lazy chunk of the bookmarks page, which is close to
// its JS budget (vite.config.ts). Loading starts with the page, so it is there before a folder or dialog shows one.
export const selectModule = import('../../lib/controls/Select.svelte');
