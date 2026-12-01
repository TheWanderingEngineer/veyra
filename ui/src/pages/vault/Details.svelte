<script lang="ts">
  // The details pane / Properties (VAULT_SPEC §12.1; i, Alt+Enter, "Properties" in the menu), a lazy chunk: a
  // preview (image, video poster, note text, link card), the name (click to rename), kind and size, Added and
  // Modified (date, time, device), the original file date, the location (click to open), "Stored on server" (with
  // padding, verified), tags (edit), versions (time, device, size; Download, Restore). Several selected: their count,
  // size and the shared actions.
  import type { Properties, VaultItem, VersionInfo } from '../../lib/vault-types';
  import VIcon from '../../components/stash/VIcon.svelte';
  import { bytes, fullDate, ago } from '../../components/stash/format';
  import Thumb from './Thumb.svelte';
  import { ops as api } from './api2';
  import { errorText, hostOf, kindLabel, nameProblem, reasonOf } from './model';
  import { fail, load, openFolder, say, setPrefs, vault } from './store.svelte';
  import { download, open, trash } from './ops';

  let props: Properties | null = $state.raw(null);
  let item: VaultItem | null = $state.raw(null);
  let versions: VersionInfo[] | null = $state.raw(null);
  let versionsNote = $state('');
  let note = $state('');
  let editing = $state(false);
  let draft = $state('');
  let renameError = $state('');

  const sel = $derived(vault.selected);
  const one = $derived(sel.length === 1 ? sel[0]! : null);
  const total = $derived(sel.reduce((n, i) => n + (i.kind === 'file' ? i.size : 0), 0));

  let timer: ReturnType<typeof setTimeout> | undefined;
  let gen = 0;
  $effect(() => {
    const it = one;
    const key = it ? `${it.id}:${it.version}` : '';
    void key;
    clearTimeout(timer);
    editing = false;
    renameError = '';
    if (!it) {
      props = null;
      item = null;
      versions = null;
      return;
    }
    item = it;
    const mine = ++gen;
    timer = setTimeout(async () => {
      try {
        const g = await api.get(it.id);
        if (mine !== gen) return;
        item = g.item;
        props = g.properties;
      } catch (e) {
        if (mine === gen && reasonOf(e) !== 'not_found') fail(e);
      }
      versions = null;
      versionsNote = '';
      if (it.kind === 'file' && it.versions > 0) {
        try {
          const v = await api.versions(it.id);
          if (mine === gen) versions = v;
        } catch (e) {
          if (mine === gen) versionsNote = reasonOf(e) === 'offline' ? 'Earlier versions need the server.' : errorText(e);
        }
      }
      note = '';
      if (it.kind === 'note') {
        try {
          const n = await api.note(it.id);
          if (mine === gen) note = n.text;
        } catch {
          if (mine === gen) note = it.notePreview ?? '';
        }
      }
    }, 80);
  });

  function startRename(): void {
    if (!item || vault.inTrash) return;
    draft = item.name;
    editing = true;
  }
  async function saveName(): Promise<void> {
    if (!item || !editing) return;
    const name = draft.trim();
    if (name === item.name || !name) return void (editing = false);
    const p = nameProblem(name);
    if (p) return void (renameError = p);
    try {
      item = await api.rename(item.id, name);
      editing = false;
      renameError = '';
      say(`Renamed to ${name}`);
    } catch (e) {
      renameError = errorText(e);
    }
  }
  async function restoreVersion(v: VersionInfo): Promise<void> {
    if (!item) return;
    try {
      await api.restoreVersion(item.id, v.version);
      say(`Version from ${fullDate(v.replacedMs)} restored; the current one is kept as a version`);
      void load(true);
    } catch (e) {
      fail(e);
    }
  }
  const tags = (items: VaultItem[]) => void import('./actions').then((m) => m.runMenu('tags', items));
  const moveTo = (items: VaultItem[]) => void import('./actions').then((m) => m.runMenu('move', items));
  const dev = (d: { name: string; thisDevice: boolean }) => (d.thisDevice ? `${d.name} (this device)` : d.name);
</script>

<aside class="pane" aria-label="Details">
  <div class="ph">
    <h2>Details</h2>
    <button class="ib" type="button" aria-label="Close details" title="Close (i)" onclick={() => setPrefs({ details: false })}><VIcon name="close" /></button>
  </div>

  {#if one && item}
    <div class="preview">
      {#if item.kind === 'note'}
        <div class="notetext selectable">{note || item.notePreview || 'Empty note'}</div>
      {:else if item.kind === 'link'}
        <div class="linkprev"><VIcon name="link" size={28} /><span>{item.url ? hostOf(item.url) : ''}</span></div>
      {:else}
        <Thumb {item} />
      {/if}
    </div>

    {#if editing}
      <input
        class="field nameedit"
        bind:value={draft}
        aria-label="Name"
        aria-invalid={!!renameError}
        onkeydown={(e) => {
          if (e.key === 'Enter') void saveName();
          else if (e.key === 'Escape') {
            e.stopPropagation();
            editing = false;
          }
        }}
        onblur={saveName}
        {@attach (n) => n.select()}
      />
      {#if renameError}<p class="err" role="alert">{renameError}</p>{/if}
    {:else}
      <button class="name" type="button" title={vault.inTrash ? item.name : 'Rename'} onclick={startRename}>{item.name}</button>
    {/if}
    <p class="kind">{kindLabel(item)}{item.kind === 'file' ? ` · ${bytes(item.size)}` : item.kind === 'folder' ? ` · ${item.childCount} items · ${bytes(item.size)}` : ''}</p>

    <div class="acts">
      {#if item.kind === 'folder'}
        <button class="button small" type="button" onclick={() => open(item!)}><VIcon name="folder" size={14} />Open</button>
      {:else if item.kind === 'note'}
        <button class="button small" type="button" onclick={() => (vault.editing = item!.id)}><VIcon name="edit" size={14} />Edit</button>
      {:else if (item.viewable || item.kind === 'link') && item.state !== 'damaged'}
        <button class="button small" type="button" onclick={() => open(item!)}><VIcon name="open" size={14} />Open</button>
      {/if}
      {#if item.kind === 'file' && item.state !== 'damaged'}
        <button class="button small" type="button" onclick={() => download([item!.id])}><VIcon name="download" size={14} />Download</button>
      {/if}
    </div>

    <dl class="props">
      <dt>Added</dt>
      <dd>{fullDate(props?.addedMs ?? item.createdMs)}<span class="dv">{dev(props?.addedBy ?? item.addedBy)}</span></dd>
      <dt>Modified</dt>
      <dd>{fullDate(props?.modifiedMs ?? item.modifiedMs)}<span class="dv">{dev(props?.changedBy ?? item.changedBy)}</span></dd>
      {#if props?.fileModifiedMs}
        <dt>Original file date</dt>
        <dd>{fullDate(props.fileModifiedMs)}</dd>
      {/if}
      {#if props?.location.length}
        <dt>Location</dt>
        <dd class="loc">
          {#each props.location as c, i (c.id)}
            {#if i}<VIcon name="chevron" size={10} />{/if}<button type="button" class="link" onclick={() => openFolder(c.id)}>{i === 0 ? 'Vault' : c.name}</button>
          {/each}
        </dd>
      {/if}
      {#if item.url}
        <dt>Address</dt>
        <dd class="selectable url">{item.url}</dd>
      {/if}
      {#if props && props.storedBytes > 0}
        <dt>Stored on server</dt>
        <dd>
          {bytes(props.storedBytes)} encrypted{#if props.verified}<span class="ok"><VIcon name="shield" size={13} />Verified on this device</span>{/if}
          {#if props.contentHash}<span class="dv mono" title="Start of the content hash (BLAKE2b)">{props.contentHash}</span>{/if}
        </dd>
      {/if}
      {#if item.trashedMs}
        <dt>In the Trash since</dt>
        <dd>{fullDate(item.trashedMs)}</dd>
      {/if}
    </dl>

    <div class="block">
      <div class="bh"><h3>Tags</h3>{#if !vault.inTrash}<button class="link" type="button" onclick={() => tags([item!])}>Edit</button>{/if}</div>
      {#if item.tags.length}
        <div class="tagset">{#each item.tags as t (t)}<span class="tag">#{t}</span>{/each}</div>
      {:else}
        <p class="muted">No tags</p>
      {/if}
    </div>

    {#if item.kind === 'file'}
      <div class="block">
        <div class="bh"><h3>Versions</h3></div>
        {#if versionsNote}
          <p class="muted">{versionsNote}</p>
        {:else if item.versions === 0}
          <p class="muted">No earlier versions. Replacing the file keeps the old one here for 30 days.</p>
        {:else if !versions}
          <p class="muted">{item.versions} earlier version{item.versions === 1 ? '' : 's'}…</p>
        {:else}
          <ul class="vers">
            {#each versions as v (v.version)}
              <li>
                <span class="vt1">{ago(v.replacedMs, Date.now())}<span class="dv">{dev(v.by)} · {bytes(v.size)}</span></span>
                <button class="ib" type="button" aria-label="Download this version" title="Download" onclick={() => api.downloadVersion(item!.id, v.version).then(() => say('Downloading the earlier version'), fail)}><VIcon name="download" size={15} /></button>
                <button class="ib" type="button" aria-label="Restore this version" title="Restore" onclick={() => restoreVersion(v)}><VIcon name="restore" size={15} /></button>
              </li>
            {/each}
          </ul>
        {/if}
      </div>
    {/if}
  {:else if sel.length > 1}
    <div class="many">
      <span class="stack" aria-hidden="true"><VIcon name="copy" size={26} /></span>
      <p class="name">{sel.length} items selected</p>
      <p class="kind">{total ? `${bytes(total)} in files` : ''}</p>
      {#if !vault.inTrash}
        <div class="acts col">
          {#if sel.some((i) => i.kind === 'file')}<button class="button small" type="button" onclick={() => download(sel.filter((i) => i.kind === 'file').map((i) => i.id))}><VIcon name="download" size={14} />Download</button>{/if}
          <button class="button small" type="button" onclick={() => moveTo(sel)}><VIcon name="move" size={14} />Move to…</button>
          <button class="button small" type="button" onclick={() => tags(sel)}><VIcon name="tag" size={14} />Tags…</button>
          <button class="button small" type="button" onclick={() => trash(sel)}><VIcon name="trash" size={14} />Move to Trash</button>
        </div>
      {/if}
    </div>
  {:else}
    <div class="many">
      <span class="stack" aria-hidden="true"><VIcon name="info" size={24} /></span>
      <p class="muted">Select an item to see when it was added and changed, by which device, its tags and earlier versions.</p>
    </div>
  {/if}
</aside>

<style>
  /* A sheet beside the items, lifted off the window; it slides in from the right. */
  .pane {
    display: flex;
    flex-direction: column;
    gap: var(--space-3);
    min-width: 0;
    height: calc(100% - 16px);
    margin: var(--space-2) var(--space-2) var(--space-2) 0;
    padding: var(--space-2) var(--space-4) var(--space-6);
    border-radius: var(--radius-xl);
    background: var(--surface);
    box-shadow: var(--sheet-shadow), 0 8px 24px -14px light-dark(rgb(19 18 26 / 0.18), rgb(0 0 0 / 0.5));
    overflow-y: auto;
    scrollbar-width: thin;
    animation: slide var(--motion-emphasis) var(--ease-glide);
  }
  @keyframes slide {
    from {
      opacity: 0;
      translate: 16px 0;
    }
  }
  .ph {
    display: flex;
    align-items: center;
    justify-content: space-between;
    min-height: 40px;
    margin-right: -8px;
  }
  h2,
  h3 {
    margin: 0;
    color: var(--text-secondary);
    font-size: var(--text-sm);
    font-weight: var(--weight-medium);
  }
  .preview {
    border-radius: var(--radius-lg);
    overflow: hidden;
    box-shadow: inset 0 0 0 var(--border-w) var(--border);
  }
  .notetext {
    max-height: 260px;
    padding: var(--space-3) var(--space-4);
    overflow: auto;
    background: color-mix(in oklab, var(--mono-3-bg) 40%, var(--surface));
    font-size: var(--text-sm);
    line-height: 1.55;
    white-space: pre-wrap;
  }
  .linkprev {
    display: flex;
    flex-direction: column;
    align-items: center;
    justify-content: center;
    gap: var(--space-2);
    aspect-ratio: 16 / 9;
    background: var(--mono-1-bg);
    color: var(--mono-1-fg);
    font-weight: var(--weight-medium);
  }
  .name {
    margin: var(--space-1) 0 0 -6px;
    padding: 2px 6px;
    border: 0;
    border-radius: var(--radius-sm);
    background: none;
    color: var(--text-primary);
    font-size: var(--text-xl);
    font-weight: var(--weight-semibold);
    letter-spacing: -0.01em;
    line-height: 1.3;
    text-align: left;
    overflow-wrap: anywhere;
    cursor: text;
    transition: background-color var(--motion-micro) var(--ease-out);
  }
  .name:hover {
    background: var(--surface-hover);
    transition-duration: var(--motion-instant);
  }
  .nameedit {
    width: 100%;
    font-weight: var(--weight-semibold);
  }
  .kind {
    margin: calc(-1 * var(--space-2)) 0 0;
    color: var(--text-secondary);
    font-size: var(--text-sm);
    font-variant-numeric: tabular-nums;
  }
  .acts {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-2);
  }
  .acts.col {
    flex-direction: column;
    align-items: stretch;
  }
  .props {
    display: grid;
    gap: 2px;
    margin: 0;
    padding: var(--space-3) 0;
    border-block: var(--border-w) solid var(--border);
  }
  dt {
    margin-top: var(--space-2);
    color: var(--text-secondary);
    font-size: var(--text-xs);
    font-weight: var(--weight-medium);
  }
  dt:first-child {
    margin-top: 0;
  }
  dd {
    display: flex;
    flex-direction: column;
    margin: 0;
    font-size: var(--text-md);
    font-variant-numeric: tabular-nums;
  }
  .dv {
    color: var(--text-secondary);
    font-size: var(--text-xs);
  }
  .mono {
    font-family: var(--font-mono);
  }
  .url {
    overflow-wrap: anywhere;
  }
  .loc {
    flex-direction: row;
    flex-wrap: wrap;
    align-items: center;
    gap: 2px;
    color: var(--text-secondary);
  }
  .ok {
    display: inline-flex;
    align-items: center;
    gap: 4px;
    color: var(--success);
    font-size: var(--text-xs);
  }
  .block {
    display: flex;
    flex-direction: column;
    gap: var(--space-2);
  }
  .bh {
    display: flex;
    align-items: center;
    justify-content: space-between;
  }
  .bh .link {
    font-size: var(--text-sm);
  }
  .tagset {
    display: flex;
    flex-wrap: wrap;
    gap: 4px;
  }
  .muted {
    margin: 0;
    color: var(--text-secondary);
    font-size: var(--text-sm);
    line-height: 1.5;
  }
  .vers {
    margin: 0 -8px;
    padding: 0;
    list-style: none;
  }
  .vers li {
    display: flex;
    align-items: center;
    gap: 2px;
    padding: var(--space-1) 0 var(--space-1) var(--space-2);
    border-radius: var(--radius-md);
  }
  .vers li:hover {
    background: var(--surface-hover);
  }
  .vt1 {
    display: flex;
    flex: 1;
    flex-direction: column;
    font-size: var(--text-sm);
    font-variant-numeric: tabular-nums;
  }
  .many {
    display: flex;
    flex-direction: column;
    align-items: center;
    gap: var(--space-2);
    margin-top: var(--space-6);
    text-align: center;
  }
  .many .name {
    margin: 0;
    cursor: default;
  }
  .many .name:hover {
    background: none;
  }
  .many .acts {
    width: 100%;
    margin-top: var(--space-3);
  }
  .stack {
    display: grid;
    place-items: center;
    width: 56px;
    height: 56px;
    margin-bottom: var(--space-2);
    border-radius: var(--radius-xl);
    background: var(--surface-hover);
    color: var(--text-secondary);
  }
  @media (max-width: 900px) {
    .pane {
      position: fixed;
      z-index: 40;
      top: 0;
      right: 0;
      bottom: 0;
      width: var(--pane-w);
      height: auto;
      background: var(--surface-raised);
      box-shadow: var(--rim), var(--shadow-popover);
    }
  }
</style>
