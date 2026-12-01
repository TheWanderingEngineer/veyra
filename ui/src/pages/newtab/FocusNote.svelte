<script lang="ts">
  // "Today's focus" widget (NTP-004, local only): one line the user sets for the day, with a done check. Stored in
  // the new tab configuration (focus.text / done / day); a note from an earlier day is treated as unset, so the
  // question comes back every morning.
  import { dayStamp, type Config } from './config';
  import Glyph from './Glyph.svelte';
  import Checkbox from '../../lib/controls/Checkbox.svelte';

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
        <Checkbox class="box" checked={focus.done} onchange={(e) => onChange({ done: e.currentTarget.checked })} />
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
  /* Plain text in the page's ink: the question over a quiet underline field; once set, the line with a round
     check (the shared checkbox, larger) and an X that fades in on hover. */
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
    font-weight: var(--weight-medium);
    text-shadow: var(--ink-shadow, none);
  }
  form {
    display: grid;
    justify-items: center;
    gap: var(--space-1);
    width: 100%;
  }
  input[type='text'] {
    width: min(400px, 100%);
    height: 40px;
    padding: 0 var(--space-2);
    border: 0;
    border-radius: 0;
    background: transparent;
    box-shadow: inset 0 -1px 0 var(--field-hover, var(--border-strong));
    color: inherit;
    font-size: var(--text-xl);
    text-align: center;
    transition: box-shadow var(--motion-micro) var(--ease-standard);
  }
  input[type='text']:hover {
    box-shadow: inset 0 -1px 0 var(--ink-2, var(--text-secondary));
  }
  input[type='text']:focus-visible {
    outline: none;
    box-shadow: inset 0 -1.5px 0 var(--ring, var(--focus-ring));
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
  /* The shared checkbox, larger and round, in the background's ink colors. */
  .check :global(.box) {
    width: 22px;
    height: 22px;
    border-color: var(--field-hover, var(--border-strong));
    border-radius: var(--radius-full);
    background: transparent;
  }
  .check :global(.box:checked) {
    border-color: transparent;
    background: var(--ink, var(--accent));
  }
  .check :global(.box::after) {
    top: 3px;
    left: 6.5px;
    width: 6px;
    height: 11px;
    border-color: var(--ink-on, var(--accent-text));
  }
  .text {
    overflow: hidden;
    font-size: var(--text-2xl);
    font-weight: var(--weight-medium);
    letter-spacing: -0.01em;
    white-space: nowrap;
    text-overflow: ellipsis;
    text-shadow: var(--ink-shadow, none);
    transition: opacity var(--motion-micro) var(--ease-standard);
  }
  .done .text {
    text-decoration: line-through;
    text-decoration-thickness: 1.5px;
    opacity: 0.6;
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
