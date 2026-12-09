<script lang="ts">
  // Notes (WRK-005): text with a little formatting: Ctrl/Cmd+B bold, +I italics, +U underline, Ctrl/Cmd+Shift+8 a
  // bulleted list, Ctrl/Cmd+Shift+7 a numbered one, or start a line with "- " or "1. ". Pasting keeps the text only.
  // Saved about half a second after typing stops, as a small, cleaned subset of HTML (no attributes, no links).
  import { onMount } from 'svelte';
  import Head from './Head.svelte';
  import type { WidgetProps } from '../widgets';

  let { widget, update }: WidgetProps = $props();
  let box: HTMLDivElement;
  let focused = false;
  let timer: ReturnType<typeof setTimeout> | undefined;

  const ALLOWED = new Set(['B', 'STRONG', 'I', 'EM', 'U', 'S', 'STRIKE', 'UL', 'OL', 'LI', 'BR', 'DIV', 'P']);
  /** A clean copy of |html|: only the tags above (others keep their text), no attributes. */
  function clean(html: string): string {
    const src = new DOMParser().parseFromString(`<body>${html}</body>`, 'text/html').body;
    const out = document.createElement('div');
    const copy = (from: Node, to: Node) => {
      for (const c of Array.from(from.childNodes)) {
        if (c.nodeType === Node.TEXT_NODE) to.appendChild(document.createTextNode(c.nodeValue ?? ''));
        else if (c.nodeType === Node.ELEMENT_NODE) {
          const tag = (c as Element).tagName;
          if (tag === 'SCRIPT' || tag === 'STYLE') continue;
          if (ALLOWED.has(tag)) {
            const el = document.createElement(tag === 'STRIKE' ? 's' : tag.toLowerCase());
            to.appendChild(el);
            copy(c, el);
          } else {
            copy(c, to);
          }
        }
      }
    };
    copy(src, out);
    return out.innerHTML;
  }

  function render(html: string) {
    box.innerHTML = clean(html);
  }

  onMount(() => {
    render((widget.cfg.html as string) ?? '');
    return () => {
      if (timer) {
        clearTimeout(timer);
        save();
      }
    };
  });

  // Changed elsewhere (undo on the page, another tab): show it unless the caret is here.
  $effect(() => {
    const html = (widget.cfg.html as string) ?? '';
    if (box && !focused && clean(html) !== box.innerHTML) render(html);
  });

  function save() {
    timer = undefined;
    const html = box.textContent?.trim() || box.querySelector('li') ? clean(box.innerHTML) : '';
    if (html !== widget.cfg.html) update({ html }, false);
  }
  function oninput() {
    clearTimeout(timer);
    timer = setTimeout(save, 500);
  }

  function onkeydown(e: KeyboardEvent) {
    const mod = e.ctrlKey || e.metaKey;
    if (mod && e.shiftKey && (e.code === 'Digit8' || e.code === 'Digit7')) {
      e.preventDefault();
      document.execCommand(e.code === 'Digit8' ? 'insertUnorderedList' : 'insertOrderedList');
      oninput();
      return;
    }
    // "- " or "1. " at the start of a line starts a list.
    if (e.key === ' ' && !mod) {
      const sel = getSelection();
      const node = sel?.anchorNode;
      if (node && node.nodeType === Node.TEXT_NODE && sel!.anchorOffset <= 3) {
        const before = (node.nodeValue ?? '').slice(0, sel!.anchorOffset);
        const list = before === '-' || before === '*' ? 'insertUnorderedList' : before === '1.' ? 'insertOrderedList' : '';
        if (list && !(node.parentElement?.closest('li'))) {
          e.preventDefault();
          (node as Text).deleteData(0, before.length);
          document.execCommand(list);
          oninput();
        }
      }
    }
  }
  function onpaste(e: ClipboardEvent) {
    e.preventDefault();
    document.execCommand('insertText', false, e.clipboardData?.getData('text/plain') ?? '');
  }
</script>

<Head title={widget.title || 'Notes'} />
<div
  class="notes"
  bind:this={box}
  contenteditable="true"
  role="textbox"
  aria-multiline="true"
  aria-label={widget.title || 'Notes'}
  tabindex="0"
  dir="auto"
  data-placeholder="Write something…"
  spellcheck="true"
  {oninput}
  {onkeydown}
  {onpaste}
  onfocus={() => (focused = true)}
  onblur={() => {
    focused = false;
    if (timer) {
      clearTimeout(timer);
      save();
    }
  }}
></div>

<style>
  .notes {
    flex: 1;
    min-height: 0;
    margin: 6px 6px 8px;
    padding: 4px 10px 10px;
    overflow-y: auto;
    border-radius: var(--radius-md);
    outline: none;
    font-size: var(--text-md);
    line-height: 1.55;
    overflow-wrap: anywhere;
    white-space: pre-wrap;
  }
  .notes:focus-visible {
    box-shadow: inset 0 0 0 1.5px color-mix(in oklab, var(--focus-ring) 60%, transparent);
  }
  .notes:empty::before {
    content: attr(data-placeholder);
    color: var(--text-tertiary);
    pointer-events: none;
  }
  .notes :global(ul),
  .notes :global(ol) {
    margin: 2px 0;
    padding-inline-start: 1.4em;
    white-space: normal;
  }
  .notes :global(p) {
    margin: 0;
  }
</style>
