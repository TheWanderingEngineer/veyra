<script lang="ts" module>
  import type { BookmarkNode } from '../../components/bookmarks/model';

  export type DialogState =
    | { mode: 'add'; type: 'url' | 'folder'; parentId: number }
    | { mode: 'edit'; node: BookmarkNode; keyword: string }
    | { mode: 'move'; ids: number[] }
    | { mode: 'purge'; ids: number[] };

  export interface DialogResult {
    title: string;
    url: string;
    folderId: number;
    /** Address-bar keyword (OMN-006), lowercase; "" for none. */
    keyword: string;
  }
</script>

<script lang="ts">
  // Modal dialog of the manager: add/edit a bookmark or folder, pick a folder to move to, confirm a permanent
  // delete. Native <dialog> (focus trap, Esc closes); the caller does the bridge call and returns an error text.
  // The caller creates a new dialog for every request, so the props are read once.
  import { onMount } from 'svelte';
  import { displayTitle, flattenFolders, type TreeNode } from '../../components/bookmarks/model';
  import { selectModule } from './select';

  type Props = { state: DialogState; tree: TreeNode[]; onsubmit: (r: DialogResult) => Promise<string | null>; onclose: () => void };

  const props: Props = $props();
  // svelte-ignore state_referenced_locally
  const { state: s, onsubmit } = props;

  const edit = s.mode === 'edit' ? s.node : null;
  const fields = s.mode === 'add' || s.mode === 'edit';
  const isFolder = s.mode === 'add' ? s.type === 'folder' : edit?.type === 'folder';
  const count = s.mode === 'move' || s.mode === 'purge' ? s.ids.length : 0;
  const items = count === 1 ? '1 item' : `${count} items`;
  // A moved folder cannot go into itself (the backend also refuses its subfolders).
  // svelte-ignore state_referenced_locally
  const folders = flattenFolders(props.tree, s.mode === 'move' ? new Set(s.ids) : undefined);
  const heading =
    s.mode === 'add' ? (isFolder ? 'Add folder' : 'Add bookmark') : edit ? (isFolder ? 'Rename folder' : 'Edit bookmark') : s.mode === 'move' ? `Move ${items} to` : 'Delete forever?';

  let title = edit?.title ?? '';
  let url = edit?.url ?? '';
  const initialKeyword = s.mode === 'edit' ? s.keyword : '';
  let keyword = initialKeyword;
  let folderId = $state(s.mode === 'add' ? s.parentId : (folders[0]?.node.id ?? 0));
  let error = $state('');
  let busy = false;
  let dialog: HTMLDialogElement;

  onMount(() => {
    dialog = document.querySelector('dialog')!;
    dialog.showModal();
  });

  async function submit(e: SubmitEvent) {
    e.preventDefault();
    if (busy) return;
    busy = true;
    error = (await onsubmit({ title, url, folderId, keyword: keyword.trim().toLowerCase() })) ?? '';
    busy = false;
    if (!error) dialog.close();
  }
</script>

<dialog onclose={props.onclose} aria-labelledby="dlg-title">
  <form onsubmit={submit}>
    <h2 id="dlg-title">{heading}</h2>
    {#if fields}
      <label>
        Name
        <!-- svelte-ignore a11y_autofocus -->
        <input class="field" value={edit?.title ?? ''} oninput={(e) => (title = e.currentTarget.value)} maxlength="1024" autofocus placeholder={isFolder ? 'New folder' : 'Page name'} />
      </label>
      {#if !isFolder}
        <label>
          URL
          <input class="field" value={edit?.url ?? ''} oninput={(e) => (url = e.currentTarget.value)} maxlength="8192" required spellcheck="false" placeholder="https://" />
        </label>
        <label>
          Keyword
          <input class="field" value={initialKeyword} oninput={(e) => (keyword = e.currentTarget.value)} maxlength="32" spellcheck="false" autocomplete="off" placeholder="Optional, e.g. news" />
          <span class="hint">Type it in the address bar to open this bookmark. With %s in the URL, type the keyword and search words.</span>
        </label>
      {/if}
    {:else if s.mode === 'move'}
      <div class="pick">
        <span id="dlg-folder">Folder</span>
        {#await selectModule then { default: Select }}
          <Select
            labelledby="dlg-folder"
            value={folderId}
            options={folders.map((f) => ({ value: f.node.id, label: displayTitle(f.node), depth: f.depth }))}
            onchange={(id) => (folderId = id)}
          />
        {/await}
      </div>
    {:else}
      <p>{count === 1 ? 'This item' : items} will be deleted permanently. This cannot be undone.</p>
    {/if}
    {#if error}<p class="error" role="alert">{error}</p>{/if}
    <div class="buttons">
      <button class="button" type="button" onclick={() => dialog.close()}>Cancel</button>
      <button class="button" class:primary={s.mode !== 'purge'} class:danger={s.mode === 'purge'}>{fields ? 'Save' : s.mode === 'move' ? 'Move' : 'Delete forever'}</button>
    </div>
  </form>
</dialog>

<style>
  /* A --shadow-3 sheet (kit.css): title, fields, then the actions with the main one right-most. */
  dialog {
    width: min(440px, calc(100vw - 32px));
    padding: var(--space-6);
    border: 0;
  }
  form {
    display: grid;
    gap: var(--space-4);
  }
  h2 {
    margin: 0;
    font-size: var(--text-xl);
    font-weight: var(--weight-semibold);
  }
  label,
  .pick {
    display: grid;
    gap: 6px;
    color: var(--text-secondary);
    font-size: var(--text-sm);
    font-weight: var(--weight-medium);
  }
  .field {
    width: 100%;
    font-size: var(--text-base);
    font-weight: var(--weight-regular);
  }
  p {
    margin: 0;
    color: var(--text-secondary);
  }
  .error {
    color: var(--warning);
    font-size: var(--text-sm);
  }
  .hint {
    font-weight: var(--weight-regular);
    line-height: 1.45;
  }
  .buttons {
    display: flex;
    justify-content: flex-end;
    gap: var(--space-2);
    margin-top: var(--space-2);
  }
  /* Kit fix-up: page.css's `button { font: inherit; color: inherit }` outranks kit.css's :where() rules. */
  .button {
    font-weight: var(--weight-medium);
  }
  .primary {
    color: var(--accent-text);
  }
  .danger {
    color: light-dark(#fff, #2a0a07);
  }
</style>
