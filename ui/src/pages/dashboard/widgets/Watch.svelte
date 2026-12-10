<script lang="ts">
  // Watch a page (WRK-005): one part of a web page (a price, a chapter title, "In stock"), checked as often as set
  // while the dashboard is visible (slowly in the background; every 15 min with notices on). The browser fetches the
  // page's HTML without running it (dashboard.fetch); pagepart.ts finds the part. A change lights the card up with the
  // value it had before until you have seen it, and can send a notice (any change, below / above a number, contains a
  // text). What it showed last is kept with the dashboard, so it paints at once and survives restarts.
  import { untrack } from 'svelte';
  import Head from './Head.svelte';
  import Setup from './Setup.svelte';
  import Problem from './Problem.svelte';
  import WIcon from '../WIcon.svelte';
  import { ago, every, fetchWeb, FetchError, hostOf, isOnline, notify, openUrl } from '../live';
  import { direction, shouldNotify, type NotifyRule } from '../extract';
  import { extract, parseHtml, type Mode } from '../pagepart';
  import type { WidgetProps } from '../widgets';

  let { widget, setCache, openSettings }: WidgetProps = $props();
  const c = $derived(widget.cfg);
  const cache = $derived(widget.cache);
  const url = $derived(typeof c.url === 'string' ? c.url : '');
  const selector = $derived(typeof c.selector === 'string' ? c.selector : '');
  const mode = $derived((c.mode as Mode) ?? 'text');
  const value = $derived(typeof cache.value === 'string' ? cache.value : null);
  const prev = $derived(typeof cache.prev === 'string' ? cache.prev : null);
  const changed = $derived(typeof cache.changedAt === 'number' && cache.seen === false);
  const title = $derived(widget.title || hostOf(url) || 'Watch');

  let error = $state('');
  let offline = $state(false);
  let picture = $state('');
  let now = $state(Date.now());
  // The setting the cached value was read with: a new address / selector / mode starts over.
  const key = $derived(`${url}\n${selector}\n${mode}`);
  // Plain values: the checking rhythm restarts only when they change (not when the widget is merely re-stored, as
  // by an undo).
  const minutes = $derived(typeof c.refreshMin === 'number' ? c.refreshMin : 15);

  async function check() {
    now = Date.now();
    if (!url || !selector) return;
    if (!isOnline()) {
      offline = true;
      return;
    }
    offline = false;
    try {
      const f = await fetchWeb(url, 'text');
      const part = extract(parseHtml(f.body), selector, mode, f.url);
      if (!part) {
        error = 'That part is not on the page any more (the site may have changed). Choose it again in the settings.';
        setCache({ error, checkedAt: f.fetchedMs });
        return;
      }
      error = '';
      const fresh = cache.key !== key;
      const before = fresh ? null : value;
      if (before !== part.value) {
        setCache({
          key,
          value: part.value,
          prev: before,
          changedAt: before === null ? null : f.fetchedMs,
          seen: before === null,
          checkedAt: f.fetchedMs,
          error: '',
        });
        const rule = (c.notify as NotifyRule) ?? 'off';
        const away = document.visibilityState === 'hidden' || !document.hasFocus();
        if (away && shouldNotify(rule, String(c.threshold ?? ''), before, part.value)) {
          notify(widget.id, title, before === null ? part.value : `${mode === 'image' ? 'new picture' : part.value} (was ${mode === 'image' ? 'another' : before})`);
        }
      } else {
        setCache({ checkedAt: f.fetchedMs, error: '' });
      }
    } catch (e) {
      error = e instanceof FetchError ? e.message : String(e);
      if (!isOnline()) offline = true;
    }
  }

  $effect(() => {
    void key;
    void minutes;
    return untrack(() => every(minutes * 60_000, check, widget.id));
  });

  // Pictures: the browser fetches them too (as data: URLs).
  $effect(() => {
    const src = mode === 'image' ? value : null;
    picture = '';
    if (!src) return;
    let live = true;
    fetchWeb(src, 'image')
      .then((f) => live && (picture = f.body))
      .catch(() => {});
    return () => (live = false);
  });

  const dir = $derived(mode === 'number' ? direction(prev, value ?? '') : '');
  const meta = $derived(offline ? 'Offline' : error && value !== null ? 'Could not check' : typeof cache.checkedAt === 'number' ? `Checked ${ago(cache.checkedAt, now)}` : '');
  const seen = () => setCache({ seen: true });
</script>

{#if !url || !selector}
  <Head {title} />
  <Setup icon="watch" text="Watch a price, a new chapter or a stock status on any page." action="Choose a page" onclick={openSettings} />
{:else}
  <div class="watch" class:changed>
    <Head {title} {meta} tone={error && value !== null ? 'warn' : ''} />
    {#if value === null}
      {#if error || offline}
        <Problem text={error} {offline} onretry={check} />
      {:else}
        <div class="skeleton" aria-hidden="true"><span></span><span></span></div>
      {/if}
    {:else}
      <div class="body">
        {#if mode === 'image'}
          {#if picture}<img src={picture} alt={title} />{:else}<div class="pic-skel" aria-hidden="true"></div>{/if}
        {:else}
          <p class="value" class:num={mode === 'number'} dir="auto" aria-live="polite">
            {value}
            {#if dir}<span class="dir {dir}" aria-label={dir === 'up' ? 'went up' : 'went down'}><WIcon name={dir} size={16} /></span>{/if}
          </p>
        {/if}
        {#if changed}
          <div class="change">
            <span>Changed {ago(cache.changedAt as number, now)}{prev !== null && mode !== 'image' ? ` · was ${prev}` : ''}</span>
            <button type="button" class="link-button" onclick={seen}>Seen</button>
          </div>
        {/if}
      </div>
      <button type="button" class="open" title="Open the page" aria-label="Open {hostOf(url)}" onclick={(e) => openUrl(url, e)}><WIcon name="open" size={14} /></button>
    {/if}
  </div>
{/if}

<style>
  .watch {
    position: relative;
    display: flex;
    flex: 1;
    flex-direction: column;
    min-height: 0;
    border-radius: inherit;
    transition: box-shadow var(--motion-emphasis) var(--ease-standard);
  }
  /* A change waits to be seen: an accent glow inside the card. */
  .changed {
    box-shadow:
      inset 0 0 0 1.5px color-mix(in oklab, var(--accent) 70%, transparent),
      inset 0 0 28px color-mix(in oklab, var(--accent) 14%, transparent);
  }
  .body {
    display: flex;
    flex: 1;
    flex-direction: column;
    justify-content: center;
    gap: 6px;
    min-height: 0;
    padding: 4px 16px 14px;
  }
  .value {
    display: -webkit-box;
    margin: 0;
    overflow: hidden;
    font-size: clamp(16px, min(14cqh, 9cqw), 26px);
    font-weight: var(--weight-medium);
    line-height: 1.3;
    -webkit-line-clamp: 3;
    line-clamp: 3;
    -webkit-box-orient: vertical;
    overflow-wrap: anywhere;
  }
  .value.num {
    display: flex;
    align-items: center;
    gap: 6px;
    font-size: clamp(26px, min(30cqh, 18cqw), 60px);
    font-weight: 300;
    font-feature-settings: var(--font-display-features), 'tnum';
    letter-spacing: -0.03em;
    line-height: 1.05;
  }
  .dir {
    display: grid;
    place-items: center;
    width: 24px;
    height: 24px;
    border-radius: 50%;
    background: var(--surface-hover);
    color: var(--text-secondary);
  }
  .change {
    display: flex;
    flex-wrap: wrap;
    align-items: baseline;
    gap: 4px 10px;
    color: var(--accent);
    font-size: var(--text-sm);
    font-weight: var(--weight-medium);
  }
  img {
    max-width: 100%;
    max-height: 100%;
    min-height: 0;
    margin: 0 auto;
    border-radius: var(--radius-md);
    object-fit: contain;
  }
  .pic-skel {
    flex: 1;
    border-radius: var(--radius-md);
    background: var(--skeleton);
  }
  .skeleton {
    display: grid;
    gap: 10px;
    padding: 12px 16px;
  }
  .skeleton span {
    height: 22px;
    border-radius: 6px;
    background: var(--skeleton);
  }
  .skeleton span + span {
    width: 50%;
    height: 12px;
  }
  .open {
    position: absolute;
    bottom: 8px;
    inset-inline-end: 8px;
    display: grid;
    place-items: center;
    width: 26px;
    height: 26px;
    padding: 0;
    border: 0;
    border-radius: var(--radius-sm);
    background: none;
    color: var(--text-tertiary);
    opacity: 0;
    cursor: pointer;
    transition: opacity var(--motion-micro) var(--ease-standard);
  }
  :global(.frame:hover) .open,
  .open:focus-visible {
    opacity: 1;
  }
  .open:hover {
    background: var(--surface-hover);
    color: var(--text-primary);
  }
</style>
