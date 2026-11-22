// Typed access to the profiles bridge (docs/bridge/profiles.md) for veyra://profiles/, the profile picker
// (PRF-002). Allowed here: profiles.list, profiles.create, profiles.open, profiles.setPickerAtStartup.
import { connectPage } from '../../lib/page-bridge';
import { parseProfileList, parseProfileReply, type Profile, type ProfileList } from '../../lib/profiles';

// The dev mock is a separate chunk, only fetched outside CEF (`npm run dev`).
const bridge = connectPage(async (cmd, args) => (await import('./devMock')).devMock(cmd, args));

export const isMock = bridge.mock;

export const api = {
  list: async (): Promise<ProfileList> => parseProfileList(await bridge.call('profiles.list')),
  create: async (name: string): Promise<Profile> => parseProfileReply(await bridge.call('profiles.create', name ? { name } : {})),
  /** Opens (or focuses) the profile's window; in the startup picker window the browser then closes the picker. */
  open: (id: number) => bridge.call('profiles.open', { id }),
  setPickerAtStartup: (enabled: boolean) => bridge.call('profiles.setPickerAtStartup', { enabled }),
  onChanged(listener: () => void): void {
    bridge.subscribe((e) => {
      if (e.event === 'profiles.changed') listener();
    });
  },
};
