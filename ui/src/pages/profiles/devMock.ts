// Development stand-in for veyra://profiles/ (`npm run dev` only; lazily imported, never loaded inside CEF).
// The picker window belongs to no profile: currentId 0. Add ?tab to preview the page as opened in a tab of the
// first profile.
import { profilesMock } from '../../lib/profiles-mock';

export async function devMock(cmd: string, args: Record<string, unknown>): Promise<unknown> {
  await new Promise((r) => setTimeout(r, 40));
  return profilesMock(cmd, args, new URLSearchParams(location.search).has('tab') ? 1 : 0);
}
