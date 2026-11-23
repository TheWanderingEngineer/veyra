<script lang="ts">
  // "Today's focus" widget (NTP-004, local only): one line the user sets for the day, with a done check. Stored in
  // the new tab configuration (focus.text / done / day); a note from an earlier day is treated as unset, so the
  // question comes back every morning.
  import { dayStamp, type Config } from './config';
  import Glyph from './Glyph.svelte';

  let { focus, onChange }: { focus: Config['focus']; onChange: (focus: Partial<Config['focus']>) => void } = $props();

  // Re-evaluated on visibility so a tab left open overnight asks again.
  let today = $state(dayStamp(new Date()));
  $effect(() => {
    const refresh = () => (today = dayStamp(new Date()));
    document.addEventListener('visibilitychange', refresh);
    return () => document.removeEventListener('visibilitychange', refresh);
  });

  const current = $derived(focus.day === today && focus.text !== '');
  let draft = $state('');

  function submit(event: SubmitEvent) {
    event.preventDefault();
    const text = draft.trim().slice(0, 80);
    if (!text) return;
    onChange({ text, done: false, day: dayStamp(new Date()) });
    draft = '';
  }
</script>

<section class="focus" aria-label="Today's focus">
  {#if current}
    <p class="eyebrow">Today</p>
    <div class="note" class:done={focus.done}>
      <label class="check">
        <input type="checkbox" checked={focus.done} onchange={(e) => onChange({ done: e.currentTarget.checked })} />
        <span class="box" aria-hidden="true"><Glyph name="check" size={14} /></span>
        <span class="text">{focus.text}</span>
      </label>
      <button type="button" class="clear" aria-label="Clear today's focus" onclick={() => onChange({ text: '', done: false, day: 0 })}>
        <Glyph name="close" size={14} />
      </button>
    </div>
  {:else}
    <form onsubmit={submit}>
      <label for="focus-input" class="eyebrow">What is your main focus today?</label>
      <input id="focus-input" bind:value={draft} type="text" maxlength="80" autocomplete="off" spellcheck="true" enterkeyhint="done" />
    </form>
  {/if}
</section>

<style>
  .focus {
    display: grid;
    justify-items: center;
    gap: var(--space-2);
    width: min(520px, 100%);
    text-align: center;
  }
  .eyebrow {
    margin: 0;
    color: var(--ink-2, var(--text-secondary));
    font-size: var(--text-md);
    text-shadow: var(--ink-shadow, none);
  }
  form {
    display: grid;
    justify-items: center;
    gap: var(--space-2);
    width: 100%;
  }
  input[type='text'] {
    width: min(420px, 100%);
    height: 40px;
    padding: 0 var(--space-2);
    border: 0;
    border-bottom: 1.5px solid var(--field-border, var(--border-strong));
    border-radius: 0;
    background: transparent;
    color: inherit;
    font-size: var(--text-xl);
    text-align: center;
    transition: border-color var(--motion-micro) var(--ease-standard);
  }
  input[type='text']:hover {
    border-bottom-color: var(--field-hover, var(--text-secondary));
  }
  input[type='text']:focus-visible {
    outline: none;
    border-bottom-color: var(--field-focus, var(--accent));
  }
  .note {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    max-width: 100%;
  }
  .check {
    position: relative;
    display: flex;
    align-items: center;
    gap: var(--space-3);
    min-width: 0;
    cursor: pointer;
  }
  .check input {
    position: absolute;
    opacity: 0;
    pointer-events: none;
  }
  .box {
    display: grid;
    flex: none;
    place-items: center;
    width: 22px;
    height: 22px;
    border: 1.5px solid var(--field-hover, var(--border-strong));
    border-radius: var(--radius-full);
    color: transparent;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      color var(--motion-micro) var(--ease-standard);
  }
  .check input:checked + .box {
    border-color: transparent;
    background: var(--ink, var(--accent));
    color: var(--ink-on, var(--accent-text));
  }
  .check input:focus-visible + .box {
    outline: var(--focus-w) solid var(--focus-ring);
    outline-offset: 2px;
  }
  .text {
    overflow: hidden;
    font-size: var(--text-2xl);
    font-weight: var(--weight-medium);
    white-space: nowrap;
    text-overflow: ellipsis;
    text-shadow: var(--ink-shadow, none);
  }
  .done .text {
    text-decoration: line-through;
    text-decoration-thickness: 1.5px;
    opacity: 0.65;
  }
  .clear {
    display: grid;
    flex: none;
    place-items: center;
    width: 28px;
    height: 28px;
    padding: 0;
    border: 0;
    border-radius: var(--radius-full);
    background: none;
    color: var(--ink-2, var(--text-secondary));
    cursor: pointer;
    opacity: 0;
    transition: opacity var(--motion-micro) var(--ease-standard);
  }
  .note:hover .clear,
  .clear:focus-visible {
    opacity: 1;
  }
  .clear:hover {
    background: var(--tile-hover, var(--surface-hover));
    color: inherit;
  }
</style>
