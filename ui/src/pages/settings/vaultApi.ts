// Data layer of the "Vault & Stash" section of veyra://settings/ (lazily loaded with VaultSection.svelte; VAULT_SPEC
// §12.5). Contract: docs/bridge/vault.md (the settings page may call vault.status, vault.settings, vault.setSettings,
// vault.clearCache, vault.emptyTrash, vault.syncNow, stash.status, stash.previewTtl, stash.setTtl, stash.clear).
// Replies are validated by the vault page's parsers. Outside CEF the vault dev mock answers (the settings page's own
// mock knows no vault commands).
import type { DeviceSettings, VaultStatus } from '../../lib/vault-types';
import { api, isMock } from './api';
import { parseStatus } from '../vault/parse';
import { parseDeviceSettings } from '../vault/parse2';

const call = async (cmd: string, args: Record<string, unknown> = {}): Promise<unknown> =>
  isMock ? (await import('../vault/devMock')).vaultDevMock(cmd, args) : api.call(cmd, args);

/** Stash lifetime choices (VAULT_SPEC §9, §12.5): presets and the custom range 10 minutes … 30 days. */
export const TTL_PRESETS = [
  [3600, '1 hour'],
  [86400, '24 hours'],
  [604800, '7 days'],
] as const;
export const TTL_MIN = 600;
export const TTL_MAX = 2592000;
export const UNITS = [
  [60, 'minutes'],
  [3600, 'hours'],
  [86400, 'days'],
] as const;

/** Seconds of a custom lifetime, or null when outside 10 minutes … 30 days. */
export function customSeconds(amount: number, unit: number): number | null {
  if (!Number.isFinite(amount) || amount <= 0) return null;
  const s = Math.round(amount * unit);
  return s >= TTL_MIN && s <= TTL_MAX ? s : null;
}

/** The custom form's starting values for a lifetime: the largest unit that divides it. */
export function splitTtl(seconds: number): { amount: number; unit: number } {
  for (const [unit] of [...UNITS].reverse()) if (seconds % unit === 0) return { amount: seconds / unit, unit };
  return { amount: Math.round(seconds / 60), unit: 60 };
}

/** Cache size choices (bytes, D-6: 512 MB default). */
export const CACHE_CHOICES = [
  [268435456, '256 MB'],
  [536870912, '512 MB'],
  [2147483648, '2 GB'],
  [8589934592, '8 GB'],
] as const;

const count = (v: unknown, key: string) => Math.max(0, Math.floor(Number((v as Record<string, unknown> | null)?.[key]) || 0));

export const vaultSettings = {
  status: async (): Promise<VaultStatus> => parseStatus(await call('vault.status')),
  device: async (): Promise<DeviceSettings> => parseDeviceSettings(await call('vault.settings')),
  setDevice: (p: { cacheLimit?: number; meteredLarge?: 'wait' | 'allow' }) => call('vault.setSettings', p),
  clearCache: () => call('vault.clearCache'),
  emptyTrash: async () => count(await call('vault.emptyTrash'), 'done'),
  syncNow: () => call('vault.syncNow'),
  previewTtl: async (seconds: number) => count(await call('stash.previewTtl', { seconds }), 'wouldDelete'),
  setTtl: async (seconds: number) => count(await call('stash.setTtl', { seconds }), 'ttlSeconds'),
  /** Opens or focuses veyra://vault/ (proposed command; pages cannot navigate to veyra:// themselves). */
  openVault: () => call('vault.openPage'),
};
