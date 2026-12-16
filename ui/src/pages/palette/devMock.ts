// Stand-in for the browser during `npm run dev` (lazy chunk; never loaded inside CEF).
const cmd = (id: string, title: string, category: string, keys: string[] = [], palette = true) => ({ id, title, category, keywords: '', keys, specs: keys, palette });

export function devMock(name: string, args: Record<string, unknown>): unknown {
  switch (name) {
    case 'palette.list':
      return {
        platform: 'win',
        private: false,
        recent: ['settings.themeDark', 'tab.new'],
        commands: [
          cmd('tab.new', 'New tab', 'Tabs', ['Ctrl+T']),
          cmd('window.new', 'New window', 'Window', ['Ctrl+N']),
          cmd('window.newPrivate', 'New private window', 'Window', ['Ctrl+Shift+N']),
          cmd('tab.close', 'Close tab', 'Tabs', ['Ctrl+W']),
          cmd('session.reopenClosed', 'Reopen closed tab', 'Tabs', ['Ctrl+Shift+T']),
          cmd('tab.select1', 'Go to tab 1', 'Tabs', ['Ctrl+1'], false),
          cmd('tab.search', 'Search tabs', 'Tabs', ['Ctrl+Shift+A']),
          cmd('location.focus', 'Focus address bar', 'Navigation', ['Ctrl+L']),
          cmd('page.find', 'Find in page', 'Page', ['Ctrl+F']),
          cmd('page.zoomIn', 'Zoom in', 'Page', ['Ctrl+=']),
          cmd('history.open', 'History', 'Pages', ['Ctrl+H']),
          cmd('settings.open', 'Settings', 'Pages'),
          cmd('settings.themeDark', 'Theme: Dark', 'Appearance'),
          cmd('palette.shortcuts', 'Keyboard shortcuts', 'Help'),
        ],
        tabs: [
          { id: 1, windowId: 1, title: 'Veyra — GitHub', url: 'https://github.com/veyra', active: true, here: true },
          { id: 2, windowId: 1, title: 'Svelte docs', url: 'https://svelte.dev/docs', active: false, here: true },
          { id: 7, windowId: 2, title: 'Rust book', url: 'https://doc.rust-lang.org/book/', active: true, here: false },
        ],
      };
    case 'session.recentlyClosed':
      return { items: [{ id: 3, kind: 'tab', url: 'https://example.com/', title: 'Example Domain', tabs: 1, closedAt: Date.now() }] };
    case 'bookmarks.search':
      return { items: [{ id: 11, type: 'url', title: 'MDN Web Docs', url: 'https://developer.mozilla.org/' }] };
    case 'history.search':
      return { items: [{ id: 21, url: 'https://news.ycombinator.com/', title: 'Hacker News', time: Date.now() }], next: null };
    case 'profiles.list':
      return { currentId: 1, profiles: [{ id: 1, name: 'Default' }, { id: 2, name: 'Work' }] };
    default:
      console.info('[palette mock]', name, args);
      return { ok: true };
  }
}
