// veyra://dashboard/?id=<docId> (WRK-005): one dashboard document per tab (docs/bridge/workspace.md, dashboard.md).
import { mount } from 'svelte';
import '../../styles/page.css';
import '../../styles/kit.css';
import { initPageTheme } from '../../lib/theme';
import Dashboard from './Dashboard.svelte';

initPageTheme();

const target = document.getElementById('app');
if (!target) throw new Error('#app missing');

export default mount(Dashboard, { target });
