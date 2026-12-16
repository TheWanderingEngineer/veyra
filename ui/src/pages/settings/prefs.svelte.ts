// The profile's preferences (settings.getAll, docs/bridge/settings.md) shared by the settings page and its lazily
// loaded sections: Settings.svelte loads them and applies settings.changed events; a section reads `prefs.get(key)`
// and writes with `prefs.set(key, value)` (failures become an error toast).
import { api, type Pref, type PrefValue } from './api';
import { applyFinish, applyTheme, finishParamKey, isFinishName } from '../../lib/theme';
import { paramValues } from './finishValues';
import { say } from './say';

const PALETTE = 'appearance.palette';
const message = (e: unknown) => (e instanceof Error ? e.message : String(e));

class Prefs {
  all = $state.raw<Map<string, Pref>>(new Map());
  /** Why the last load failed ('' after a successful one). */
  error = $state('');
  /** True once the first load answered, success or not. */
  settled = $state(false);

  get(key: string): Pref | undefined {
    return this.all.get(key);
  }

  /** Applies a value the browser confirmed (reply or settings.changed event). */
  apply(key: string, value: PrefValue): void {
    const p = this.all.get(key);
    if (!p) return;
    const next = new Map(this.all);
    next.set(key, { ...p, value });
    this.all = next;
    if (key === 'appearance.theme') applyTheme(value);
    if (key === 'appearance.finish' || key === PALETTE || finishParamKey(key)) this.applyFinish();
  }

  /** THM-013: this page shows the stored finish with its parameters right away (the browser tells the others), and
   *  THM-014 the palette's colors with them (its "p*" entries; the browser checked the string). */
  applyFinish(): void {
    const f = this.all.get('appearance.finish')?.value;
    const pal = Object.fromEntries(`${this.all.get(PALETTE)?.value}`.split(';').map((e) => e.split('=')).filter((e) => e[0][0] == 'p').map(([k, v]) => [k, v[0] == '#' ? v : +v]));
    if (isFinishName(f)) applyFinish(f, { ...paramValues(this.all, f), ...pal });
    // THM-004: the browser derives a system palette's accent from the OS accent: take its colors.
    if (isFinishName(f) && pal.pal && `${this.all.get(PALETTE)?.value}`.startsWith('id=system;')) void api.look().then((r) => r?.params && applyFinish(f, r.params), () => {});
  }

  async load(): Promise<void> {
    try {
      const r = await api.all();
      this.all = r.prefs;
      const t = r.prefs.get('appearance.theme');
      if (t) applyTheme(t.value);
      this.applyFinish();
      this.error = '';
    } catch (e) {
      this.error = message(e);
    } finally {
      this.settled = true;
    }
  }

  async set(key: string, value: PrefValue): Promise<void> {
    try {
      const r = await api.set(key, value);
      this.apply(r.key, r.value);
    } catch (e) {
      say(`Could not change the setting: ${message(e)}`, true);
    }
  }

  async reset(key: string): Promise<void> {
    try {
      const r = await api.reset(key);
      this.apply(r.key, r.value);
    } catch (e) {
      say(`Could not reset the setting: ${message(e)}`, true);
    }
  }
}

export const prefs = new Prefs();
