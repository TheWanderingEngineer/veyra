<script lang="ts">
  // Quick Wheel section of veyra://settings/#wheel (UI-060): on/off, hold time, the Mac trackpad gesture, how a wedge
  // is chosen, the look, the ring of each context (drag or Alt+Up/Down to reorder, switch actions on and off, reset),
  // and this device's "Sync Quick Wheel settings" switch. A lazy chunk (sections.ts). Contract: docs/bridge/wheel.md.
  import { onMount } from 'svelte';
  import type { SectionProps } from './sections';
  import { onPageEvent } from './api';
  import {
    enabledCount,
    holdLabel,
    MAX_WEDGES,
    MIN_WEDGES,
    moveItem,
    parseWheel,
    WHEEL_CONTEXTS,
    wheelApi,
    type WheelAction,
    type WheelContext,
    type WheelSettings,
  } from './wheelApi';
  import { FALLBACK_ICON, WHEEL_ICONS } from '../wheel/icons';
  import { sectorPath, wedgeSpan, itemPosition } from '../wheel/geometry';
  import StatePanel from '../../components/feedback/StatePanel.svelte';
  import Segmented from '../../lib/controls/Segmented.svelte';
  import Select from '../../lib/controls/Select.svelte';
  import Switch from '../../lib/controls/Switch.svelte';

  let { say, show }: SectionProps = $props();

  let s = $state.raw<WheelSettings | null>(null);
  let failed = $state(false);
  let ctx = $state<WheelContext>('page');
  let dragFrom = $state(-1);
  let dragOver = $state(-1);
  const message = (e: unknown) => (e instanceof Error ? e.message : String(e));
  const isMac = typeof navigator !== 'undefined' && /Mac/.test(navigator.platform);

  async function load(): Promise<void> {
    try {
      s = await wheelApi.get();
      failed = false;
    } catch {
      failed = true;
    }
  }

  onMount(() => {
    void load();
    return onPageEvent((e) => {
      if (e.event !== 'wheel.changed') return;
      try {
        s = parseWheel(e.data);
      } catch {
        /* Malformed event: keep the current state. */
      }
    });
  });

  async function update(patch: Parameters<typeof wheelApi.set>[0]): Promise<void> {
    try {
      s = await wheelApi.set(patch);
    } catch (e) {
      say(`Could not change the setting: ${message(e)}`, true);
    }
  }

  const actions = $derived(s?.contexts[ctx].actions ?? []);
  const count = $derived(enabledCount(actions));
  const isDefault = $derived.by(() => {
    if (!s) return true;
    const on = actions.filter((a) => a.on).map((a) => a.id);
    const d = s.contexts[ctx].defaults;
    return on.length === d.length && on.every((id, i) => id === d[i]);
  });

  async function saveActions(next: WheelAction[]): Promise<void> {
    if (!s) return;
    const before = s;
    // Shown at once; the reply (or a failure) settles it.
    s = { ...s, contexts: { ...s.contexts, [ctx]: { ...s.contexts[ctx], actions: next } } };
    try {
      s = await wheelApi.setActions(ctx, next);
    } catch (e) {
      s = before;
      say(`Could not change the wheel: ${message(e)}`, true);
    }
  }

  function toggle(i: number, on: boolean): void {
    if (on && count >= MAX_WEDGES) return say(`The wheel holds up to ${MAX_WEDGES} actions. Turn one off first.`, true);
    if (!on && count <= MIN_WEDGES) return say(`The wheel needs at least ${MIN_WEDGES} actions.`, true);
    void saveActions(actions.map((a, k) => (k === i ? { ...a, on } : a)));
  }

  function move(from: number, to: number, focus = false): void {
    if (to < 0 || to >= actions.length || from === to) return;
    void saveActions(moveItem(actions, from, to));
    if (focus) requestAnimationFrame(() => document.getElementById(`wheel-handle-${to}`)?.focus());
  }

  async function reset(): Promise<void> {
    try {
      s = await wheelApi.reset(ctx);
      say('Back to the default actions.');
    } catch (e) {
      say(`Could not reset: ${message(e)}`, true);
    }
  }

  function onHandleKey(e: KeyboardEvent, i: number): void {
    if (!e.altKey) return;
    if (e.key === 'ArrowUp') move(i, i - 1, true);
    else if (e.key === 'ArrowDown') move(i, i + 1, true);
    else return;
    e.preventDefault();
  }

  // Preview: the enabled actions as the ring draws them (clockwise from the top).
  const preview = $derived(actions.filter((a) => a.on).slice(0, MAX_WEDGES));
  const R1 = 92;
  const R0 = 32;
  const holdOptions = $derived((s?.holdChoices ?? []).map((ms) => ({ value: ms, label: holdLabel(ms) })));
  const icon = (name: string) => WHEEL_ICONS[name] ?? FALLBACK_ICON;
</script>

{#if failed}
  <div class="card"><div class="row"><StatePanel compact kind="error" title="Quick Wheel settings are not available." action={{ label: 'Try again', run: load }} /></div></div>
{:else if !s}
  <div class="card"><div class="row"><StatePanel compact kind="loading" /></div></div>
{:else}
  {#if show('wheel-enabled') || show('wheel-hold') || (isMac && show('wheel-fingers')) || show('wheel-activation') || show('wheel-look')}
    <div class="card">
      {#if show('wheel-enabled')}
        <div class="row" id="wheel-enabled">
          <div class="text">
            <label class="label" for="wheel-enabled-switch">Quick Wheel</label>
            <span class="hint">Hold the right mouse button on a page and a ring of actions opens. A quick right-click still shows the usual menu.</span>
          </div>
          <Switch id="wheel-enabled-switch" checked={s.enabled} onchange={(e) => update({ enabled: e.currentTarget.checked })} />
        </div>
      {/if}
      {#if show('wheel-hold')}
        <div class="row" id="wheel-hold">
          <div class="text">
            <span class="label" id="wheel-hold-label">Hold time</span>
            <span class="hint">How long to hold the button{isMac && s.fingers ? ' (or rest two fingers)' : ''} before the wheel opens.</span>
          </div>
          <Select value={s.holdMs} options={holdOptions} labelledby="wheel-hold-label" disabled={!s.enabled} onchange={(v) => update({ holdMs: v })} />
        </div>
      {/if}
      {#if isMac && show('wheel-fingers')}
        <div class="row" id="wheel-fingers">
          <div class="text">
            <label class="label" for="wheel-fingers-switch">Trackpad: hold two fingers</label>
            <span class="hint">Rest two fingers on the trackpad without pressing for the hold time. Slide them toward an action and lift them to run it.</span>
          </div>
          <Switch id="wheel-fingers-switch" checked={s.fingers} disabled={!s.enabled} onchange={(e) => update({ fingers: e.currentTarget.checked })} />
        </div>
      {/if}
      {#if show('wheel-activation')}
        <div class="row" id="wheel-activation">
          <div class="text">
            <span class="label" id="wheel-activation-label">Choosing an action</span>
            <span class="hint">
              {s.activation === 'release'
                ? `Move toward an action and let go of the button${isMac && s.fingers ? ' (or lift the fingers)' : ''}. Letting go in the middle closes the wheel.`
                : 'The wheel stays open when you let go; click an action. Esc or a click outside closes it.'}
            </span>
          </div>
          <Segmented
            name="wheel-activation"
            labelledby="wheel-activation-label"
            disabled={!s.enabled}
            options={[['release', 'Release'], ['click', 'Click']] as const}
            value={s.activation}
            onchange={(v) => update({ activation: v })}
          />
        </div>
      {/if}
      {#if show('wheel-look')}
        <div class="row" id="wheel-look">
          <div class="text">
            <span class="label" id="wheel-look-label">Look</span>
            <span class="hint">Labels under the icons, and the size of the ring.</span>
          </div>
          <div class="look">
            <Segmented
              name="wheel-labels"
              label="Labels"
              disabled={!s.enabled}
              options={[['on', 'Icon + label'], ['off', 'Icon only']] as const}
              value={s.labels ? 'on' : 'off'}
              onchange={(v) => update({ labels: v === 'on' })}
            />
            <Segmented
              name="wheel-size"
              label="Size"
              disabled={!s.enabled}
              options={[['comfortable', 'Comfortable'], ['compact', 'Compact']] as const}
              value={s.size}
              onchange={(v) => update({ size: v })}
            />
          </div>
        </div>
      {/if}
    </div>
  {/if}

  {#if show('wheel-actions')}
    <h3>Actions</h3>
    <div class="card" id="wheel-actions">
      <div class="row column">
        <div class="ctx-bar">
          <Segmented name="wheel-context" label="Where the wheel opens" options={WHEEL_CONTEXTS} value={ctx} onchange={(v) => (ctx = v)} />
        </div>
        <div class="editor">
          <figure class="preview" aria-label="Preview of the {WHEEL_CONTEXTS.find((c) => c[0] === ctx)?.[1]} wheel">
            <svg viewBox="-104 -104 208 208" width="208" height="208" aria-hidden="true">
              <circle class="pv-body" r={R1} />
              {#each preview as a, i (a.id)}
                {@const span = wedgeSpan(i, preview.length, 3, (R0 + R1) / 2)}
                {@const pos = itemPosition(i, preview.length, R0, R1, false)}
                <path class="pv-plate" d={sectorPath(R0 + 3, R1 - 3, span[0], span[1], 5)} />
                <g class="pv-icon" transform="translate({pos.icon.x - 8} {pos.icon.y + 8 - 8}) scale({16 / 24})">
                  {#each icon(a.icon) as d (d)}<path {d} />{/each}
                </g>
              {/each}
              <circle class="pv-hub" r={R0 - 2} />
            </svg>
            <figcaption>{count} of {MAX_WEDGES} · clockwise from the top</figcaption>
          </figure>
          <ul class="actions" aria-label="Actions, in ring order">
            {#each actions as a, i (a.id)}
              <li
                class:off={!a.on}
                class:drop={dragOver === i && dragFrom !== i}
                draggable="true"
                ondragstart={(e) => {
                  dragFrom = i;
                  e.dataTransfer?.setData('text/plain', a.id);
                  if (e.dataTransfer) e.dataTransfer.effectAllowed = 'move';
                }}
                ondragover={(e) => {
                  if (dragFrom < 0) return;
                  e.preventDefault();
                  dragOver = i;
                }}
                ondragleave={() => {
                  if (dragOver === i) dragOver = -1;
                }}
                ondrop={(e) => {
                  e.preventDefault();
                  if (dragFrom >= 0) move(dragFrom, i);
                  dragFrom = -1;
                  dragOver = -1;
                }}
                ondragend={() => {
                  dragFrom = -1;
                  dragOver = -1;
                }}
              >
                <button
                  type="button"
                  class="handle"
                  id="wheel-handle-{i}"
                  aria-label="Move {a.label} (Alt+Up or Alt+Down)"
                  title="Drag, or Alt+Up / Alt+Down"
                  onkeydown={(e) => onHandleKey(e, i)}
                >
                  <svg viewBox="0 0 24 24" width="14" height="14" aria-hidden="true"><path d="M9 6h.01M15 6h.01M9 12h.01M15 12h.01M9 18h.01M15 18h.01" /></svg>
                </button>
                <svg class="icon" viewBox="0 0 24 24" width="18" height="18" aria-hidden="true">
                  {#each icon(a.icon) as d (d)}<path {d} />{/each}
                </svg>
                <span class="name">{a.label}</span>
                <Switch small checked={a.on} label="Show {a.label}" onchange={(e) => toggle(i, e.currentTarget.checked)} />
              </li>
            {/each}
          </ul>
        </div>
        <div class="foot">
          <span class="hint">Every action keeps its direction. One that cannot work in the moment (Back with no history, Send with no other device) stays in its place, dimmed.</span>
          <button class="button" type="button" disabled={isDefault} onclick={reset}>Reset to defaults</button>
        </div>
      </div>
    </div>
  {/if}

  {#if show('wheel-sync')}
    <div class="card">
      <div class="row" id="wheel-sync">
        <div class="text">
          <label class="label" for="wheel-sync-switch">Sync Quick Wheel settings</label>
          <span class="hint">Your other devices get the same wheel through Veyra Sync. Off: this {isMac ? 'Mac' : 'PC'} keeps its own.</span>
        </div>
        <Switch id="wheel-sync-switch" checked={s.sync} onchange={(e) => update({ sync: e.currentTarget.checked })} />
      </div>
    </div>
  {/if}
{/if}

<style>
  .look {
    display: flex;
    flex-wrap: wrap;
    justify-content: flex-end;
    gap: var(--space-2);
  }
  .ctx-bar {
    overflow-x: auto;
  }
  .editor {
    display: grid;
    grid-template-columns: 208px minmax(0, 1fr);
    gap: var(--space-5);
    align-items: start;
  }
  @media (max-width: 720px) {
    .editor {
      grid-template-columns: minmax(0, 1fr);
      justify-items: center;
    }
  }
  .preview {
    position: sticky;
    top: var(--space-6);
    display: grid;
    justify-items: center;
    gap: var(--space-2);
    margin: 0;
  }
  .preview figcaption {
    color: var(--text-secondary);
    font-size: var(--text-xs);
    font-variant-numeric: tabular-nums;
  }
  .pv-body {
    fill: var(--surface-raised);
    stroke: var(--border);
  }
  .pv-plate {
    fill: light-dark(rgb(19 18 26 / 0.035), rgb(255 255 255 / 0.04));
  }
  .pv-hub {
    fill: var(--surface);
    stroke: var(--border);
  }
  .pv-icon path,
  .icon path,
  .handle path {
    fill: none;
    stroke: currentColor;
    stroke-width: 2;
    stroke-linecap: round;
    stroke-linejoin: round;
  }
  .pv-icon {
    color: var(--text-primary);
  }
  .handle path {
    stroke-width: 2.6;
  }
  .actions {
    display: flex;
    flex-direction: column;
    gap: 2px;
    width: 100%;
    margin: 0;
    padding: var(--space-1);
    border-radius: var(--st-radius-inner);
    background: var(--st-inset);
    list-style: none;
  }
  .actions li {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    min-height: 38px;
    padding: 0 var(--space-2) 0 var(--space-1);
    border-radius: var(--radius-sm);
    transition: background-color var(--duration-fast, 120ms) ease-out;
  }
  .actions li:hover {
    background: var(--surface-hover);
  }
  .actions li.drop {
    box-shadow: inset 0 2px 0 var(--accent);
  }
  .actions li.off .name,
  .actions li.off .icon {
    color: var(--text-tertiary, var(--text-secondary));
  }
  .handle {
    display: grid;
    place-items: center;
    flex: none;
    width: 24px;
    height: 28px;
    padding: 0;
    border: 0;
    border-radius: var(--radius-sm);
    background: none;
    color: var(--text-secondary);
    cursor: grab;
  }
  .handle:focus-visible {
    outline: 2px solid var(--focus-ring, var(--accent));
    outline-offset: 1px;
  }
  .icon {
    flex: none;
    color: var(--text-primary);
  }
  .name {
    flex: 1;
    min-width: 0;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .foot {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: var(--space-4);
  }
  .foot .hint {
    flex: 1;
  }
  @media (prefers-reduced-motion: reduce) {
    .actions li {
      transition: none;
    }
  }
</style>
