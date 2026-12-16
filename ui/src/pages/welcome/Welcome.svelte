<script lang="ts">
  // veyra://welcome/ (ONB-001): the first-run welcome, opened once in the first window of a new profile
  // (app/features/welcome/welcome_feature.cc) and again from Settings → About. Six short steps, each skippable:
  // welcome, import from Chrome / Edge / Brave, theme, privacy at a glance, sync, tips. "Skip" on any step and
  // "Start browsing" at the end mark it done; it never opens by itself again. Contract: docs/bridge/welcome.md.
  import { onMount, tick } from 'svelte';
  import { connectPage } from '../../lib/page-bridge';
  import Segmented from '../../lib/controls/Segmented.svelte';
  import { MODES, STEPS, STEP_TITLES, THEMES, dnsText, parseState, themeIdOf, tips, type StepId, type WelcomeState } from './steps';

  const bridge = connectPage();
  const call = (cmd: string, args?: Record<string, unknown>) => bridge.call(cmd, args);

  let index = $state(0);
  let ws = $state<WelcomeState>(parseState({}));
  let note = $state('');
  let heading: HTMLHeadingElement | undefined = $state();

  const step = $derived<StepId>(STEPS[index]);
  const themeId = $derived(themeIdOf(ws.palette));
  const tipList = $derived(tips(ws.mac));
  // The import panel is a chunk of its own, loaded when its step is reached.
  let ImportPanel = $state.raw<typeof import('../../components/import/ImportPanel.svelte').default | null>(null);
  $effect(() => {
    if (step === 'import' && !ImportPanel) void import('../../components/import/ImportPanel.svelte').then((m) => (ImportPanel = m.default));
  });

  async function go(next: number): Promise<void> {
    index = Math.min(Math.max(next, 0), STEPS.length - 1);
    note = '';
    await tick();
    heading?.focus();
  }

  // Marks the welcome done; the browser then shows the new tab page in this tab.
  const finish = () => void call('welcome.done').catch(() => undefined);

  async function set(key: 'theme' | 'palette' | 'shields', value: string): Promise<void> {
    const before = { ...ws };
    if (key === 'theme') ws.theme = value;
    else if (key === 'palette') ws.palette = value;
    else ws.shields = value;
    try {
      await call('welcome.set', { key, value });
    } catch {
      ws = before;
      note = 'That could not be changed. You can change it later in Settings.';
    }
  }

  const openSettings = (section: string) => void call('welcome.openSettings', { section }).catch(() => undefined);

  onMount(() => {
    // Live theme changes (this page's own choices included) arrive as settings.changed (lib/theme.ts).
    bridge.subscribe(() => undefined);
    call('welcome.state').then(
      (v) => (ws = parseState(v)),
      () => undefined,
    );
  });
</script>

<main class="welcome" aria-labelledby="welcome-title">
  <nav class="dots" aria-label="Steps">
    <ol>
      {#each STEPS as s, i (s)}
        <li>
          <button type="button" class="dot" class:on={i === index} class:past={i < index} aria-current={i === index ? 'step' : undefined} aria-label="{STEP_TITLES[s]} (step {i + 1} of {STEPS.length})" onclick={() => go(i)}></button>
        </li>
      {/each}
    </ol>
  </nav>

  <section class="card lg panel" data-step={step}>
    {#if step === 'welcome'}
      <svg class="mark" width="56" height="56" viewBox="260.84 272.84 502.33 502.33" aria-hidden="true" focusable="false">
        <path class="back" d="M604 340L728 340L584.84 682.1L522.84 533.94Z" />
        <path class="front" d="M296 340L420 340L574 708L450 708Z" />
      </svg>
      <h1 id="welcome-title" tabindex="-1" bind:this={heading}>Welcome to Veyra</h1>
      <p class="lead">A quiet, private browser. A few short steps to make it yours: each one can be skipped, and everything can be changed later in Settings.</p>
    {:else if step === 'import'}
      <h1 id="welcome-title" tabindex="-1" bind:this={heading}>Bring your things over</h1>
      <p class="lead">Bookmarks, history and your own search engines from Chrome, Edge or Brave on this computer.</p>
      {#if ImportPanel}<ImportPanel {call} compact onpasswords={() => openSettings('passwords')} />{/if}
    {:else if step === 'theme'}
      <h1 id="welcome-title" tabindex="-1" bind:this={heading}>Pick a look</h1>
      <p class="lead">Light, dark or following your system, and the colors you like.</p>
      <Segmented name="welcome-mode" label="Light or dark" options={MODES} value={ws.theme as (typeof MODES)[number][0]} onchange={(v) => void set('theme', v)} />
      <div class="themes" role="radiogroup" aria-label="Colors">
        {#each THEMES as t (t.id)}
          <button type="button" role="radio" aria-checked={themeId === t.id} class="theme" class:on={themeId === t.id} onclick={() => void set('palette', t.palette)}>
            <span class="swatch" style:background={t.swatch} aria-hidden="true"></span>
            <span>{t.name}</span>
          </button>
        {/each}
      </div>
    {:else if step === 'privacy'}
      <h1 id="welcome-title" tabindex="-1" bind:this={heading}>Private by default</h1>
      <p class="lead">What Veyra already does for you.</p>
      <ul class="facts">
        <li>
          <strong>Shields</strong> block ads and trackers on every site.
          <Segmented
            name="welcome-shields"
            label="Shields level"
            options={[
              ['standard', 'Standard'],
              ['aggressive', 'Strict'],
            ]}
            value={ws.shields === 'aggressive' ? 'aggressive' : 'standard'}
            onchange={(v) => void set('shields', v)}
          />
          <span class="muted small">Strict blocks more and may break a few sites.{ws.shields === 'off' ? ' Shields are off right now.' : ''}</span>
        </li>
        <li><strong>Secure DNS.</strong> {dnsText(ws.dns)}</li>
        <li><strong>Nothing about you is sent.</strong> Veyra sends no usage data, no crash reports and no install IDs, to anyone.</li>
      </ul>
      <button type="button" class="link-button" onclick={() => openSettings('privacy')}>All privacy settings</button>
    {:else if step === 'sync'}
      <h1 id="welcome-title" tabindex="-1" bind:this={heading}>Your devices, in sync</h1>
      <p class="lead">Bookmarks, tabs, history and passwords on all your devices, end-to-end encrypted, on your own server. Optional.</p>
      <div class="row-actions">
        <button type="button" class="button" onclick={() => openSettings('sync')}>Set up sync</button>
        <span class="muted small">Opens Settings → Sync in a new tab.</span>
      </div>
    {:else}
      <h1 id="welcome-title" tabindex="-1" bind:this={heading}>A few things worth knowing</h1>
      <dl class="tips">
        {#each tipList as t (t.title)}
          <div>
            <dt>{t.title}</dt>
            <dd>{t.text}</dd>
          </div>
        {/each}
      </dl>
    {/if}

    {#if note}<p class="note" role="status">{note}</p>{/if}

    <div class="nav">
      {#if index > 0}
        <button type="button" class="button ghost" onclick={() => go(index - 1)}>Back</button>
      {/if}
      <span class="grow"></span>
      {#if index < STEPS.length - 1}
        <button type="button" class="button ghost" onclick={finish}>{index === 0 ? 'Skip all' : 'Skip the rest'}</button>
        <button type="button" class="button primary" onclick={() => go(index + 1)}>{index === 0 ? 'Get started' : 'Next'}</button>
      {:else}
        <button type="button" class="button primary" onclick={finish}>Start browsing</button>
      {/if}
    </div>
  </section>
</main>

<style>
  .welcome {
    display: flex;
    flex-direction: column;
    align-items: center;
    gap: var(--space-5);
    min-height: 100vh;
    padding: 8vh var(--space-5) var(--space-6);
  }
  .dots ol {
    display: flex;
    gap: var(--space-2);
    margin: 0;
    padding: 0;
    list-style: none;
  }
  .dot {
    width: 8px;
    height: 8px;
    padding: 0;
    border: 0;
    border-radius: var(--radius-full);
    background: var(--border-strong);
    cursor: pointer;
    transition:
      width var(--motion-standard) var(--ease-out),
      background-color var(--motion-micro) var(--ease-standard);
  }
  .dot.past {
    background: color-mix(in oklab, var(--accent) 45%, var(--border-strong));
  }
  .dot.on {
    width: 22px;
    background: var(--accent);
  }
  .dot:focus-visible,
  .theme:focus-visible {
    outline: var(--focus-w) solid var(--focus-ring);
    outline-offset: 2px;
  }
  .panel {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
    width: min(640px, 100%);
    padding: var(--space-6);
  }
  @media (prefers-reduced-motion: no-preference) {
    .panel > :global(*) {
      animation: arrive var(--motion-emphasis) var(--ease-out) both;
    }
    .dot {
      transition-duration: var(--motion-standard), var(--motion-micro);
    }
  }
  @media (prefers-reduced-motion: reduce) {
    .dot {
      transition: none;
    }
  }
  @keyframes arrive {
    from {
      opacity: 0;
      translate: 0 4px;
    }
  }
  h1 {
    margin: 0;
    font-size: var(--text-3xl);
    outline: none;
  }
  .lead {
    margin: 0;
    color: var(--text-secondary);
    font-size: var(--text-md);
  }
  .mark .back {
    fill: var(--fold-back);
  }
  .mark .front {
    fill: var(--fold-front);
  }
  .themes {
    display: grid;
    grid-template-columns: repeat(auto-fill, minmax(112px, 1fr));
    gap: var(--space-2);
  }
  .theme {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    padding: 8px 10px;
    border: var(--border-w) solid var(--border);
    border-radius: var(--radius-md);
    background: var(--surface);
    color: var(--text-primary);
    cursor: pointer;
  }
  .theme:hover {
    background: var(--surface-hover);
  }
  .theme.on {
    border-color: var(--accent);
    background: var(--accent-soft);
  }
  .swatch {
    flex: none;
    width: 18px;
    height: 18px;
    border-radius: var(--radius-full);
    box-shadow: inset 0 0 0 1px color-mix(in oklab, var(--text-primary) 12%, transparent);
  }
  .facts {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
    margin: 0;
    padding: 0;
    list-style: none;
  }
  .facts li {
    display: flex;
    flex-direction: column;
    align-items: flex-start;
    gap: var(--space-2);
  }
  .tips {
    display: grid;
    gap: var(--space-3);
    margin: 0;
  }
  .tips dt {
    font-weight: var(--weight-semibold);
  }
  .tips dd {
    margin: 0;
    color: var(--text-secondary);
  }
  .row-actions {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: var(--space-3);
  }
  .muted {
    color: var(--text-secondary);
  }
  .small {
    font-size: var(--text-sm);
  }
  .note {
    margin: 0;
    color: var(--warning);
  }
  .nav {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    margin-block-start: var(--space-2);
  }
  .grow {
    flex: 1;
  }
</style>
