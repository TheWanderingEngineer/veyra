/**
 * Results and failures of changes on the settings pages: a toast (UI-031, lib/toast.ts), imported on first use so
 * the toast code stays out of the page's eager JS.
 */
export function say(message: string, error = false): void {
  void import('../../lib/toast').then((t) => t.toast(message, error ? { kind: 'error' } : undefined));
}
