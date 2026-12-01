import { mount } from 'svelte';
import '../../styles/page.css';
import '../../styles/kit.css';
import { initPageTheme } from '../../lib/theme';
import Picker from './Picker.svelte';

// In the startup picker window no profile is loaded, so settings.getTheme fails there and the page follows the
// OS color scheme (prefers-color-scheme); opened in a tab, it uses the profile's theme like every page.
initPageTheme();

const target = document.getElementById('app');
if (!target) throw new Error('#app missing');

export default mount(Picker, { target });
