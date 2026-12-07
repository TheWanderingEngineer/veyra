<script lang="ts">
  // Appearance section of veyra://settings/#appearance (THM-001, THM-013, TB-004, GRP-001, TAB-015): theme, finish, bookmarks
  // bar, the size and weight of tab group names and what a link click does. A lazy chunk
  // (sections.ts); preferences through ./prefs.svelte.ts. New appearance options are one more row in a card below
  // (and a search entry in sections.ts).
  import Segmented from '../../lib/controls/Segmented.svelte';
  import Radio from '../../lib/controls/Radio.svelte';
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

  // GRP-001: tab group names in the sidebar.
  const SIZE_LABELS: Record<(typeof GROUP_TITLE_SIZES)[number], string> = { small: 'Small', default: 'Default', large: 'Large', larger: 'Larger' };
  const WEIGHT_LABELS: Record<(typeof GROUP_TITLE_WEIGHTS)[number], string> = { regular: 'Regular', semibold: 'Semibold', bold: 'Bold' };
  const sizeOptions = GROUP_TITLE_SIZES.map((v) => [v, SIZE_LABELS[v]] as const);
  const weightOptions = GROUP_TITLE_WEIGHTS.map((v) => [v, WEIGHT_LABELS[v]] as const);
  const gtSize = $derived(prefs.get('appearance.groupTitleSize'));
  const gtWeight = $derived(prefs.get('appearance.groupTitleWeight'));
  const stickyNewTab = $derived(prefs.get('appearance.stickyNewTab'));
  // Tabs pack: hover cards and their pictures (TAB-008), the "Already open" notice (TAB-012).
  const hoverCards = $derived(prefs.get('tabs.hoverCards'));
  const hoverThumbs = $derived(prefs.get('tabs.hoverThumbnails'));
  const dupNotice = $derived(prefs.get('tabs.duplicateNotice'));
  const packRows = $derived(
    (hoverCards && show('hover-cards')) || (hoverThumbs && show('hover-thumbnails')) || (dupNotice && show('duplicate-notice')),
  );

  // TAB-015: what a plain click on a link does (Ctrl/Cmd, Shift and middle clicks keep their meaning).
  const linkClick = $derived(prefs.get('tabs.linkClick'));
  const LINK_MODES: [string, string, string][] = [
    ['new-tab', 'Open in a new tab', 'The page opens in a new tab next to this one, and Veyra switches to it.'],
    ['same-tab', 'Open in the same tab', 'The page replaces the one you are on, like most browsers do.'],
    ['other-sites', 'New tab only for other sites', 'Links within the same site stay in the tab; links to other sites open a new tab.'],
  ];
</script>

{#if show('theme') || show('finish')}
  <div class="card">
    {#if show('theme')}
      <div class="row column" id="theme">
        <div class="text">
          <span class="label" id="theme-label">Theme</span>
          <span class="hint">System follows your Windows setting. Applies to Veyra, its pages and websites.</span>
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
    {#if show('finish')}<FinishSetting />{/if}
  </div>
{/if}

<!-- THM-014: the color palette (with lib/palette.ts in this lazy chunk). -->
{#if show('palette')}<PaletteControls />{/if}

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

{#if (stickyNewTab && show('sticky-new-tab')) || (gtSize && show('group-title-size')) || (gtWeight && show('group-title-weight')) || packRows}
  <h3>Tabs</h3>
  <div class="card">
    {#if stickyNewTab && show('sticky-new-tab')}
      <!-- VT-001: the "New tab" row stays at the top of the tab list while it scrolls. -->
      <div class="row" id="sticky-new-tab">
        <div class="text">
          <label class="label" for="sticky-new-tab-switch">Keep “New tab” in view</label>
          <span class="hint">The New tab button stays at the top of the tab list while you scroll through many tabs.</span>
        </div>
        <Switch
          id="sticky-new-tab-switch"
          checked={stickyNewTab.value === true}
          disabled={!stickyNewTab.editable}
          onchange={(e) => prefs.set('appearance.stickyNewTab', e.currentTarget.checked)}
        />
      </div>
    {/if}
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
    <!-- Tabs pack (TAB-008, TAB-012): hover cards, their pictures and the "Already open" notice. -->
    {#if hoverCards && show('hover-cards')}
      <div class="row" id="hover-cards">
        <div class="text">
          <label class="label" for="hover-cards-switch">Tab previews on hover</label>
          <span class="hint">Resting the pointer on a tab shows a card with its full title, its site and whether it is asleep or playing sound.</span>
        </div>
        <Switch
          id="hover-cards-switch"
          checked={hoverCards.value === true}
          disabled={!hoverCards.editable}
          onchange={(e) => prefs.set('tabs.hoverCards', e.currentTarget.checked)}
        />
      </div>
    {/if}
    {#if hoverThumbs && show('hover-thumbnails')}
      <div class="row" id="hover-thumbnails">
        <div class="text">
          <label class="label" for="hover-thumbnails-switch">Page pictures in previews</label>
          <span class="hint">The card shows a small picture of the page. Pictures stay in memory only and are never saved. Not available on macOS.</span>
        </div>
        <Switch
          id="hover-thumbnails-switch"
          checked={hoverThumbs.value === true}
          disabled={!hoverThumbs.editable || hoverCards?.value === false}
          onchange={(e) => prefs.set('tabs.hoverThumbnails', e.currentTarget.checked)}
        />
      </div>
    {/if}
    {#if dupNotice && show('duplicate-notice')}
      <div class="row" id="duplicate-notice">
        <div class="text">
          <label class="label" for="duplicate-notice-switch">Tell me when a page is already open</label>
          <span class="hint">Opening a page that is open in another tab offers to switch to it. Private and normal windows are never compared.</span>
        </div>
        <Switch
          id="duplicate-notice-switch"
          checked={dupNotice.value === true}
          disabled={!dupNotice.editable}
          onchange={(e) => prefs.set('tabs.duplicateNotice', e.currentTarget.checked)}
        />
      </div>
    {/if}
  </div>
{/if}

{#if linkClick && show('link-click')}
  {@const lc = linkClick}
  <h3>Links</h3>
  <div class="card">
    <div class="row column" id="link-click">
      <fieldset disabled={!lc.editable}>
        <legend>When you click a link</legend>
        {#each LINK_MODES as [mode, label, hint] (mode)}
          <label class="choice">
            <Radio name="link-click" value={mode} checked={lc.value === mode} onchange={() => prefs.set('tabs.linkClick', mode)} />
            <span class="text">
              <span class="label">{label}</span>
              <span class="hint">{hint}</span>
            </span>
          </label>
        {/each}
      </fieldset>
      <p class="hint">Ctrl/Cmd+click, Shift+click and middle click keep their usual meaning. Private windows follow this setting too.</p>
    </div>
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
