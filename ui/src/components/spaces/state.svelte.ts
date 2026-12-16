// This window's spaces (WS-002), shared by the switcher (host.ts) and the tab menu's "Move to space" (TabMenu.svelte):
// filled from `spaces.list` and the `spaces.state` event by host.ts. Empty until the host started (private windows:
// never, they have no spaces).
import { call } from '../../lib/store.svelte';
import { toast } from '../../lib/toast';
import { nextSpaceName, type SpaceInfo, type SpacesState } from './model';

export const spaces: SpacesState = $state({ active: '', spaces: [] });

export function setSpaces(s: SpacesState): void {
  spaces.active = s.active;
  spaces.spaces = s.spaces;
}

const failed = (what: string, e: unknown) =>
  toast(`Could not ${what} (${e instanceof Error ? e.message : String(e)})`, { kind: 'error' });

/** Moves tabs (or a whole group) to space |id|; the tabs leave this list. */
export async function moveToSpace(id: string, target: { ids?: number[]; group?: number }): Promise<void> {
  try {
    await call('spaces.moveTabs', { space: id, ...target });
    const s = spaces.spaces.find((x) => x.id === id);
    const n = target.ids?.length ?? 0;
    toast(`Moved ${target.group ? 'the group' : n === 1 ? 'the tab' : `${n} tabs`} to ${s?.name ?? 'the space'}`, {
      action: { label: 'Show', run: () => void call('spaces.switch', { id }).catch(() => {}) },
    });
  } catch (e) {
    failed('move the tabs', e);
  }
}

/** A new space (named "Space N"), optionally with tabs moved into it; |show|: switch to it. */
export async function newSpace(opts: { ids?: number[]; show?: boolean } = {}): Promise<string | null> {
  try {
    const r = (await call('spaces.create', { name: nextSpaceName(spaces.spaces), switch: opts.show ?? !opts.ids, ids: opts.ids ?? [] })) as {
      id?: unknown;
    };
    if (typeof r?.id !== 'string') return null;
    const sid = r.id;
    if (opts.ids?.length) {
      toast(`Moved ${opts.ids.length === 1 ? 'the tab' : `${opts.ids.length} tabs`} to a new space`, {
        action: { label: 'Show', run: () => void call('spaces.switch', { id: sid }).catch(() => {}) },
      });
    }
    return sid;
  } catch (e) {
    failed('create the space', e);
    return null;
  }
}

/** The spaces tabs can move to from here (every one but the shown space). */
export const otherSpaces = (): SpaceInfo[] => spaces.spaces.filter((s) => s.id !== spaces.active);
