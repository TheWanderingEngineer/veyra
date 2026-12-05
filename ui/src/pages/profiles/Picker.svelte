<script lang="ts">
  // veyra://profiles/ (PRF-002): the profile picker. Shown in a small window at startup when "Show profile picker
  // at startup" is on, and usable in a normal tab. Click or Enter on a profile opens it (the browser then closes the
  // picker window); arrow keys move between the cards. Data: ./api.ts, docs/bridge/profiles.md.
  import { onMount, tick } from 'svelte';
  import { api, isMock } from './api';
  import Avatar from '../../components/profiles/Avatar.svelte';
  import Checkbox from '../../lib/controls/Checkbox.svelte';
  import { profileErrorText, type ProfileList } from '../../lib/profiles';

  let list: ProfileList | null = $state.raw(null);
  let error = $state('');
  let adding = $state(false);
  let name = $state('');
  let busy = $state(false);
  let grid: HTMLElement | undefined = $state();

  async function load(): Promise<void> {
    try {
      list = await api.list();
    } catch (e) {
      error = `Profiles could not be loaded: ${profileErrorText(e)}`;
    }
  }

  onMount(() => {
    api.onChanged(() => void load());
    void load().then(async () => {
      await tick();
      // Start on the most recently used profile, so Enter opens it.
      const last = list?.profiles.reduce((a, b) => (b.lastUsed > a.lastUsed ? b : a), list.profiles[0]!);
      (last ? document.getElementById(`profile-${last.id}`) : grid?.querySelector('button'))?.focus();
    });
  });

  async function open(id: number): Promise<void> {
    if (busy) return;
    busy = true;
    error = '';
    try {
      await api.open(id);
    } catch (e) {
      error = `Could not open the profile: ${profileErrorText(e)}`;
    } finally {
      busy = false;
    }
  }

  async function create(e: SubmitEvent): Promise<void> {
    e.preventDefault();
    if (busy) return;
    busy = true;
    error = '';
    try {
      const p = await api.create(name.trim());
      name = '';
      adding = false;
      // profiles.changed reloads the list too, but the dev mock sends no events.
      await load();
      await tick();
      document.getElementById(`profile-${p.id}`)?.focus();
      await api.open(p.id);
    } catch (err) {
      error = `Could not add the profile: ${profileErrorText(err)}`;
    } finally {
      busy = false;
    }
  }

  async function startAdding(): Promise<void> {
    adding = true;
    await tick();
    document.getElementById('new-name')?.focus();
  }

  async function cancelAdding(): Promise<void> {
    adding = false;
    name = '';
    await tick();
    document.getElementById('add-card')?.focus();
  }

  async function setPicker(enabled: boolean): Promise<void> {
    try {
      await api.setPickerAtStartup(enabled);
      if (list) list = { ...list, pickerAtStartup: enabled };
    } catch (e) {
      error = `Could not change the setting: ${profileErrorText(e)}`;
    }
  }

  /** Arrow keys move between the cards (a grid of 3 columns, 2 when narrow). */
  function onGridKeydown(e: KeyboardEvent): void {
    const cards = [...(grid?.querySelectorAll<HTMLElement>('.card') ?? [])];
    const i = cards.indexOf(document.activeElement as HTMLElement);
    if (i < 0) return;
    const columns = grid ? getComputedStyle(grid).gridTemplateColumns.split(' ').length : 1;
    const step: Record<string, number> = { ArrowLeft: -1, ArrowRight: 1, ArrowUp: -columns, ArrowDown: columns };
    let next = e.key in step ? i + step[e.key]! : e.key === 'Home' ? 0 : e.key === 'End' ? cards.length - 1 : -1;
    if (next < 0 && e.key in step) next = i;
    if (next < 0) return;
    e.preventDefault();
    cards[Math.min(next, cards.length - 1)]?.focus();
  }

  const status = (id: number, open: boolean) => (id === list?.currentId ? 'This window' : open ? 'Open' : '');
</script>

<main>
  <header class="head">
    <svg class="mark" viewBox="0 -5 176.09 150" width="28" height="24" aria-hidden="true">
      <path class="fold-back" d="M125.54 -5L176.09 -5L117.73 134.44L92.46 74.05Z" />
      <path class="fold-front" d="M0 -5L50.54 -5L113.32 145L62.77 145Z" />
    </svg>
    <h1>Choose a profile</h1>
    <p class="sub">Each profile keeps its own history, bookmarks, cookies and extensions.</p>
  </header>

  {#if isMock}<p class="note">Development mock: changes are not saved.</p>{/if}

  <!-- Arrow keys bubble up from the card buttons. -->
  <!-- svelte-ignore a11y_no_noninteractive_element_interactions -->
  <div class="grid" role="list" aria-label="Profiles" bind:this={grid} onkeydown={onGridKeydown}>
    {#if list}
      {#each list.profiles as p (p.id)}
        {@const s = status(p.id, p.open)}
        <div role="listitem">
          <button id="profile-{p.id}" class="card" type="button" aria-label={s ? `${p.name}, ${s}` : p.name} onclick={() => open(p.id)}>
            <Avatar name={p.name} color={p.color} avatar={p.avatar} picture={p.picture} />
            <span class="name">{p.name}</span>
            <span class="state" class:here={p.id === list.currentId}>{s}</span>
          </button>
        </div>
      {/each}
      <div role="listitem">
        <button id="add-card" class="card add" type="button" aria-expanded={adding} aria-controls="add-form" onclick={startAdding}>
          <span class="plus" aria-hidden="true">
            <svg width="20" height="20" viewBox="0 0 24 24"><path d="M12 5v14M5 12h14" /></svg>
          </span>
          <span class="name">Add profile</span>
          <span class="state"></span>
        </button>
      </div>
    {:else if !error}
      {#each [0, 1, 2] as i (i)}<div class="card skeleton" aria-hidden="true"></div>{/each}
    {/if}
  </div>

  {#if adding}
    <!-- svelte-ignore a11y_no_noninteractive_element_interactions -->
    <form id="add-form" class="add-form" onsubmit={create} onkeydown={(e) => e.key === 'Escape' && cancelAdding()}>
      <input
        id="new-name"
        class="field"
        type="text"
        maxlength="40"
        value={name}
        oninput={(e) => (name = e.currentTarget.value)}
        placeholder="Name (optional)"
        aria-label="Name of the new profile"
        autocomplete="off"
        spellcheck="false"
      />
      <button class="button primary" type="submit" disabled={busy}>Add and open</button>
      <button class="button" type="button" onclick={cancelAdding}>Cancel</button>
    </form>
  {/if}

  {#if error}<p class="error" role="alert">{error}</p>{/if}

  {#if list}
    <label class="startup">
      <Checkbox checked={list.pickerAtStartup} onchange={(e) => setPicker(e.currentTarget.checked)} />
      Show this at startup
    </label>
  {/if}
</main>

<style>
  main {
    display: flex;
    flex-direction: column;
    gap: var(--space-5);
    max-width: 500px;
    min-height: 100vh;
    margin: 0 auto;
    padding: var(--space-6);
  }
  header {
    display: grid;
    justify-items: center;
    gap: var(--space-2);
    padding-top: var(--space-6);
    text-align: center;
  }
  h1 {
    margin: 0;
    font-size: var(--text-4xl);
    line-height: 1.2;
  }
  .card :global(.avatar) {
    box-shadow:
      inset 0 0 0 1px light-dark(rgb(255 255 255 / 0.14), rgb(19 18 26 / 0.12)),
      0 1px 2px light-dark(rgb(19 18 26 / 0.12), rgb(0 0 0 / 0.3));
  }

  @media (max-width: 400px) {
    main {
      padding: var(--space-4);
    }
  }
  /* Page-only class names, written global to keep the page within its CSS budget (Svelte's scoping hash costs
     15-23 bytes per selector); none of them is used by a component on this page. */
  :global {
    .mark {
      margin-bottom: var(--space-2);
    }
    .mark .fold-front {
      fill: var(--fold-front);
    }
    .mark .fold-back {
      fill: var(--fold-back);
    }
    .sub {
      text-wrap: balance;
    }
    .sub,
    .note {
      margin: 0;
      color: var(--text-secondary);
    }
    .note {
      text-align: center;
      font-size: var(--text-sm);
    }
  
    .grid {
      display: grid;
      grid-template-columns: repeat(3, minmax(0, 1fr));
      gap: var(--space-3);
      margin-top: var(--space-2);
    }
    /* Profiles are sheets (kit .card, restyled by the finish) that lift towards the pointer: a small rise and a
       deeper shadow that fades in on a layer of its own, so the finish's own shadow stays as it is. */
    .card {
      position: relative;
      display: flex;
      flex-direction: column;
      align-items: center;
      gap: var(--space-2);
      width: 100%;
      min-height: 132px;
      padding: var(--space-5) var(--space-2) var(--space-3);
      border: 0;
      color: var(--text-primary);
      --avatar-size: 56px;
      transition:
        translate var(--motion-standard) var(--ease-spring),
        scale var(--motion-standard) var(--ease-spring);
    }
    .card::after {
      content: '';
      position: absolute;
      inset: 0;
      border-radius: inherit;
      box-shadow: var(--shadow-popover);
      opacity: 0;
      pointer-events: none;
      transition: opacity var(--motion-micro) var(--ease-out);
    }
    .card:hover:not(.skeleton) {
      translate: 0 -2px;
    }
    .card:hover:not(.skeleton)::after {
      opacity: 1;
      transition-duration: var(--motion-standard);
    }
    .card:active:not(.skeleton) {
      translate: 0;
      scale: 0.98;
      transition-duration: var(--motion-instant);
    }
    .name {
      max-width: 100%;
      margin-top: var(--space-1);
      overflow: hidden;
      text-overflow: ellipsis;
      white-space: nowrap;
      font-weight: var(--weight-medium);
    }
    .state {
      min-height: 16px;
      line-height: 16px;
      color: var(--text-secondary);
      font-size: var(--text-sm);
    }
    .state.here {
      color: var(--accent);
      font-weight: var(--weight-medium);
    }
    .plus {
      display: grid;
      place-items: center;
      width: 56px;
      height: 56px;
      border: 1.5px dashed var(--border-strong);
      border-radius: 50%;
      color: var(--text-secondary);
      transition: color var(--motion-micro) var(--ease-out);
    }
    .add:hover .plus {
      color: var(--accent);
    }
    .plus svg {
      fill: none;
      stroke: currentColor;
      stroke-width: 1.75;
      stroke-linecap: round;
    }
    .skeleton {
      opacity: 0.55;
    }
  
    .add-form {
      display: flex;
      gap: var(--space-2);
    }
    .add-form .field {
      flex: 1;
      min-width: 0;
    }
    /* Kit fix-up: page.css's `button { font: inherit; color: inherit }` outranks kit.css's :where() rules. */
    .button {
      font-weight: var(--weight-medium);
    }
    .button.primary {
      color: var(--accent-text);
    }
    .error {
      margin: 0;
      color: var(--warning);
      text-align: center;
    }
    .startup {
      display: flex;
      align-items: center;
      justify-content: center;
      gap: var(--space-2);
      margin-top: auto;
      color: var(--text-secondary);
      font-size: var(--text-md);
    }
  
    @media (max-width: 400px) {
      .grid {
        grid-template-columns: repeat(2, minmax(0, 1fr));
      }
    }
    @media (forced-colors: active) {
      .card {
        border: 1px solid CanvasText;
      }
    }
  }
</style>
