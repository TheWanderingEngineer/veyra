<script lang="ts">
  // "Import from another browser" (PWD-005): how to export a CSV file from Chrome, Edge or Firefox, then choose it
  // (passwords.import runs after this closes with "Choose file"). Veyra never reads another browser's password
  // store; the steps say so. Loaded on first use with ./dialog.css.
  import { onMount } from 'svelte';
  import './dialog.css';

  let { onclose }: { onclose: (choose: boolean) => void } = $props();
  let dialog: HTMLDialogElement;

  const browsers = {
    chrome: {
      name: 'Chrome',
      steps: [
        'In Chrome, open Google Password Manager: menu ⋮ › Passwords and autofill › Google Password Manager, or go to `chrome://password-manager/settings`.',
        'Under Export passwords, choose Download file and confirm with your computer’s password if Chrome asks.',
        'Save the file, for example to your Downloads folder.',
      ],
    },
    edge: {
      name: 'Edge',
      steps: [
        'In Edge, go to `edge://settings/passwords` (newer versions open Wallet › Passwords).',
        'Choose More actions (…) next to the list of saved passwords, then Export passwords, and confirm if Edge asks.',
        'Save the file, for example to your Downloads folder.',
      ],
    },
    firefox: {
      name: 'Firefox',
      steps: [
        'In Firefox, open Passwords: menu ☰ › Passwords, or go to `about:logins`.',
        'Choose the menu ••• at the top right, then Export passwords, and confirm if Firefox asks.',
        'Save the file, for example to your Downloads folder.',
      ],
    },
  } as const;
  type Browser = keyof typeof browsers;
  let which = $state<Browser>('chrome');

  onMount(() => {
    dialog.returnValue = '';
    dialog.showModal();
  });
</script>

<dialog class="st-dialog guide" bind:this={dialog} aria-labelledby="pw-guide-title" onclose={() => onclose(dialog.returnValue === 'ok')}>
  <form method="dialog">
    <!-- svelte-ignore a11y_autofocus -->
    <h2 id="pw-guide-title" tabindex="-1" autofocus>Import from another browser</h2>
    <p class="hint">
      Veyra does not read other browsers’ saved passwords. Export them from that browser to a CSV file, then choose the
      file here.
    </p>
    <div class="tabs" role="group" aria-label="Browser">
      {#each Object.entries(browsers) as [id, b] (id)}
        <button type="button" class="tab" aria-pressed={which === id} onclick={() => (which = id as Browser)}>{b.name}</button>
      {/each}
    </div>
    <ol class="steps" aria-label="Steps in {browsers[which].name}">
      {#each browsers[which].steps as step (step)}
        <!-- `address` parts: addresses to type in that browser. -->
        <li>{#each step.split('`') as part, i (i)}{#if i % 2}<code>{part}</code>{:else}{part}{/if}{/each}</li>
      {/each}
      <li>Back here, choose <strong>Choose file…</strong> and pick the saved file. Passwords you already saved in Veyra stay; a login with a new password is updated and keeps the old one in its history.</li>
    </ol>
    <p class="hint warn">
      The file holds your passwords in plain text. Delete it once the import is done, and empty the Recycle Bin or Trash.
    </p>
    <div class="actions">
      <button class="button" value="">Cancel</button>
      <button class="button primary" value="ok">Choose file…</button>
    </div>
  </form>
</dialog>

<style>
  .guide {
    width: min(520px, calc(100vw - 32px));
  }
  .tabs {
    display: inline-flex;
    gap: 2px;
    margin: var(--space-4) 0 var(--space-3);
    padding: 2px;
    border-radius: var(--radius-md);
    background: var(--st-inset);
  }
  .tab {
    min-width: 76px;
    height: 28px;
    padding: 0 var(--space-3);
    border: 0;
    border-radius: calc(var(--radius-md) - 2px);
    background: transparent;
    color: var(--text-secondary);
    font: inherit;
    font-size: var(--text-sm);
    cursor: pointer;
  }
  .tab:hover {
    color: var(--text-primary);
  }
  .tab[aria-pressed='true'] {
    background: var(--surface);
    color: var(--text-primary);
    font-weight: var(--weight-medium);
    box-shadow: 0 0 0 var(--border-w) var(--border-strong);
  }
  .steps {
    display: grid;
    gap: var(--space-2);
    margin: 0;
    padding-left: var(--space-5);
    color: var(--text-primary);
    font-size: var(--text-sm);
    line-height: 1.5;
  }
  code {
    padding: 0 3px;
    border-radius: 4px;
    background: var(--st-inset);
    font-family: var(--font-mono);
    font-size: 0.92em;
    white-space: nowrap;
  }
  .warn {
    margin-top: var(--space-4);
  }
</style>
