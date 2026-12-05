<script lang="ts">
  // Profile switcher (PRF-002), loaded on first open by ProfileButton. Opens upwards from the sidebar footer.
  // WAI-ARIA menu pattern like the main menu: Up/Down move, Home/End jump, Enter/Space activate, Esc closes and
  // returns focus to the button, Tab or a click elsewhere closes. A profile opens (or focuses) its window through
  // profiles.open; "Add profile" creates one with a default name and opens its window; "Manage profiles" opens the
  // settings section. Contract: docs/bridge/profiles.md.
  import { onMount } from 'svelte';
  import Avatar from './Avatar.svelte';
  import { colorOf, parseProfileList, profileErrorText, type Profile } from '../../lib/profiles';
  import { dismissible } from '../../lib/dismiss';
  import { call, onFeatureEvent, send, ui } from '../../lib/store.svelte';

  let {
    button,
    focus,
    onClose,
  }: { button?: HTMLElement; focus: 'first' | 'last'; onClose: (returnFocus: boolean) => void } = $props();

  let menu: HTMLDivElement | undefined = $state();
  // Until profiles.list answers, the window's own profile stands in (from the state snapshot).
  const self = ui.profile;
  let profiles: Profile[] = $state.raw(
    self ? [{ ...self, color: colorOf(self.color), picture: self.picture ?? '', isDefault: self.id === 1, open: true, createdAt: 0, lastUsed: 0 }] : [],
  );
  let currentId = $state(self?.id ?? 0);
  let message = $state('');

  async function load(): Promise<void> {
    try {
      const list = parseProfileList(await call('profiles.list'));
      profiles = list.profiles;
      currentId = list.currentId;
    } catch (e) {
      message = `Could not load profiles: ${profileErrorText(e)}`;
    }
  }

  const items = () => [...(menu?.querySelectorAll<HTMLElement>('[role="menuitem"]') ?? [])];

  onMount(() => {
    const all = items();
    (focus === 'last' ? all[all.length - 1] : all[0])?.focus();
    void load();
    const off = onFeatureEvent('profiles.changed', () => void load());
    const undismiss = dismissible(() => onClose(false)); // Presses outside the sidebar (lib/dismiss.ts).
    return () => {
      off();
      undismiss();
    };
  });

  async function run(cmd: string, args: Record<string, unknown>): Promise<void> {
    try {
      await call(cmd, args);
      onClose(false);
    } catch (e) {
      message = profileErrorText(e);
    }
  }

  function choose(p: Profile) {
    if (p.id === currentId) onClose(false);
    else void run('profiles.open', { id: p.id });
  }

  function manage() {
    void send('tabs.new', { url: 'veyra://settings/#profiles' });
    onClose(false);
  }

  function onKeydown(e: KeyboardEvent) {
    const all = items();
    const i = all.indexOf(document.activeElement as HTMLElement);
    let next = -1;
    switch (e.key) {
      case 'ArrowDown':
        next = (i + 1) % all.length;
        break;
      case 'ArrowUp':
        next = (i - 1 + all.length) % all.length;
        break;
      case 'Home':
        next = 0;
        break;
      case 'End':
        next = all.length - 1;
        break;
      case 'Escape':
        e.preventDefault();
        onClose(true);
        return;
      case 'Tab':
        onClose(false);
        return;
      default:
        return;
    }
    e.preventDefault();
    all[next]?.focus();
  }

  function onPointerDown(e: PointerEvent) {
    const target = e.target as Node;
    if (!menu?.contains(target) && !button?.contains(target)) onClose(false);
  }

  const stateOf = (p: Profile) => (p.id === currentId ? 'this window' : p.open ? 'open' : '');
</script>

<svelte:window onpointerdown={onPointerDown} onblur={() => onClose(false)} />

<div bind:this={menu} id="profiles-menu" class="menu" role="menu" aria-label="Profiles" tabindex="-1" onkeydown={onKeydown}>
  <div role="group" aria-labelledby="profiles-menu-caption">
    <span class="caption" id="profiles-menu-caption">Profiles</span>
    {#each profiles as p (p.id)}
      {@const s = stateOf(p)}
      <button type="button" role="menuitem" tabindex="-1" aria-label={s ? `${p.name}, ${s}` : p.name} onclick={() => choose(p)}>
        <Avatar name={p.name} color={p.color} avatar={p.avatar} picture={ui.private ? '' : p.picture} />
        <span class="name">{p.name}</span>
        {#if p.id === currentId}
          <svg class="icon mark" width="14" height="14" viewBox="0 0 24 24" aria-hidden="true"><path d="M5 12.5l4.5 4.5L19 7.5" /></svg>
        {:else if p.open}
          <span class="dot" aria-hidden="true" title="Open"></span>
        {/if}
      </button>
    {/each}
  </div>
  <hr />
  <button type="button" role="menuitem" tabindex="-1" onclick={() => run('profiles.create', { open: true })}>
    <svg class="icon" width="16" height="16" viewBox="0 0 24 24" aria-hidden="true"><path d="M12 5v14M5 12h14" /></svg>
    <span class="name">Add profile</span>
  </button>
  <button type="button" role="menuitem" tabindex="-1" onclick={manage}>
    <svg class="icon" width="16" height="16" viewBox="0 0 24 24" aria-hidden="true">
      <circle cx="12" cy="8.5" r="3.5" />
      <path d="M5 19.5c1.2-3.3 3.8-5 7-5s5.8 1.7 7 5" />
    </svg>
    <span class="name">Manage profiles</span>
  </button>
  {#if message}<p class="msg" role="alert">{message}</p>{/if}
</div>

<style>
  /* A raised sheet like the main menu, opening upwards from the footer and growing from the avatar button. */
  .menu {
    position: absolute;
    z-index: 10;
    bottom: calc(100% + var(--space-1));
    left: var(--space-2);
    right: var(--space-2);
    max-width: 280px;
    max-height: calc(100vh - 64px);
    overflow-y: auto;
    padding: var(--space-1);
    border: var(--border-w) solid var(--border);
    border-radius: var(--radius-lg);
    background: var(--surface-raised);
    box-shadow: var(--rim), var(--shadow-popover);
    transform-origin: 104px 100%;
    --pop-from: 4px;
    --avatar-size: 20px;
    scrollbar-width: thin;
    scrollbar-color: var(--border-strong) transparent;
  }
  .menu:focus-visible {
    outline: none;
  }
  .caption {
    display: block;
    padding: 6px 10px var(--space-1);
    color: var(--text-secondary);
    font-size: var(--text-xs);
    font-weight: var(--weight-medium);
  }
  button {
    display: flex;
    align-items: center;
    gap: 10px;
    width: 100%;
    height: var(--row-h);
    padding: 0 10px 0 6px;
    border-radius: var(--radius-md);
    color: var(--text-primary);
    text-align: left;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  button:hover,
  button:focus-visible {
    background: var(--surface-hover);
    transition-duration: var(--motion-instant), var(--motion-standard);
  }
  button:active {
    background: var(--surface-pressed);
    scale: 0.985;
  }
  button:focus-visible {
    outline: none;
    box-shadow: inset 0 0 0 var(--focus-w) var(--focus-ring);
  }
  button > .icon {
    width: 20px;
    color: var(--text-secondary);
  }
  .name {
    flex: 1;
    min-width: 0;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  button > .mark {
    width: 14px;
    color: var(--accent);
  }
  .dot {
    flex: none;
    width: 6px;
    height: 6px;
    margin-right: 4px;
    border-radius: 50%;
    background: var(--text-tertiary);
  }
  hr {
    height: 1px;
    margin: var(--space-1) 10px;
    border: 0;
    background: var(--border);
  }
  .msg {
    margin: var(--space-1) 10px 6px;
    color: var(--danger);
    font-size: var(--text-xs);
  }
  @media (forced-colors: active) {
    button:focus-visible,
    button:hover {
      outline: 2px solid Highlight;
    }
    .dot {
      background: CanvasText;
    }
  }
  /* The button that opened this, while it is open (in this lazy chunk, so it costs the startup CSS nothing). */
  :global(.footer .profile[aria-expanded='true']) {
    background: var(--surface-pressed);
    color: var(--text-primary);
  }
</style>