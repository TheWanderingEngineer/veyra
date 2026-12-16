import { mount } from 'svelte';
import '../../styles/page.css';
import Preview from './Preview.svelte';

// veyra://preview/ (WS-001): the link preview's card over the page area (app/core/link_preview.h). The browser
// serves the page with the finish applied and sends the theme with every state, so it needs no settings call.
document.documentElement.classList.add('preview-page');
const target = document.getElementById('app');
if (!target) throw new Error('#app missing');

export default mount(Preview, { target });
