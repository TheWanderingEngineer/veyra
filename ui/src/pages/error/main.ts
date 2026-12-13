import { mount } from 'svelte';
import '../../styles/page.css';
import '../../styles/kit.css';
import { initPageTheme } from '../../lib/theme';
import ErrorPage from './ErrorPage.svelte';
// veyra://dangerous/ (SAFE-003) is served from this bundle (app/core/internal_pages.cc InternalPageFile): a page
// bundle of its own would split the shared Svelte chunks of every other page and push them over their budgets.
import DangerousPage from '../dangerous/DangerousPage.svelte';

initPageTheme();

const target = document.getElementById('app');
if (!target) throw new Error('#app missing');

export default location.host === 'dangerous' ? mount(DangerousPage, { target }) : mount(ErrorPage, { target });
