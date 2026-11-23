// Lazy chunk behind lib/toast.ts toast(): mounts the one Toaster of the document (UI-031).
import { mount } from 'svelte';
import Toaster from './Toaster.svelte';

export default (raised: boolean) => mount(Toaster, { target: document.body, props: { raised } });
