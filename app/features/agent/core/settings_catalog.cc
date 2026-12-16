#include "app/features/agent/core/settings_catalog.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <utility>

#include "app/features/settings/core/settings_schema.h"

namespace veyra::agent::settings_catalog {
namespace {

using json::Value;

std::string Lower(std::string_view s) {
  std::string out(s);
  for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return out;
}

std::string Capitalize(std::string_view s) {
  std::string out(s);
  if (!out.empty()) out[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(out[0])));
  return out;
}

// ------------------------------------------------------------------ builders

struct B {
  Def d;
  B(std::string key, std::string section, std::string label, std::string description) {
    d.key = std::move(key);
    d.section = std::move(section);
    d.label = std::move(label);
    d.description = std::move(description);
    d.pref = d.key;  // Most settings are prefs of the same name; Get() changes it.
  }
  B& Bool() {
    d.type = Type::kBool;
    return *this;
  }
  B& Choice(std::vector<std::string> c) {
    d.type = Type::kChoice;
    d.choices = std::move(c);
    return *this;
  }
  B& Int(int64_t min, int64_t max) {
    d.type = Type::kInt;
    d.min = min;
    d.max = max;
    return *this;
  }
  B& Ints(std::vector<int64_t> c) {
    d.type = Type::kInt;
    d.int_choices = std::move(c);
    return *this;
  }
  B& Text(size_t max_length) {
    d.type = Type::kText;
    d.max_length = max_length;
    return *this;
  }
  B& List() {
    d.type = Type::kList;
    return *this;
  }
  B& Pref(std::string pref) {
    d.pref = std::move(pref);
    return *this;
  }
  // Read from a bridge reply instead of a pref.
  B& Get(std::string getter, std::string path, bool synced = false) {
    d.pref.clear();
    d.getter = std::move(getter);
    d.path = std::move(path);
    d.synced_explicit = synced;
    return *this;
  }
  B& Set(std::string setter, std::string args_template) {
    d.writer = Writer::kTemplate;
    d.setter = std::move(setter);
    d.args_template = std::move(args_template);
    return *this;
  }
  // settings.set {key: <pref>, value}.
  B& SettingsSet() { return Set("settings.set", "{\"key\":" + json::Quote(d.pref) + ",\"value\":$v}"); }
  B& ReadOnly(std::string why) {
    d.writer = Writer::kNone;
    d.read_only = std::move(why);
    return *this;
  }
  B& Weaker(std::vector<std::string> values) {
    d.weaker = std::move(values);
    return *this;
  }
  B& Platform(std::string p) {
    d.platform = std::move(p);
    return *this;
  }
};

std::vector<Def> Build() {
  std::vector<Def> out;
  auto add = [&](B& b) { out.push_back(std::move(b.d)); };
#define ADD(expr)   \
  do {              \
    B b_ = expr;    \
    add(b_);        \
  } while (false)

  // ---------------------------------------------------------------- Appearance
  ADD(B("appearance.theme", "appearance", "Theme",
        "Light, dark, or follow the operating system (\"system\"). Applies to Veyra and to pages' "
        "prefers-color-scheme.")
          .Choice({"system", "light", "dark"})
          .SettingsSet());
  ADD(B("appearance.finish", "appearance", "Finish",
        "The look of every surface Veyra draws: matte (flat, calm, fine grain; default), glossy (lit glass, "
        "sheen), frosted (milky acrylic glass), satin (soft luster), paper (warm fibrous paper), aurora (luminous "
        "color bands). Each finish has its own sliders (appearance.<finish>.<param>).")
          .Choice({"matte", "glossy", "frosted", "satin", "paper", "aurora"})
          .SettingsSet());
  for (settings::Finish f : settings::kFinishes) {
    const std::string fname(settings::FinishName(f));
    for (const settings::FinishParam& p : settings::FinishParams(f)) {
      const std::string param(p.name);
      ADD(B(settings::FinishParamKey(f, p.name), "appearance", Capitalize(fname) + " finish: " + param,
            "Slider 0..100 of the " + fname + " finish (default " + std::to_string(p.default_value) +
                "). Only visible while appearance.finish is \"" + fname + "\"." +
                (param == "corners" ? " Corners scale the corner radius: 0 a quarter, 50 as designed, 100 1.75x."
                                    : ""))
              .Int(settings::kFinishParamMin, settings::kFinishParamMax)
              .SettingsSet());
    }
  }
  ADD(B("appearance.palette", "appearance", "Color palette",
        "The accent palette, \"\" for Veyra's Indigo. Written by the Settings page's palette editor as "
        "\"key=value;...\"; prefer leaving it to the user, or set \"\" to reset.")
          .Text(1024)
          .SettingsSet());
  ADD(B("bookmarks.showBar", "appearance", "Show the favorites bar",
        "The bar of favorites (bookmarks bar folder) above the page. Also Ctrl/Cmd+Shift+B.")
          .Bool()
          .SettingsSet());
  ADD(B("appearance.autoHideSidebar", "appearance", "Hide the sidebar automatically",
        "The tab sidebar hides and slides in over the page when the pointer reaches the window's left edge.")
          .Bool()
          .SettingsSet());
  ADD(B("appearance.autoHideReveal", "appearance", "Auto-hidden sidebar: show after",
        "How long the pointer rests at the edge before the hidden sidebar shows: instant (0 ms), quick (120 ms), "
        "normal (300 ms), relaxed (600 ms).")
          .Choice({"instant", "quick", "normal", "relaxed"})
          .SettingsSet());
  ADD(B("appearance.autoHideEdge", "appearance", "Auto-hidden sidebar: edge width",
        "Width in pixels of the window edge that brings the hidden sidebar (1..16; the Settings page offers 2, 4, "
        "8).")
          .Int(1, 16)
          .SettingsSet());
  ADD(B("appearance.autoHideLinger", "appearance", "Auto-hidden sidebar: hide after",
        "Milliseconds the shown sidebar stays after the pointer left it.")
          .Choice({"150", "300", "600", "1000"})
          .SettingsSet());
  ADD(B("appearance.groupTitleSize", "appearance", "Tab group name size",
        "Text size of tab group names in the sidebar: small 12 px, default 13 px, large 14 px, larger 15 px.")
          .Choice({"small", "default", "large", "larger"})
          .SettingsSet());
  ADD(B("appearance.groupTitleWeight", "appearance", "Tab group name weight", "Font weight of tab group names.")
          .Choice({"regular", "semibold", "bold"})
          .SettingsSet());

  // ---------------------------------------------------------------- Tabs
  ADD(B("appearance.stickyNewTab", "tabs", "Keep \"New tab\" in view",
        "The sidebar's New tab row stays at the top while the tab list scrolls.")
          .Bool()
          .SettingsSet());
  ADD(B("tabs.shortTitles", "tabs", "Shorter tab titles",
        "Tab titles in the sidebar are shortened (site names, unread counts removed); the full title is in the "
        "tooltip.")
          .Bool()
          .SettingsSet());
  ADD(B("tabs.hoverCards", "tabs", "Hover cards", "A card with the title, site and state shows over a hovered tab.")
          .Bool()
          .SettingsSet());
  ADD(B("tabs.hoverThumbnails", "tabs", "Page previews in hover cards", "Hover cards show a picture of the page.")
          .Bool()
          .SettingsSet());
  ADD(B("tabs.duplicateNotice", "tabs", "Notice for duplicate tabs",
        "When a page opens that is already open in another tab, a notice offers to switch to it.")
          .Bool()
          .SettingsSet());
  ADD(B("tabs.ghostDuration", "tabs", "Ghost tabs close after",
        "How long an unused ghost (temporary) tab stays before it closes itself.")
          .Choice({"30m", "1h", "6h", "12h", "1d", "3d", "1w", "1mo"})
          .SettingsSet());
  ADD(B("tabs.afterClose", "tabs", "After closing the active tab",
        "Which tab shows next: \"recent\" (the one used before it) or \"next\" (its neighbour).")
          .Choice({"recent", "next"})
          .SettingsSet());
  ADD(B("tabs.linkClick", "tabs", "When you click a link",
        "new-tab: links open in a new tab next to the current one (default); same-tab: in the same tab; "
        "other-sites: same-site links stay in the tab, other sites open a new tab.")
          .Choice({"new-tab", "same-tab", "other-sites"})
          .SettingsSet());
  ADD(B("tabs.linkPreview", "tabs", "Link preview",
        "How a link opens in the floating preview over the page: shift (Shift+click, default), alt (Alt+click), "
        "longpress (hold the mouse on the link), off (Shift+click opens a new window).")
          .Choice({"shift", "alt", "longpress", "off"})
          .SettingsSet());
  ADD(B("synctabs.sidebar", "tabs", "Tabs from other devices in the sidebar",
        "Shows the open tabs of the user's other synced devices as a section of the sidebar.")
          .Bool()
          .Set("synctabs.setSidebar", "{\"show\":$v}"));

  // ---------------------------------------------------------------- Quick Wheel
  ADD(B("wheel.enabled", "wheel", "Quick Wheel",
        "Holding the right mouse button on a page opens a ring of quick actions; a quick right-click still shows "
        "the normal menu.")
          .Bool()
          .Set("wheel.set", "{\"enabled\":$v}"));
  ADD(B("wheel.holdMs", "wheel", "Quick Wheel hold time", "Milliseconds the right button is held before the ring opens.")
          .Ints({250, 500, 700, 1000, 1500, 2000})
          .Set("wheel.set", "{\"holdMs\":$v}"));
  ADD(B("wheel.fingers", "wheel", "Quick Wheel: trackpad two-finger hold",
        "macOS: resting two fingers on the trackpad (no press) opens the ring.")
          .Bool()
          .Platform("mac")
          .Set("wheel.set", "{\"fingers\":$v}"));
  ADD(B("wheel.activation", "wheel", "Quick Wheel: choose by",
        "\"release\": letting go runs the action under the pointer; \"click\": the ring stays open until a click.")
          .Choice({"release", "click"})
          .Set("wheel.set", "{\"activation\":$v}"));
  ADD(B("wheel.labels", "wheel", "Quick Wheel labels", "Show text labels under the icons.")
          .Bool()
          .Set("wheel.set", "{\"labels\":$v}"));
  ADD(B("wheel.size", "wheel", "Quick Wheel size", "How big the ring is drawn: comfortable (default) or compact.")
          .Choice({"comfortable", "compact"})
          .Set("wheel.set", "{\"size\":$v}"));
  ADD(B("wheel.sync", "wheel", "Sync Quick Wheel settings",
        "This device follows (and shares) the account's Quick Wheel settings. Device-local itself.")
          .Bool()
          .Set("wheel.set", "{\"sync\":$v}"));

  // ---------------------------------------------------------------- Search
  ADD(B("search.engine", "search", "Search engine",
        "Engine id of the address bar's default search: brave, duckduckgo, startpage, ecosia, kagi, google, bing, "
        "or a custom engine id (custom-<n>). Call get_settings and look at the value; the feature refuses "
        "unknown ids.")
          .Text(64)
          .Set("search.setDefault", "{\"id\":$v}"));
  ADD(B("search.suggest", "search", "Search suggestions",
        "Ask the search engine for suggestions while typing in the address bar (the typed text goes to the "
        "engine).")
          .Bool()
          .Set("search.setSuggest", "{\"enabled\":$v}"));
  ADD(B("search.suggestPrivate", "search", "Search suggestions in private windows",
        "Also ask for suggestions in private windows.")
          .Bool()
          .Set("search.setSuggest", "{\"private\":$v}"));

  // ---------------------------------------------------------------- On startup
  ADD(B("startup.mode", "startup", "On startup",
        "What Veyra opens when it starts: newtab (a new tab page), restore (continue where you left off), pages "
        "(the specific pages set in Settings).")
          .Choice({"newtab", "restore", "pages"})
          .Get("session.getStartup", "mode")
          .Set("session.setStartup", "{\"mode\":$v}"));
  ADD(B("startup.pages", "startup", "Startup pages", "The pages opened at startup when startup.mode is \"pages\".")
          .List()
          .Get("session.getStartup", "pages")
          .ReadOnly("Edit the list in Settings > On startup."));

  // ---------------------------------------------------------------- New tab page
  const auto ntp = [](std::string field, std::string label, std::string description) {
    std::string path = field;
    std::string tmpl = "$v";
    // "a.b" -> {"a":{"b":$v}}
    size_t start = 0;
    std::vector<std::string> parts;
    for (size_t dot; (dot = field.find('.', start)) != std::string::npos; start = dot + 1) {
      parts.push_back(field.substr(start, dot - start));
    }
    parts.push_back(field.substr(start));
    for (auto it = parts.rbegin(); it != parts.rend(); ++it) tmpl = "{" + json::Quote(*it) + ":" + tmpl + "}";
    B b("newtab." + field, "newtab", std::move(label), std::move(description));
    b.Get("newtab.getConfig", path).Set("newtab.setConfig", tmpl);
    return b;
  };
  ADD(ntp("style", "New tab layout",
          "search (a search box and shortcuts), minimal (background only), clock (a large clock).")
          .Choice({"search", "minimal", "clock"}));
  ADD(ntp("clock24h", "24-hour clock", "The new tab clock uses 24-hour time.").Bool());
  ADD(ntp("greetingName", "Greeting name", "The name in the clock layout's greeting (at most 40 characters).")
          .Text(160));
  ADD(ntp("recentlyClosed", "Recently closed widget", "Recently closed tabs and windows on the new tab page.").Bool());
  ADD(ntp("syncBackground", "Sync the new tab background",
          "This device shares and follows the account's new tab background.")
          .Bool());
  ADD(ntp("search.shortcuts", "Shortcuts (search layout)", "The shortcut tiles under the search box.").Bool());
  ADD(ntp("search.topSites", "Most visited sites (search layout)", "Fill free tiles with most visited sites.").Bool());
  ADD(ntp("search.rows", "Shortcut rows (search layout)", "Rows of tiles, 1..4.").Int(1, 4));
  ADD(ntp("clock.seconds", "Clock seconds", "The clock layout shows seconds.").Bool());
  ADD(ntp("clock.greeting", "Clock greeting", "The clock layout shows a greeting.").Bool());
  ADD(ntp("widgets.readingList", "Reading list widget", "Newest unread reading list items on the new tab page.")
          .Bool());
  ADD(ntp("widgets.focus", "Focus widget", "A \"today's focus\" line on the new tab page.").Bool());
  ADD(ntp("widgets.quote", "Quote widget", "A quote on the new tab page.").Bool());
  ADD(ntp("widgets.meters", "Usage meters widget", "Veyra's own CPU, memory and network use on the new tab page.")
          .Bool());
  ADD(ntp("tiles.shape", "Tile shape", "Shape of the shortcut tiles.").Choice({"rounded", "square", "circle"}));
  ADD(ntp("tiles.labels", "Tile labels", "Names under the shortcut tiles.").Bool());
  ADD(ntp("layout.align", "New tab alignment", "Content at the top or in the center.").Choice({"top", "center"}));
  ADD(ntp("backdrop.motion", "Background motion", "Live backgrounds: normal, slow, or off (a still frame).")
          .Choice({"normal", "slow", "off"}));

  // ---------------------------------------------------------------- Privacy and security
  ADD(B("history.retentionDays", "privacy", "Keep history for",
        "Days of browsing history kept (0 = forever). Older visits are deleted right away when this is lowered.")
          .Int(0, 36500)
          .Get("history.getSettings", "retentionDays")
          .Set("history.setRetention", "{\"days\":$v}"));
  ADD(B("history.excludedHosts", "privacy", "Sites never recorded in history",
        "Hosts (with their subdomains) that are never written to history.")
          .List()
          .Get("history.getSettings", "excludedHosts")
          .ReadOnly("Edit the list in Settings > Privacy and security > Sites never recorded."));
  ADD(B("privacy.blockThirdPartyCookies", "privacy", "Block third-party cookies",
        "Blocks cookies of other sites embedded in a page (cross-site tracking). On by default.")
          .Bool()
          .Set("privacy.setSettings", "{\"blockThirdPartyCookies\":$v}")
          .Weaker({"false"}));
  ADD(B("privacy.referrerPolicy", "privacy", "Referrer sent to other sites",
        "trim (default: only the site's origin goes to other sites), strict (no referrer across sites), chromium "
        "(Chromium's default, sends more).")
          .Choice({"trim", "strict", "chromium"})
          .Set("privacy.setSettings", "{\"referrerPolicy\":$v}")
          .Weaker({"\"chromium\""}));
  ADD(B("privacy.webrtcPolicy", "privacy", "WebRTC IP address protection",
        "public-only (default: WebRTC uses only the public address, hides local network addresses), proxy-only "
        "(strictest), default (Chromium's default, may expose local addresses).")
          .Choice({"public-only", "proxy-only", "default"})
          .Pref("privacy.webrtcIpPolicy")
          .Set("privacy.setSettings", "{\"webrtcPolicy\":$v}")
          .Weaker({"\"default\""}));
  ADD(B("privacy.dns", "privacy", "Secure DNS",
        "DNS over HTTPS: off, automatic (upgrade when the system's DNS supports it), or a secure provider: "
        "cloudflare, quad9, mullvad. A NextDNS or custom provider shows as \"nextdns\" / \"custom\" and is set "
        "in Settings.")
          .Choice({"off", "automatic", "cloudflare", "quad9", "mullvad"})
          .Get("privacy.getSettings", "dns")
          .Weaker({"\"off\""}));
  out.back().writer = Writer::kDns;
  out.back().setter = "privacy.setDns";
  static const std::pair<const char*, const char*> kPermissions[] = {
      {"location", "Location"},         {"camera", "Camera"},
      {"microphone", "Microphone"},     {"notifications", "Notifications"},
      {"clipboard", "Clipboard"},       {"automaticDownloads", "Automatic downloads"},
      {"popups", "Pop-ups"},            {"javascript", "JavaScript"},
      {"images", "Images"},             {"sound", "Sound"},
      {"autoplay", "Autoplay with sound"},
  };
  for (const auto& [name, label] : kPermissions) {
    const std::string n = name;
    const bool can_ask = n == "location" || n == "camera" || n == "microphone" || n == "notifications" ||
                         n == "clipboard" || n == "automaticDownloads";
    std::vector<std::string> choices = can_ask ? std::vector<std::string>{"ask", "allow", "block"}
                                               : std::vector<std::string>{"allow", "block"};
    ADD(B("privacy.default." + n, "privacy", std::string("Sites may use: ") + label,
          std::string("The default for every site without its own exception: ") +
              (can_ask ? "ask (each site asks first), allow, or block." : "allow or block.") +
              " Per-site exceptions are kept.")
            .Choice(std::move(choices))
            .Get("privacy.getDefaults", "permissions[name=" + n + "].value")
            .Set("privacy.setDefault", "{\"name\":" + json::Quote(n) + ",\"value\":$v}")
            .Weaker(can_ask && n != "automaticDownloads" ? std::vector<std::string>{"\"allow\""}
                                                         : std::vector<std::string>{}));
  }
  ADD(B("privacy.thirdPartyAllowed", "privacy", "Sites allowed third-party cookies",
        "Sites where third-party cookies are allowed while you are on them.")
          .List()
          .Get("privacy.getSettings", "thirdPartyAllowed")
          .ReadOnly("Edit it in Settings > Privacy and security > Site settings."));

  // ---------------------------------------------------------------- Passwords (read-only)
  const char* kPasswordsReadOnly = "Password settings are changed by the user in Settings > Passwords.";
  ADD(B("passwords.offerToSave", "passwords", "Offer to save passwords",
        "Veyra offers to save passwords after a sign-in.")
          .Bool()
          .ReadOnly(kPasswordsReadOnly));
  ADD(B("passwords.generatorLength", "passwords", "Generated password length", "Length of generated passwords.")
          .Int(8, 128)
          .ReadOnly(kPasswordsReadOnly));
  ADD(B("passwords.generatorSymbols", "passwords", "Symbols in generated passwords", "Generated passwords use symbols.")
          .Bool()
          .ReadOnly(kPasswordsReadOnly));

  // ---------------------------------------------------------------- Shields
  ADD(B("shields.level", "shields", "Shields level",
        "Ad and tracker blocking on every site: standard (default), aggressive (more lists, may break sites), off "
        "(nothing blocked: a protection is turned off). Per-site switches are separate (set_site_shields).")
          .Choice({"standard", "aggressive", "off"})
          .Set("shields.setSettings", "{\"level\":$v}")
          .Weaker({"\"off\""}));
  ADD(B("shields.stripTrackingParams", "shields", "Remove tracking parameters",
        "Removes tracking parameters (utm_*, fbclid, ...) from addresses you open.")
          .Bool()
          .Set("shields.setSettings", "{\"stripTrackingParams\":$v}")
          .Weaker({"false"}));
  ADD(B("shields.gpc", "shields", "Global Privacy Control",
        "Tells sites not to sell or share your data (the Sec-GPC signal).")
          .Bool()
          .Set("shields.setSettings", "{\"gpc\":$v}")
          .Weaker({"false"}));
  ADD(B("shields.autoUpdate", "shields", "Update filter lists automatically",
        "Downloads new versions of the filter lists. Applies to every profile.")
          .Bool()
          .Get("shields.getSettings", "autoUpdate")
          .Set("shields.setSettings", "{\"autoUpdate\":$v}")
          .Weaker({"false"}));
  ADD(B("shields.allowlist", "shields", "Sites with Shields off", "Sites where Shields are switched off.")
          .List()
          .Get("shields.getSettings", "allowlist", true)
          .ReadOnly("Use set_site_shields for one site, or Settings > Shields."));

  // ---------------------------------------------------------------- Ambient sounds
  ADD(B("ambient.showButton", "ambient", "Ambient sound button", "The ambient sound button in the sidebar footer.")
          .Bool()
          .Set("ambient.setSettings", "{\"showButton\":$v}"));
  ADD(B("ambient.defaultMix", "ambient", "Default ambient mix",
        "What the sound button plays: a preset id (focus, rainy, night, sleep, ...) or \"mix:<id>\" for a saved "
        "mix (list_ambient_mixes).")
          .Text(64)
          .Set("ambient.setSettings", "{\"defaultMix\":$v}"));
  ADD(B("ambient.startOnLaunch", "ambient", "Play ambient sound on launch", "Starts the default mix when Veyra starts.")
          .Bool()
          .Set("ambient.setSettings", "{\"startOnLaunch\":$v}"));
  ADD(B("ambient.duckMode", "ambient", "When a tab plays sound",
        "duck (lower the ambient sound), pause, or ignore.")
          .Choice({"duck", "pause", "ignore"})
          .Set("ambient.setSettings", "{\"duckMode\":$v}"));
  ADD(B("ambient.duckLevel", "ambient", "Ducked volume", "Percent of the volume kept while ducked (0..80).")
          .Int(0, 80)
          .Set("ambient.setSettings", "{\"duckLevel\":$v}"));
  ADD(B("ambient.fadeInMs", "ambient", "Fade in", "Fade-in in milliseconds (0..10000).")
          .Int(0, 10000)
          .Set("ambient.setSettings", "{\"fadeInMs\":$v}"));
  ADD(B("ambient.fadeOutMs", "ambient", "Fade out", "Fade-out in milliseconds (0..10000).")
          .Int(0, 10000)
          .Set("ambient.setSettings", "{\"fadeOutMs\":$v}"));
  ADD(B("ambient.timerFadeSec", "ambient", "Sleep timer fade", "Seconds the sleep timer fades out at its end (5..300).")
          .Int(5, 300)
          .Set("ambient.setSettings", "{\"timerFadeSec\":$v}"));

  // ---------------------------------------------------------------- Sound effects
  ADD(B("sounds.enabled", "sounds", "Sound effects", "Small, quiet sounds for tabs, menus, bookmarks and downloads.")
          .Bool()
          .Set("sounds.setSettings", "{\"enabled\":$v}"));
  ADD(B("sounds.pack", "sounds", "Sound style", "veyra (default), soft (soft clicks), glass, wood, tones (minimal).")
          .Choice({"veyra", "soft", "glass", "wood", "tones"})
          .Set("sounds.setSettings", "{\"pack\":$v}"));
  ADD(B("sounds.volume", "sounds", "Sound effects volume", "Master volume of the sound effects, 0..100.")
          .Int(0, 100)
          .Set("sounds.setSettings", "{\"volume\":$v}"));
  ADD(B("sounds.private", "sounds", "Sound effects in private windows", "Private windows make sounds too.")
          .Bool()
          .Set("sounds.setSettings", "{\"private\":$v}"));
  ADD(B("sounds.quietWhenBusy", "sounds", "Quiet while presenting",
        "No sounds while presenting, in full screen or in focus / do-not-disturb modes.")
          .Bool()
          .Set("sounds.setSettings", "{\"quietWhenBusy\":$v}"));
  static const std::pair<const char*, const char*> kSoundEvents[] = {
      {"click", "Click"},       {"tabOpen", "Open a tab"},      {"tabClose", "Close a tab"},
      {"tabSwitch", "Switch tabs"}, {"menuOpen", "Open a menu"}, {"menuClose", "Close a menu"},
      {"pin", "Pin or unpin"},  {"bookmark", "Add a favorite"}, {"download", "Download finished"},
      {"error", "Error"},       {"drop", "Drop a tab"},         {"toggle", "Flip a switch"},
  };
  for (const auto& [id, label] : kSoundEvents) {
    const std::string ev = id;
    ADD(B("sounds.on." + ev, "sounds", std::string("Sound: ") + label, std::string("Play the \"") + label + "\" sound.")
            .Bool()
            .Set("sounds.setSettings", "{\"events\":{" + json::Quote(ev) + ":{\"on\":$v}}}"));
    ADD(B("sounds.level." + ev, "sounds", std::string("Sound volume: ") + label,
          std::string("Volume of the \"") + label + "\" sound, 0..100.")
            .Int(0, 100)
            .Set("sounds.setSettings", "{\"events\":{" + json::Quote(ev) + ":{\"volume\":$v}}}"));
  }

  // ---------------------------------------------------------------- Translation
  const auto tr = [](std::string field, std::string label, std::string description) {
    // field "selection.mode" -> path config.selection.mode, patch {"patch":{"selection":{"mode":$v}}}
    const size_t dot = field.find('.');
    const std::string a = field.substr(0, dot);
    std::string tmpl;
    if (field.rfind("engines.ai.", 0) == 0) {
      tmpl = "{\"patch\":{\"engines\":{\"ai\":{" + json::Quote(field.substr(11)) + ":$v}}}}";
    } else {
      tmpl = "{\"patch\":{" + json::Quote(a) + ":{" + json::Quote(field.substr(dot + 1)) + ":$v}}}";
    }
    B b("translate." + field, "translation", std::move(label), std::move(description));
    b.Get("translate.getConfig", "config." + field).Set("translate.setConfig", tmpl);
    return b;
  };
  ADD(tr("selection.mode", "Translate selected text",
         "auto (a bubble when text is selected), modifier (hold a key while selecting), button (a small button), "
         "off.")
          .Choice({"auto", "modifier", "button", "off"}));
  ADD(tr("selection.delayMs", "Selection bubble delay", "Milliseconds before the bubble shows (0..1500).").Int(0, 1500));
  ADD(tr("selection.modifier", "Selection modifier key", "The key for mode \"modifier\".")
          .Choice({"alt", "ctrl", "shift"}));
  ADD(tr("selection.from", "Selection: from language", "Language code of selected text (\"auto\" or a code).")
          .Text(16));
  ADD(tr("selection.to", "Selection: to language", "Language code selected text is translated to.").Text(16));
  ADD(tr("selection.both", "Selection: both directions", "Translate between the two languages either way.").Bool());
  ADD(tr("selection.speak", "Selection: listen button", "Offer to read the translation aloud.").Bool());
  ADD(tr("page.target", "Translate pages to", "Language code pages are translated to.").Text(16));
  ADD(tr("page.offer", "Offer to translate pages", "Offer translation for pages in other languages.").Bool());
  ADD(tr("engines.ai.enabled", "AI translation",
         "Use an AI provider (Claude or an OpenAI-compatible server) for translation; the text then leaves this "
         "computer. API keys are never shown to agents.")
          .Bool());
  ADD(tr("engines.ai.provider", "AI translation provider", "anthropic or openai (an OpenAI-compatible server).")
          .Choice({"anthropic", "openai"}));

  // ---------------------------------------------------------------- Downloads
  ADD(B("downloads.directory", "downloads", "Download folder",
        "Absolute folder path where downloads are saved; \"\" = the system Downloads folder.")
          .Text(1024)
          .SettingsSet());
  ADD(B("downloads.askWhere", "downloads", "Ask where to save each file", "Show a save dialog for every download.")
          .Bool()
          .SettingsSet());

  // ---------------------------------------------------------------- Memory
  ADD(B("memory.sleepAfter", "memory", "Put inactive tabs to sleep",
        "Minutes of inactivity before a background tab sleeps (frees memory, keeps its place): auto (by installed "
        "RAM), off, 5, 15, 30, 60, 120.")
          .Choice({"auto", "off", "5", "15", "30", "60", "120"})
          .Set("memory.setSettings", "{\"sleepAfter\":$v}"));
  ADD(B("memory.sleepPinned", "memory", "Pinned tabs may sleep", "Pinned tabs sleep automatically too.")
          .Bool()
          .Set("memory.setSettings", "{\"sleepPinned\":$v}"));
  ADD(B("memory.neverSleepSites", "memory", "Sites that never sleep", "Sites whose tabs never sleep automatically.")
          .List()
          .Get("memory.getSettings", "neverSleepSites", true)
          .ReadOnly("Edit the list in Settings > Memory."));

  // ---------------------------------------------------------------- Vault & Stash, Sync
  ADD(B("vault.cacheLimit", "vault", "Vault cache size",
        "Bytes of Vault files kept on this device for offline use: 268435456 (256 MB), 536870912 (512 MB), "
        "2147483648 (2 GB), 8589934592 (8 GB). Needs a signed-in Vault.")
          .Ints({268435456LL, 536870912LL, 2147483648LL, 8589934592LL})
          .Get("vault.settings", "cacheLimit")
          .Set("vault.setSettings", "{\"cacheLimit\":$v}"));
  ADD(B("vault.meteredLarge", "vault", "Large Vault transfers on metered networks",
        "wait (hold large transfers until an unmetered network) or allow.")
          .Choice({"wait", "allow"})
          .Get("vault.settings", "meteredLarge")
          .Set("vault.setSettings", "{\"meteredLarge\":$v}"));
  ADD(B("stash.ttlSeconds", "vault", "Stash items expire after",
        "Seconds Stash items live (account-wide, every device; 600..2592000). Lowering it deletes items that are "
        "older at once.")
          .Int(600, 2592000)
          .Get("stash.status", "ttlSeconds", true)
          .Set("stash.setTtl", "{\"seconds\":$v}"));
  ADD(B("sync.meteredMode", "sync", "Sync on metered networks",
        "all (sync everything), except_history (default: history waits for an unmetered network), none (wait "
        "for an unmetered network).")
          .Choice({"all", "except_history", "none"})
          .Get("sync.status", "meteredMode")
          .Set("sync.setMeteredMode", "{\"mode\":$v}"));
  ADD(B("clipshare.otherApps", "sync", "Share clipboard from other apps",
        "Text copied in other apps is shared with the user's devices too (not only copies made in Veyra).")
          .Bool()
          .Set("clipshare.setOtherApps", "{\"on\":$v}"));

  // ---------------------------------------------------------------- Updates, System
  ADD(B("update.autoCheck", "updates", "Check for updates automatically",
        "Checks for a new Veyra version shortly after launch and every 6 hours.")
          .Bool()
          .Get("update.status", "autoCheck")
          .Set("update.setAutoCheck", "{\"enabled\":$v}")
          .Weaker({"false"}));
  ADD(B("update.channel", "updates", "Update channel", "stable or dev (newer, less tested builds).")
          .Choice({"stable", "dev"})
          .Get("update.status", "channel")
          .Set("update.setChannel", "{\"channel\":$v}"));
  ADD(B("system.hardwareAcceleration", "system", "Hardware acceleration",
        "Use the graphics card (applies after a restart of Veyra; app-wide).")
          .Bool()
          .Get("reliability.status", "hardwareAcceleration.enabled")
          .Set("reliability.setHardwareAcceleration", "{\"enabled\":$v}"));
#undef ADD
  return out;
}

}  // namespace

const std::vector<Def>& All() {
  static const std::vector<Def>* all = new std::vector<Def>(Build());
  return *all;
}

const Def* Find(std::string_view key) {
  for (const Def& d : All()) {
    if (d.key == key) return &d;
  }
  return nullptr;
}

const std::vector<Section>& Sections() {
  static const std::vector<Section>* s = new std::vector<Section>{
      {"sync", "Sync"},
      {"vault", "Vault & Stash"},
      {"appearance", "Appearance"},
      {"tabs", "Tabs"},
      {"wheel", "Quick Wheel"},
      {"search", "Search"},
      {"startup", "On startup"},
      {"newtab", "New tab page"},
      {"privacy", "Privacy and security"},
      {"passwords", "Passwords"},
      {"shields", "Shields"},
      {"ambient", "Ambient sounds"},
      {"sounds", "Sound effects"},
      {"translation", "Translation"},
      {"downloads", "Downloads"},
      {"memory", "Memory"},
      {"updates", "Updates"},
      {"system", "System"},
  };
  return *s;
}

const Section* FindSection(std::string_view id) {
  for (const Section& s : Sections()) {
    if (s.id == id) return &s;
  }
  return nullptr;
}

std::string Validate(const Def& def, const Value& v) {
  using T = Value::Type;
  if (def.writer == Writer::kNone) {
    return def.key + " is read-only for agents. " + def.read_only;
  }
  switch (def.type) {
    case Type::kBool:
      if (v.type != T::kBool) return def.key + " takes true or false.";
      break;
    case Type::kInt: {
      if (v.type != T::kNumber || !v.integer) return def.key + " takes an integer.";
      const int64_t n = *v.integer;
      if (!def.int_choices.empty()) {
        if (std::find(def.int_choices.begin(), def.int_choices.end(), n) == def.int_choices.end()) {
          std::string list;
          for (int64_t c : def.int_choices) list += (list.empty() ? "" : ", ") + std::to_string(c);
          return def.key + " takes one of: " + list + ".";
        }
      } else if (n < def.min || n > def.max) {
        return def.key + " takes an integer from " + std::to_string(def.min) + " to " + std::to_string(def.max) +
               ".";
      }
      break;
    }
    case Type::kChoice: {
      if (v.type != T::kString) return def.key + " takes a string.";
      if (std::find(def.choices.begin(), def.choices.end(), v.string) == def.choices.end()) {
        std::string list;
        for (const std::string& c : def.choices) list += (list.empty() ? "" : ", ") + c;
        return def.key + " takes one of: " + list + ".";
      }
      break;
    }
    case Type::kText:
      if (v.type != T::kString) return def.key + " takes a string.";
      if (v.string.size() > def.max_length) {
        return def.key + " takes at most " + std::to_string(def.max_length) + " bytes.";
      }
      break;
    case Type::kList: return def.key + " is a list and read-only for agents.";
  }
  if (def.setter == "settings.set") {
    prefs::Value pv;
    if (v.type == T::kBool) {
      pv = v.boolean;
    } else if (v.type == T::kNumber) {
      pv = *v.integer;
    } else {
      pv = v.string;
    }
    const settings::Validation r = settings::ValidateSetting(def.pref, pv);
    if (!r.ok) return r.error.empty() ? def.key + ": not a valid value." : r.error;
  }
  return {};
}

std::string SetterArgs(const Def& def, const Value& value) {
  if (def.writer == Writer::kDns) {
    if (value.type == Value::Type::kString && (value.string == "off" || value.string == "automatic")) {
      return "{\"mode\":" + json::Quote(value.string) + "}";
    }
    return "{\"mode\":\"secure\",\"provider\":" + json::Write(value) + "}";
  }
  std::string out = def.args_template;
  const std::string text = json::Write(value);
  const size_t at = out.find("$v");
  if (at != std::string::npos) out.replace(at, 2, text);
  return out;
}

const Value* Lookup(const Value& root, std::string_view path) {
  const Value* cur = &root;
  while (!path.empty() && cur) {
    const size_t dot = path.find('.');
    std::string_view part = path.substr(0, dot);
    path = dot == std::string_view::npos ? std::string_view() : path.substr(dot + 1);
    // "list[key=value]"
    const size_t br = part.find('[');
    if (br != std::string_view::npos) {
      const std::string_view name = part.substr(0, br);
      std::string_view sel = part.substr(br + 1);
      if (sel.empty() || sel.back() != ']') return nullptr;
      sel.remove_suffix(1);
      const size_t eq = sel.find('=');
      if (eq == std::string_view::npos) return nullptr;
      const std::string_view k = sel.substr(0, eq), want = sel.substr(eq + 1);
      const Value* list = cur->is_object() ? cur->Find(name) : nullptr;
      cur = nullptr;
      if (!list || list->type != Value::Type::kArray) return nullptr;
      for (const Value& item : list->array) {
        const Value* f = item.is_object() ? item.Find(k) : nullptr;
        if (f && f->is_string() && f->string == want) {
          cur = &item;
          break;
        }
      }
      continue;
    }
    cur = cur->is_object() ? cur->Find(part) : nullptr;
  }
  return cur;
}

Value ReadFromReply(const Def& def, const Value& reply) {
  if (def.writer == Writer::kDns || def.path == "dns") {
    const Value* dns = Lookup(reply, "dns");
    Value out;
    if (!dns || !dns->is_object()) return out;
    const Value* mode = dns->Find("mode");
    const Value* provider = dns->Find("provider");
    if (!mode || !mode->is_string()) return out;
    out.type = Value::Type::kString;
    out.string = mode->string == "secure" && provider && provider->is_string() && !provider->string.empty()
                     ? provider->string
                     : mode->string;
    return out;
  }
  const Value* v = Lookup(reply, def.path);
  return v ? *v : Value();
}

bool IsWeaker(const Def& def, const Value& value) {
  const std::string text = json::Write(value);
  return std::find(def.weaker.begin(), def.weaker.end(), text) != def.weaker.end();
}

std::string Display(const Value& v) {
  switch (v.type) {
    case Value::Type::kBool: return v.boolean ? "On" : "Off";
    case Value::Type::kString: return v.string.empty() ? "(empty)" : v.string;
    case Value::Type::kNull: return "(unknown)";
    default: return json::Write(v);
  }
}

std::vector<const Def*> Search(std::string_view query, size_t limit) {
  // A few everyday words mapped to the words the catalog uses.
  static const std::map<std::string, std::string> kSynonyms = {
      {"dark", "theme"},       {"light", "theme"},        {"mode", "theme"},        {"color", "palette"},
      {"colour", "palette"},   {"adblock", "shields"},    {"ads", "shields"},       {"tracker", "shields"},
      {"trackers", "shields"}, {"blocker", "shields"},    {"cookie", "cookies"},    {"bookmarks", "favorites"},
      {"bookmark", "favorites"}, {"favourites", "favorites"}, {"ram", "sleep"},     {"memory", "sleep"},
      {"volume", "sound"},     {"audio", "sound"},        {"music", "ambient"},     {"noise", "ambient"},
      {"language", "translate"}, {"translation", "translate"}, {"doh", "dns"},      {"startup", "starts"},
      {"homepage", "startup"}, {"wheel", "wheel"},        {"gpu", "hardware"},      {"engine", "search"},
  };
  std::vector<std::string> words;
  {
    std::string w;
    const std::string q = Lower(query);
    for (char c : q + " ") {
      if (std::isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '-' || c == '_') {
        w.push_back(c);
      } else if (!w.empty()) {
        if (w.size() >= 2) words.push_back(w);
        w.clear();
      }
    }
  }
  std::vector<std::pair<int, const Def*>> hits;
  for (const Def& d : All()) {
    const Section* s = FindSection(d.section);
    const std::string label = Lower(d.label);
    const std::string hay = Lower(d.key + " " + d.label + " " + d.description + " " + (s ? s->title : "") + " " +
                                  d.section);
    int score = 0;
    bool all = !words.empty();
    for (const std::string& w : words) {
      const auto syn = kSynonyms.find(w);
      const bool in_label = label.find(w) != std::string::npos ||
                            (syn != kSynonyms.end() && label.find(syn->second) != std::string::npos);
      const bool in_hay = in_label || hay.find(w) != std::string::npos ||
                          (syn != kSynonyms.end() && hay.find(syn->second) != std::string::npos);
      if (!in_hay) {
        all = false;
        break;
      }
      score += in_label ? 3 : 1;
      if (Lower(d.key) == w) score += 10;
    }
    if (all) hits.emplace_back(score, &d);
  }
  std::stable_sort(hits.begin(), hits.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
  std::vector<const Def*> out;
  for (const auto& [score, d] : hits) {
    if (out.size() >= limit) break;
    out.push_back(d);
  }
  return out;
}

}  // namespace veyra::agent::settings_catalog
