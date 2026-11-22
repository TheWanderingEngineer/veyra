// The tab list's rarely used parts in one lazy chunk (TabList.svelte loads it on the first press or right click):
// drag and drop (TAB-001, GRP-003) and the tab / group menu (TAB-006, GRP-005).
export { startDrag } from './tabDrag';
export { default as TabMenu } from '../components/TabMenu.svelte';
