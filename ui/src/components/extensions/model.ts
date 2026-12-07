// The extension menu's data (EXT-011): the `extensions.siteAccess` reply (docs/bridge/extensions.md), checked as
// untrusted input. Pure, so it is unit tested (ui/tests/extmenu.test.mjs).

export type SiteChoice = 'click' | 'site' | 'all';

export interface SiteAccess {
  /** Chromium's host access: on click, on specific sites, on all sites; 'none' asks for no site access. */
  access: 'none' | 'click' | 'specific' | 'all';
  /** The active page's host (empty: not a website). */
  host: string;
  /** The extension asks for this site. */
  canSite: boolean;
  /** It may run on this site without a click. */
  onSite: boolean;
  /** false: installed by policy or part of the browser (no "Remove"). */
  canRemove: boolean;
}

export function parseSiteAccess(reply: unknown): SiteAccess | null {
  const r = reply as Record<string, unknown> | null;
  if (!r || typeof r !== 'object') return null;
  const access = r.access;
  if (access !== 'none' && access !== 'click' && access !== 'specific' && access !== 'all') return null;
  const host = typeof r.host === 'string' && r.host.length <= 253 ? r.host : '';
  return { access, host, canSite: r.canSite === true && !!host, onSite: r.onSite === true, canRemove: r.canRemove !== false };
}

/** The radio rows to show and the checked one (null: the extension asks for no site access). */
export function siteChoices(s: SiteAccess | null): { rows: SiteChoice[]; checked: SiteChoice } | null {
  if (!s || s.access === 'none') return null;
  const rows: SiteChoice[] = s.canSite ? ['click', 'site', 'all'] : ['click', 'all'];
  const checked: SiteChoice = s.access === 'all' ? 'all' : s.onSite && s.canSite ? 'site' : 'click';
  return { rows, checked };
}

export function choiceLabel(c: SiteChoice, host: string): string {
  return c === 'click' ? 'When you click it' : c === 'site' ? `On ${host}` : 'On all sites';
}
