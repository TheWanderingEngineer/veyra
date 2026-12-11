<script lang="ts">
  // The sidebar's agent overlay (AGT-004, AGT-005), a lazy chunk mounted by host.svelte.ts:
  //  - an accent glow around the panel and a "Claude is using Veyra" pill with Stop, in the agent's window (or the
  //    window with its tabs in "current" mode) while a session is active; an idle "Claude's window" pill otherwise;
  //  - approval cards for sensitive calls (every normal window): Allow once / Allow for this session / Deny. No
  //    answer before the countdown ends counts as Deny (the connector decides; the card just goes).
  // Collapsed panel (rail): a single attention button that opens the panel.
  import { agent, type AgentApproval } from './host.svelte';
  import { call, send, ui } from '../../lib/store.svelte';
  import './agent.css';

  const s = $derived(agent.s);
  const busy = $derived(!!s && agent.here && (s.active || s.inFlight > 0));
  const cards = $derived(s?.approvals ?? []);
  const client = $derived(s?.sessions[0]?.client || 'Claude');
  let answering = $state(new Set<number>());
  let failed = $state('');

  async function answer(a: AgentApproval, how: 'once' | 'session' | 'deny'): Promise<void> {
    answering = new Set(answering).add(a.id);
    try {
      await call('agent.answer', { id: a.id, answer: how });
      failed = '';
    } catch {
      failed = 'That request has already ended.';
    }
  }

  async function stop(): Promise<void> {
    try {
      await call('agent.stop');
    } catch {
      failed = 'Could not stop the connector. Turn it off in Settings.';
    }
  }

  // Time left, from the state's snapshot (the bar runs in CSS).
  const left = (a: AgentApproval) => Math.max(0, a.remainingMs - (Date.now() - agent.at));
  const minutes = (ms: number) => (ms >= 90_000 ? `${Math.round(ms / 60_000)} min` : `${Math.max(1, Math.round(ms / 1000))} s`);
</script>

{#if busy}<div class="agent-glow" aria-hidden="true"></div>{/if}

{#if ui.rail}
  {#if cards.length || agent.here}
    <button
      class="agent-rail"
      class:ask={cards.length > 0}
      title={cards.length ? `${client} is asking for permission` : `${client} is using Veyra`}
      aria-label={cards.length ? `${client} is asking for permission: open the panel` : `${client} is using Veyra: open the panel`}
      onclick={() => void send('sidebar.setCollapsed', { collapsed: false })}
    >
      <span class="dot" class:live={busy}></span>
    </button>
  {/if}
{:else}
  <div class="agent-stack" role="region" aria-label="Claude">
    {#each cards as a (a.id)}
      <article class="agent-card" aria-labelledby="agent-ask-{a.id}" aria-describedby="agent-detail-{a.id}">
        <div class="head">
          <span class="who">{a.client || client}</span>
          <span class="asks">asks to</span>
        </div>
        <h2 id="agent-ask-{a.id}">{a.title}</h2>
        <p id="agent-detail-{a.id}" class="detail">{a.detail}</p>
        {#if a.site}<p class="site">{a.site}</p>{/if}
        <div class="timer" title="No answer counts as Deny">
          <span class="bar" style:animation-duration="{left(a)}ms" style:--start="{Math.min(1, left(a) / Math.max(1, a.timeoutMs))}"></span>
          <span class="sr">No answer within {minutes(left(a))} counts as Deny.</span>
        </div>
        <div class="actions">
          <button class="primary" disabled={answering.has(a.id)} onclick={() => void answer(a, 'once')}>Allow once</button>
          <button disabled={answering.has(a.id)} onclick={() => void answer(a, 'session')}>Allow for this session</button>
          <button class="deny" disabled={answering.has(a.id)} onclick={() => void answer(a, 'deny')}>Deny</button>
        </div>
      </article>
    {/each}

    {#if agent.here && s}
      <div class="agent-pill" class:live={busy} role="status">
        <span class="dot" class:live={busy} aria-hidden="true"></span>
        <span class="text">{busy ? `${client} is using Veyra` : "Claude's window"}</span>
        <button class="stop" onclick={() => void stop()} title="End every Claude session and turn the connector off">Stop</button>
      </div>
    {/if}
    {#if failed}<p class="agent-error" role="alert">{failed}</p>{/if}
  </div>
{/if}
