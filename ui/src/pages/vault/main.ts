import { mount } from 'svelte';
import '../../styles/page.css';
import '../../styles/kit.css';
import './vault.css';
import { initPageTheme } from '../../lib/theme';
import { isMock } from './api';
import Vault from './Vault.svelte';

initPageTheme();
// `npm run dev`: ?theme=dark&finish=glossy previews a theme and finish without the browser (devMock.ts).
if (isMock) void import('./devMock').then((m) => m.devAppearance());

const target = document.getElementById('app');
if (!target) throw new Error('#app missing');

export default mount(Vault, { target });
