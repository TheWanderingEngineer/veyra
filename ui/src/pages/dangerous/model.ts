// veyra://dangerous/?url=..&threat=..&match=.. (SAFE-003): parses and validates what the browser put in the
// page's URL (app/features/safebrowsing/core/safe_lists.h BuildWarningPageUrl). Everything here ends up as
// plain text in the page; nothing is inserted as HTML or used as a link.

export type Threat = 'phishing' | 'malware';

export interface WarningInfo {
  /** The blocked address as text ("" if missing or invalid). */
  url: string;
  /** Its host ("" if none). */
  host: string;
  threat: Threat;
  /** An address entry matched (this page of the site), not the whole site. */
  byUrl: boolean;
}

export interface WarningCopy {
  title: string;
  heading: string;
  /** "{host}" is replaced by the host (as its own text element). */
  explanation: string;
  hint: string;
}

const MAX_URL = 4096;

function hostOf(url: string): string {
  try {
    const u = new URL(url);
    return u.protocol === 'http:' || u.protocol === 'https:' ? u.hostname : '';
  } catch {
    return '';
  }
}

export function parseWarningInfo(search: string): WarningInfo {
  const params = new URLSearchParams(search);
  let url = params.get('url') ?? '';
  if (url.length > MAX_URL || /[\u0000-\u001f\u007f]/.test(url)) url = '';
  const host = hostOf(url);
  if (!host) url = '';
  const threat: Threat = params.get('threat') === 'malware' ? 'malware' : 'phishing';
  return { url, host, threat, byUrl: params.get('match') === 'url' };
}

export function copyFor(info: WarningInfo): WarningCopy {
  const what = info.threat === 'malware' ? 'malware' : 'phishing';
  const explanation = info.byUrl
    ? `This page on {host} is on a list of ${what} sites.`
    : `{host} is on a list of ${what} sites.`;
  const hint =
    info.threat === 'malware'
      ? 'It may try to install harmful programs on this computer or trick you into running them.'
      : 'It may pretend to be a site you trust to steal passwords, card numbers or other personal details.';
  return {
    title: 'Dangerous site',
    heading: 'Dangerous site',
    explanation,
    hint,
  };
}

/** The explanation split around "{host}" so the page can render the host as its own (text) element. */
export function explanationParts(copy: WarningCopy, info: WarningInfo): { before: string; host: string; after: string } {
  const at = copy.explanation.indexOf('{host}');
  const before = copy.explanation.slice(0, at);
  const after = copy.explanation.slice(at + '{host}'.length);
  if (info.host) return { before, host: info.host, after };
  const word = before ? 'this site' : 'This site';
  return { before: before + word + after, host: '', after: '' };
}
