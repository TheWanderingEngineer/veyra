<script lang="ts">
  // The inline title editor of a card (F2, the pencil; a lazy chunk loaded with the interactions). Enter saves,
  // Shift+Enter is a new line, Escape cancels, leaving the field saves.
  import { autofocus, autosize } from './fx';

  let { value, onsave }: { value: string; onsave: (title: string | null) => void } = $props();
  let done = false;

  function finish(el: HTMLTextAreaElement, keep: boolean) {
    if (done) return;
    done = true;
    onsave(keep ? el.value : null);
  }
  function key(e: KeyboardEvent & { currentTarget: HTMLTextAreaElement }) {
    e.stopPropagation();
    if (e.key === 'Enter' && !e.shiftKey) {
      e.preventDefault();
      finish(e.currentTarget, true);
    } else if (e.key === 'Escape') {
      e.preventDefault();
      finish(e.currentTarget, false);
    }
  }
</script>

<textarea class="edit" dir="auto" rows="1" aria-label="Card title" {value} use:autofocus use:autosize onkeydown={key} onblur={(e) => finish(e.currentTarget, true)}></textarea>

<style>
  .edit {
    width: 100%;
    margin: -3px -5px;
    padding: 2px 4px;
    border: 0;
    border-radius: var(--radius-sm);
    outline: none;
    background: color-mix(in oklab, currentColor 6%, transparent);
    box-shadow: inset 0 0 0 1.5px var(--focus-ring);
    color: inherit;
    font-size: var(--text-md);
    line-height: 1.45;
    resize: none;
    overflow: hidden;
    box-sizing: content-box;
  }
</style>
