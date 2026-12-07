# translate bridge

Veyra Translation (TRN-001..TRN-011): quick translate of selected text (a card next to the selection with the word's
meaning in its sentence), page translation in place with "Show original", on-device engine (Mozilla's Bergamot with
Firefox Translations models, downloaded on demand) and an optional AI provider (Anthropic or any OpenAI-compatible
server). Code: `app/features/translate/` (CEF-free core in `core/`), page script `renderer/content.js` (compiled in
as `renderer/content_js.inc` by `tools/translate/embed_content.mjs`), engine page `ui/public/translate-engine/`,
settings `ui/src/pages/settings/TranslationSection.svelte`, sidebar button `ui/src/components/translate/`.

| Command | Args | Reply | Callers |
|---|---|---|---|
| `translate.getConfig` | `{}` | `Settings` | sidebar, `veyra://settings` |
| `translate.setConfig` | `{patch: ConfigPatch}` | `Settings`; all or nothing (400 with the reason on any bad value) | sidebar, `veyra://settings` |
| `translate.models` | `{}` | `Models` | sidebar, `veyra://settings` |
| `translate.downloadModel` | `{id: PairId}` | `Models` (the download runs on; `translate.models` events follow); 400 unknown pair / no feed | sidebar, `veyra://settings` |
| `translate.deleteModel` | `{id: PairId}` | `Models`; cancels a running download; the engine file goes with the last pair | sidebar, `veyra://settings` |
| `translate.setKey` | `{provider: 'anthropic' \| 'openai', key: string}` | `Settings` (`keys[provider]` true); 400 if it does not look like a key (8..512 printable ASCII), 500 if the keystore refused | sidebar, `veyra://settings` |
| `translate.clearKey` | `{provider}` | `Settings` | sidebar, `veyra://settings` |
| `translate.testAi` | `{}` | `{translation, meaning, ms, remote}`: one short sentence through the provider; 400 not set up, 502 with the provider's error | sidebar, `veyra://settings` |
| `translate.tabState` | `{tabId}` | `TabState` | sidebar |
| `translate.translatePage` | `{tabId, to?: lang}` | `TabState`; starts at once, or after the page's language sample, or after the language files are downloaded | sidebar |
| `translate.showOriginal` | `{tabId}` | `TabState`; the page gets its original nodes back at once | sidebar |
| `translate.neverSite` | `{tabId}` | `TabState`; adds the tab's host to `page.neverSites` and shows the original | sidebar |
| `translate.neverLanguage` / `translate.alwaysLanguage` | `{lang, tabId?}` | `TabState`; moves `lang` between `page.never` and `page.always` | sidebar |

| Event | Data | When |
|---|---|---|
| `translate.config` | `Settings` | after any change of the settings or of the saved keys |
| `translate.models` | `Models` | download progress (at most every 250 ms), a file verified, failed or removed |
| `translate.state` | `TabState` | to the tab's window only: language detected, translation started / progressed / reverted / failed |

Commands (palette and shortcuts): `translate.page` "Translate page / show original" (Ctrl/Cmd+Shift+Y),
`translate.selection` "Translate selection" (Ctrl/Cmd+Shift+U). Page context menu: "Translate “…”" after the search
item when text is selected, "Translate page to Arabic" / "Show original" at the end of the page menu (private windows
included: they translate on the device only).

Types:

```ts
PairId = string            // "aren", "enar": from + to
Settings = {
  config: Config,
  languages: {code, name, native, rtl: boolean, local: boolean /* on-device to or from English */}[],
  keys: {anthropic: boolean, openai: boolean},   // a key is in the OS keystore (never the key itself)
  aiReady: boolean,        // enabled, and a key or a loopback OpenAI-compatible server
  models: Models,
}
Config = {
  selection: {mode: 'auto' | 'modifier' | 'button' | 'off', delayMs: 0..1500, modifier: 'alt' | 'ctrl' | 'shift',
              from: lang, to: lang, both: boolean, speak: boolean},
  page: {target: lang, offer: boolean, always: lang[], never: lang[], neverSites: host[]},
  engines: {order: ('local' | 'ai')[],
            ai: {enabled: boolean, provider: 'anthropic' | 'openai', anthropicModel: string /* claude-* */,
                 openaiBase: string /* https://..., or http:// on loopback / private network */, openaiModel: string}},
}
ConfigPatch = any part of Config (nested objects merge; lists replace)
Models = {available: boolean /* a feed is configured */, engine: {state, bytes, received, version},
          pairs: {id: PairId, from, to, version, quality, bytes, received, state, error?}[]}
state = 'none' | 'queued' | 'downloading' | 'verifying' | 'ready' | 'failed'
TabState = {tabId, windowId, status: 'unavailable' | 'idle' | 'offer' | 'downloading' | 'translating' | 'done' | 'error',
            lang, langName, rtl, target, targetName, offer, always, active, from, to, fromName, toName,
            engine: '' | 'local' | 'ai', engineName, remote /* the text leaves this computer */,
            total, done, failed /* segments */, progress /* 0..1 while downloading */, error, private}
```

## Prefs (per profile, device-local: not synced)

| Key | Type | Default |
|---|---|---|
| `translate.config` | string (JSON `Config`) | `""` = defaults: selection auto after 250 ms, English <-> Arabic, both ways, Listen on; pages into Arabic, offer on; engines local then AI, AI off, Anthropic `claude-sonnet-5-5` |
| `translate.aiKeys` | string | `""`: which providers have a key in the keystore (`"anthropic,openai"`) |

API keys: OS keystore items `translate.ai.<provider>.<profile dir>` (Windows: DPAPI; macOS: Keychain), read once per
session on a file thread when the AI provider is first used, never written to prefs, sync, logs or replies.

## Page script protocol ("veyra.trn" process messages, one JSON string each way)

Page -> browser: `hello`; `sample {lang, text (≤2400 chars), title}`; `sel {id, trigger: auto|probe|button|modifier|menu,
text, before, after, lang}`; `act {a: translatePage | download {id} | copy {text}}`; `seg {job, batch, prio, items:
html[]}` (≤ 8 segments / 3000 chars per batch from the script, ≤ 40 / 64 KB accepted; inline elements as
`<span id=N>`, atoms as `<img id=N>`); `pstate {job, total, done, failed, reverted?}`.

Browser -> page: `cfg {cfg}`; `probe {id, ok}`; `bubble {id, state: loading|done|error|models|downloading, from, to,
fromName, toName, rtlFrom, rtlTo, word?, meaning?, alternatives?, pos?, parts: {text, mark}[], plain, engine, engineName,
remote, ms, message?, progress?, action?}`; `hide`; `menu`; `page {cmd: start {job, from, to, rtl} | revert}`;
`done {job, batch, items | error}`; `sample`.

The word card (TRN-006, 0.2.9). `meaning` is the headline: the dictionary meaning of the selected word alone, in its
base form (`core/headword.h`): for Arabic masculine singular indefinite, without و/ف, ب/ل/ك, ال or a pronoun suffix,
a bare-verb imperative as the present tense (`اكتب` -> `يكتب`); for English without articles, conjunctions,
possessives or a trailing object pronoun. An Arabic selection is also translated without its proclitics (a third
text to the engine). The sentence only picks the sense: the word alone leads when the sentence's form shares its root
/ stem (the sentence's form, if it differs by more than gender or number, is the first alternative); another word in
the sentence (a different sense) leads, with the word alone as the alternative. `parts` still mark the in-context
words. With the AI engine the model also returns `dictionary` (the headword) and `pos` (noun, verb, adjective,
adverb, pronoun, preposition, conjunction, interjection, numeral or phrase): the card shows the headword with `pos`
as a small label and the in-sentence meaning as the first alternative; an answer without them (older local models)
works as before.

`cfg.look` (0.2.9): `{finish, accent?, accentDark?, card?, cardDark?, accent2?, accent2Dark?}`, the finish name and
the palette's colors (`#rrggbb`, THM-014: `pal`, `pad`, `prl`, `ptd`, and the second gradient stop when the gradient
is on accents); no colors in private windows (Veyra's own) or with the default palette. The script uses only known
finish names and `#rrggbb` values; the card and its button follow the theme, the accent and the finish (frosted: a
blurred translucent card unless reduced transparency is asked for; glossy, satin, paper, aurora: their light and
tint), and the browser sends `cfg` again when the theme, finish or palette changes.

The browser trusts nothing in these messages beyond "the user selected this text in this tab": the origin is the
frame's committed URL, sizes are capped, selections are rate-limited (20 per 10 s per tab, AI 30 per minute), and a
page's segments are accepted only for the job the browser started.

## Engines

- **Local** (`translate_engine.cc`): one hidden Alloy browser per process on an in-memory request context showing
  `https://translate.veyra.browser/engine.html`, served by a scheme handler on that context only (the host does not
  exist on the network). CSP `default-src 'none'; script-src 'self' 'wasm-unsafe-eval'; worker-src 'self';
  connect-src 'self'`. Web Workers (1, or 2 with ≥ 6 cores) run Bergamot; jobs by priority (selection, visible,
  rest); the browser closes after 10 minutes without work. Files from `<feed>/translation/` (R7 in
  NETWORK_ENDPOINTS), pinned by size and SHA-256 in `core/model_catalog_entries.inc`, stored once per install in
  `<user data>/Veyra/translation/`. Publishing: `tools/release/publish_translation_models.ps1`.
- **AI** (`ai_client.cc`, prompts `core/ai_prompt.cc`): Anthropic Messages API (`x-api-key`, `anthropic-version:
  2026-10-21`, structured JSON output, effort low) or `<base>/chat/completions` (Bearer key, JSON mode). The text is
  sent as JSON data with the instruction to treat it as data only; a selection goes with its sentence. Timeouts
  30 s (selection) / 90 s (a page batch); at most 4 requests at a time. Never for private windows.

Test builds only: `--veyra-translate-catalog-test=<file>`, `--veyra-translate-base-test=<url>` (models),
`--veyra-translate-anthropic-url-test=<url>` (Anthropic mock), `--veyra-translate-verbose-test` (TRNTIME /
TRNENGINE log lines). End to end: `tests/translate/translate_e2e.ps1` (Windows), `translate_e2e_mac.sh`.
