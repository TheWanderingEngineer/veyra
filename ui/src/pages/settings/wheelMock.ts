// Development stand-in for wheel.* (docs/bridge/wheel.md; `npm run dev` only, lazily imported by devMock.ts).
const LABELS: Record<string, [string, string]> = {
  newTab: ['New tab', 'plus'], back: ['Back', 'back'], forward: ['Forward', 'forward'], reload: ['Reload', 'reload'],
  reopenClosed: ['Reopen', 'reopen'], commandCenter: ['Command', 'command'], history: ['History', 'history'],
  downloads: ['Downloads', 'download'], openVault: ['Open Vault', 'vault'], openStash: ['Open Stash', 'stash'],
  pinTab: ['Pin', 'pin'], muteTab: ['Mute', 'mute'], duplicateTab: ['Duplicate', 'duplicate'], closeTab: ['Close', 'close'],
  ghostTab: ['Ghost tab', 'ghost'], screenshot: ['Screenshot', 'camera'], vaultPage: ['Vault', 'vault'],
  stashPage: ['Stash', 'stash'], sendPage: ['Send', 'send'], copyPageLink: ['Copy link', 'link'],
  bookmark: ['Bookmark', 'bookmark'], readingList: ['Read later', 'glasses'], translatePage: ['Translate', 'translate'],
};
const PAGE = ['newTab', 'screenshot', 'vaultPage', 'sendPage', 'stashPage', 'reopenClosed', 'back', 'commandCenter'];
const state = {
  enabled: true,
  holdMs: 250,
  activation: 'release',
  labels: true,
  size: 'comfortable',
  sync: true,
  fingers: true,
  order: [...PAGE, ...Object.keys(LABELS).filter((k) => !PAGE.includes(k))],
  on: new Set(PAGE),
};

function reply(): unknown {
  const actions = state.order.map((id) => ({ id, on: state.on.has(id), label: LABELS[id]![0], icon: LABELS[id]![1] }));
  const ctx = { actions, defaults: PAGE };
  return {
    enabled: state.enabled,
    holdMs: state.holdMs,
    activation: state.activation,
    labels: state.labels,
    size: state.size,
    sync: state.sync,
    fingers: state.fingers,
    holdChoices: [250, 500, 700, 1000, 1500, 2000],
    contexts: { page: ctx, link: ctx, image: ctx, selection: ctx, video: ctx, veyra: ctx },
  };
}

export function wheelMock(cmd: string, args: Record<string, unknown>): unknown {
  if (cmd === 'wheel.set') Object.assign(state, args);
  if (cmd === 'wheel.setActions' && Array.isArray(args.actions)) {
    const list = args.actions as { id: string; on: boolean }[];
    state.order = list.map((a) => a.id);
    state.on = new Set(list.filter((a) => a.on).map((a) => a.id));
  }
  if (cmd === 'wheel.reset') {
    state.order = [...PAGE, ...Object.keys(LABELS).filter((k) => !PAGE.includes(k))];
    state.on = new Set(PAGE);
  }
  return reply();
}
