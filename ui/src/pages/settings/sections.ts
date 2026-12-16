// The sections of veyra://settings/ (UI-020, UI-022): the left navigation, the deep links and the search index.
//
// ADDING A SECTION = one entry in SECTIONS below, nothing else in Settings.svelte:
//
//   {
//     id: 'ambient',                      // veyra://settings/#ambient, the nav link and the <section id>
//     title: 'Ambient sounds',            // nav label and section heading
//     description: 'Calm background sounds while you browse.',   // one line under the heading
//     icon: 'M4 12h2M8 8v8M12 5v14M16 8v8M20 12h0',             // SVG path data, 24x24 box, stroked
//     load: () => import('./AmbientSection.svelte'),             // a lazy chunk (page JS budget)
//     entries: [{ id: 'ambient-sound', text: 'Rain forest cafe white noise volume' }],
//   },
//
// The component (SectionProps below) renders the section's content only: the page draws the heading and the
// description. Use the shared row markup (settings.css), e.g.
//
//   <div class="card">
//     <div class="row" id="ambient-sound">          <!-- id = a search entry / deep link: #ambient-sound -->
//       <div class="text"><label class="label" for="x">Title</label><span class="hint">Description</span></div>
//       <Switch id="x" checked={...} onchange={...} />   <!-- control, aligned right (src/lib/controls/) -->
//     </div>
//   </div>
//   <h3>Group heading</h3>
//   <div class="card">...</div>
//
// Search: a section matches when every typed word is in its title or in one entry's text (with the title). With
// entries, a component may hide rows that do not match with `show(entryId)`; without, it is shown whole.
// Deep links: #<section id> opens a section, #<entry id> opens its section and scrolls to the element with that id.
import type { Component } from 'svelte';

/** Props every section component gets. */
export interface SectionProps {
  /** A toast for the result or failure of a change (UI-031). */
  say: (message: string, error?: boolean) => void;
  /** False for a search entry of this section that does not match the current search (always true without one). */
  show: (entryId: string) => boolean;
}

export interface SearchEntry {
  /** Element id of the row in the section (deep link target) and the key of `show()`. */
  id: string;
  /** Words the search field matches, besides the section's title and description. */
  text: string;
}

export interface SettingsSection {
  id: string;
  title: string;
  description: string;
  /** Stroked SVG path data in a 24x24 box. */
  icon: string;
  /** The section component: it takes SectionProps, or no props at all. */
  load: () => Promise<{ default: Component<SectionProps> | Component<Record<string, never>> }>;
  entries?: SearchEntry[];
}

export const SECTIONS: SettingsSection[] = [
  {
    id: 'profiles',
    title: 'Profiles',
    description: 'People who use Veyra on this computer, each with their own history, bookmarks and settings.',
    icon: 'M12 4a4 4 0 1 0 0 8a4 4 0 0 0 0-8zM4.5 20c1.2-3.6 4.2-5.5 7.5-5.5s6.3 1.9 7.5 5.5',
    load: () => import('./Profiles.svelte'),
    entries: [{ id: 'profile-list', text: 'people add delete rename color avatar emoji picker startup switch' }],
  },
  {
    id: 'sync',
    title: 'Sync',
    description: 'Your data on all your devices, end-to-end encrypted.',
    icon: 'M19 12a7 7 0 0 1-12 5M5 12a7 7 0 0 1 12-5M17 4v4h-4M7 20v-4h4',
    // No search entries: the settings page is at its JS budget; "sync" finds the section by its title.
    load: () => import('./SyncSection.svelte'),
  },
  {
    id: 'vault',
    title: 'Vault & Stash',
    description: 'Your files on your own server, and a short-lived inbox between your devices. End-to-end encrypted.',
    icon: 'M4.5 5.5a1 1 0 0 1 1-1h13a1 1 0 0 1 1 1v12a1 1 0 0 1-1 1h-13a1 1 0 0 1-1-1zM12 8.5a3 3 0 1 0 0 6a3 3 0 1 0 0-6zM7 18.5v1.5M17 18.5v1.5',
    load: () => import('./VaultSection.svelte'),
    entries: [
      { id: 'vault-server', text: 'Vault server files connection sync open' },
      { id: 'vault-storage', text: 'Vault storage space used quota disk full backup' },
      { id: 'stash-lifetime', text: 'Stash delete items after lifetime hours days temporary inbox' },
      { id: 'vault-trash', text: 'Vault trash empty deleted forever 30 days' },
      { id: 'vault-cache', text: 'Vault cache size offline clear' },
      { id: 'vault-metered', text: 'Vault large transfers metered connection mobile data' },
    ],
  },
  {
    id: 'appearance',
    title: 'Appearance',
    description: 'How Veyra and its pages look.',
    icon: 'M12 3.5a8.5 8.5 0 1 0 0 17c1 0 1.6-.7 1.6-1.6c0-.4-.2-.8-.4-1.1c-.3-.3-.4-.7-.4-1.1c0-.9.7-1.6 1.6-1.6h1.9a4.2 4.2 0 0 0 4.2-4.2c0-4.1-3.8-7.4-8.5-7.4zM7.5 12h.01M9.5 8h.01M14.5 8h.01',
    load: () => import('./AppearanceSection.svelte'),
    entries: [
      { id: 'theme', text: 'Theme light dark system mode color scheme' },
      { id: 'finish', text: 'Finish matte glossy frosted acrylic satin paper aurora glass sheen shine flat grain texture blur corners look' },
      { id: 'palette', text: 'Colors palette accent gradient tint' },
      { id: 'color-theme', text: 'Theme themes porcelain fjord sandstone sage nightfall onyx contrast high contrast system accent' }, // THM-007
      { id: 'density', text: 'Density compact comfortable spacing rows size' }, // UI-008
      { id: 'bookmarks-bar', text: 'Show bookmarks bar toolbar favorites Ctrl+Shift+B' },
      { id: 'auto-hide-sidebar', text: 'Hide sidebar automatically auto-hide autohide invisible overlay full width edge slide Ctrl+Shift+H' },
      { id: 'auto-hide-reveal', text: 'Sidebar show after delay sensitivity edge reveal instant quick normal relaxed' },
      { id: 'auto-hide-edge', text: 'Sidebar edge size sensitivity pixels thin wide' },
      { id: 'auto-hide-linger', text: 'Sidebar hide after delay linger stays' },
      { id: 'group-title-size', text: 'Tab groups group name title text font size small large larger sidebar' },
      { id: 'group-title-weight', text: 'Tab groups group name title text font weight bold semibold regular sidebar' },
    ],
  },
  {
    id: 'tabs',
    title: 'Tabs',
    description: 'The tab list, previews, ghost tabs and links.',
    icon: 'M4 5.5h16M4 12h16M4 18.5h10',
    load: () => import('./TabsSection.svelte'),
    entries: [
      { id: 'sticky-new-tab', text: 'New tab button keep in view sticky top tab list scroll sidebar' },
      { id: 'short-titles', text: 'Shorter tab titles smart rename short names site unread count clutter' },
      { id: 'hover-cards', text: 'Hover card preview tooltip title site asleep sound' },
      { id: 'hover-thumbnails', text: 'Hover preview page picture thumbnail screenshot image' },
      { id: 'duplicate-notice', text: 'Duplicate already open same page switch keep both notice' },
      { id: 'ghost-duration', text: 'Ghost tabs temporary close automatically after inactive unused expire duration' },
      { id: 'auto-close', text: 'Close tabs not used for days automatically old unused stale cleanup tidy declutter' },
      { id: 'after-close', text: 'After closing a tab close go to last used recent previous next neighbour last tab window' },
      { id: 'link-click', text: 'Links click open in new tab same tab other sites' },
      { id: 'link-preview', text: 'Link preview peek floating card shift alt option click press hold long press split view' },
    ],
  },
  {
    id: 'wheel',
    title: 'Quick Wheel',
    description: 'Hold the right mouse button for a ring of quick actions.',
    icon: 'M12 3a9 9 0 1 0 0 18a9 9 0 0 0 0-18zM12 9a3 3 0 1 0 0 6a3 3 0 0 0 0-6zM12 3v6M12 15v6M3 12h6M15 12h6',
    load: () => import('./QuickWheelSection.svelte'),
    entries: [
      { id: 'wheel-enabled', text: 'Quick Wheel radial pie menu hold right mouse button click gesture on off context menu' },
      { id: 'wheel-hold', text: 'Hold time delay long press milliseconds seconds right button wheel' },
      // macOS only (the row is hidden elsewhere).
      { id: 'wheel-fingers', text: 'Trackpad two fingers rest hold touch no press Mac wheel gesture' },
      { id: 'wheel-activation', text: 'Choose action release click activate select wedge wheel' },
      { id: 'wheel-look', text: 'Labels icons only compact comfortable size wheel look' },
      { id: 'wheel-actions', text: 'Wheel actions order reorder drag customize page link image text selection video veyra pages reset defaults' },
      { id: 'wheel-sync', text: 'Sync Quick Wheel settings devices wheel' },
    ],
  },
  {
    // KEY-002: custom keyboard shortcuts (ShortcutsSection.svelte, docs/bridge/commands.md).
    id: 'shortcuts',
    title: 'Keyboard shortcuts',
    description: 'Change the keys of any command, or add your own.',
    icon: 'M3 7h18v10H3zM7 11h.01M11 11h.01M15 11h.01M8 14h8',
    load: () => import('./ShortcutsSection.svelte'),
    entries: [{ id: 'shortcut-list', text: 'keyboard shortcuts keys hotkeys key bindings customize change record conflict reset' }],
  },
  {
    id: 'search',
    title: 'Search',
    description: 'The search engine of the address bar, keywords and suggestions.',
    icon: 'M11 4.5a6.5 6.5 0 1 0 0 13a6.5 6.5 0 0 0 0-13zM15.8 15.8L20 20',
    load: () => import('./SearchSection.svelte'),
    entries: [
      {
        id: 'search-engine',
        text: 'Search engine address bar default Brave DuckDuckGo Startpage Ecosia Kagi Google Bing suggestions private keyword shortcut site YouTube Wikipedia GitHub custom add',
      },
    ],
  },
  {
    id: 'default',
    title: 'Default browser',
    description: 'Open links from other apps in Veyra.',
    icon: 'M12 3.5a8.5 8.5 0 1 0 0 17a8.5 8.5 0 0 0 0-17zM3.5 12h17M12 3.5c2.3 2.4 3.4 5.2 3.4 8.5s-1.1 6.1-3.4 8.5c-2.3-2.4-3.4-5.2-3.4-8.5s1.1-6.1 3.4-8.5z',
    load: () => import('./DefaultSection.svelte'),
    entries: [{ id: 'default-state', text: 'Make default Windows apps links' }],
  },
  {
    id: 'startup',
    title: 'On startup',
    description: 'What Veyra opens when it starts.',
    icon: 'M12 3.5v8M6.7 7a7.5 7.5 0 1 0 10.6 0',
    load: () => import('./StartupSection.svelte'),
    entries: [
      { id: 'startup-mode', text: 'Startup open new tab page continue where you left off restore session specific pages' },
      // macOS only (the row is hidden elsewhere).
      { id: 'startup-keep-running', text: 'Keep running last window closes quit Dock background Mac macOS' },
    ],
  },
  {
    id: 'newtab',
    title: 'New tab page',
    description: 'The layout and widgets of new tabs.',
    icon: 'M6 4h12a2 2 0 0 1 2 2v12a2 2 0 0 1-2 2H6a2 2 0 0 1-2-2V6a2 2 0 0 1 2-2zM12 9v6M9 12h6',
    load: () => import('./NewTabSection.svelte'),
    entries: [
      { id: 'ntp-style', text: 'Layout style search minimal clock focus pomodoro dashboard zen split agenda cinema' },
      { id: 'ntp-tiles', text: 'Shortcuts most visited sites tiles' },
      { id: 'ntp-clock', text: '24-hour clock time format' },
      { id: 'ntp-greeting', text: 'Greeting name' },
      { id: 'ntp-closed', text: 'Recently closed tabs windows widget' },
      { id: 'ntp-sync', text: 'Sync background across devices wallpaper' },
    ],
  },
  {
    id: 'privacy',
    title: 'Privacy and security',
    description: 'History, cookies, site permissions and secure connections.',
    icon: 'M7.5 10.5V8a4.5 4.5 0 0 1 9 0v2.5M6.5 10.5h11a1.5 1.5 0 0 1 1.5 1.5v6.5a1.5 1.5 0 0 1-1.5 1.5h-11A1.5 1.5 0 0 1 5 18.5V12a1.5 1.5 0 0 1 1.5-1.5zM12 14.5v2',
    load: () => import('./PrivacySection.svelte'),
    entries: [
      { id: 'history-retention', text: 'Keep history retention days forever delete old' },
      { id: 'clear-history', text: 'Clear browsing history delete time range' },
      { id: 'clear-data', text: 'Clear cookies cache cached images files site data saved passwords' },
      { id: 'excluded-sites', text: 'Sites never recorded excluded history exceptions' },
      { id: 'third-party-cookies', text: 'Block third-party cookies tracking exceptions allowed sites' },
      {
        id: 'site-settings',
        text: 'Site settings permissions camera microphone location notifications pop-ups popups JavaScript cookies site data storage autoplay sound media',
      },
      { id: 'referrer', text: 'Referrer referer header other sites' },
      { id: 'webrtc', text: 'WebRTC IP address local network leak' },
      { id: 'https-only', text: 'Always use secure connections HTTPS-Only https only mode http not secure warning' },
      { id: 'secure-dns', text: 'Secure DNS over HTTPS DoH Cloudflare Quad9 Mullvad NextDNS' },
      { id: 'safe-browsing', text: 'Dangerous sites warning phishing malware scam safe browsing lists update' },
      { id: 'clipboard-commands', text: 'Clipboard commands copied command paste Run Win+R terminal PowerShell fake verify human captcha ClickFix allowed sites' },
    ],
  },
  {
    id: 'passwords',
    title: 'Passwords',
    description: 'Saved sign-ins, kept encrypted, and strong passwords for new accounts.',
    icon: 'M8 13a4 4 0 1 0 0 8a4 4 0 0 0 0-8zM10.8 14.2L20 5M17 8l2.5 2.5M14.5 10.5l2 2',
    load: () => import('./PasswordsSection.svelte'),
    entries: [
      { id: 'passwords-offer', text: 'Offer to save passwords sign in login' },
      { id: 'passwords-reauth', text: 'Ask again after Touch ID Windows Hello confirm minutes' },
      { id: 'passwords-generator', text: 'Generator strong password length symbols' },
      { id: 'passwords-health', text: 'Health weak reused' },
      { id: 'passwords-list', text: 'Saved logins accounts username add edit delete reveal copy' },
      { id: 'passwords-never', text: 'Never saved sites exceptions' },
      { id: 'passwords-import', text: 'Import CSV another browser Chrome Edge Firefox Bitwarden 1Password Safari' },
      { id: 'passwords-export', text: 'Export CSV file backup' },
    ],
  },
  {
    id: 'import',
    title: 'Import',
    description: 'Bookmarks, history and search engines from Chrome, Edge or Brave.',
    icon: 'M12 4v11M7.5 10.5L12 15l4.5-4.5M5 19.5h14',
    load: () => import('./ImportSection.svelte'),
    entries: [{ id: 'import-browsers', text: 'Chrome Edge Brave another browser bookmarks history search engines migrate' }],
  },
  {
    id: 'vpn',
    title: 'VPN',
    description: "Veyra's own WireGuard VPN, with your provider's or your own servers.",
    icon: 'M12 3.5 5.5 6v5.2c0 4 2.7 7.6 6.5 9.3c3.8-1.7 6.5-5.3 6.5-9.3V6zM9 12h6M12 9v6',
    load: () => import('./VpnSection.svelte'),
    entries: [
      { id: 'vpn-on', text: 'VPN on off connect WireGuard country location kill switch' },
      { id: 'vpn-locations', text: 'VPN import conf zip file Mullvad Proton IVPN AirVPN Windscribe' },
      { id: 'vpn-scope', text: 'VPN private windows' },
      { id: 'vpn-bypass', text: 'VPN bypass direct split tunnel local network Tailscale' },
    ],
  },
  {
    id: 'shields',
    title: 'Shields',
    description: 'Blocks ads, trackers and cookie banners on every site.',
    icon: 'M12 3.5l7 2.8v5.2c0 4.3-2.9 7.6-7 9c-4.1-1.4-7-4.7-7-9V6.3l7-2.8zM9 12l2 2l4-4',
    load: () => import('./ShieldsSection.svelte'),
    entries: [
      {
        id: 'shields-level',
        text: 'Ads trackers blocker blocking level cookie banners filter lists tracking parameters Global Privacy Control GPC allowlist blocklist import export',
      },
      { id: 'shields-fingerprint', text: 'Fingerprint protection fingerprinting canvas WebGL audio farbling CPU cores memory tracking' },
      { id: 'shields-userlists', text: 'Lists you added filter list address URL subscribe' },
      { id: 'shields-popups', text: 'Pop-ups blocked popups new tab ads allowed sites' },
      { id: 'shields-rules', text:'Custom filter rules my own rules adblock uBlock syntax' },
      { id: 'shields-hidden', text: 'Hidden elements element picker hide element undo show again' },
    ],
  },
  {
    id: 'ambient',
    title: 'Ambient sounds',
    description: 'Calm background sounds that play while you browse: generated on this device, or from a YouTube link.',
    icon: 'M4 10v4M8 7v10M12 4v16M16 8v8M20 11v2',
    load: () => import('./AmbientSection.svelte'),
    entries: [
      { id: 'ambient-button', text: 'Sound music noise rain focus sleep sidebar footer button show hide' },
      { id: 'ambient-default', text: 'Sound default mix preset focus rainy night deep sleep' },
      { id: 'ambient-launch', text: 'Sound play start on launch startup' },
      { id: 'ambient-ducking', text: 'Sound tab plays video call lower duck pause volume' },
      { id: 'ambient-fades', text: 'Sound fade in fade out sleep timer' },
      { id: 'ambient-mixes', text: 'Sound saved mixes rename delete' },
      { id: 'ambient-youtube', text: 'Sound YouTube link video music custom source loop section speed add remove' },
    ],
  },
  {
    id: 'sounds',
    title: 'Sound effects',
    description: 'Small, quiet sounds for tabs, menus, bookmarks and downloads. Off until you turn them on.',
    icon: 'M4 9.5h3l4.5-4v13l-4.5-4H4zM15.5 9.2a4 4 0 0 1 0 5.6M18.2 6.6a7.6 7.6 0 0 1 0 10.8',
    load: () => import('./SoundsSection.svelte'),
    entries: [
      { id: 'sounds-enabled', text: 'Sound effects UI sounds audio feedback on off volume' },
      { id: 'sounds-style', text: 'Sound effects style pack soft clicks glass wood minimal tones sample' },
      {
        id: 'sounds-events',
        text: 'Sound effects tab open close switch menu pin unpin bookmark favorite download finished error click button preview play',
      },
      { id: 'sounds-quiet', text: 'Sound effects private windows quiet do not disturb focus presentation full screen game mute reset' },
    ],
  },
  {
    id: 'translation',
    title: 'Translation',
    description: 'Translate selected words and whole pages, privately on this device.',
    icon: 'M4 5.5h8M8 3.5v2M5.5 5.5c.8 3 3 5.5 6 6.5M10.5 5.5c-.8 3-3 5.5-6 6.5M13 20.5l4-9l4 9M14.4 17.5h5.2',
    load: () => import('./TranslationSection.svelte'),
    entries: [
      { id: 'translate-selection', text: 'Translate selected text word meaning popup bubble select highlight Arabic English language listen pronounce' },
      { id: 'translate-pages', text: 'Translate pages language always never sites offer target' },
      { id: 'translate-models', text: 'Translation language files models download offline on device delete size' },
      { id: 'translate-ai', text: 'Translation AI provider Claude Anthropic OpenAI Ollama API key model' },
    ],
  },
  {
    id: 'downloads',
    title: 'Downloads',
    description: 'Where downloaded files are saved.',
    icon: 'M12 4v11M7.5 10.5L12 15l4.5-4.5M5 19.5h14',
    load: () => import('./DownloadsSection.svelte'),
    entries: [
      { id: 'download-folder', text: 'Download location folder directory save' },
      { id: 'download-ask', text: 'Ask where to save each file' },
      { id: 'download-warn', text: 'Warn about risky downloads programs installers unsafe dangerous malware keep discard' },
    ],
  },
  {
    id: 'memory',
    title: 'Memory',
    description: 'Sleeping tabs free memory for the tabs you use.',
    icon: 'M8 6h8a2 2 0 0 1 2 2v8a2 2 0 0 1-2 2H8a2 2 0 0 1-2-2V8a2 2 0 0 1 2-2zM10 10h4v4h-4zM9.5 3v3M14.5 3v3M9.5 18v3M14.5 18v3M3 9.5h3M3 14.5h3M18 9.5h3M18 14.5h3',
    load: () => import('./MemorySection.svelte'),
    entries: [
      { id: 'memory-usage', text: 'Usage meters live CPU memory RAM network download upload speed processes' },
      { id: 'memory-sleep', text: 'Sleeping tabs RAM put inactive tabs to sleep discard' },
      { id: 'memory-pinned', text: 'Sleeping tabs pinned' },
      { id: 'memory-sites', text: 'Sleeping tabs sites that never sleep exceptions' },
    ],
  },
  {
    id: 'agent',
    title: 'Claude & agents',
    description: 'Let Claude use this browser for you: pages, tabs and Veyra features, with your yes for anything sensitive.',
    icon: 'M12 3.5l1.9 5.1l5.1 1.9l-5.1 1.9L12 17.5l-1.9-5.1L5 10.5l5.1-1.9zM18.5 16l.8 2.2l2.2.8l-2.2.8l-.8 2.2l-.8-2.2l-2.2-.8l2.2-.8z',
    load: () => import('./AgentSection.svelte'),
    entries: [
      { id: 'agent-enabled', text: 'Claude AI agent MCP connector on off stop' },
      { id: 'agent-setup', text: 'Claude Code desktop app setup command access key token port' },
      { id: 'agent-browsing', text: 'Claude window own current' },
      { id: 'agent-policy', text: 'Claude permissions ask allow approve sensitive Vault Stash notes content' },
      { id: 'agent-activity', text: 'Claude activity log clear' },
    ],
  },
  {
    id: 'updates',
    title: 'Updates',
    description: 'New versions of Veyra, downloaded in the background.',
    icon: 'M19.5 12a7.5 7.5 0 0 1-13.4 4.6M4.5 12a7.5 7.5 0 0 1 13.4-4.6M18.5 3.5v4h-4M5.5 20.5v-4h4',
    load: () => import('./UpdatesSection.svelte'),
    entries: [
      { id: 'updates-status', text: 'Update updates automatic automatically check now channel stable dev restart server feed version release notes security' },
    ],
  },
  {
    id: 'system',
    title: 'System',
    description: 'Data checks and backups, crash reports and graphics.',
    icon: 'M4 7h9M17 7h3M4 17h3M11 17h9M15 5v4M9 15v4',
    load: () => import('./SystemSection.svelte'),
    entries: [
      { id: 'system-backups', text: 'Data backups databases restore check health damaged' },
      { id: 'system-crashes', text: 'Crash reports save report closed unexpectedly' },
      { id: 'system-logs', text: 'Diagnostic log logs' },
      { id: 'system-gpu', text: 'Hardware acceleration graphics GPU card flicker' },
    ],
  },
  {
    id: 'about',
    title: 'About Veyra',
    description: 'Version and components.',
    icon: 'M12 3.5a8.5 8.5 0 1 0 0 17a8.5 8.5 0 0 0 0-17zM12 11v5M12 7.8h.01',
    load: () => import('./AboutSection.svelte'),
    entries: [
      { id: 'version', text: 'Version Veyra Chromium CEF' },
      { id: 'credits', text: 'Live background credits videos artists Pixabay Pexels' },
    ],
  },
];

/**
 * Sections that start a cluster of the navigation (a little air above them): you and your data; how Veyra looks
 * and opens; privacy; sound; housekeeping; about.
 */
export const NAV_BREAKS: ReadonlySet<string> = new Set(['appearance', 'privacy', 'ambient', 'downloads', 'about']);

// ------------------------------------------------------------------ search and deep links (pure, ui/tests)

/** Lower-cased words of a search query. */
export const searchWords = (query: string): string[] => query.toLowerCase().split(/\s+/).filter(Boolean);

/**
 * Ids (sections and entries) that match every word. Without words, everything matches. A section without entries
 * is one entry of its own.
 */
export function matchIds(words: string[], sections: readonly SettingsSection[] = SECTIONS): Set<string> {
  const out = new Set<string>();
  for (const s of sections) {
    const entries = s.entries?.length ? s.entries : [{ id: s.id, text: '' }];
    for (const e of entries) {
      const hay = `${e.text} ${s.title}`.toLowerCase();
      if (words.every((w) => hay.includes(w))) {
        out.add(e.id);
        out.add(s.id);
      }
    }
  }
  return out;
}

/**
 * The section a URL hash opens and the element to scroll to: "#shields" -> shields, "#webrtc" -> privacy and the
 * row #webrtc. Unknown or empty hashes open the first section.
 */
export function resolveHash(
  hash: string,
  sections: readonly SettingsSection[] = SECTIONS,
): { section: SettingsSection; anchor: string | null } {
  let id = hash.replace(/^#/, '');
  try {
    id = decodeURIComponent(id);
  } catch {
    /* Malformed escape: use it as typed. */
  }
  const own = sections.find((s) => s.id === id);
  if (own) return { section: own, anchor: null };
  const parent = sections.find((s) => s.entries?.some((e) => e.id === id));
  if (parent) return { section: parent, anchor: id };
  return { section: sections[0]!, anchor: null };
}
