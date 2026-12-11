// The sidebar's side of the Veyra Agent Connector (AGT-004, AGT-005, docs/bridge/agent.md), started by
// PanelChrome.svelte (a lazy chunk, so none of this counts against the sidebar's eager budget):
//  - follows "agent.state" (and asks once with agent.get, for a window opened while a session runs);
//  - mounts AgentOverlay.svelte (lazy) while there is something to show: approval cards (every normal window),
//    the accent glow + "Claude is using Veyra" pill with Stop (the agent's window, or in "current" mode the window
//    with the agent's tabs);
//  - marks the rows of tabs the agent opened (data-agent, styled by the overlay chunk's agent.css).
// Private windows show nothing: the agent never sees them.
import { mount, tick, unmount } from 'svelte';
import { call, onFeatureEvent, ui } from '../../lib/store.svelte';

export interface AgentApproval {
  id: number;
  tool: string;
  title: string;
  detail: string;
  site?: string;
  client: string;
  remainingMs: number;
  timeoutMs: number;
}

export interface AgentState {
  enabled: boolean;
  active: boolean;
  inFlight: number;
  browsing: string;
  agentTabs: number[];
  agentWindowTabs: number[];
  approvals: AgentApproval[];
  sessions: { client: string }[];
}

/** What the overlay shows. `here`: this window is the agent's (or holds its tabs in "current" mode). */
export const agent = $state<{ s: AgentState | null; here: boolean; at: number }>({ s: null, here: false, at: 0 });

let overlay: Record<string, unknown> | null = null;
let loading = false;
let root: HTMLElement | null = null;

function parse(d: Record<string, unknown>): AgentState | null {
  if (typeof d.enabled !== 'boolean') return null;
  const ids = (v: unknown) => (Array.isArray(v) ? v.filter((x): x is number => typeof x === 'number') : []);
  return {
    enabled: d.enabled,
    active: d.active === true,
    inFlight: typeof d.inFlight === 'number' ? d.inFlight : 0,
    browsing: d.browsing === 'current' ? 'current' : 'own',
    agentTabs: ids(d.agentTabs),
    agentWindowTabs: ids(d.agentWindowTabs),
    approvals: Array.isArray(d.approvals) ? (d.approvals as AgentApproval[]) : [],
    sessions: Array.isArray(d.sessions) ? (d.sessions as { client: string }[]) : [],
  };
}

function refresh(): void {
  const s = agent.s;
  const mine = new Set(ui.tabs.map((t) => t.id));
  agent.here = !!s && s.enabled && (s.browsing === 'own' ? s.agentWindowTabs : s.agentTabs).some((id) => mine.has(id));
  const want = !!s && !ui.private && (s.approvals.length > 0 || agent.here);
  if (want && !overlay) void show();
  else if (!want && overlay) hide();
  void tick().then(markRows);
}

async function show(): Promise<void> {
  if (loading || !root) return;
  loading = true;
  try {
    const { default: Overlay } = await import('./AgentOverlay.svelte');
    if (!overlay && root) {
      const host = document.createElement('div');
      host.className = 'agent-host';
      root.append(host);
      overlay = mount(Overlay, { target: host });
    }
  } finally {
    loading = false;
  }
}

function hide(): void {
  if (!overlay) return;
  void unmount(overlay, { outro: true });
  overlay = null;
  setTimeout(() => {
    if (!overlay) root?.querySelectorAll('.agent-host').forEach((el) => el.remove());
  }, 400);
}

// The rows of the agent's tabs (only while the overlay chunk, and with it agent.css, is loaded).
function markRows(): void {
  const ids = new Set((agent.s?.enabled ? agent.s.agentTabs : []).map((id) => `t${id}`));
  for (const row of document.querySelectorAll<HTMLElement>('.tabs .tab[data-key]')) {
    const on = ids.has(row.dataset.key ?? '');
    if (on === row.hasAttribute('data-agent')) continue;
    row.toggleAttribute('data-agent', on);
    if (on) row.setAttribute('aria-roledescription', 'tab used by Claude');
    else row.removeAttribute('aria-roledescription');
  }
}

/** Call once with the sidebar element; returns the cleanup. */
export function startAgent(el: HTMLElement): () => void {
  root = el;
  const apply = (d: Record<string, unknown>) => {
    const s = parse(d);
    if (!s) return;
    agent.s = s;
    agent.at = Date.now();
    refresh();
  };
  const off = onFeatureEvent('agent.state', apply);
  call('agent.get').then((d) => apply(d as Record<string, unknown>), () => {});
  const stopTabs = $effect.root(() => {
    $effect(() => {
      void ui.tabs;
      void ui.private;
      refresh();
    });
  });
  return () => {
    off();
    stopTabs();
    hide();
    root = null;
  };
}
