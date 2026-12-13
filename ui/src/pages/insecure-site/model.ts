// veyra://insecure-site/?url=<http URL> (SEC-020, "Always use secure connections"): the browser shows this page in
// place of a plain http:// page whose https:// address did not answer (app/features/httpsonly/core/https_only.h
// builds the address). What the page reads from its URL is validated here and only ever shown as text.

export interface InsecureSiteInfo {
  /** The http:// URL the tab was going to ("" if the page's address carries none or a bad one). */
  url: string;
  /** Its host (with the port, if any), shown in the explanation. */
  host: string;
}

const MAX_URL = 4096;

/** Reads `?url=` from the page's query string: only an http:// URL is accepted. */
export function parseInsecureSite(search: string): InsecureSiteInfo {
  const raw = new URLSearchParams(search).get('url') ?? '';
  if (!raw || raw.length > MAX_URL) return { url: '', host: '' };
  try {
    const u = new URL(raw);
    if (u.protocol !== 'http:' || !u.hostname) return { url: '', host: '' };
    return { url: raw, host: u.host };
  } catch {
    return { url: '', host: '' };
  }
}

export const COPY = {
  title: 'Not secure',
  heading: "This site doesn't support a secure connection",
  explanation: 'Your internet provider or others on the network can see and change this page.',
  hint: 'If you continue, Veyra remembers your choice for this site until you quit Veyra (at most a day).',
  hintPrivate: 'If you continue, Veyra remembers your choice for this site until you close your private windows.',
  proceed: 'Continue to site',
  back: 'Go back',
} as const;
