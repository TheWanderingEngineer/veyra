<script lang="ts">
  // The reader view (PG-006): veyra://reader/?t=<token> shows a live tab's page, ?id=<item> a reading list item
  // from its offline copy (RL-003). The article is extracted here (extract.ts: Readability on an inert document,
  // then an allowlist) and shown with the reader's own typography and themes (reader.css). Reading progress of
  // saved items is kept (and synced) and the item is marked read at the end. Keys: Esc leaves the reader (or closes
  // the settings), + / - text size, T theme, F font, M read / unread, S save to the reading list.
  import { onMount, tick } from 'svelte';
  import { api } from './api';
  import { extract, type Article } from './extract';
  import {
    effectiveTheme,
    estimateMinutes,
    isArabicScript,
    LEADINGS,
    linkDisposition,
    MAX_SIZE,
    MIN_SIZE,
    minutesLabel,
    nextTheme,
    progressOf,
    READ_AT,
    resumes,
    siteOf,
    WIDTHS,
    type ArticleReply,
    type ReaderPrefs,
    type ThemeChoice,
  } from './model';
  import { DEFAULT_PREFS } from './model';

  const params = new URLSearchParams(location.search);
  const token = params.get('t') ?? '';
  const itemId = params.get('id') ?? '';
  const mac = /mac/i.test(navigator.platform);
  document.documentElement.dataset.os = mac ? 'mac' : 'win';

  let reply = $state.raw<ArticleReply | null>(null);
  let article = $state.raw<Article | null>(null);
  let failure = $state<'' | 'expired' | 'nocopy' | 'noarticle' | 'error'>('');
  let prefs = $state<ReaderPrefs>({ ...DEFAULT_PREFS });
  let systemDark = $state(matchMedia('(prefers-color-scheme: dark)').matches);
  let settingsOpen = $state(false);
  let scrolled = $state(false);
  let away = $state(false);
  let permille = $state(0);
  let read = $state(false);
  let saved = $state(false);
  let toastText = $state('');
  let body: HTMLElement | undefined = $state();
  let popEl: HTMLElement | undefined = $state();
  let aaBtn: HTMLButtonElement | undefined = $state();

  const theme = $derived(effectiveTheme(prefs.theme, systemDark));
  const arabic = $derived(!!article && isArabicScript(article.sample, article.lang));
  const minutes = $derived(article ? estimateMinutes(article.length, article.lang) : 0);
  const site = $derived(article?.siteName || reply?.site || siteOf(reply?.url ?? ''));
  const id = $derived(reply?.item?.id ?? '');
  const canSave = $derived(!!reply && !reply.private && !saved && !!token);

  // The theme and text settings live on <html> (custom properties through the CSSOM).
  $effect(() => {
    const root = document.documentElement;
    root.dataset.rt = theme;
    root.style.setProperty('--rs', `${prefs.size}px`);
    root.style.setProperty('--rm', `${WIDTHS[prefs.width] ?? WIDTHS[1]}ch`);
    root.style.setProperty('--rl', String(LEADINGS[prefs.spacing] ?? LEADINGS[1]));
  });

  let toastTimer: ReturnType<typeof setTimeout> | undefined;
  function toast(text: string): void {
    toastText = text;
    clearTimeout(toastTimer);
    toastTimer = setTimeout(() => (toastText = ''), 2200);
  }

  async function setPrefs(p: Partial<ReaderPrefs>): Promise<void> {
    prefs = { ...prefs, ...p };
    try {
      prefs = await api.setPrefs(p);
    } catch {
      /* Kept for this page only. */
    }
  }

  // ------------------------------------------------------------------ progress

  let lastSent = -1;
  let sendTimer: ReturnType<typeof setTimeout> | undefined;
  let autoRead = false;

  function sendProgress(): void {
    clearTimeout(sendTimer);
    if (!id || !saved || Math.abs(permille - lastSent) < 5) return;
    lastSent = permille;
    void api.setProgress(id, permille).catch(() => {});
  }

  let lastY = 0;
  let frame = 0;
  function onScroll(): void {
    if (frame) return;
    frame = requestAnimationFrame(() => {
      frame = 0;
      const y = scrollY;
      const doc = document.documentElement;
      permille = progressOf(y, doc.scrollHeight, innerHeight);
      scrolled = y > 24;
      // The toolbar slides away while reading down and comes back on the way up.
      if (!settingsOpen) away = y > 140 && y > lastY + 2 ? true : y < lastY - 6 ? false : away;
      lastY = y;
      clearTimeout(sendTimer);
      sendTimer = setTimeout(sendProgress, 1200);
      if (permille >= READ_AT && id && saved && !read && !autoRead) {
        autoRead = true;
        void markRead(true, false);
      }
    });
  }

  async function markRead(value: boolean, announce = true): Promise<void> {
    if (!id) return;
    read = value;
    try {
      await api.setRead(id, value);
      if (announce) toast(value ? 'Marked as read' : 'Marked as unread');
    } catch {
      read = !value;
    }
  }

  async function save(): Promise<void> {
    if (!canSave) return;
    try {
      const r = (await api.save(token)) as { id?: unknown };
      saved = true;
      if (reply && typeof r.id === 'string') reply = { ...reply, saved: true, item: { id: r.id, read: false, permille: 0, minutes, title: article?.title ?? '' } };
      toast('Saved to your reading list');
      sendProgress();
    } catch {
      toast('Could not save this page');
    }
  }

  async function exit(): Promise<void> {
    sendProgress();
    try {
      await api.exit();
    } catch {
      history.back();
    }
  }

  // ------------------------------------------------------------------ keys and links

  function onKeydown(e: KeyboardEvent): void {
    if (e.defaultPrevented || e.altKey || e.ctrlKey || e.metaKey) return;
    const t = e.target as HTMLElement;
    if (t.closest('input, textarea, [contenteditable]')) return;
    switch (e.key) {
      case 'Escape':
        e.preventDefault();
        if (settingsOpen) {
          settingsOpen = false;
          aaBtn?.focus();
        } else void exit();
        return;
      case '+':
      case '=':
        void setPrefs({ size: Math.min(MAX_SIZE, prefs.size + 1) });
        break;
      case '-':
        void setPrefs({ size: Math.max(MIN_SIZE, prefs.size - 1) });
        break;
      case 't':
      case 'T':
        void setPrefs({ theme: nextTheme(prefs.theme) });
        break;
      case 'f':
      case 'F':
        void setPrefs({ font: prefs.font === 'serif' ? 'sans' : 'serif' });
        break;
      case 'm':
      case 'M':
        if (id && saved) void markRead(!read);
        break;
      case 's':
      case 'S':
        if (canSave) void save();
        break;
      default:
        return;
    }
    e.preventDefault();
  }

  function onClick(e: MouseEvent): void {
    const a = (e.target as Element).closest?.('a[href]') as HTMLAnchorElement | null;
    if (!a) return;
    e.preventDefault();
    if (e.button > 1) return;
    sendProgress();
    void api.openLink(a.href, linkDisposition(e)).catch(() => {});
  }

  function onPointerDown(e: PointerEvent): void {
    if (settingsOpen && popEl && !popEl.contains(e.target as Node) && !aaBtn?.contains(e.target as Node)) settingsOpen = false;
  }

  // ------------------------------------------------------------------ load

  async function load(): Promise<void> {
    try {
      prefs = await api.prefs();
    } catch {
      /* Defaults. */
    }
    let r: ArticleReply;
    try {
      r = await api.article(token ? { t: token } : { id: itemId });
    } catch (err) {
      const code = (err as { code?: number }).code;
      failure = code === 404 ? 'expired' : 'error';
      return;
    }
    reply = r;
    saved = r.saved;
    read = r.item?.read ?? false;
    if (!r.html) {
      failure = 'nocopy';
      document.title = r.title || siteOf(r.url);
      return;
    }
    let a: Article | null = null;
    try {
      a = await extract(r.html, r.url, r.title);
    } catch {
      a = null;
    }
    if (!a) {
      failure = 'noarticle';
      document.title = r.title || siteOf(r.url);
      return;
    }
    article = a;
    document.title = a.title || r.title;
    await tick();
    if (body) body.replaceChildren(a.content);
    // A saved item learns its real title, excerpt and reading time from the article.
    if (r.item) {
      const m = estimateMinutes(a.length, a.lang);
      if (m !== r.item.minutes || (a.title && a.title !== r.item.title)) {
        void api
          .setInfo(r.item.id, { title: a.title, excerpt: a.excerpt, minutes: m, lang: a.lang, dir: a.dir, site: a.siteName })
          .catch(() => {});
      }
      if (resumes(r.item.permille)) {
        await tick();
        requestAnimationFrame(() => {
          const doc = document.documentElement;
          const target = ((doc.scrollHeight - innerHeight) * r.item!.permille) / 1000;
          doc.style.scrollBehavior = 'auto';
          scrollTo(0, target);
          doc.style.scrollBehavior = '';
          lastSent = r.item!.permille;
          toast('Back where you left off');
        });
      }
      if (r.item.read) autoRead = true;
    }
  }

  onMount(() => {
    const mq = matchMedia('(prefers-color-scheme: dark)');
    const onScheme = () => (systemDark = mq.matches);
    mq.addEventListener('change', onScheme);
    const onHide = () => {
      if (document.visibilityState === 'hidden') sendProgress();
    };
    document.addEventListener('visibilitychange', onHide);
    addEventListener('pagehide', sendProgress);
    // Images that cannot load (offline copy without a network, gone from the site) disappear instead of showing a
    // broken-image box.
    const onImageError = (e: Event) => {
      if (e.target instanceof HTMLImageElement) e.target.classList.add('broken');
    };
    document.addEventListener('error', onImageError, true);
    try {
      api.subscribe((event, data) => {
        if (event === 'readinglist.prefs') prefs = { ...prefs, ...(data as Partial<ReaderPrefs>) };
      });
    } catch {
      /* No live updates. */
    }
    void load();
    return () => {
      mq.removeEventListener('change', onScheme);
      document.removeEventListener('visibilitychange', onHide);
      removeEventListener('pagehide', sendProgress);
      document.removeEventListener('error', onImageError, true);
    };
  });

  const THEME_LABEL: Record<ThemeChoice, string> = { system: 'System', light: 'Light', sepia: 'Sepia', dark: 'Dark' };
  const fmtDate = (ms: number) => (ms > 0 ? new Date(ms).toLocaleDateString(undefined, { day: 'numeric', month: 'short', year: 'numeric' }) : '');
  const exitKey = 'Esc';
  const readerKey = mac ? '⌥⌘R' : 'F9';
</script>

<svelte:window onscroll={onScroll} onkeydown={onKeydown} onpointerdown={onPointerDown} />

<div class="progress" style:--p={permille / 1000} aria-hidden="true"></div>

<header class="bar" class:scrolled class:away>
  <button class="tb" type="button" onclick={exit} title="Leave reader view ({exitKey} or {readerKey})" aria-label="Leave reader view">
    <svg width="18" height="18" viewBox="0 0 24 24" aria-hidden="true"><path d="M14.5 6l-6 6 6 6" /></svg>
    <span class="label-text">Leave reader</span>
  </button>
  <span class="where">{article?.title ?? ''}</span>
  {#if reply && !reply.private && (saved || canSave)}
    {#if saved}
      {#if id}
        <button class="tb icon" class:on={read} type="button" onclick={() => markRead(!read)} aria-pressed={read} title={read ? 'Mark as unread (M)' : 'Mark as read (M)'} aria-label={read ? 'Mark as unread' : 'Mark as read'}>
          <svg width="18" height="18" viewBox="0 0 24 24" aria-hidden="true"><circle cx="12" cy="12" r="8.5" /><path d="M8.5 12.2l2.4 2.4 4.6-5" /></svg>
        </button>
      {/if}
      <span class="tb on" title="In your reading list">
        <svg class="fillable" width="18" height="18" viewBox="0 0 24 24" aria-hidden="true"><path d="M7 4.5h10a1 1 0 0 1 1 1v14l-6-3.6-6 3.6v-14a1 1 0 0 1 1-1z" /></svg>
        <span class="label-text">Saved</span>
      </span>
    {:else}
      <button class="tb" type="button" onclick={save} title="Save to reading list (S)">
        <svg width="18" height="18" viewBox="0 0 24 24" aria-hidden="true"><path d="M7 4.5h10a1 1 0 0 1 1 1v14l-6-3.6-6 3.6v-14a1 1 0 0 1 1-1zM12 8.5v5M9.5 11h5" /></svg>
        <span class="label-text">Save</span>
      </button>
    {/if}
  {/if}
  <button class="tb icon" type="button" bind:this={aaBtn} aria-expanded={settingsOpen} aria-haspopup="dialog" title="Text and theme" aria-label="Text and theme" onclick={() => (settingsOpen = !settingsOpen)}>
    <span class="aa" aria-hidden="true">Aa</span>
  </button>
</header>

{#if settingsOpen}
  <div class="pop" role="dialog" aria-label="Text and theme" bind:this={popEl}>
    <div class="themes" role="group" aria-label="Theme">
      {#each ['system', 'light', 'sepia', 'dark'] as const as t (t)}
        <button type="button" class="swatch" aria-pressed={prefs.theme === t} onclick={() => setPrefs({ theme: t })}>
          <span class="chip t-{t}"><span>Aa</span></span>
          {THEME_LABEL[t]}
        </button>
      {/each}
    </div>
    <div class="row">
      <span class="label">Font</span>
      <div class="seg" role="group" aria-label="Font">
        <button type="button" class="serif" aria-pressed={prefs.font === 'serif'} onclick={() => setPrefs({ font: 'serif' })}>Serif</button>
        <button type="button" class="sans" aria-pressed={prefs.font === 'sans'} onclick={() => setPrefs({ font: 'sans' })}>Sans</button>
      </div>
    </div>
    <div class="row">
      <span class="label">Size</span>
      <div class="size">
        <button type="button" disabled={prefs.size <= MIN_SIZE} aria-label="Smaller text" title="Smaller text (-)" onclick={() => setPrefs({ size: prefs.size - 1 })}>A<small>−</small></button>
        <output aria-live="polite">{prefs.size}</output>
        <button type="button" disabled={prefs.size >= MAX_SIZE} aria-label="Larger text" title="Larger text (+)" onclick={() => setPrefs({ size: prefs.size + 1 })}><big>A</big>+</button>
      </div>
    </div>
    <div class="row">
      <span class="label">Width</span>
      <div class="seg" role="group" aria-label="Line width">
        {#each [0, 1, 2] as w (w)}
          <button type="button" aria-pressed={prefs.width === w} aria-label={['Narrow', 'Medium', 'Wide'][w]} title={['Narrow', 'Medium', 'Wide'][w]} onclick={() => setPrefs({ width: w })}>
            <svg width="22" height="14" viewBox="0 0 22 14" aria-hidden="true"><path d={['M7 3h8M7 7h8M7 11h8', 'M5 3h12M5 7h12M5 11h12', 'M2 3h18M2 7h18M2 11h18'][w]} /></svg>
          </button>
        {/each}
      </div>
    </div>
    <div class="row">
      <span class="label">Spacing</span>
      <div class="seg" role="group" aria-label="Line spacing">
        {#each [0, 1, 2] as s (s)}
          <button type="button" aria-pressed={prefs.spacing === s} aria-label={['Compact', 'Normal', 'Airy'][s]} title={['Compact', 'Normal', 'Airy'][s]} onclick={() => setPrefs({ spacing: s })}>
            <svg width="18" height="16" viewBox="0 0 18 16" aria-hidden="true"><path d={['M3 5h12M3 8h12M3 11h12', 'M3 4h12M3 8h12M3 12h12', 'M3 2.5h12M3 8h12M3 13.5h12'][s]} /></svg>
          </button>
        {/each}
      </div>
    </div>
    <div class="row">
      <span class="label">Align</span>
      <div class="seg" role="group" aria-label="Alignment">
        <button type="button" aria-pressed={prefs.align === 'start'} onclick={() => setPrefs({ align: 'start' })}>
          <svg width="18" height="16" viewBox="0 0 18 16" aria-hidden="true"><path d={article?.dir === 'rtl' ? 'M3 3h12M7 6.5h8M3 10h12M8 13.5h7' : 'M3 3h12M3 6.5h8M3 10h12M3 13.5h7'} /></svg>
          <span>&nbsp;{article?.dir === 'rtl' ? 'Right' : 'Left'}</span>
        </button>
        <button type="button" aria-pressed={prefs.align === 'justify'} onclick={() => setPrefs({ align: 'justify' })}>
          <svg width="18" height="16" viewBox="0 0 18 16" aria-hidden="true"><path d="M3 3h12M3 6.5h12M3 10h12M3 13.5h12" /></svg>
          <span>&nbsp;Justify</span>
        </button>
      </div>
    </div>
    <p class="hint"><kbd>+</kbd> <kbd>−</kbd> size · <kbd>T</kbd> theme · <kbd>F</kbd> font{#if id}&nbsp;· <kbd>M</kbd> read{/if}{#if canSave}&nbsp;· <kbd>S</kbd> save{/if} · <kbd>Esc</kbd> leave</p>
  </div>
{/if}

<!-- svelte-ignore a11y_click_events_have_key_events, a11y_no_noninteractive_element_interactions -->
<main class="page" onclick={onClick} onauxclick={onClick}>
  {#if failure === 'expired'}
    <div class="state">
      <h1>This reader page has expired</h1>
      <p>Reader pages of open tabs are kept only while Veyra runs. Go back to the page and open the reader again.</p>
      <button class="btn primary" type="button" onclick={() => history.back()}>Go back</button>
    </div>
  {:else if failure === 'error'}
    <div class="state">
      <h1>The reader view is unavailable</h1>
      <p>Veyra could not load this article.</p>
      <button class="btn primary" type="button" onclick={() => location.reload()}>Try again</button>
    </div>
  {:else if failure === 'nocopy' || failure === 'noarticle'}
    <div class="state">
      <h1>{failure === 'nocopy' ? 'No offline copy yet' : 'No article found'}</h1>
      <p>
        {failure === 'nocopy'
          ? 'This item was saved on another device or before its page loaded here. Open the page once and Veyra keeps a copy for reading offline.'
          : 'Veyra could not find the main text of this page.'}
      </p>
      {#if reply}<button class="btn primary" type="button" onclick={() => api.openLink(reply!.url, 'current')}>Open the page</button>{/if}
    </div>
  {:else if !article}
    <div class="skeleton" aria-busy="true" aria-label="Loading the article"><i class="h"></i><i></i><i></i><i></i><i></i><i></i><i></i></div>
  {:else}
    <article class="article" class:sans={prefs.font === 'sans'} class:justify={prefs.align === 'justify'} class:arabic dir={article.dir} lang={article.lang || undefined}>
      <p class="meta">
        {#if site}<a class="site" href={reply?.url}>{site}</a><span class="dot" aria-hidden="true"></span>{/if}
        <bdi>{minutesLabel(minutes)}</bdi>
      </p>
      <h1 class="title">{article.title}</h1>
      {#if article.byline}<p class="byline">{article.byline}</p>{/if}
      {#if reply?.offline && reply.savedMs}
        <p class="saved-note">
          <svg width="13" height="13" viewBox="0 0 24 24" aria-hidden="true"><path d="M12 4v11M7.5 10.5L12 15l4.5-4.5M5 19.5h14" /></svg>
          Offline copy from {fmtDate(reply.savedMs)}
        </p>
      {/if}
      <hr class="divider" />
      <div class="body" bind:this={body}></div>
      <footer class="end">
        <span class="glyph"><svg width="20" height="20" viewBox="0 0 24 24" aria-hidden="true"><path d="M6 12.5l4 4 8-9" /></svg></span>
        {#if id && saved}
          <p>{read ? 'Finished. It is marked as read in your reading list.' : 'You reached the end.'}</p>
          <div class="actions">
            <button class="btn" type="button" onclick={() => markRead(!read)}>{read ? 'Mark as unread' : 'Mark as read'}</button>
            <a class="btn" href={reply?.url}>Open original</a>
          </div>
        {:else}
          <p>You reached the end.</p>
          <div class="actions">
            {#if canSave}<button class="btn primary" type="button" onclick={save}>Save to reading list</button>{/if}
            <a class="btn" href={reply?.url}>Open original</a>
          </div>
        {/if}
      </footer>
    </article>
  {/if}
</main>

{#if toastText}<div class="toast" role="status">{toastText}</div>{/if}
