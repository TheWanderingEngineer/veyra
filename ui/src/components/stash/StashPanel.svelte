<script lang="ts">
  // The Stash (STH-*, VAULT_SPEC §12.3): drop zone, paste, quick text input, the items with preview, time, device and
  // "Deletes in …", their actions (copy, download, open, move to Vault, delete), Clear all and the signed-out /
  // offline / empty states. One component for three places: the sidebar popover (layout "popover", inside
  // StashPopover.svelte), the vault page's Home column ("column") and its Stash view ("page"). The transport and
  // the event source are passed in, so the sidebar uses its store and the page its page bridge.
  //
  // Keyboard (listbox of items): Up/Down move, Home/End, Enter the default action, Ctrl/Cmd+C copy, Delete delete,
  // Ctrl/Cmd+V paste (anywhere in the panel outside the text field); the actions are buttons in each item's toolbar,
  // reachable with Tab. The countdowns refresh every 30 s, only while the panel is shown (PERF-014).
  import { onMount, tick } from 'svelte';
  import type { StashItem, VaultState } from '../../lib/vault-types';
  import { toast } from '../../lib/toast';
  import VIcon from './VIcon.svelte';
  import { canCopy, clearQuestion, countdown, defaultAction, liveItems, metaLine, parseStashList, parseStashStatus, serverClock } from './model';
  import { ttlLabel, ttlShort } from './format';
  import { grab, limited, sliceUpload, thumbnail, type Dropped } from './upload';

  type Call = (cmd: string, args?: Record<string, unknown>) => Promise<unknown>;
  interface Props {
    call: Call;
    /** Subscribes to bridge events; returns the unsubscribe function. */
    subscribe: (fn: (name: string, data: Record<string, unknown>) => void) => () => void;
    layout?: 'popover' | 'column' | 'page';
    onclose?: () => void;
    /** "Open Vault" (popover: a new tab; the page: its Stash view or a folder). |folderId| after "Move to Vault". */
    onopenvault?: (folderId?: string) => void;
    /** A drop that opened the popover (the footer button is a drop target). */
    initialDrop?: Dropped | null;
    /** Max items shown (the Home column shows the newest few). */
    limit?: number;
  }
  let { call, subscribe, layout = 'popover', onclose, onopenvault, initialDrop = null, limit = 1000 }: Props = $props();

  let items: StashItem[] = $state.raw([]);
  let ttl = $state(86400);
  let vstate = $state<VaultState | 'unknown'>('unknown');
  let loaded = $state(false);
  let failed = $state('');
  let now = $state(Date.now());
  let text = $state('');
  let over = $state(false);
  let confirmClear = $state(false);
  let active = $state(0);
  let listEl: HTMLElement | undefined = $state();
  const clock = serverClock();
  const uid = $props.id();

  const shown = $derived(liveItems(items, now).slice(0, limit));
  const offline = $derived(vstate === 'offline');
  const ready = $derived(vstate !== 'signed_out' && vstate !== 'unavailable' && vstate !== 'private' && vstate !== 'unknown');
  const readyCount = $derived(shown.filter((s) => s.state === 'ready').length);

  const message = (e: unknown) => {
    const m = String((e as Error)?.message ?? e);
    return (/: ([^:]+)$/.exec(m)?.[1] ?? m).trim();
  };
  const reasonOf = (e: unknown) => /\(\d+\): ([a-z_]+):/.exec(String((e as Error)?.message ?? ''))?.[1] ?? '';

  let gen = 0;
  async function load(): Promise<void> {
    const mine = ++gen;
    try {
      const [st, list] = await Promise.all([call('stash.status').then(parseStashStatus), call('stash.list').then(parseStashList)]);
      if (mine !== gen) return;
      vstate = st.state;
      clock.set(list.nowMs);
      now = clock.now();
      items = list.items;
      ttl = list.ttlSeconds;
      failed = '';
      void thumbs();
    } catch (e) {
      if (mine !== gen) return;
      const r = reasonOf(e);
      if (r === 'signed_out' || r === 'unavailable') vstate = r;
      else if (r === 'forbidden') vstate = 'private';
      else failed = message(e) || "Couldn't load the Stash.";
    } finally {
      if (mine === gen) loaded = true;
    }
  }

  let reload: ReturnType<typeof setTimeout> | undefined;
  onMount(() => {
    void load();
    const off = subscribe((name, data) => {
      if (name === 'stash.changed') {
        if (typeof data.ttlSeconds === 'number') ttl = data.ttlSeconds;
        clearTimeout(reload);
        reload = setTimeout(() => void load(), 120);
      } else if (name === 'vault.status' && typeof data.state === 'string') {
        vstate = data.state as VaultState;
      }
    });
    // Countdowns: every 30 s while the panel is visible; nothing runs while it is hidden.
    let timer: ReturnType<typeof setInterval> | undefined;
    const run = () => {
      clearInterval(timer);
      if (document.visibilityState === 'visible') timer = setInterval(() => (now = clock.now()), 30_000);
      now = clock.now();
    };
    run();
    document.addEventListener('visibilitychange', run);
    if (initialDrop) void take(initialDrop);
    return () => {
      off();
      clearTimeout(reload);
      clearInterval(timer);
      document.removeEventListener('visibilitychange', run);
    };
  });

  // ------------------------------------------------------------------ adding

  /** Image Files dropped through the slice path wait here for their item, to get a thumbnail (VAULT_SPEC §11.7). */
  const waiting: { name: string; size: number; file: File }[] = [];
  async function thumbs(): Promise<void> {
    if (!waiting.length) return;
    for (const s of items) {
      if (s.thumb || s.state !== 'ready' || !s.device.thisDevice) continue;
      const i = waiting.findIndex((w) => w.name === (s.name ?? s.title) && w.size === s.size);
      if (i < 0) continue;
      const [w] = waiting.splice(i, 1);
      const t = await thumbnail(w!.file);
      if (t) void call('stash.setThumbnail', { id: s.id, ...t }).catch(() => {});
    }
  }

  async function take(d: Dropped): Promise<void> {
    if (d.internal.length) return; // Vault items: "Move to Stash" is not a thing.
    const files = d.files.filter((f) => f.size > 0 || f.type);
    try {
      const r = (await call('stash.drop', { files: files.map((f) => ({ name: f.name, size: f.size })), hasLink: !!d.url, hasText: !!d.text })) as { accepted?: unknown };
      if (r?.accepted === true) return say(files.length ? `Stashing ${files.length === 1 ? files[0]!.name : `${files.length} files`}` : 'Stashed');
    } catch (e) {
      if (reasonOf(e) !== 'no_drop') return say(message(e), true);
    }
    // No drag data on the browser side: stream the files ourselves, links and text as items.
    if (files.length) {
      for (const f of files) if (f.type.startsWith('image/')) waiting.push({ name: f.name, size: f.size, file: f });
      const big = files.find((f) => f.size > 2 * 1024 ** 3);
      if (big) say(`${big.name} is larger than 2 GB, the Stash limit`, true);
      const results = await limited(files.filter((f) => f.size <= 2 * 1024 ** 3).map((f) => () => sliceUpload(call, { area: 'stash' }, f)));
      const bad = results.filter((r) => r.status === 'rejected').length;
      if (bad) say(`Couldn't stash ${bad} file${bad === 1 ? '' : 's'}`, true);
    }
    if (d.url) await addText(d.url);
    else if (d.text) await addText(d.text);
  }

  async function addText(t: string): Promise<void> {
    const value = t.trim();
    if (!value) return;
    try {
      await call('stash.addText', { text: value });
      void load();
    } catch (e) {
      // item_exists: the same item was already created (a retry): done.
      if (reasonOf(e) === 'item_exists') void load();
      else say(message(e), true);
    }
  }

  async function submit(e: SubmitEvent): Promise<void> {
    e.preventDefault();
    const t = text;
    text = '';
    await addText(t);
  }

  async function paste(): Promise<void> {
    try {
      const r = (await call('stash.paste')) as { kind?: unknown; queued?: unknown };
      if (r?.kind === 'none') say('Nothing to paste');
      else say(r?.kind === 'files' ? `Stashing ${Number(r.queued) || 1} file${Number(r.queued) === 1 ? '' : 's'}` : 'Stashed');
      void load();
    } catch (e) {
      say(message(e), true);
    }
  }

  const pick = () => call('stash.pick').then(() => load(), (e) => say(message(e), true));

  // ------------------------------------------------------------------ item actions

  function say(t: string, error = false): void {
    toast(t, error ? { kind: 'error' } : undefined);
  }

  async function act(s: StashItem, what: 'open' | 'copy' | 'download' | 'vault' | 'delete'): Promise<void> {
    try {
      if (what === 'open') await call('stash.open', { id: s.id });
      else if (what === 'copy') {
        const r = (await call('stash.copy', { id: s.id })) as { kind?: unknown };
        say(r?.kind === 'link' ? 'Link copied' : r?.kind === 'image' ? 'Image copied' : 'Copied');
      } else if (what === 'download') {
        await call('stash.download', { id: s.id });
        say(`Saving ${s.name ?? s.title} to Downloads`);
      } else if (what === 'vault') {
        const r = (await call('stash.toVault', { id: s.id })) as { item?: { parentId?: unknown } };
        items = items.filter((x) => x.id !== s.id);
        const folder = typeof r?.item?.parentId === 'string' ? r.item.parentId : '';
        toast('Moved to Vault', onopenvault ? { action: { label: 'Open', run: () => onopenvault(folder) } } : undefined);
      } else {
        items = items.filter((x) => x.id !== s.id);
        await call('stash.delete', { id: s.id });
        say('Deleted from the Stash');
      }
    } catch (e) {
      if (reasonOf(e) === 'not_viewable' && what === 'open') return act(s, s.kind === 'file' ? 'download' : 'copy');
      say(message(e), true);
      void load();
    }
  }

  function run(s: StashItem): void {
    const a = defaultAction(s);
    if (a !== 'none') void act(s, a);
  }

  async function clearAll(): Promise<void> {
    confirmClear = false;
    try {
      const r = (await call('stash.clear')) as { deleted?: unknown };
      const n = Number(r?.deleted) || 0;
      items = items.filter((s) => s.state !== 'ready');
      say(n === 1 ? 'Deleted 1 item' : `Deleted ${n} items`);
    } catch (e) {
      say(message(e), true);
    }
  }

  const cancelUpload = (s: StashItem) => s.transferId && call('vault.cancelTransfer', { id: s.transferId }).then(() => load(), (e) => say(message(e), true));
  const retryUpload = (s: StashItem) => s.transferId && call('vault.retryTransfer', { id: s.transferId }).then(() => load(), (e) => say(message(e), true));

  // ------------------------------------------------------------------ keyboard, drag

  const options = () => [...(listEl?.querySelectorAll<HTMLElement>('[role="option"]') ?? [])];
  async function focusOption(i: number): Promise<void> {
    active = Math.max(0, Math.min(shown.length - 1, i));
    await tick();
    options()[active]?.focus();
  }

  function onListKey(e: KeyboardEvent, s: StashItem, i: number): void {
    if (e.target !== e.currentTarget) return; // Keys on the toolbar buttons are theirs.
    const mod = e.ctrlKey || e.metaKey;
    if (e.key === 'ArrowDown' || e.key === 'ArrowUp') void focusOption(i + (e.key === 'ArrowDown' ? 1 : -1));
    else if (e.key === 'Home' || e.key === 'End') void focusOption(e.key === 'Home' ? 0 : shown.length - 1);
    else if (e.key === 'Enter') run(s);
    else if (e.key === 'Delete' || (e.key === 'Backspace' && e.metaKey)) {
      void act(s, 'delete');
      void focusOption(i);
    } else if (mod && e.key.toLowerCase() === 'c' && canCopy(s)) void act(s, 'copy');
    else return;
    e.preventDefault();
  }

  function onPanelKey(e: KeyboardEvent): void {
    const inField = e.target instanceof HTMLInputElement || e.target instanceof HTMLTextAreaElement;
    if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === 'v' && !inField && ready) {
      e.preventDefault();
      void paste();
    }
  }

  function onDragOver(e: DragEvent): void {
    const types = e.dataTransfer?.types ?? [];
    if (!ready || types.includes('application/x-veyra-vault')) return;
    if (!types.includes('Files') && !types.includes('text/uri-list') && !types.includes('text/plain')) return;
    e.preventDefault();
    e.stopPropagation();
    if (e.dataTransfer) e.dataTransfer.dropEffect = 'copy';
    over = true;
  }
  function onDragLeave(e: DragEvent): void {
    if (!(e.relatedTarget instanceof Node && (e.currentTarget as Node).contains(e.relatedTarget))) over = false;
  }
  function onDrop(e: DragEvent): void {
    if (!ready || e.dataTransfer?.types.includes('application/x-veyra-vault')) return;
    e.preventDefault();
    e.stopPropagation();
    over = false;
    // The DataTransfer empties when this event ends: read it now.
    void take(grab(e.dataTransfer));
  }

  const kindIcon = (s: StashItem) => (s.kind === 'image' ? 'image' : s.kind === 'link' ? 'link' : s.kind === 'text' ? 'text' : s.mime === 'application/pdf' ? 'document' : 'file');
  const actionLabel = (s: StashItem) => ({ open: s.kind === 'link' ? 'Open link' : 'Open', copy: 'Copy', download: 'Download', none: '' })[defaultAction(s)];
</script>

<!-- svelte-ignore a11y_no_static_element_interactions -->
<div
  class="stash {layout}"
  class:over
  ondragover={onDragOver}
  ondragleave={onDragLeave}
  ondrop={onDrop}
  onkeydown={onPanelKey}
>
  {#if layout !== 'page'}
    <div class="head">
      <h2 id="{uid}-t">Stash{#if readyCount}<span class="count">&nbsp;· {readyCount}</span>{/if}</h2>
      {#if ready}
        <button class="ttl" type="button" title="Change how long items stay (Settings)" onclick={() => call('vault.openSettings').catch(() => {})}>
          Deletes after {layout === 'popover' ? ttlShort(ttl) : ttlLabel(ttl)}
        </button>
      {/if}
      {#if layout === 'popover'}
        {#if onopenvault}
          <button class="ib" type="button" aria-label="Open Vault" title="Open Vault" onclick={() => onopenvault()}><VIcon name="open" /></button>
        {/if}
        <button class="ib" type="button" aria-label="Close" title="Close (Esc)" onclick={() => onclose?.()}><VIcon name="close" /></button>
      {/if}
    </div>
  {/if}

  {#if vstate === 'signed_out' || vstate === 'unavailable' || vstate === 'private'}
    <div class="hero">
      <span class="mark" aria-hidden="true"><VIcon name="stash" size={22} /></span>
      <p class="title">
        {vstate === 'signed_out' ? 'Stash uses your Veyra Sync account' : vstate === 'private' ? "Stash isn't available in private windows" : "Your server doesn't have the Vault yet"}
      </p>
      <p class="text">
        {vstate === 'signed_out'
          ? 'Sign in to Sync to move things between your devices.'
          : vstate === 'private'
            ? 'Open a normal window to use it.'
            : 'Update veyra-sync to 0.3.0 or newer.'}
      </p>
      {#if vstate === 'signed_out'}
        <button class="btn primary" type="button" onclick={() => call('vault.openSettings').catch(() => {})}>Open Sync settings</button>
      {/if}
    </div>
  {:else if failed && !items.length}
    <div class="hero">
      <p class="title">Couldn't load the Stash</p>
      <p class="text">{failed}</p>
      <button class="btn" type="button" onclick={() => void load()}>Try again</button>
    </div>
  {:else}
    {#if offline}
      <p class="banner" role="status"><VIcon name="cloud" size={14} /> Offline — new items wait for the server.</p>
    {/if}
    <div class="drop" class:big={loaded && !shown.length}>
      {#if loaded && !shown.length}
        <span class="mark" aria-hidden="true"><VIcon name="stash" size={22} /></span>
        <p class="title">{over ? 'Drop to stash' : 'Drop or paste anything'}</p>
        <p class="text">Stash things here to get them on your other devices. Items are deleted after {ttlLabel(ttl)}.</p>
      {:else}
        <p class="drop-text">{over ? 'Drop to stash' : 'Drop or paste anything'}</p>
      {/if}
      <span class="drop-actions">
        <button class="ib" type="button" aria-label="Choose files to stash" title="Choose files" onclick={pick}><VIcon name="plus" /></button>
        <button class="ib" type="button" aria-label="Paste into the Stash" title="Paste ({navigator.platform.startsWith('Mac') ? '⌘' : 'Ctrl+'}V)" onclick={paste}><VIcon name="paste" /></button>
      </span>
    </div>
    <form class="quick" onsubmit={submit}>
      <input type="text" bind:value={text} placeholder="Type a note or link…" aria-label="Stash a note or link" maxlength="65536" autocomplete="off" spellcheck="false" />
      <button class="ib" type="submit" aria-label="Stash it" title="Stash (Enter)" disabled={!text.trim()}><VIcon name="send" size={14} /></button>
    </form>

    {#if shown.length}
      <ul class="slist" role="listbox" aria-labelledby={layout === 'page' ? undefined : `${uid}-t`} aria-label={layout === 'page' ? 'Stash items' : undefined} bind:this={listEl}>
        {#each shown as s, i (s.id)}
          {@const cd = countdown(s, now)}
          {@const a = defaultAction(s)}
          <li
            class="item"
            class:busy={s.state === 'uploading'}
            role="option"
            aria-selected={i === active}
            tabindex={i === active ? 0 : -1}
            title={a === 'none' ? s.title : `${actionLabel(s)}: ${s.title}`}
            onclick={(e) => !(e.target as Element).closest('button') && run(s)}
            onkeydown={(e) => onListKey(e, s, i)}
            onfocus={() => (active = i)}
          >
            <span class="thumb" class:img={!!s.thumb}>
              {#if s.thumb}
                <img src={s.thumb} alt="" loading="lazy" decoding="async" draggable="false" />
              {:else}
                <VIcon name={kindIcon(s)} size={layout === 'page' ? 20 : 18} />
              {/if}
            </span>
            <span class="body">
              <span class="name">{s.kind === 'text' ? `“${s.title}”` : s.title}</span>
              {#if s.state === 'uploading'}
                <span class="meta">
                  <span class="bar" aria-hidden="true"><span style:width="{Math.round((s.progress ?? 0) * 100)}%"></span></span>
                  {Math.round((s.progress ?? 0) * 100)} %
                </span>
              {:else if s.state === 'failed'}
                <span class="meta warn">Upload failed</span>
              {:else if s.state === 'pending'}
                <span class="meta">Waiting for the server</span>
              {:else}
                <span class="meta"><span class="ml">{metaLine(s, now)}</span>{#if cd}<span class="cd" class:soon={cd.soon}> · {cd.text}</span>{/if}</span>
              {/if}
            </span>
            <span class="tools" role="toolbar" aria-label="Actions for {s.title}">
              {#if s.state === 'uploading'}
                <button class="ib" type="button" aria-label="Cancel upload" title="Cancel" onclick={() => cancelUpload(s)}><VIcon name="close" /></button>
              {:else if s.state === 'failed'}
                <button class="ib" type="button" aria-label="Retry upload" title="Retry" onclick={() => retryUpload(s)}><VIcon name="restore" /></button>
              {:else}
                {#if canCopy(s)}
                  <button class="ib" type="button" aria-label="Copy" title="Copy" onclick={() => act(s, 'copy')}><VIcon name="copy" /></button>
                {/if}
                {#if s.kind === 'image' || s.kind === 'file'}
                  <button class="ib" type="button" aria-label="Download" title="Download" disabled={offline} onclick={() => act(s, 'download')}><VIcon name="download" /></button>
                {/if}
                {#if s.kind === 'link' || s.viewable}
                  <button class="ib" type="button" aria-label="Open in a new tab" title="Open" disabled={offline && s.kind !== 'link'} onclick={() => act(s, 'open')}><VIcon name="open" /></button>
                {/if}
                <button class="ib" type="button" aria-label="Move to Vault" title="Move to Vault" disabled={offline} onclick={() => act(s, 'vault')}><VIcon name="vault" /></button>
                <button class="ib" type="button" aria-label="Delete" title="Delete (Del)" onclick={() => act(s, 'delete')}><VIcon name="trash" /></button>
              {/if}
            </span>
          </li>
        {/each}
      </ul>
    {:else if !loaded}
      <ul class="slist" aria-hidden="true">
        {#each [0, 1, 2] as k (k)}<li class="item skel"><span class="thumb"></span><span class="body"><span class="sk w1"></span><span class="sk w2"></span></span></li>{/each}
      </ul>
    {/if}

    {#if readyCount && layout !== 'column'}
      <div class="foot">
        {#if confirmClear}
          <span class="ask" role="alert">{clearQuestion(readyCount)}</span>
          <button class="btn danger small" type="button" onclick={clearAll}>Delete</button>
          <button class="btn small" type="button" onclick={() => (confirmClear = false)}>Cancel</button>
        {:else}
          <button class="link" type="button" onclick={() => (confirmClear = true)}>Clear all</button>
          {#if onopenvault && layout === 'popover'}<button class="link" type="button" onclick={() => onopenvault()}>Open Vault</button>{/if}
        {/if}
      </div>
    {/if}
  {/if}
</div>

<style>
  .stash {
    --row: 52px;
    display: flex;
    flex-direction: column;
    min-height: 0;
    color: var(--text-primary);
    font-size: var(--text-md);
  }
  .stash.page {
    --row: 64px;
    font-size: var(--text-base);
  }
  .head {
    display: flex;
    align-items: center;
    gap: 2px;
    padding: var(--space-2) 6px var(--space-2) var(--space-3);
  }
  .column .head {
    padding: 0 0 var(--space-2);
    flex-wrap: wrap;
  }
  h2 {
    margin: 0;
    font-size: var(--text-base);
    font-weight: var(--weight-semibold);
    letter-spacing: -0.005em;
    white-space: nowrap;
  }
  .column h2 {
    font-size: var(--text-lg);
  }
  /* No TTL chip (signed out, unavailable): the buttons still sit at the end. */
  .head h2 + .ib {
    margin-left: auto;
  }
  .count {
    color: var(--text-secondary);
    font-weight: var(--weight-regular);
  }
  .ttl {
    margin-left: auto;
    padding: 2px var(--space-2);
    border: 0;
    border-radius: var(--radius-full);
    background: none;
    color: var(--text-secondary);
    font: inherit;
    font-size: var(--text-xs);
    white-space: nowrap;
    cursor: pointer;
  }
  .column .ttl {
    margin-left: 0;
    padding-left: 0;
    flex-basis: 100%;
    text-align: left;
  }
  .ttl:hover {
    color: var(--text-primary);
    background: var(--surface-hover);
  }
  .ib {
    display: inline-grid;
    place-items: center;
    flex: none;
    width: 28px;
    height: 28px;
    padding: 0;
    border: 0;
    border-radius: var(--radius-md);
    background: none;
    color: var(--text-secondary);
    cursor: pointer;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      color var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  .ib:hover:not(:disabled) {
    background: var(--surface-hover);
    color: var(--text-primary);
    transition-duration: var(--motion-instant);
  }
  .ib:active:not(:disabled) {
    background: var(--surface-pressed);
    scale: 0.92;
  }
  .ib:disabled {
    color: var(--text-disabled);
    cursor: default;
  }

  .drop {
    position: relative;
    display: flex;
    align-items: center;
    gap: var(--space-2);
    margin: 0 var(--space-2) var(--space-2);
    padding: var(--space-2) var(--space-1) var(--space-2) var(--space-3);
    border: 1.5px dashed var(--border-strong);
    border-radius: var(--radius-md);
    color: var(--text-secondary);
    transition:
      border-color var(--motion-standard) var(--ease-standard),
      background-color var(--motion-standard) var(--ease-standard);
  }
  .column .drop,
  .page .drop {
    margin: 0 0 var(--space-3);
  }
  .drop.big {
    flex-direction: column;
    gap: var(--space-2);
    padding: var(--space-5) var(--space-4);
    text-align: center;
  }
  .over .drop {
    border-color: var(--accent);
    background: color-mix(in oklab, var(--accent) 9%, transparent);
    color: var(--accent);
  }
  .drop-text {
    flex: 1;
    margin: 0;
    font-size: var(--text-sm);
  }
  .drop-actions {
    display: flex;
    gap: 2px;
  }
  .mark {
    display: grid;
    place-items: center;
    width: 44px;
    height: 44px;
    border-radius: var(--radius-full);
    background: var(--accent-soft);
    color: var(--accent);
  }
  .title {
    margin: 0;
    color: var(--text-primary);
    font-weight: var(--weight-semibold);
  }
  .text {
    margin: 0;
    font-size: var(--text-sm);
    line-height: 1.45;
    max-width: 34ch;
  }

  .quick {
    display: flex;
    align-items: center;
    gap: 2px;
    margin: 0 var(--space-2) var(--space-2);
    padding: 0 2px 0 var(--space-3);
    border-radius: var(--radius-md);
    background: var(--surface-hover);
    box-shadow: inset 0 0 0 var(--border-w) var(--border);
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      box-shadow var(--motion-micro) var(--ease-standard);
  }
  .column .quick,
  .page .quick {
    margin: 0 0 var(--space-3);
  }
  .quick:focus-within {
    background: var(--surface);
    box-shadow:
      inset 0 0 0 1.5px var(--focus-ring),
      0 0 0 3px color-mix(in oklab, var(--focus-ring) 24%, transparent);
  }
  .quick input {
    flex: 1;
    min-width: 0;
    height: 30px;
    border: 0;
    outline: none;
    background: transparent;
    color: var(--text-primary);
    font: inherit;
    font-size: var(--text-sm);
  }
  .quick input::placeholder {
    color: var(--text-secondary);
  }

  .banner {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    margin: 0 var(--space-2) var(--space-2);
    padding: var(--space-1) var(--space-2);
    border-radius: var(--radius-md);
    background: var(--skeleton);
    color: var(--text-secondary);
    font-size: var(--text-xs);
  }

  .slist {
    flex: 1;
    min-height: 0;
    margin: 0;
    padding: 0 var(--space-1) var(--space-1);
    list-style: none;
    overflow-y: auto;
    overscroll-behavior: contain;
  }
  .column .slist,
  .page .slist {
    padding: 0;
    overflow: visible;
  }
  .item {
    position: relative;
    display: flex;
    align-items: center;
    gap: var(--space-3);
    min-height: var(--row);
    padding: var(--space-1) var(--space-2);
    border-radius: var(--radius-md);
    cursor: default;
    transition: background-color var(--motion-micro) var(--ease-standard);
  }
  .page .item,
  .column .item {
    padding: var(--space-2);
  }
  .page .item + .item {
    margin-top: 2px;
  }
  .item:hover,
  .item:focus-within {
    background: var(--surface-hover);
    transition-duration: var(--motion-instant);
  }
  .item:focus-visible {
    outline: var(--focus-w) solid var(--focus-ring);
    outline-offset: -2px;
  }
  .thumb {
    display: grid;
    place-items: center;
    flex: none;
    width: 40px;
    height: 40px;
    border-radius: var(--radius-md);
    background: var(--skeleton);
    box-shadow: inset 0 0 0 var(--border-w) var(--border);
    color: var(--text-secondary);
    overflow: hidden;
  }
  .page .thumb {
    width: 48px;
    height: 48px;
  }
  .thumb img {
    width: 100%;
    height: 100%;
    object-fit: cover;
  }
  .body {
    display: flex;
    flex: 1;
    flex-direction: column;
    gap: 2px;
    min-width: 0;
  }
  .name,
  .meta {
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .name {
    font-weight: var(--weight-medium);
  }
  .meta {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    color: var(--text-secondary);
    font-size: var(--text-xs);
    font-variant-numeric: tabular-nums;
  }
  .ml {
    overflow: hidden;
    text-overflow: ellipsis;
  }
  .cd {
    flex: none;
    margin-left: calc(-1 * var(--space-2));
  }
  .cd.soon,
  .warn {
    color: var(--warning);
  }
  .bar {
    position: relative;
    flex: 1;
    max-width: 120px;
    height: 4px;
    border-radius: var(--radius-full);
    background: var(--skeleton);
    overflow: hidden;
  }
  .bar span {
    position: absolute;
    inset: 0 auto 0 0;
    border-radius: inherit;
    background: var(--accent);
    transition: width var(--motion-standard) var(--ease-standard);
  }
  /* The toolbar shows on hover / focus, over the end of the row (narrow popovers have no room for a column). */
  .tools {
    position: absolute;
    top: 50%;
    right: var(--space-1);
    display: flex;
    gap: 0;
    padding-left: var(--space-5);
    border-radius: var(--radius-md);
    background: linear-gradient(90deg, transparent, var(--bg-row, var(--surface)) var(--space-5));
    opacity: 0;
    transform: translateY(-50%);
    pointer-events: none;
    transition: opacity var(--motion-micro) var(--ease-standard);
  }
  .item:hover .tools,
  .item:focus-within .tools {
    opacity: 1;
    pointer-events: auto;
  }
  .page .tools {
    position: static;
    padding: 0;
    background: none;
    opacity: 0.001;
    transform: none;
  }
  .page .item:hover .tools,
  .page .item:focus-within .tools {
    opacity: 1;
  }
  /* The toolbar fades into the hovered row: the sheet's color under the hover wash. */
  .popover .item {
    --bg-row: color-mix(in srgb, var(--glass, var(--surface-raised)) 94.5%, var(--text-primary));
  }
  .busy .tools {
    opacity: 1;
    pointer-events: auto;
  }

  /* Stepped like every endless indicator of the sidebar (PERF-006): it draws only when the value changes. */
  .skel .thumb,
  .sk {
    animation: pulse 1.4s steps(6) infinite;
  }
  .sk {
    display: block;
    height: 10px;
    border-radius: var(--radius-full);
    background: var(--skeleton);
  }
  .w1 {
    width: 60%;
  }
  .w2 {
    width: 40%;
  }
  @keyframes pulse {
    50% {
      opacity: 0.5;
    }
  }

  .foot {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    min-height: 40px;
    padding: 6px var(--space-3);
    border-top: var(--border-w) solid var(--border);
  }
  .page .foot {
    margin-top: var(--space-3);
    padding: var(--space-3) 0 0;
  }
  .foot .link:last-child:not(:first-child) {
    margin-left: auto;
  }
  .ask {
    flex: 1;
    font-size: var(--text-sm);
  }
  .link {
    padding: 2px 0;
    border: 0;
    background: none;
    color: var(--accent);
    font: inherit;
    font-size: var(--text-sm);
    cursor: pointer;
  }
  .link:hover {
    text-decoration: underline;
  }
  .btn {
    height: 30px;
    padding: 0 var(--space-3);
    border: var(--border-w) solid var(--border-strong);
    border-radius: var(--radius-md);
    background: var(--surface);
    color: var(--text-primary);
    font: inherit;
    font-size: var(--text-sm);
    white-space: nowrap;
    cursor: pointer;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  .btn.small {
    height: 26px;
    padding: 0 var(--space-2);
  }
  .btn:hover {
    background: var(--surface-hover);
  }
  .btn.primary,
  .btn.danger {
    border-color: transparent;
    background: var(--accent);
    color: var(--accent-text);
    font-weight: var(--weight-medium);
  }
  .btn.danger {
    background: var(--danger);
    color: light-dark(#fff, #2a0a07);
  }
  .btn:is(.primary, .danger):hover {
    filter: brightness(1.08);
  }
  .btn:active {
    scale: 0.97;
  }
  .hero {
    display: flex;
    flex-direction: column;
    align-items: center;
    gap: var(--space-2);
    padding: var(--space-5) var(--space-4) var(--space-6);
    color: var(--text-secondary);
    text-align: center;
  }
  @media (prefers-reduced-motion: reduce) {
    .skel .thumb,
    .sk {
      animation: none;
    }
  }
  @media (forced-colors: active) {
    .item:hover,
    .item:focus-within,
    .item[aria-selected='true'] {
      outline: 1px solid Highlight;
    }
    .tools {
      background: Canvas;
    }
    .bar span {
      background: Highlight;
    }
  }
</style>
