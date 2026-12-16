<script lang="ts">
  // Tabs section of veyra://settings/#tabs: the tab list (VT-001 "New tab" in view, TAB-018 shorter titles), hover
  // cards and their pictures (TAB-008), the "Already open" notice (TAB-012), ghost tabs (TAB-017), the link preview (WS-001) and what a link
  // click does (TAB-015). A lazy chunk (sections.ts); preferences through ./prefs.svelte.ts.
  import Radio from '../../lib/controls/Radio.svelte';
  import Select from '../../lib/controls/Select.svelte';
  import Switch from '../../lib/controls/Switch.svelte';
  import { GHOST_DURATIONS } from '../../components/ghostModel';
  import type { SectionProps } from './sections';
  import { prefs } from './prefs.svelte';

  let { show }: SectionProps = $props();

  const stickyNewTab = $derived(prefs.get('appearance.stickyNewTab'));
  const shortTitles = $derived(prefs.get('tabs.shortTitles'));
  const hoverCards = $derived(prefs.get('tabs.hoverCards'));
  const hoverThumbs = $derived(prefs.get('tabs.hoverThumbnails'));
  const dupNotice = $derived(prefs.get('tabs.duplicateNotice'));
  const ghost = $derived(prefs.get('tabs.ghostDuration'));
  // TAB-013: "Close tabs not used for X days" (off by default; core: app/features/spaces/core/tab_tidy.h).
  const autoClose = $derived(prefs.get('tabs.autoClose'));
  const AUTO_CLOSE = [
    { value: 'off', label: 'Never' },
    { value: '1d', label: 'After 1 day' },
    { value: '3d', label: 'After 3 days' },
    { value: '7d', label: 'After 7 days' },
    { value: '14d', label: 'After 14 days' },
    { value: '30d', label: 'After 30 days' },
  ];
  const ghostOptions = GHOST_DURATIONS.map((d) => ({ value: d.id, label: d.label }));
  const ghostKeys = /mac/i.test(navigator.platform) ? '⌥⌘N' : 'Ctrl+Alt+N';

  const listRows = $derived((stickyNewTab && show('sticky-new-tab')) || (shortTitles && show('short-titles')));
  const cardRows = $derived((hoverCards && show('hover-cards')) || (hoverThumbs && show('hover-thumbnails')) || (dupNotice && show('duplicate-notice')));

  // TAB-019: which tab takes over when the active one closes.
  const afterClose = $derived(prefs.get('tabs.afterClose'));
  const CLOSE_MODES: [string, string, string][] = [
    ['recent', 'The tab you used last', 'Like going back: Veyra returns to the tab you were on before.'],
    ['next', 'The tab next to it', 'The tab below the closed one (or above, at the end of the list).'],
  ];

  // TAB-015: what a plain click on a link does (Ctrl/Cmd, Shift and middle clicks keep their meaning).
  const linkClick = $derived(prefs.get('tabs.linkClick'));
  const LINK_MODES: [string, string, string][] = [
    ['new-tab', 'Open in a new tab', 'The page opens in a new tab next to this one, and Veyra switches to it.'],
    ['same-tab', 'Open in the same tab', 'The page replaces the one you are on, like most browsers do.'],
    ['other-sites', 'New tab only for other sites', 'Links within the same site stay in the tab; links to other sites open a new tab.'],
  ];

  // WS-001: how a link opens in the link preview (a floating card over the page).
  const linkPreview = $derived(prefs.get('tabs.linkPreview'));
  const PREVIEW_MODES = [
    { value: 'shift', label: 'Shift+click' },
    { value: 'alt', label: `${/mac/i.test(navigator.platform) ? 'Option' : 'Alt'}+click` },
    { value: 'longpress', label: 'Press and hold' },
    { value: 'off', label: 'Off' },
  ];
</script>

{#if listRows}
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
    {#if shortTitles && show('short-titles')}
      <!-- TAB-018: on-device rules; the full title stays in the hover card and the tooltip. -->
      <div class="row" id="short-titles">
        <div class="text">
          <label class="label" for="short-titles-switch">Shorter tab titles</label>
          <span class="hint">Drops site names, unread counts and clutter from titles in the tab list. Hover a tab for its full title; a name you give a tab always wins.</span>
        </div>
        <Switch
          id="short-titles-switch"
          checked={shortTitles.value === true}
          disabled={!shortTitles.editable}
          onchange={(e) => prefs.set('tabs.shortTitles', e.currentTarget.checked)}
        />
      </div>
    {/if}
  </div>
{/if}

{#if cardRows}
  <h3>Previews and notices</h3>
  <div class="card">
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
          <span class="hint">The card shows a small picture of the page. Pictures stay in memory only and are never saved.</span>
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

{#if ghost && show('ghost-duration')}
  {@const g = ghost}
  <h3>Ghost tabs</h3>
  <div class="card">
    <!-- TAB-017: a tab's own duration (tab menu, "Close after…") wins over this one. -->
    <div class="row" id="ghost-duration">
      <div class="text">
        <label class="label" for="ghost-duration-select">Close ghost tabs after</label>
        <span class="hint">A ghost tab closes by itself after this long without use. Ghost tabs never sync and stay out of your history. Open one from the main menu or with {ghostKeys}.</span>
      </div>
      <Select
        id="ghost-duration-select"
        value={String(g.value)}
        options={ghostOptions}
        disabled={!g.editable}
        onchange={(v) => prefs.set('tabs.ghostDuration', v)}
      />
    </div>
  </div>
{/if}

{#if autoClose && show('auto-close')}
  {@const a = autoClose}
  <h3>Unused tabs</h3>
  <div class="card">
    <div class="row" id="auto-close">
      <div class="text">
        <label class="label" for="auto-close-select">Close tabs not used for</label>
        <span class="hint">Checked once an hour. Pinned tabs, tabs playing sound and tabs that never sleep stay open; closed tabs wait in Recently closed. To choose by hand, use "Clean up tabs" in the command palette.</span>
      </div>
      <Select
        id="auto-close-select"
        value={String(a.value)}
        options={AUTO_CLOSE}
        disabled={!a.editable}
        onchange={(v) => prefs.set('tabs.autoClose', v)}
      />
    </div>
  </div>
{/if}

{#if afterClose && show('after-close')}
  {@const ac = afterClose}
  <h3>Closing tabs</h3>
  <div class="card">
    <div class="row column" id="after-close">
      <fieldset disabled={!ac.editable}>
        <legend>After closing a tab, go to</legend>
        {#each CLOSE_MODES as [mode, label, hint] (mode)}
          <label class="choice">
            <Radio name="after-close" value={mode} checked={ac.value === mode} onchange={() => prefs.set('tabs.afterClose', mode)} />
            <span class="text">
              <span class="label">{label}</span>
              <span class="hint">{hint}</span>
            </span>
          </label>
        {/each}
      </fieldset>
      <p class="hint">Closing the last tab opens a new tab page; the window stays open.</p>
    </div>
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
{#if linkPreview && show('link-preview')}
  {@const lp = linkPreview}
  {#if !(linkClick && show('link-click'))}<h3>Links</h3>{/if}
  <div class="card">
    <!-- WS-001: the card has "Open as tab" and "Open in split view"; Esc or a click outside closes it. -->
    <div class="row" id="link-preview">
      <div class="text">
        <label class="label" for="link-preview-select">Link preview</label>
        <span class="hint">Opens a link in a card over the page, to read it without leaving. Esc or a click outside closes it.{lp.value === 'off' ? ' Off: Shift+click opens a new window.' : ''}</span>
      </div>
      <Select
        id="link-preview-select"
        value={String(lp.value)}
        options={PREVIEW_MODES}
        disabled={!lp.editable}
        onchange={(v) => prefs.set('tabs.linkPreview', v)}
      />
    </div>
  </div>
{/if}
