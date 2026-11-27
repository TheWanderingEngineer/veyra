<script lang="ts">
  // Tags… (VAULT_SPEC §12.1): the tags of the selection as chips (a tag only some items have is marked "some"),
  // remove with ×, add by typing (Enter or comma) with suggestions from the Vault's tags. Applies the additions and
  // removals to every selected item at once (vault.setTags add/remove sets, so tags others added meanwhile stay).
  import { untrack } from 'svelte';
  import type { VaultItem } from '../../../lib/vault-types';
  import Modal from './Modal.svelte';
  import VIcon from '../../../components/stash/VIcon.svelte';
  import { api as reads } from '../api';
  import { ops as api } from '../api2';
  import { errorText } from '../model';
  import { load, say } from '../store.svelte';

  let { items, onclose }: { items: VaultItem[]; onclose: () => void } = $props();

  const fold = (t: string) => t.normalize('NFC').trim().toLowerCase();
  const counts = new Map<string, { tag: string; n: number }>();
  for (const it of untrack(() => items)) for (const t of it.tags) {
    const c = counts.get(fold(t));
    if (c) c.n++;
    else counts.set(fold(t), { tag: t, n: 1 });
  }
  let have = $state([...counts.values()]);
  let added: string[] = $state([]);
  let removed: string[] = $state([]);
  let text = $state('');
  let error = $state('');
  let busy = $state(false);
  let suggestions: string[] = $state([]);
  const uid = $props.id();

  $effect(() => {
    void reads.collections().then((c) => (suggestions = c.tags.map((t) => t.tag)), () => {});
  });
  const shownSuggestions = $derived.by(() => {
    const q = fold(text);
    const taken = new Set([...have.map((h) => fold(h.tag)), ...added.map(fold)]);
    return suggestions.filter((s) => !taken.has(fold(s)) && (!q || fold(s).startsWith(q))).slice(0, 8);
  });

  function add(raw: string): void {
    for (const part of raw.split(',')) {
      const t = part.normalize('NFC').trim().replace(/^#/, '').slice(0, 64);
      if (!t) continue;
      const f = fold(t);
      removed = removed.filter((r) => fold(r) !== f);
      if (!added.some((a) => fold(a) === f) && !have.some((h) => fold(h.tag) === f && h.n === items.length)) added = [...added, t];
    }
    text = '';
  }
  function drop(tag: string): void {
    const f = fold(tag);
    if (added.some((a) => fold(a) === f)) added = added.filter((a) => fold(a) !== f);
    else {
      removed = [...removed, tag];
      have = have.filter((h) => fold(h.tag) !== f);
    }
  }
  function onKey(e: KeyboardEvent): void {
    if ((e.key === 'Enter' && text.trim()) || e.key === ',') {
      e.preventDefault();
      add(text);
    } else if (e.key === 'Backspace' && !text && added.length) added = added.slice(0, -1);
  }

  async function save(): Promise<void> {
    if (text.trim()) add(text);
    if (!added.length && !removed.length) return onclose();
    busy = true;
    try {
      const r = await api.setTags(items.map((i) => i.id), added, removed);
      say(r.failed.length ? `Tags changed on ${r.done} items, ${r.failed.length} couldn't be` : items.length === 1 ? 'Tags saved' : `Tags saved on ${r.done} items`);
      void load(true);
      onclose();
    } catch (e) {
      error = errorText(e);
    } finally {
      busy = false;
    }
  }
</script>

<Modal title={items.length === 1 ? `Tags of “${items[0]!.name}”` : `Tags of ${items.length} items`} {onclose} onsubmit={save}>
  <div class="box" role="group" aria-label="Tags">
    {#each have as h (h.tag)}
      <span class="tg">
        #{h.tag}{#if items.length > 1 && h.n < items.length}<span class="some" title="{h.n} of {items.length} items">some</span>{/if}
        <button type="button" aria-label="Remove {h.tag}" onclick={() => drop(h.tag)}><VIcon name="close" size={12} /></button>
      </span>
    {/each}
    {#each added as t (t)}
      <span class="tg new">#{t}<button type="button" aria-label="Remove {t}" onclick={() => drop(t)}><VIcon name="close" size={12} /></button></span>
    {/each}
    <!-- svelte-ignore a11y_autofocus -->
    <input
      id="{uid}-i"
      bind:value={text}
      onkeydown={onKey}
      placeholder={have.length || added.length ? 'Add another…' : 'Add a tag…'}
      aria-label="Add a tag"
      autocomplete="off"
      maxlength="64"
      autofocus
    />
  </div>
  {#if shownSuggestions.length}
    <div class="sugg" aria-label="Suggestions">
      {#each shownSuggestions as s (s)}<button type="button" class="chip" onclick={() => add(s)}>#{s}</button>{/each}
    </div>
  {/if}
  {#if error}<p class="err" role="alert">{error}</p>{/if}
  {#snippet actions()}
    <button class="button" type="button" onclick={onclose}>Cancel</button>
    <button class="button primary" type="submit" disabled={busy}>Save tags</button>
  {/snippet}
</Modal>

<style>
  .box {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: 6px;
    min-height: 44px;
    padding: 6px;
    border: var(--border-w) solid var(--border-strong);
    border-radius: var(--radius-md);
    background: var(--bg);
  }
  .box:focus-within {
    border-color: var(--focus-ring);
  }
  .tg {
    display: inline-flex;
    align-items: center;
    gap: 4px;
    height: 26px;
    padding: 0 4px 0 10px;
    border-radius: var(--radius-full);
    background: var(--mono-0-bg);
    color: var(--mono-0-fg);
    font-size: var(--text-sm);
    font-weight: var(--weight-medium);
  }
  .tg.new {
    background: var(--tab-active);
    color: var(--accent);
  }
  .tg button {
    display: grid;
    place-items: center;
    width: 18px;
    height: 18px;
    padding: 0;
    border: 0;
    border-radius: var(--radius-full);
    background: none;
    color: inherit;
    cursor: pointer;
  }
  .tg button:hover {
    background: rgb(0 0 0 / 0.08);
  }
  .some {
    margin-left: 4px;
    font-size: var(--text-2xs);
    opacity: 0.75;
  }
  input {
    flex: 1;
    min-width: 120px;
    height: 28px;
    border: 0;
    outline: none;
    background: transparent;
    color: var(--text-primary);
  }
  .sugg {
    display: flex;
    flex-wrap: wrap;
    gap: 6px;
    margin-top: calc(-1 * var(--space-2));
  }
</style>
