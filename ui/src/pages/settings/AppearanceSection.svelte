<script lang="ts">
  // Appearance section of veyra://settings/#appearance (THM-001, THM-013, TB-004, GRP-001, TAB-015, UI-008): mode, density, finish, theme and accent (THM-007), bookmarks
  // bar, the size and weight of tab group names and what a link click does. A lazy chunk
  // (sections.ts); preferences through ./prefs.svelte.ts. New appearance options are one more row in a card below
  // (and a search entry in sections.ts).
  import Segmented from '../../lib/controls/Segmented.svelte';
  import Switch from '../../lib/controls/Switch.svelte';
  import type { SectionProps } from './sections';
  import { prefs } from './prefs.svelte';
  import { GROUP_TITLE_SIZES, GROUP_TITLE_WEIGHTS, THEMES, type ThemeName } from '../../lib/theme';
  import StatePanel from '../../components/feedback/StatePanel.svelte';
  import './choice.css';
  import FinishSetting from './FinishSetting.svelte';
  import PaletteControls from './PaletteControls.svelte';

  let { show }: SectionProps = $props();

  const LABELS: Record<ThemeName, string> = { system: 'System', light: 'Light', dark: 'Dark' };
  const themePref = $derived(prefs.get('appearance.theme'));
  const theme = $derived((themePref?.value as ThemeName | undefined) ?? 'system');
  const bookmarksBar = $derived(prefs.get('bookmarks.showBar'));
  // UI-008: Compact (default) or Comfortable rows, buttons and menus.
  const density = $derived(prefs.get('appearance.density'));
  const DENSITIES = [['compact', 'Compact'], ['comfortable', 'Comfortable']] as const;

  // GRP-001: tab group names in the sidebar.
  const SIZE_LABELS: Record<(typeof GROUP_TITLE_SIZES)[number], string> = { small: 'Small', default: 'Default', large: 'Large', larger: 'Larger' };
  const WEIGHT_LABELS: Record<(typeof GROUP_TITLE_WEIGHTS)[number], string> = { regular: 'Regular', semibold: 'Semibold', bold: 'Bold' };
  const sizeOptions = GROUP_TITLE_SIZES.map((v) => [v, SIZE_LABELS[v]] as const);
  const weightOptions = GROUP_TITLE_WEIGHTS.map((v) => [v, WEIGHT_LABELS[v]] as const);
  const gtSize = $derived(prefs.get('appearance.groupTitleSize'));
  const gtWeight = $derived(prefs.get('appearance.groupTitleWeight'));

  // VT-006: the auto-hiding sidebar and how eager it is.
  const autoHide = $derived(prefs.get('appearance.autoHideSidebar'));
  const ahReveal = $derived(prefs.get('appearance.autoHideReveal'));
  const ahEdge = $derived(prefs.get('appearance.autoHideEdge'));
  const ahLinger = $derived(prefs.get('appearance.autoHideLinger'));
  const REVEAL = [['instant', 'Instant'], ['quick', 'Quick'], ['normal', 'Normal'], ['relaxed', 'Relaxed']] as const;
  const EDGES = [['2', 'Thin'], ['4', 'Normal'], ['8', 'Wide']] as const;
  const LINGER = [['150', 'Soon'], ['300', 'Short'], ['600', 'Medium'], ['1000', 'Long']] as const;
  const edgeName = 'left';
  const hideKeys = /mac/i.test(navigator.platform) ? '⌃⌘S' : 'Ctrl+Shift+H';
  const osName = /mac/i.test(navigator.platform) ? 'Mac' : 'Windows setting';
</script>

{#if show('theme') || show('finish') || show('density')}
  <div class="card">
    {#if show('theme')}
      <div class="row column" id="theme">
        <div class="text">
          <span class="label" id="theme-label">Mode</span>
          <span class="hint">Light, dark, or as your {osName} is. Applies to Veyra, its pages and websites.</span>
        </div>
        {#if !themePref && prefs.settled}
          <StatePanel compact kind="error" title="The theme setting is not available." action={{ label: 'Try again', run: () => prefs.load() }} />
        {:else}
          <div class="themes" role="radiogroup" aria-labelledby="theme-label">
            {#each THEMES as t (t)}
              <label class="opt" class:selected={theme === t}>
                <input type="radio" name="theme" value={t} checked={theme === t} disabled={!themePref} onchange={() => prefs.set('appearance.theme', t)} />
                <span class="opt-face preview" aria-hidden="true">
                  {#each t === 'system' ? ['light', 'dark'] : [t] as v (v)}
                    <span class="pv preview-{v}"><span class="pv-side"></span><span class="pv-main"><span></span><span></span></span></span>
                  {/each}
                </span>
                <span class="opt-name">{LABELS[t]}</span>
              </label>
            {/each}
          </div>
        {/if}
      </div>
    {/if}
    {#if density && show('density')}
      <div class="row" id="density">
        <div class="text">
          <span class="label" id="density-label">Density</span>
          <span class="hint">Compact fits more tabs; Comfortable gives rows, buttons and menus more room.</span>
        </div>
        <Segmented name="density" options={DENSITIES} value={String(density.value)} disabled={!density.editable} labelledby="density-label" onchange={(v) => prefs.set('appearance.density', v)} />
      </div>
    {/if}
    {#if show('finish')}<FinishSetting />{/if}
  </div>
{/if}

<!-- THM-007 / THM-014: the theme and the accent (with lib/palette.ts and lib/themes.ts in this lazy chunk). -->
{#if show('palette') || show('color-theme')}<PaletteControls />{/if}

{#if bookmarksBar && show('bookmarks-bar')}
  <h3>Toolbar</h3>
  <div class="card">
    <!-- TB-004: the bookmarks bar above the page (also Ctrl+Shift+B), per profile. -->
    <div class="row" id="bookmarks-bar">
      <div class="text">
        <label class="label" for="bm-bar">Show bookmarks bar</label>
        <span class="hint">The Bookmarks bar folder above the page. Ctrl+Shift+B shows or hides it.</span>
      </div>
      <Switch id="bm-bar" checked={bookmarksBar.value === true} disabled={!bookmarksBar.editable} onchange={(e) => prefs.set('bookmarks.showBar', e.currentTarget.checked)} />
    </div>
  </div>
{/if}

{#if autoHide && (show('auto-hide-sidebar') || show('auto-hide-reveal') || show('auto-hide-edge') || show('auto-hide-linger'))}
  {@const on = autoHide.value === true}
  <h3>Sidebar</h3>
  <div class="card">
    <!-- VT-006: the sidebar hides; the page gets the whole window and the sidebar slides in over it at the edge. -->
    <div class="row" id="auto-hide-sidebar">
      <div class="text">
        <label class="label" for="auto-hide">Hide the sidebar automatically</label>
        <span class="hint">Pages use the whole window. Move the pointer to the {edgeName} edge and the sidebar slides in over the page; {hideKeys} shows or hides it.</span>
      </div>
      <Switch id="auto-hide" checked={on} disabled={!autoHide.editable} onchange={(e) => prefs.set('appearance.autoHideSidebar', e.currentTarget.checked)} />
    </div>
    {#if on && ahReveal && show('auto-hide-reveal')}
      <div class="row" id="auto-hide-reveal">
        <div class="text">
          <span class="label" id="ahr-label">Show after</span>
          <span class="hint">How long the pointer rests at the edge before the sidebar comes out.</span>
        </div>
        <Segmented name="auto-hide-reveal" options={REVEAL} value={String(ahReveal.value)} disabled={!ahReveal.editable} labelledby="ahr-label" onchange={(v) => prefs.set('appearance.autoHideReveal', v)} />
      </div>
    {/if}
    {#if on && ahEdge && show('auto-hide-edge')}
      <div class="row" id="auto-hide-edge">
        <div class="text">
          <span class="label" id="ahe-label">Edge size</span>
          <span class="hint">How close to the edge the pointer has to be.</span>
        </div>
        <Segmented name="auto-hide-edge" options={EDGES} value={String(ahEdge.value)} disabled={!ahEdge.editable} labelledby="ahe-label" onchange={(v) => prefs.set('appearance.autoHideEdge', Number(v))} />
      </div>
    {/if}
    {#if on && ahLinger && show('auto-hide-linger')}
      <div class="row" id="auto-hide-linger">
        <div class="text">
          <span class="label" id="ahl-label">Hide after</span>
          <span class="hint">How long the sidebar stays once the pointer leaves it. It stays while a menu, a rename or the address field is open.</span>
        </div>
        <Segmented name="auto-hide-linger" options={LINGER} value={String(ahLinger.value)} disabled={!ahLinger.editable} labelledby="ahl-label" onchange={(v) => prefs.set('appearance.autoHideLinger', v)} />
      </div>
    {/if}
  </div>
{/if}

{#if (gtSize && show('group-title-size')) || (gtWeight && show('group-title-weight'))}
  <h3>Tabs</h3>
  <div class="card">
    <!-- GRP-001: how the sidebar draws group names (it follows at once). -->
    {#if gtSize && show('group-title-size')}
      <div class="row" id="group-title-size">
        <div class="text">
          <span class="label" id="gts-label">Group name size</span>
          <span class="hint">The text size of group names in the tab list.</span>
        </div>
        <Segmented
          name="group-title-size"
          options={sizeOptions}
          value={String(gtSize.value)}
          disabled={!gtSize.editable}
          labelledby="gts-label"
          onchange={(v) => prefs.set('appearance.groupTitleSize', v)}
        />
      </div>
    {/if}
    {#if gtWeight && show('group-title-weight')}
      <div class="row" id="group-title-weight">
        <div class="text">
          <span class="label" id="gtw-label">Group name weight</span>
          <span class="hint">How bold group names are.</span>
        </div>
        <Segmented
          name="group-title-weight"
          options={weightOptions}
          value={String(gtWeight.value)}
          disabled={!gtWeight.editable}
          labelledby="gtw-label"
          onchange={(v) => prefs.set('appearance.groupTitleWeight', v)}
        />
      </div>
    {/if}
  </div>
{/if}

<style>
  .themes {
    display: grid;
    grid-template-columns: repeat(3, minmax(0, 1fr));
    gap: var(--space-4);
  }
  .preview {
    position: relative;
    height: 72px;
    overflow: hidden;
  }
  .preview::after {
    content: '';
    position: absolute;
    inset: 0;
    border-radius: inherit;
    box-shadow: inset 0 0 0 var(--border-w) rgb(128 128 140 / 0.35);
  }
  .pv {
    position: absolute;
    inset: 0;
    display: flex;
  }
  /* System: the dark preview over the light one, cut diagonally. */
  .pv + .pv {
    clip-path: polygon(60% 0, 100% 0, 100% 100%, 40% 100%);
  }
  .pv-side {
    width: 28%;
  }
  .pv-main {
    display: flex;
    flex: 1;
    flex-direction: column;
    gap: 6px;
    padding: 12px;
  }
  .pv-main span {
    height: 6px;
    border-radius: 3px;
  }
  .pv-main span:last-child {
    width: 60%;
  }
  /* Fixed colors (the themes' --bg, --surface and accent in tokens.css): a preview shows its theme whatever the
     current one is. */
  .preview-light {
    background: #ffffff;
  }
  .preview-light .pv-side {
    background: #f4f4f8;
    box-shadow: inset -1px 0 rgb(19 18 26 / 0.1);
  }
  .preview-light .pv-main span {
    background: #4b3fd1;
  }
  .preview-light .pv-main span:last-child {
    background: rgb(19 18 26 / 0.16);
  }
  .preview-dark {
    background: #1b1a24;
  }
  .preview-dark .pv-side {
    background: #111016;
  }
  .preview-dark .pv-main span {
    background: #a49bff;
  }
  .preview-dark .pv-main span:last-child {
    background: rgb(247 247 250 / 0.18);
  }
  @media (max-width: 480px) {
    .themes {
      grid-template-columns: 1fr;
    }
  }
</style>
