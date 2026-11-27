// Development stand-in for the update commands (docs/bridge/update.md), shared by the sidebar mock (./mock.ts) and
// the settings page dev mock. `npm run dev` only: imported from those lazily loaded mocks, never inside CEF.
// By default a normal update is ready. `?update=<preset>` in the page URL previews another state: critical,
// idle, error, downloading, off-no-feed, off-not-installed, off-no-key, off-unsupported, off-translocated,
// off-not-writable.

const preset = new URLSearchParams(location.search).get('update') ?? '';

const NOTES =
  'Veyra 0.2.0\n\n- Tabs can be pinned from the context menu.\n- Faster start when many tabs are restored.\n' +
  '- Shields: updated bundled filter lists.\n- Fixes a crash when closing a window with an open download prompt.\n' +
  '- Settings: the Updates section shows release notes.\n\nChromium is updated to the latest stable release.';

const release = (critical: boolean) => ({
  version: '0.2.0',
  critical,
  notes: critical ? `Security fix.\n\n${NOTES}` : NOTES,
  published: new Date(Date.now() - 2 * 86_400_000).toISOString(),
});

const MESSAGES: Record<string, string> = {
  idle: 'Veyra is up to date.',
  checking: 'Checking for updates…',
  downloading: 'Downloading the update…',
  verifying: 'Verifying the update…',
  ready: 'An update is ready. Restart Veyra to finish updating.',
  error: 'The last check for updates failed.',
  'not-installed': 'Updates are off in development builds.',
  'no-feed': 'Update server not configured',
  'no-key': 'This build has no update signing key, so updates are off.',
  unsupported: 'Automatic updates are not available on this platform yet.',
  translocated: 'Updates are off: Veyra runs from a temporary or read-only place.',
  'not-writable': 'Updates are off: Veyra cannot replace itself in the folder it runs from.',
};

const off = preset.startsWith('off-') ? preset.slice(4) : '';
const s = {
  state: off ? 'off' : preset === 'critical' ? 'ready' : preset || 'ready',
  off,
  message: '',
  version: '0.1.0',
  channel: 'stable',
  feedUrl: off === 'no-feed' ? '' : 'https://updates.example.org/veyra',
  feedLocked: false,
  autoCheck: true,
  lastCheck: off ? 0 : Date.now() - 2 * 3_600_000,
  error: preset === 'error' ? 'The update server could not be reached.' : '',
  progress: preset === 'downloading' ? 0.4 : 0,
  available: null as ReturnType<typeof release> | null,
  ready: null as ReturnType<typeof release> | null,
  installed: off !== 'not-installed',
};
if (s.state === 'ready') s.ready = release(preset === 'critical');
if (s.state === 'downloading') s.available = release(false);

const fail = (code: number, message: string) => Object.assign(new Error(`${message} (${code})`), { code });
const status = () => ({ ...s, message: MESSAGES[s.off || s.state] ?? '' });
let timer: ReturnType<typeof setTimeout> | undefined;

/** Answers one update.* command; `onChange` is told about every change (the sidebar mock emits update.changed). */
export function updateMock(cmd: string, args: Record<string, unknown>, onChange?: () => void): unknown {
  const changed = () => {
    onChange?.();
    return status();
  };
  switch (cmd) {
    case 'update.status':
      return status();
    case 'update.check': {
      if (s.state === 'off') throw fail(409, MESSAGES[s.off] ?? 'Updates are off');
      if (s.state === 'checking' || s.state === 'downloading' || s.state === 'verifying') return status();
      const before = s.ready;
      s.state = 'checking';
      clearTimeout(timer);
      timer = setTimeout(() => {
        s.lastCheck = Date.now();
        s.error = '';
        s.state = before ? 'ready' : 'idle';
        onChange?.();
      }, 1500);
      return changed();
    }
    case 'update.restart':
      if (!s.ready) throw fail(409, 'No update is ready');
      console.info('[dev mock] update.restart: Veyra would close every window and start version', s.ready.version);
      return { ok: true };
    case 'update.setChannel':
      if (args.channel !== 'stable' && args.channel !== 'dev') throw fail(400, 'channel must be "stable" or "dev"');
      s.channel = args.channel;
      return changed();
    case 'update.setAutoCheck':
      if (typeof args.enabled !== 'boolean') throw fail(400, 'enabled must be a boolean');
      s.autoCheck = args.enabled;
      return changed();
    case 'update.setFeedUrl': {
      if (s.feedLocked) throw fail(409, 'The update server is set on the command line');
      const url = args.url;
      if (typeof url !== 'string' || url.length > 512) throw fail(400, 'Invalid update server URL');
      if (url) {
        let u: URL;
        try {
          u = new URL(url);
        } catch {
          throw fail(400, 'Invalid update server URL');
        }
        if (!/^https?:$/.test(u.protocol) || u.username || u.password || u.hash) throw fail(400, 'Invalid update server URL');
      }
      s.feedUrl = url;
      // Like the real client: no feed turns updates off, a feed turns them back on (if nothing else keeps them off).
      if (!url && !s.off) Object.assign(s, { state: 'off', off: 'no-feed' });
      else if (url && s.off === 'no-feed') Object.assign(s, { state: s.ready ? 'ready' : 'idle', off: '' });
      return changed();
    }
    default:
      throw fail(404, `dev mock: unknown command ${cmd}`);
  }
}
