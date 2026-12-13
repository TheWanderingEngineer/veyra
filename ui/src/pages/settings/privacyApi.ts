// Data layer of the privacy and security settings (PrivacySection.svelte) and the site settings / site data page
// (Sites.svelte, veyra://settings/site/...), both lazily loaded. Contract: docs/bridge/privacy.md (PRIV-010,
// PRIV-014, PRIV-015, SEC-022, SEC-023, PERM-003, PERM-006, PERM-007). Every reply is untrusted input and is
// validated here. MED-005 adds the "autoplay" permission (same commands).
import { api } from './api';

export type ReferrerPolicy = 'chromium' | 'trim' | 'strict';
export type WebRtcPolicy = 'default' | 'public-only' | 'proxy-only';
export type DnsMode = 'off' | 'automatic' | 'secure';
export type CookieRule = 'default' | 'allow' | 'session' | 'block';
export type PermValue = 'default' | 'allow' | 'block' | 'ask';

export interface DnsProvider {
  id: string;
  name: string;
  template: string;
}

export interface PrivacySettings {
  blockThirdPartyCookies: boolean;
  referrerPolicy: ReferrerPolicy;
  webrtcPolicy: WebRtcPolicy;
  thirdPartyAllowed: string[];
  /** providerName: short name of the stored server ("Quad9", a custom host); "" if none. */
  dns: { mode: DnsMode; provider: string; providerName: string; custom: string; editable: boolean };
  dnsProviders: DnsProvider[];
}

export interface SiteSummary {
  site: string;
  origin: string;
  cookies: number;
  cookieRule: CookieRule;
  permissions: number;
}

export interface Permission {
  name: string;
  value: PermValue;
  effective: PermValue;
  default: PermValue;
  canAsk: boolean;
}

export interface CookieInfo {
  name: string;
  domain: string;
  path: string;
  size: number;
  secure: boolean;
  httpOnly: boolean;
  session: boolean;
  expires: number;
  sameSite: string;
}

export interface SiteDetails {
  origin: string;
  site: string;
  permissions: Permission[];
  cookieRule: CookieRule;
  thirdPartyCookiesBlocked: boolean;
  cookies: CookieInfo[];
  cookieCount: number;
  /** Bytes of quota-managed storage (IndexedDB, Cache Storage, ...), -1 if unknown. */
  storageUsage: number;
}

type Obj = Record<string, unknown>;
const isObj = (v: unknown): v is Obj => typeof v === 'object' && v !== null && !Array.isArray(v);
const str = (v: unknown, max: number): string => (typeof v === 'string' ? v.slice(0, max) : '');
const num = (v: unknown): number => (typeof v === 'number' && Number.isFinite(v) ? v : 0);
const oneOf = <T extends string>(v: unknown, values: readonly T[], fallback: T): T =>
  values.includes(v as T) ? (v as T) : fallback;
const strings = (v: unknown, max: number, limit: number): string[] =>
  Array.isArray(v) ? v.filter((s): s is string => typeof s === 'string' && s.length > 0 && s.length <= max).slice(0, limit) : [];

const RULES = ['default', 'allow', 'session', 'block'] as const;
const VALUES = ['default', 'allow', 'block', 'ask'] as const;

export function parseSettings(v: unknown): PrivacySettings {
  if (!isObj(v) || typeof v.blockThirdPartyCookies !== 'boolean') throw new Error('malformed privacy settings');
  const dns = isObj(v.dns) ? v.dns : {};
  return {
    blockThirdPartyCookies: v.blockThirdPartyCookies,
    referrerPolicy: oneOf(v.referrerPolicy, ['chromium', 'trim', 'strict'] as const, 'trim'),
    webrtcPolicy: oneOf(v.webrtcPolicy, ['default', 'public-only', 'proxy-only'] as const, 'public-only'),
    thirdPartyAllowed: strings(v.thirdPartyAllowed, 253, 5000),
    dns: {
      mode: oneOf(dns.mode, ['off', 'automatic', 'secure'] as const, 'automatic'),
      provider: str(dns.provider, 32),
      providerName: str(dns.providerName, 64),
      custom: str(dns.custom, 512),
      editable: dns.editable === true,
    },
    dnsProviders: (Array.isArray(v.dnsProviders) ? v.dnsProviders : [])
      .filter((p): p is Obj => isObj(p) && typeof p.id === 'string' && typeof p.name === 'string')
      .slice(0, 20)
      .map((p) => ({ id: str(p.id, 32), name: str(p.name, 64), template: str(p.template, 512) })),
  };
}

function parseSites(v: unknown): { sites: SiteSummary[]; totalCookies: number } {
  if (!isObj(v) || !Array.isArray(v.sites)) throw new Error('malformed site list');
  const sites = v.sites
    .filter((s): s is Obj => isObj(s) && typeof s.site === 'string' && s.site.length > 0 && s.site.length <= 255)
    .slice(0, 2000)
    .map((s) => ({
      site: s.site as string,
      origin: str(s.origin, 2048),
      cookies: num(s.cookies),
      cookieRule: oneOf(s.cookieRule, RULES, 'default'),
      permissions: num(s.permissions),
    }));
  return { sites, totalCookies: num(v.totalCookies) };
}

function parsePermission(v: unknown): Permission | null {
  if (!isObj(v) || typeof v.name !== 'string' || v.name.length > 32) return null;
  return {
    name: v.name,
    value: oneOf(v.value, VALUES, 'default'),
    effective: oneOf(v.effective, VALUES, 'default'),
    default: oneOf(v.default, VALUES, 'default'),
    canAsk: v.canAsk === true,
  };
}

export function parseSite(v: unknown): SiteDetails {
  if (!isObj(v) || typeof v.origin !== 'string' || typeof v.site !== 'string') throw new Error('malformed site');
  const cookies = (Array.isArray(v.cookies) ? v.cookies : [])
    .filter((c): c is Obj => isObj(c) && typeof c.name === 'string')
    .slice(0, 500)
    .map((c) => ({
      name: str(c.name, 256),
      domain: str(c.domain, 255),
      path: str(c.path, 256),
      size: num(c.size),
      secure: c.secure === true,
      httpOnly: c.httpOnly === true,
      session: c.session === true,
      expires: num(c.expires),
      sameSite: str(c.sameSite, 16),
    }));
  return {
    origin: v.origin.slice(0, 2048),
    site: v.site.slice(0, 255),
    permissions: (Array.isArray(v.permissions) ? v.permissions : []).map(parsePermission).filter((p): p is Permission => p !== null),
    cookieRule: oneOf(v.cookieRule, RULES, 'default'),
    thirdPartyCookiesBlocked: v.thirdPartyCookiesBlocked !== false,
    cookies,
    cookieCount: num(v.cookieCount),
    storageUsage: typeof v.storageUsage === 'number' && Number.isFinite(v.storageUsage) ? v.storageUsage : -1,
  };
}

function parseDefaults(v: unknown): Permission[] {
  if (!isObj(v) || !Array.isArray(v.permissions)) throw new Error('malformed defaults');
  return v.permissions.map(parsePermission).filter((p): p is Permission => p !== null);
}

export const privacy = {
  settings: async () => parseSettings(await api.call('privacy.getSettings')),
  setSettings: async (partial: Partial<Pick<PrivacySettings, 'blockThirdPartyCookies' | 'referrerPolicy' | 'webrtcPolicy'>>) =>
    parseSettings(await api.call('privacy.setSettings', partial)),
  setDns: async (mode: DnsMode, provider?: string, custom?: string) =>
    parseSettings(await api.call('privacy.setDns', mode === 'secure' ? { mode, provider, custom: custom ?? '' } : { mode })),
  sites: async () => parseSites(await api.call('privacy.listSites')),
  site: async (origin: string) => parseSite(await api.call('privacy.getSite', { origin })),
  setPermission: (origin: string, name: string, value: PermValue) =>
    api.call('privacy.setSitePermission', { origin, name, value }),
  setCookies: (site: string, rule: CookieRule) => api.call('privacy.setSiteCookies', { site, rule }),
  resetSite: (origin: string) => api.call('privacy.resetSite', { origin }),
  clearSite: (origin: string) => api.call('privacy.clearSiteData', { origin }),
  clearAll: () => api.call('privacy.clearAllSiteData'),
  defaults: async () => parseDefaults(await api.call('privacy.getDefaults')),
  setDefault: (name: string, value: PermValue) => api.call('privacy.setDefault', { name, value }),
};

/** Labels of the permissions the site page shows (order from the browser). */
export const PERMISSION_LABELS: Record<string, string> = {
  location: 'Location',
  camera: 'Camera',
  microphone: 'Microphone',
  notifications: 'Notifications',
  clipboard: 'Clipboard',
  automaticDownloads: 'Automatic downloads',
  popups: 'Pop-ups and redirects',
  javascript: 'JavaScript',
  images: 'Images',
  sound: 'Sound',
  autoplay: 'Autoplay with sound',
};

/** Extra explanation under a permission's label (MED-005: what autoplay "block" does and does not do). */
export const PERMISSION_HINTS: Record<string, string> = {
  autoplay: 'Block: media with sound waits until you interact with the page. Muted videos may still play.',
};

export const VALUE_LABELS: Record<PermValue, string> = { default: 'Default', allow: 'Allow', block: 'Block', ask: 'Ask' };

export const RULE_LABELS: Record<CookieRule, string> = {
  default: 'Default',
  allow: 'Allow third-party cookies on this site',
  session: 'Clear cookies when Veyra closes',
  block: 'Block all cookies',
};

/** Client-side routes of the settings document (main.ts listens): veyra://settings/site/... and back. */
export function go(path: string): void {
  history.pushState(null, '', path);
  dispatchEvent(new Event('veyra:route'));
}

/** veyra://settings/site/<origin> for an origin. */
export const sitePath = (origin: string) => `/site/${origin}`;

export function formatBytes(n: number): string {
  if (n < 0) return 'unknown';
  if (n < 1024) return `${n} B`;
  if (n < 1024 * 1024) return `${(n / 1024).toFixed(1)} KB`;
  return `${(n / (1024 * 1024)).toFixed(1)} MB`;
}
