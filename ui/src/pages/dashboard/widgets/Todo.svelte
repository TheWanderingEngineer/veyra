<script lang="ts">
  // To-do list (WRK-005): add with Enter, tick off, edit in place (click the text), remove with the × or by
  // emptying the text, reorder with Alt+Up / Alt+Down. "Hide finished" and "Clear finished" are in its settings.
  import { tick } from 'svelte';
  import Head from './Head.svelte';
  import WIcon from '../WIcon.svelte';
  import { newId } from '../model';
  import type { WidgetProps } from '../widgets';

  type Item = { id: string; text: string; done: boolean };
  let { widget, update }: WidgetProps = $props();
  const items = $derived((Array.isArray(widget.cfg.items) ? widget.cfg.items : []) as Item[]);
  const shown = $derived(widget.cfg.hideDone ? items.filter((i) => !i.done) : items);
  const left = $derived(items.filter((i) => !i.done).length);
  let draft = $state('');
  let list: HTMLUListElement;

  function add(e: Event) {
    e.preventDefault();
    const text = draft.trim();
    if (!text) return;
    update({ items: [...items, { id: newId(), text: text.slice(0, 500), done: false }] });
    draft = '';
    void tick().then(() => list?.lastElementChild?.scrollIntoView({ block: 'nearest' }));
  }
  const set = (id: string, patch: Partial<Item>) => update({ items: items.map((i) => (i.id === id ? { ...i, ...patch } : i)) });
  const remove = (id: string) => update({ items: items.filter((i) => i.id !== id) });

  function edit(id: string, e: Event) {
    const text = (e.currentTarget as HTMLElement).textContent?.replace(/\s+/g, ' ').trim() ?? '';
    const item = items.find((i) => i.id === id);
    if (!item || text === item.text) return;
    if (!text) remove(id);
    else set(id, { text: text.slice(0, 500) });
  }
  function key(id: string, e: KeyboardEvent) {
    const el = e.currentTarget as HTMLElement;
    if (e.key === 'Enter') {
      e.preventDefault();
      el.blur();
    } else if (e.key === 'Escape') {
      el.textContent = items.find((i) => i.id === id)?.text ?? '';
      el.blur();
    } else if (e.altKey && (e.key === 'ArrowUp' || e.key === 'ArrowDown')) {
      e.preventDefault();
      const at = items.findIndex((i) => i.id === id);
      const to = at + (e.key === 'ArrowUp' ? -1 : 1);
      if (to < 0 || to >= items.length) return;
      const next = [...items];
      [next[at], next[to]] = [next[to]!, next[at]!];
      update({ items: next });
      void tick().then(() => (list.querySelector(`[data-item="${id}"] .text`) as HTMLElement | null)?.focus());
    }
  }
</script>

<Head title={widget.title || 'To-do'} meta={items.length ? (left ? `${left} left` : 'All done') : ''} />
<ul class="items" bind:this={list}>
  {#each shown as item (item.id)}
    <li data-item={item.id} class:done={item.done}>
      <label class="tick">
        <input type="checkbox" checked={item.done} aria-label={item.text} onchange={(e) => set(item.id, { done: (e.currentTarget as HTMLInputElement).checked })} />
        <span class="box" aria-hidden="true"><WIcon name="done" size={12} /></span>
      </label>
      <span class="text" contenteditable="plaintext-only" role="textbox" tabindex="0" dir="auto" spellcheck="true" onblur={(e) => edit(item.id, e)} onkeydown={(e) => key(item.id, e)}>{item.text}</span>
      <button type="button" class="x" aria-label="Remove {item.text}" onclick={() => remove(item.id)}><WIcon name="close" size={14} /></button>
    </li>
  {/each}
</ul>
<form class="add" onsubmit={add}>
  <span class="plus" aria-hidden="true"><WIcon name="plus" size={15} /></span>
  <input placeholder="Add a to-do" aria-label="Add a to-do" maxlength="500" dir="auto" bind:value={draft} />
</form>

<style>
  .items {
    flex: 1;
    min-height: 0;
    margin: 6px 0 0;
    padding: 0 8px;
    overflow-y: auto;
    list-style: none;
  }
  li {
    display: flex;
    align-items: flex-start;
    gap: 8px;
    padding: 5px 6px;
    border-radius: var(--radius-md);
    transition: background-color var(--motion-micro) var(--ease-standard);
  }
  li:hover {
    background: var(--surface-hover);
  }
  .tick {
    position: relative;
    flex: none;
    margin-top: 2px;
    cursor: pointer;
  }
  .tick input {
    position: absolute;
    inset: 0;
    opacity: 0;
    cursor: pointer;
  }
  .box {
    display: grid;
    place-items: center;
    width: 18px;
    height: 18px;
    border-radius: 50%;
    box-shadow: inset 0 0 0 1.5px var(--border-strong);
    color: transparent;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      box-shadow var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  .tick:hover .box {
    box-shadow: inset 0 0 0 1.5px var(--accent);
  }
  .tick input:focus-visible + .box {
    outline: var(--focus-w) solid var(--focus-ring);
    outline-offset: 2px;
  }
  .done .box {
    background: var(--accent);
    box-shadow: none;
    color: var(--accent-text);
  }
  .tick input:active + .box {
    scale: 0.85;
  }
  .text {
    flex: 1;
    min-width: 0;
    border-radius: 3px;
    outline: none;
    font-size: var(--text-md);
    line-height: 1.4;
    overflow-wrap: anywhere;
    transition: color var(--motion-standard) var(--ease-standard);
  }
  .text:focus-visible {
    box-shadow: 0 0 0 2px color-mix(in oklab, var(--focus-ring) 50%, transparent);
  }
  .done .text {
    color: var(--text-tertiary);
    text-decoration: line-through;
    text-decoration-color: color-mix(in oklab, var(--text-tertiary) 70%, transparent);
  }
  .x {
    display: grid;
    flex: none;
    place-items: center;
    width: 22px;
    height: 22px;
    padding: 0;
    border: 0;
    border-radius: var(--radius-sm);
    background: none;
    color: var(--text-tertiary);
    opacity: 0;
    cursor: pointer;
  }
  li:hover .x,
  .x:focus-visible {
    opacity: 1;
  }
  .x:hover {
    color: var(--danger);
  }
  .add {
    display: flex;
    flex: none;
    align-items: center;
    gap: 8px;
    margin: 4px 8px 10px;
    padding: 0 10px;
    border-radius: var(--radius-md);
    background: var(--surface-hover);
    color: var(--text-tertiary);
  }
  .add:focus-within {
    box-shadow: inset 0 0 0 1.5px var(--focus-ring);
    color: var(--accent);
  }
  .add input {
    flex: 1;
    min-width: 0;
    height: 32px;
    padding: 0;
    border: 0;
    outline: none;
    background: none;
    color: var(--text-primary);
  }
  .add input::placeholder {
    color: var(--text-tertiary);
  }
</style>
