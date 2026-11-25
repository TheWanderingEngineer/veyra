<script lang="ts" generics="V extends string | number">
  // The shared dropdown (a select-only combobox, WAI-ARIA APG): a button that opens a list of options. Focus stays
  // on the button (aria-activedescendant), so popovers that close on focus loss stay open. Keys: Up/Down,
  // Home/End, PageUp/PageDown, Enter/Space (pick), Esc (close, nothing else sees it), Tab (pick and move on),
  // Alt+Up/Down, and type-ahead. The list is a popover in the top layer, placed inside the viewport (opens upwards
  // when there is no room below), so no narrow sidebar or small popover cuts it off. Options exist only while it
  // is open. Logic: select.ts; styles: select.css.
  import { edge, find, place, step, type Option } from './select';
  import './select.css';

  interface Props {
    value: V;
    options: readonly Option<V>[];
    /** A pick of another option. Returning false (or a promise of false) shows |value| again: the change failed,
     *  or the Select is an action menu that always shows its placeholder. */
    onchange: (value: V) => unknown;
    id?: string;
    /** Accessible name, when no <label for={id}> or |labelledby| names it. */
    label?: string;
    labelledby?: string;
    /** Shown when no option has |value|. */
    placeholder?: string;
    disabled?: boolean;
    /** Smaller, for the sidebar's popovers. */
    small?: boolean;
    /** No border or fill until hovered (inline in a toolbar or footer). */
    quiet?: boolean;
    title?: string;
    class?: string;
  }
  let { value, options, onchange, id, label, labelledby, placeholder = '', disabled = false, small = false, quiet = false, title, class: cls = '' }: Props = $props();

  const uid = $props.id();
  const MAX_H = 320;
  // Shown at once on a pick; follows |value| when it changes.
  let current = $derived(value);
  let open = $state(false);
  let active = $state(-1);
  let btn: HTMLButtonElement = $state()!;
  let list: HTMLElement | undefined = $state();
  let up = $state(false);
  let typed = '';
  let typedAt = 0;
  const index = $derived(options.findIndex((o) => o.value === current));

  function show(at = index): void {
    if (disabled) return;
    active = at >= 0 && !options[at]!.disabled ? at : edge(options);
    open = true;
  }

  function choose(i: number): void {
    open = false;
    const o = options[i];
    if (!o || o.disabled || o.value === current) return;
    current = o.value;
    void Promise.resolve(onchange(o.value)).then((ok) => {
      if (ok === false) current = value;
    });
  }

  function typeahead(ch: string): void {
    const now = Date.now();
    typed = now - typedAt > 700 ? ch : typed + ch;
    typedAt = now;
    const i = find(options, open ? active : index, typed);
    if (i < 0) return;
    if (open) active = i;
    else show(i);
  }

  function onkeydown(e: KeyboardEvent): void {
    const k = e.key;
    const printable = k.length === 1 && !e.ctrlKey && !e.metaKey && !e.altKey;
    if (!open) {
      if (k === 'ArrowDown' || k === 'ArrowUp' || k === 'Enter' || k === ' ') show();
      else if (k === 'Home' || k === 'End') show(edge(options, k === 'End'));
      else if (printable) typeahead(k);
      else return;
    } else if (k === 'Escape') {
      open = false;
      e.stopPropagation();
    } else if (k === 'Tab') {
      choose(active);
      return; // Focus moves on.
    } else if (k === 'Enter' || (k === ' ' && !(typed && Date.now() - typedAt < 700))) choose(active);
    else if (e.altKey && (k === 'ArrowUp' || k === 'ArrowDown')) choose(active);
    else if (k === 'ArrowDown' || k === 'ArrowUp') active = step(options, active, k === 'ArrowDown' ? 1 : -1);
    else if (k === 'Home' || k === 'End') active = edge(options, k === 'End');
    else if (k === 'PageDown' || k === 'PageUp') {
      for (let n = 0; n < 8; n++) active = step(options, active, k === 'PageDown' ? 1 : -1);
    } else if (printable) typeahead(k);
    else return;
    e.preventDefault();
  }

  // Open: into the top layer, placed by the button (from the list's natural size), and again when the page
  // scrolls or resizes; closed when the button leaves the viewport, on a press elsewhere or leaving the window.
  $effect(() => {
    const l = list;
    if (!l) return;
    l.showPopover();
    const close = () => (open = false);
    const position = () => {
      const s = l.style;
      const de = document.documentElement;
      const r = btn.getBoundingClientRect();
      if (r.bottom < 0 || r.top > de.clientHeight) return close();
      s.width = '';
      s.maxHeight = `${MAX_H}px`;
      const p = place(r, l.offsetWidth, l.offsetHeight, de.clientWidth, de.clientHeight);
      s.top = `${p.top}px`;
      s.left = `${p.left}px`;
      s.width = `${p.width}px`;
      s.maxHeight = `${Math.min(MAX_H, p.maxHeight)}px`;
      up = p.up;
    };
    position();
    const away = (e: Event) => {
      const t = e.target as Node;
      if (!l.contains(t) && !btn.contains(t)) close();
    };
    const scroll = (e: Event) => {
      if (!l.contains(e.target as Node)) position();
    };
    document.addEventListener('pointerdown', away, true);
    addEventListener('scroll', scroll, true);
    addEventListener('resize', position);
    addEventListener('blur', close);
    return () => {
      document.removeEventListener('pointerdown', away, true);
      removeEventListener('scroll', scroll, true);
      removeEventListener('resize', position);
      removeEventListener('blur', close);
    };
  });

  // The active option stays in view.
  $effect(() => {
    const o = list?.querySelector<HTMLElement>(`#${uid}o${active}`);
    if (!list || !o) return;
    if (o.offsetTop < list.scrollTop) list.scrollTop = o.offsetTop - 4;
    else if (o.offsetTop + o.offsetHeight > list.scrollTop + list.clientHeight) list.scrollTop = o.offsetTop + o.offsetHeight - list.clientHeight + 4;
  });
</script>

<button
  bind:this={btn}
  type="button"
  {id}
  class="vc-select {cls}"
  class:sm={small}
  class:quiet
  role="combobox"
  aria-haspopup="listbox"
  aria-expanded={open}
  aria-controls={open ? `${uid}l` : undefined}
  aria-activedescendant={open && active >= 0 ? `${uid}o${active}` : undefined}
  aria-label={label}
  aria-labelledby={labelledby}
  {disabled}
  {title}
  onclick={() => (open ? (open = false) : show())}
  {onkeydown}
  onblur={() => (open = false)}
>
  <span class="vc-value" class:ph={index < 0}>{options[index]?.label ?? placeholder}</span>
  <svg class="vc-chev" width="10" height="10" viewBox="0 0 10 10" aria-hidden="true"><path d="M2.5 3.75 5 6.25l2.5-2.5" /></svg>
</button>
{#if open}
  <!-- Pointer only: the keyboard stays on the button. mousedown is cancelled so the button keeps the focus. -->
  <!-- svelte-ignore a11y_click_events_have_key_events, a11y_no_noninteractive_element_interactions -->
  <div
    bind:this={list}
    id="{uid}l"
    class="vc-list"
    class:sm={small}
    class:up
    role="listbox"
    tabindex="-1"
    popover="manual"
    aria-label={label ?? btn.labels?.[0]?.textContent?.trim()}
    aria-labelledby={labelledby}
    onmousedown={(e) => e.preventDefault()}
  >
    {#each options as o, i (i)}
      {#if o.group && o.group !== options[i - 1]?.group}<div class="vc-group" role="presentation">{o.group}</div>{/if}
      <!-- svelte-ignore a11y_interactive_supports_focus -->
      <div
        id="{uid}o{i}"
        role="option"
        class="vc-opt"
        class:active={i === active}
        aria-selected={i === index}
        aria-disabled={o.disabled || undefined}
        style:--d={o.depth || undefined}
        onpointermove={() => o.disabled || (active = i)}
        onclick={(e) => {
          e.preventDefault();
          if (!o.disabled) choose(i);
        }}
      >
        <svg class="vc-tick" width="14" height="14" viewBox="0 0 16 16" aria-hidden="true"><path d="M3.5 8.5 6.5 11.5 12.5 4.5" /></svg>
        <span>{o.label}</span>
      </div>
    {/each}
  </div>
{/if}
