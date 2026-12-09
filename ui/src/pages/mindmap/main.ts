import { mount } from 'svelte';
import '../../styles/page.css';
import '../../styles/kit.css';
import '../../styles/tones.css';
import { initPageTheme } from '../../lib/theme';
import MindMap from './MindMap.svelte';

initPageTheme();
// The tab icon (a lazy chunk: the page budget).
void import('../../lib/kindFavicon').then((m) => m.followKindFavicon('mindmap'));

const target = document.getElementById('app');
if (!target) throw new Error('#app missing');

export default mount(MindMap, { target });
