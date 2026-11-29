// Covers: PERF-006 (the sidebar's endless indicators are stepped)
//
// The sidebar is a page of its own next to the tab. A smooth infinite CSS animation in it (a loading tab's spinner,
// the ambient player's level bars, a running download) makes it draw and present a frame at every display refresh
// (120-144 Hz) for as long as it runs. Next to a playing 1080p60 video that doubled the GPU process's CPU time
// (about 10 % -> 20 % of a core on the Windows reference machine; docs/PERF_REFERENCE.md, video playback). With
// steps() Chromium only draws when the value changes, which costs about as much as no animation. Run with `npm test`.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { test } from 'node:test';

// Indicators that run while something lasts (not one-shot entrances).
const SOURCES = [
  '../src/components/Favicon.svelte',
  '../src/components/ambient/ambient.css',
  '../src/components/ambient/YoutubeSources.svelte',
  '../src/components/downloads/DownloadsButton.svelte',
];

test('endless sidebar indicators animate in steps, not smoothly', () => {
  for (const path of SOURCES) {
    const css = readFileSync(new URL(path, import.meta.url), 'utf8');
    const endless = [...css.matchAll(/animation:\s*([^;]*\binfinite\b[^;]*);/g)].map((m) => m[1]);
    assert.ok(endless.length > 0, `${path}: no endless animation found (update this test)`);
    for (const value of endless) assert.match(value, /\bsteps\(/, `${path}: "${value}" is not stepped`);
  }
});
