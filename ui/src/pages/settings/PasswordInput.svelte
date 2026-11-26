<script lang="ts">
  // A password field of the Passwords section's forms (add a password, edit one): Show / Hide and, optionally, a
  // Generate button (passwords.generate with the generator settings). Part of their lazy chunks.
  import { failure, passwords, PASSWORD_MAX } from './passwordsApi';

  interface Props {
    value: string;
    /** Every change of the text (typed or generated). */
    oninput: (value: string) => void;
    id: string;
    placeholder?: string;
    required?: boolean;
    describedby?: string;
    /** A failed Generate, for the form's message line. */
    onerror?: (message: string) => void;
    /** Shows the Generate button (off for fields that ask for an existing password, such as the sync dialogs). */
    generate?: boolean;
    autocomplete?: 'new-password' | 'current-password';
  }
  let {
    value,
    oninput,
    id,
    placeholder = '',
    required = false,
    describedby,
    onerror,
    generate: canGenerate = true,
    autocomplete = 'new-password',
  }: Props = $props();

  let visible = $state(false);
  let busy = $state(false);

  async function generate(): Promise<void> {
    busy = true;
    try {
      oninput(await passwords.generate());
      visible = true; // A generated password is shown, so it can be checked before saving.
    } catch (e) {
      onerror?.(failure('Could not generate a password', e));
    } finally {
      busy = false;
    }
  }
</script>

<div class="pw-input">
  <input
    {id}
    class="mono"
    type={visible ? 'text' : 'password'}
    {value}
    oninput={(e) => oninput(e.currentTarget.value)}
    maxlength={PASSWORD_MAX}
    {placeholder}
    {required}
    aria-describedby={describedby}
    spellcheck="false"
    {autocomplete}
    autocapitalize="off"
  />
  <button class="link-button" type="button" aria-pressed={visible} aria-controls={id} onclick={() => (visible = !visible)}>
    {visible ? 'Hide' : 'Show'}
  </button>
  {#if canGenerate}<button class="button" type="button" disabled={busy} onclick={generate}>Generate</button>{/if}
</div>

<style>
  .pw-input {
    display: flex;
    align-items: center;
    gap: var(--space-2);
  }
  input {
    flex: 1;
    min-width: 0;
    height: var(--control-h);
    padding: 0 var(--space-3);
    border: var(--border-w) solid var(--border-strong);
    border-radius: var(--radius-md);
    background: var(--surface);
    color: var(--text-primary);
  }
  input[type='password'] {
    font-family: var(--font-ui);
    letter-spacing: 0.08em;
  }
</style>
