// Sizes in words for the Vault, the Stash and the settings section. Its own tiny module: the vault page's startup
// bundle needs only this from ./format.ts (whose date formatters are for the lazy parts).

const UNITS = ['B', 'KB', 'MB', 'GB', 'TB'];

/** "0 B", "812 B", "2.4 MB", "586 GB": binary units with the familiar labels (as Windows shows them). */
export function bytes(n: number): string {
  if (!Number.isFinite(n) || n <= 0) return '0 B';
  let i = 0;
  let v = n;
  while (v >= 1024 && i < UNITS.length - 1) {
    v /= 1024;
    i++;
  }
  const digits = i === 0 || v >= 10 ? 0 : 1;
  // 9.96 rounds to "10.0": show "10" instead.
  const text = v.toFixed(digits);
  return `${text.endsWith('.0') ? text.slice(0, -2) : text} ${UNITS[i]}`;
}
