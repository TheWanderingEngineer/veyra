// veyra://error/?kind=..&code=..&name=..&url=..&n=.. (UI-040): parses and validates what the browser put in the
// page's URL (app/core/error_pages.h builds it). Everything here ends up as plain text in the page; nothing is
// ever inserted as HTML or used as a link.

export type ErrorKind = 'offline' | 'dns' | 'connection' | 'timeout' | 'ssl' | 'generic' | 'crashed' | 'vpn';

const KINDS: readonly ErrorKind[] = ['offline', 'dns', 'connection', 'timeout', 'ssl', 'generic', 'crashed', 'vpn'];

export interface ErrorInfo {
  kind: ErrorKind;
  /** net::Error code (negative) or the renderer's exit code for crashed pages. */
  code: number;
  /** e.g. "ERR_CONNECTION_REFUSED"; "" if unknown. */
  name: string;
  /** The failed URL as text (may be ""). */
  url: string;
  /** Host to name in the explanation ("" if the URL has none, e.g. data: or file:). */
  host: string;
}

export interface ErrorCopy {
  /** Short document title (shown in the tab list). */
  title: string;
  heading: string;
  /** Explanation; "{host}" is replaced by the host (as text), or the fallback wording when there is none. */
  explanation: string;
  hint: string;
  action: string;
}

const MAX_URL = 8192;

function hostOf(url: string): string {
  try {
    const u = new URL(url);
    return u.protocol === 'http:' || u.protocol === 'https:' ? u.host : '';
  } catch {
    return '';
  }
}

/** Parses |search| (location.search). Invalid or missing values fall back to a generic error. */
export function parseErrorInfo(search: string): ErrorInfo {
  const params = new URLSearchParams(search);
  const kindParam = params.get('kind') ?? '';
  const kind: ErrorKind = (KINDS as readonly string[]).includes(kindParam) ? (kindParam as ErrorKind) : 'generic';
  const codeParam = params.get('code') ?? '';
  const code = /^-?\d{1,10}$/.test(codeParam) ? Number(codeParam) : 0;
  const nameParam = params.get('name') ?? '';
  const name = /^[A-Z0-9_]{1,64}$/.test(nameParam) ? nameParam : '';
  let url = params.get('url') ?? '';
  if (url.length > MAX_URL || /[\u0000-\u001f\u007f]/.test(url)) url = '';
  return { kind, code, name, url, host: hostOf(url) };
}

const COPY: Record<ErrorKind, Omit<ErrorCopy, 'title'>> = {
  offline: {
    heading: "You're offline",
    explanation: "Veyra can't reach {host} because this device isn't connected to the internet.",
    hint: 'Check your Wi-Fi or network cable, then try again.',
    action: 'Retry',
  },
  dns: {
    heading: "This site can't be found",
    explanation: "Veyra couldn't find the server for {host}. The address may be misspelled, or the site may no longer exist.",
    hint: "Check the address for typos. If it's right, your network's DNS may be having trouble; try again in a moment.",
    action: 'Retry',
  },
  connection: {
    heading: "Can't connect to this site",
    explanation: '{host} refused or dropped the connection.',
    hint: 'The site may be down or blocking connections. Try again in a moment.',
    action: 'Retry',
  },
  timeout: {
    heading: 'This site is taking too long',
    explanation: '{host} took too long to respond.',
    hint: 'The site may be busy or your connection slow. Try again later.',
    action: 'Retry',
  },
  ssl: {
    heading: "Can't connect securely",
    explanation: "Veyra couldn't set up a secure connection to {host}.",
    hint: 'The site may use outdated or unsupported security settings. Nothing was sent to it.',
    action: 'Retry',
  },
  generic: {
    heading: "This page couldn't be loaded",
    explanation: 'Something went wrong while loading {host}.',
    hint: 'Try again. If it keeps happening, the page may be unavailable or blocked.',
    action: 'Retry',
  },
  crashed: {
    heading: 'This page crashed',
    explanation: 'Something went wrong while displaying {host}.',
    hint: 'Reload to try again. If it keeps crashing, the page may be using too much memory.',
    action: 'Reload',
  },
  // VPN-004: the kill switch held the page back while the tunnel is not up (the page retries by itself).
  vpn: {
    heading: 'VPN is reconnecting…',
    explanation: 'Veyra is holding {host} back so it never loads outside your VPN.',
    hint: 'The page opens by itself as soon as the VPN is connected again. To browse without it, turn the VPN off.',
    action: 'Retry',
  },
};

/** The VPN page's wording when the VPN cannot connect at all (a missing engine or keys): the reason from vpn.status. */
export function vpnFailedCopy(copy: ErrorCopy, reason: string): ErrorCopy {
  return {
    ...copy,
    heading: "VPN can't connect",
    hint: (reason ? reason + ' ' : '') + 'Nothing loads outside the VPN while it is on.',
  };
}

export function copyFor(info: ErrorInfo): ErrorCopy {
  const copy = COPY[info.kind];
  // The sidebar keeps the crashed tab's familiar title.
  const title = info.kind === 'crashed' ? 'Page crashed - reload to try again' : info.host || copy.heading;
  return { ...copy, title };
}

/** The explanation split around "{host}" so the page can render the host as its own (text) element. */
export function explanationParts(copy: ErrorCopy, info: ErrorInfo): { before: string; host: string; after: string } {
  const at = copy.explanation.indexOf('{host}');
  if (at < 0) return { before: copy.explanation, host: '', after: '' };
  const before = copy.explanation.slice(0, at);
  const after = copy.explanation.slice(at + '{host}'.length);
  if (info.host) return { before, host: info.host, after };
  // No host (file:, data:): plain wording, capitalised at the start of the sentence.
  const fallback = info.kind === 'crashed' ? 'this page' : 'the page';
  const word = before ? fallback : fallback.charAt(0).toUpperCase() + fallback.slice(1);
  return { before: before + word + after, host: '', after: '' };
}

// SEC-022: secure DNS ("secure" mode, Quad9 by default) never falls back to plain DNS. For a "site can't be found"
// page the browser says whether secure DNS explains it (privacy.dnsCheck, docs/bridge/privacy.md).

export type DnsHint = 'none' | 'unreachable' | 'privateName';

export interface DnsCheck {
  hint: DnsHint;
  /** Short provider name ("Quad9", or a custom server's host); text only. */
  provider: string;
}

/** Validates a privacy.dnsCheck reply; anything unexpected means "nothing to add". */
export function parseDnsCheck(v: unknown): DnsCheck {
  const o = (v && typeof v === 'object' ? v : {}) as Record<string, unknown>;
  const hint: DnsHint = o.hint === 'unreachable' || o.hint === 'privateName' ? o.hint : 'none';
  const raw = typeof o.provider === 'string' ? o.provider : '';
  const provider = raw.length <= 64 && !/[\u0000-\u001f\u007f]/.test(raw) && raw ? raw : 'your DNS provider';
  return { hint: o.mode === 'secure' ? hint : 'none', provider };
}

/** The "dns" page's wording when secure DNS explains the failure (null: keep the normal wording). */
export function secureDnsCopy(copy: ErrorCopy, check: DnsCheck): ErrorCopy | null {
  if (check.hint === 'unreachable') {
    return {
      ...copy,
      heading: `Secure DNS (${check.provider}) could not be reached`,
      explanation: "Veyra couldn't look up {host} because your secure DNS provider didn't answer.",
      hint:
        'This often happens on Wi-Fi that needs a sign-in page (hotels, trains, cafés) or on a network that blocks ' +
        'secure DNS. Veyra never switches to unprotected DNS by itself: to sign in to such a Wi-Fi, set Secure DNS ' +
        'to Automatic for a moment, or choose another provider.',
    };
  }
  if (check.hint === 'privateName') {
    return {
      ...copy,
      explanation: '{host} looks like a name that only your home network or Tailscale knows.',
      hint:
        `Secure DNS asks ${check.provider}, which only knows public names. Use the device's IP address instead, ` +
        'or set Secure DNS to Automatic.',
    };
  }
  return null;
}
