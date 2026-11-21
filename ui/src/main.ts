import { mount } from 'svelte';
import './app.css';
import App from './App.svelte';
import { call, onFeatureEvent } from './lib/store.svelte';
import { initSidebarTheme } from './lib/theme';

const target = document.getElementById('app');
if (!target) throw new Error('#app missing');

const app = mount(App, { target });
initSidebarTheme(call, onFeatureEvent);

export default app;
