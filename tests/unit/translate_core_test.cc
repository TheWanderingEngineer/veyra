// Covers: TRN-001 (language detection), TRN-002 (engines: model catalog, AI requests/answers, engine order),
// TRN-003 (configuration), TRN-009 (downloads: catalog files, stale files), TRN-010 (no AI in private windows),
// TRN-011 (RTL languages)

#include <set>
#include <string>

#include "app/features/translate/core/ai_prompt.h"
#include "app/features/translate/core/languages.h"
#include "app/features/translate/core/model_catalog.h"
#include "app/features/translate/core/text_markup.h"
#include "app/features/translate/core/translate_config.h"
#include "app/services/update/json.h"
#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::translate;

// ---------------------------------------------------------------- languages

TEST(TranslateLanguages, TableAndRtl) {
  std::set<std::string_view> codes;
  for (const Language& l : KnownLanguages()) EXPECT_TRUE(codes.insert(l.code).second) << l.code;
  EXPECT_TRUE(IsRtlLanguage("ar"));
  EXPECT_TRUE(IsRtlLanguage("he"));
  EXPECT_TRUE(IsRtlLanguage("fa"));
  EXPECT_FALSE(IsRtlLanguage("en"));
  EXPECT_EQ(LanguageName("ar"), "Arabic");
  EXPECT_EQ(NormalizeLanguageCode("ar-EG"), "ar");
  EXPECT_EQ(NormalizeLanguageCode("EN_us"), "en");
  EXPECT_EQ(NormalizeLanguageCode("iw"), "he");
  EXPECT_EQ(NormalizeLanguageCode("x"), "");
}

TEST(TranslateLanguages, DetectsArabicAndEnglish) {
  Detection ar = DetectLanguage("ذهبت إلى السوق صباح اليوم لشراء الخضار والفواكه الطازجة.");
  EXPECT_EQ(ar.code, "ar");
  EXPECT_EQ(ar.script, "Arab");
  EXPECT_TRUE(ar.reliable);
  Detection en = DetectLanguage("The meeting has been postponed until next week because the manager is traveling.");
  EXPECT_EQ(en.code, "en");
  EXPECT_TRUE(en.reliable);
  // A single word: the script still tells Arabic apart.
  EXPECT_EQ(DetectLanguage("المنزل").code, "ar");
  EXPECT_EQ(DetectLanguage("house", "en").code, "en");
}

TEST(TranslateLanguages, DetectsOtherLanguages) {
  EXPECT_EQ(DetectLanguage("Le gouvernement a annoncé un nouveau plan pour les écoles et les élèves.").code, "fr");
  EXPECT_EQ(DetectLanguage("Die Regierung hat einen neuen Plan für die Schulen und die Schüler angekündigt.").code,
            "de");
  EXPECT_EQ(DetectLanguage("El gobierno ha anunciado un nuevo plan para las escuelas y los alumnos.").code, "es");
  EXPECT_EQ(DetectLanguage("Правительство объявило о новом плане для школ.").code, "ru");
  EXPECT_EQ(DetectLanguage("این یک کتاب خوب است که من می‌خوانم و دوست دارم.").code, "fa");
  EXPECT_EQ(DetectLanguage("これは日本語の文章です。").code, "ja");
  EXPECT_EQ(DetectLanguage("한국어 문장입니다").code, "ko");
  EXPECT_EQ(DetectLanguage("זהו משפט בעברית").code, "he");
}

TEST(TranslateLanguages, NothingToSay) {
  EXPECT_EQ(DetectLanguage("").code, "");
  EXPECT_EQ(DetectLanguage("12345 !!! ...").code, "");
  EXPECT_FALSE(DetectLanguage("ok").reliable);
}

// ---------------------------------------------------------------- model catalog

TEST(TranslateCatalog, BuiltInIsValid) {
  const ModelCatalog& c = BuiltInModelCatalog();
  EXPECT_EQ(c.engine.kind, "engine");
  EXPECT_TRUE(IsValidModelFile(c.engine));
  EXPECT_EQ(c.engine_version, "0.6.0");
  ASSERT_NE(FindPair(c, "ar", "en"), nullptr);
  ASSERT_NE(FindPair(c, "en", "ar"), nullptr);
  std::set<std::string> names = {c.engine.name};
  for (const ModelPair& p : c.pairs) {
    std::string why;
    EXPECT_TRUE(IsValidPair(p, &why)) << why;
    for (const ModelFile& f : p.files) EXPECT_TRUE(names.insert(f.name).second) << f.name;
  }
  EXPECT_EQ(FindPair(c, "ar", "en")->bytes(), 31561787u + 4627200u + 860035u);
  EXPECT_EQ(FindPairById(c, "enar"), FindPair(c, "en", "ar"));
}

TEST(TranslateCatalog, FileNames) {
  EXPECT_TRUE(IsValidModelFileName("aren-v2.2-vocab.spm"));
  EXPECT_FALSE(IsValidModelFileName("../x"));
  EXPECT_FALSE(IsValidModelFileName("a..b"));
  EXPECT_FALSE(IsValidModelFileName("A.bin"));
  EXPECT_FALSE(IsValidModelFileName("x.bin.part"));
  EXPECT_FALSE(IsValidModelFileName(".hidden"));
  EXPECT_FALSE(IsValidModelFileName("a/b"));
  EXPECT_FALSE(IsValidModelFileName(""));
}

TEST(TranslateCatalog, Routes) {
  const ModelCatalog& c = BuiltInModelCatalog();
  EXPECT_EQ(RouteFor(c, "ar", "en").pairs.size(), 1u);
  EXPECT_FALSE(RouteFor(c, "ar", "ar").ok());
  EXPECT_FALSE(RouteFor(c, "fr", "ar").ok());  // no fr->en in this build
  ModelCatalog pivot = c;
  ModelPair fren = *FindPair(c, "ar", "en");
  fren.from = "fr";
  for (ModelFile& f : fren.files) f.name = "fr" + f.name;
  pivot.pairs.push_back(fren);
  Route r = RouteFor(pivot, "fr", "ar");
  ASSERT_EQ(r.pairs.size(), 2u);
  EXPECT_EQ(r.pairs[0]->id(), "fren");
  EXPECT_EQ(r.pairs[1]->id(), "enar");
}

TEST(TranslateCatalog, Urls) {
  EXPECT_EQ(ModelFileUrl("http://100.74.232.97:8787/", "aren-v2.2-vocab.spm"),
            "http://100.74.232.97:8787/translation/aren-v2.2-vocab.spm");
  EXPECT_EQ(ModelFileUrl("http://100.74.232.97:8787", "aren-v2.2-vocab.spm"), "");
  EXPECT_EQ(ModelFileUrl("http://100.74.232.97:8787/", "../secret"), "");
}

TEST(TranslateCatalog, StaleFiles) {
  const ModelCatalog& c = BuiltInModelCatalog();
  std::vector<FoundFile> found = {
      {"aren-v2.2-vocab.spm", 860035},       // complete: keep
      {"aren-v2.2-vocab.spm.part", 1000},    // partial download: keep
      {"enar-v2.2-vocab.spm", 5},            // wrong size: stale
      {"aren-v2.1-model.bin", 100},          // no longer listed: stale
      {"enar-v2.2-lex.50.50.s2t.bin.part", 3139692},  // a .part as large as the file: stale
  };
  std::vector<std::string> stale = StaleModelFiles(c, found);
  EXPECT_EQ(stale, (std::vector<std::string>{"enar-v2.2-vocab.spm", "aren-v2.1-model.bin",
                                             "enar-v2.2-lex.50.50.s2t.bin.part"}));
}

TEST(TranslateCatalog, ParsesTestCatalog) {
  const std::string sha(64, 'a');
  const std::string json = R"({"engine": {"name": "e.wasm", "bytes": 10, "sha256": ")" + sha +
                           R"("}, "engineVersion": "t", "pairs": [{"from": "ar", "to": "en", "version": "1",
      "files": [{"name": "m.bin", "bytes": 5, "sha256": ")" + sha + R"(", "kind": "model"},
                {"name": "v.spm", "bytes": 5, "sha256": ")" + sha + R"(", "kind": "vocab"}]}]})";
  std::string error;
  auto c = ParseModelCatalog(json, &error);
  ASSERT_TRUE(c) << error;
  EXPECT_EQ(c->engine.name, "e.wasm");
  ASSERT_EQ(c->pairs.size(), 1u);
  EXPECT_EQ(c->pairs[0].bytes(), 10u);
  // A pair without a vocabulary, a repeated name or a bad hash is refused.
  EXPECT_FALSE(ParseModelCatalog(R"({"engine": {"name": "e.wasm", "bytes": 10, "sha256": ")" + sha +
                                 R"("}, "pairs": [{"from": "ar", "to": "en", "version": "1", "files": [
      {"name": "m.bin", "bytes": 5, "sha256": ")" + sha + R"(", "kind": "model"}]}]})"));
  EXPECT_FALSE(ParseModelCatalog(R"({"engine": {"name": "e.wasm", "bytes": 10, "sha256": "xyz"}, "pairs": []})"));
  EXPECT_FALSE(ParseModelCatalog("[]"));
}

// ---------------------------------------------------------------- configuration

TEST(TranslateConfig, DefaultsAndRoundTrip) {
  Config d = ParseConfig("");
  EXPECT_EQ(d.sel_mode, "auto");
  EXPECT_EQ(d.sel_to, "ar");
  EXPECT_EQ(d.page_target, "ar");
  EXPECT_FALSE(d.ai_enabled);
  EXPECT_EQ(d.anthropic_model, "claude-sonnet-5-5");
  EXPECT_EQ(d.order, (std::vector<std::string>{"local", "ai"}));
  Config c = d;
  ASSERT_FALSE(ApplyConfigPatch(c, R"({"selection": {"mode": "button", "delayMs": 600, "from": "ar", "to": "en"},
      "page": {"target": "en", "never": ["fr"], "neverSites": ["https://www.Example.com/x"]},
      "engines": {"order": ["ai", "local"], "ai": {"enabled": true, "provider": "openai",
                  "openaiBase": "http://localhost:11434/v1/", "openaiModel": "qwen3:8b"}}})"));
  EXPECT_EQ(c.sel_mode, "button");
  EXPECT_EQ(c.sel_delay_ms, 600);
  EXPECT_EQ(c.never_sites, (std::vector<std::string>{"example.com"}));
  EXPECT_EQ(c.openai_base, "http://localhost:11434/v1");
  Config back = ParseConfig(ConfigToJson(c));
  EXPECT_EQ(ConfigToJson(back), ConfigToJson(c));
  EXPECT_EQ(back.openai_model, "qwen3:8b");
}

TEST(TranslateConfig, RejectsInvalidValues) {
  Config c;
  const std::string before = ConfigToJson(c);
  EXPECT_TRUE(ApplyConfigPatch(c, R"({"selection": {"mode": "always"}})"));
  EXPECT_TRUE(ApplyConfigPatch(c, R"({"selection": {"to": "xx"}})"));
  EXPECT_TRUE(ApplyConfigPatch(c, R"({"selection": {"delayMs": 99999}})"));
  EXPECT_TRUE(ApplyConfigPatch(c, R"({"engines": {"ai": {"openaiBase": "http://example.com/v1"}}})"));
  EXPECT_TRUE(ApplyConfigPatch(c, R"({"engines": {"ai": {"openaiBase": "https://user:pw@example.com/v1"}}})"));
  EXPECT_TRUE(ApplyConfigPatch(c, R"({"engines": {"ai": {"anthropicModel": "gpt-5"}}})"));
  EXPECT_TRUE(ApplyConfigPatch(c, R"({"engines": {"ai": {"provider": "google"}}})"));
  EXPECT_TRUE(ApplyConfigPatch(c, "not json"));
  EXPECT_EQ(ConfigToJson(c), before);
  // Garbage in prefs: defaults.
  EXPECT_EQ(ParseConfig(R"({"selection": {"mode": 5}})").sel_mode, "auto");
}

TEST(TranslateConfig, SitesAndUrls) {
  EXPECT_EQ(NormalizeSite("https://www.Example.com:8443/x?y"), "example.com");
  EXPECT_EQ(NormalizeSite("*.news.example.org"), "news.example.org");
  EXPECT_EQ(NormalizeSite("a@b.com"), "");
  EXPECT_TRUE(SiteMatches("news.example.com", "example.com"));
  EXPECT_TRUE(SiteMatches("example.com", "example.com"));
  EXPECT_FALSE(SiteMatches("badexample.com", "example.com"));
  EXPECT_TRUE(NormalizeAiBaseUrl("https://api.openai.com/v1"));
  EXPECT_TRUE(NormalizeAiBaseUrl("http://127.0.0.1:8080/v1"));
  EXPECT_TRUE(NormalizeAiBaseUrl("http://192.168.1.20:11434/v1"));
  EXPECT_TRUE(NormalizeAiBaseUrl("http://100.74.232.97:11434/v1"));
  EXPECT_FALSE(NormalizeAiBaseUrl("http://8.8.8.8/v1"));
  EXPECT_FALSE(NormalizeAiBaseUrl("ftp://localhost/v1"));
  EXPECT_FALSE(NormalizeAiBaseUrl("https://example.com/v1?key=1"));
  EXPECT_TRUE(IsLoopbackUrl("http://localhost:11434/v1"));
  EXPECT_TRUE(IsLoopbackUrl("http://127.0.0.1:1/v1"));
  EXPECT_FALSE(IsLoopbackUrl("http://192.168.1.20:11434/v1"));
  EXPECT_FALSE(IsLoopbackUrl("https://api.openai.com/v1"));
}

TEST(TranslateConfig, EnginesForPrivateWindows) {
  Config c;
  c.ai_enabled = true;
  EXPECT_EQ(EnginesFor(c, false, true), (std::vector<std::string>{"local", "ai"}));
  EXPECT_EQ(EnginesFor(c, true, true), (std::vector<std::string>{"local"}));  // TRN-010
  EXPECT_EQ(EnginesFor(c, false, false), (std::vector<std::string>{"local"}));
  c.order = {"ai", "local"};
  EXPECT_EQ(EnginesFor(c, false, true), (std::vector<std::string>{"ai", "local"}));
  c.ai_enabled = false;
  EXPECT_EQ(EnginesFor(c, false, true), (std::vector<std::string>{"local"}));
}

// ---------------------------------------------------------------- AI requests and answers

namespace {

Config Anthropic() {
  Config c;
  c.ai_enabled = true;
  return c;
}

Config OpenAi(const std::string& base) {
  Config c;
  c.ai_enabled = true;
  c.ai_provider = "openai";
  c.openai_base = base;
  c.openai_model = "qwen3:8b";
  return c;
}

std::string AnthropicAnswer(const std::string& json_text, const std::string& stop = "end_turn") {
  return R"({"id":"msg_1","type":"message","role":"assistant","model":"claude-sonnet-5-5","content":[)"
         R"({"type":"thinking","thinking":"","signature":"x"},{"type":"text","text":)" +
         veyra::update::json::Quote(json_text) + R"(}],"stop_reason":")" + stop + R"("})";
}

std::string OpenAiAnswer(const std::string& content, const std::string& finish = "stop") {
  return R"({"choices":[{"index":0,"message":{"role":"assistant","content":)" +
         veyra::update::json::Quote(content) + R"(},"finish_reason":")" + finish + R"("}]})";
}

}  // namespace

TEST(TranslateAi, Configured) {
  Config c = Anthropic();
  EXPECT_TRUE(AiConfigured(c, true));
  EXPECT_FALSE(AiConfigured(c, false));
  c.ai_enabled = false;
  EXPECT_FALSE(AiConfigured(c, true));
  EXPECT_TRUE(AiConfigured(OpenAi("http://localhost:11434/v1"), false));  // a local server may need no key
  EXPECT_FALSE(AiConfigured(OpenAi("https://api.openai.com/v1"), false));
  EXPECT_FALSE(AiConfigured(OpenAi(""), true));
}

TEST(TranslateAi, AnthropicSelectionRequest) {
  SelectionInput in{"en", "ar", "I sat on the river bank.", "bank"};
  AiRequest r = BuildSelectionRequest(Anthropic(), in);
  EXPECT_EQ(r.url, "https://api.anthropic.com/v1/messages");
  EXPECT_TRUE(r.remote);
  auto body = veyra::update::json::Parse(r.body);
  ASSERT_TRUE(body);
  EXPECT_EQ(body->Find("model")->string, "claude-sonnet-5-5");
  EXPECT_EQ(body->Find("temperature"), nullptr);  // rejected on 2026-10-21
  const auto* format = body->Find("output_config")->Find("format");
  ASSERT_NE(format, nullptr);
  EXPECT_EQ(format->Find("type")->string, "json_schema");
  // The page text is JSON data in the user message, the key is never in the body.
  const std::string& user = body->Find("messages")->array[0].Find("content")->string;
  auto data = veyra::update::json::Parse(user);
  ASSERT_TRUE(data);
  EXPECT_EQ(data->Find("sentence")->string, "I sat on the river bank.");
  EXPECT_EQ(data->Find("selected_words")->string, "bank");
  EXPECT_NE(body->Find("system")->string.find("Arabic"), std::string::npos);
  bool version = false;
  for (const auto& [k, v] : r.headers) {
    EXPECT_NE(k, "x-api-key");
    version = version || (k == "anthropic-version" && v == "2026-10-21");
  }
  EXPECT_TRUE(version);
  EXPECT_EQ(AuthHeader(Anthropic(), "k").first, "x-api-key");
}

TEST(TranslateAi, OpenAiSegmentsRequest) {
  AiRequest r = BuildSegmentsRequest(OpenAi("http://localhost:11434/v1"), "en", "ar",
                                     {"Hello <span id=\"1\">world</span>", "Second"}, "Title");
  EXPECT_EQ(r.url, "http://localhost:11434/v1/chat/completions");
  EXPECT_FALSE(r.remote);
  auto body = veyra::update::json::Parse(r.body);
  ASSERT_TRUE(body);
  EXPECT_EQ(body->Find("response_format")->Find("type")->string, "json_object");
  auto data = veyra::update::json::Parse(body->Find("messages")->array[1].Find("content")->string);
  ASSERT_TRUE(data);
  EXPECT_EQ(data->Find("segments")->array.size(), 2u);
  EXPECT_EQ(AuthHeader(OpenAi("https://x.example/v1"), "k").second, "Bearer k");
  // A keyless local server gets no Authorization header (not "Bearer ").
  EXPECT_TRUE(AuthHeader(OpenAi("http://127.0.0.1:1234/v1"), "").first.empty());
  EXPECT_TRUE(AuthHeader(OpenAi("http://127.0.0.1:1234/v1"), "").second.empty());
  EXPECT_TRUE(BuildSegmentsRequest(OpenAi("https://api.openai.com/v1"), "en", "ar", {"x"}, "").remote);
}

TEST(TranslateAi, ParsesSelectionAnswers) {
  std::string error;
  auto r = ParseSelectionResponse(
      Anthropic(), 200,
      AnthropicAnswer(R"({"translation":"جلست على ضفة النهر.","meaning":"ضفة","alternatives":["شاطئ","ضفة","حافة","x"]})"),
      &error);
  ASSERT_TRUE(r) << error;
  EXPECT_EQ(r->translation, "جلست على ضفة النهر.");
  EXPECT_EQ(r->meaning, "ضفة");
  EXPECT_EQ(r->alternatives, (std::vector<std::string>{"شاطئ", "حافة"}));  // no repeat of the meaning, at most 2
  EXPECT_TRUE(r->dictionary.empty());  // optional
  EXPECT_TRUE(r->pos.empty());
  // TRN-006 (0.2.9): the dictionary headword and its part of speech (an unknown part of speech is dropped).
  auto d = ParseSelectionResponse(
      Anthropic(), 200,
      AnthropicAnswer(R"({"translation":"تعلمت القراءة والكتابة.","meaning":"والكتابة","alternatives":[],)"
                      R"("dictionary":"كتابة","pos":"Noun"})"),
      &error);
  ASSERT_TRUE(d) << error;
  EXPECT_EQ(d->dictionary, "كتابة");
  EXPECT_EQ(d->pos, "noun");
  d = ParseSelectionResponse(Anthropic(), 200,
                             AnthropicAnswer(R"({"translation":"x","meaning":"","alternatives":[],"dictionary":"","pos":"<b>"})"),
                             &error);
  ASSERT_TRUE(d) << error;
  EXPECT_TRUE(d->pos.empty());
  // The schema and the prompt ask for both.
  auto req = veyra::update::json::Parse(BuildSelectionRequest(Anthropic(), {"en", "ar", "I sat on the bank.", "bank"}).body);
  ASSERT_TRUE(req);
  EXPECT_NE(req->Find("system")->string.find("\"dictionary\""), std::string::npos);
  EXPECT_NE(req->Find("system")->string.find("masculine singular indefinite"), std::string::npos);
  // OpenAI-compatible: code fences tolerated.
  auto o = ParseSelectionResponse(OpenAi("http://localhost:1/v1"), 200,
                                  OpenAiAnswer("```json\n{\"translation\":\"Hi\",\"meaning\":\"\",\"alternatives\":[]}\n```"),
                                  &error);
  ASSERT_TRUE(o) << error;
  EXPECT_EQ(o->translation, "Hi");
}

TEST(TranslateAi, AnswerErrors) {
  std::string error;
  EXPECT_FALSE(ParseSelectionResponse(Anthropic(), 200, AnthropicAnswer("{}", "refusal"), &error));
  EXPECT_NE(error.find("declined"), std::string::npos);
  EXPECT_FALSE(ParseSelectionResponse(Anthropic(), 200, AnthropicAnswer("{\"translation\":\"x", "max_tokens"), &error));
  EXPECT_NE(error.find("cut off"), std::string::npos);
  EXPECT_FALSE(ParseSelectionResponse(
      Anthropic(), 401, R"({"type":"error","error":{"type":"authentication_error","message":"invalid x-api-key"}})",
      &error));
  EXPECT_NE(error.find("key was not accepted"), std::string::npos);
  EXPECT_FALSE(ParseSelectionResponse(Anthropic(), 529, "overloaded", &error));
  EXPECT_FALSE(ParseSelectionResponse(Anthropic(), 200, AnthropicAnswer("not json"), &error));
  EXPECT_FALSE(ParseSelectionResponse(OpenAi("http://localhost:1/v1"), 200, OpenAiAnswer("{}", "length"), &error));
  EXPECT_FALSE(ParseSelectionResponse(OpenAi("http://localhost:1/v1"), 200, "<html>", &error));
}

TEST(TranslateAi, ParsesSegments) {
  std::string error;
  auto s = ParseSegmentsResponse(Anthropic(), 200, AnthropicAnswer(R"({"segments":["أ","ب"]})"), 2, &error);
  ASSERT_TRUE(s) << error;
  EXPECT_EQ(s->size(), 2u);
  EXPECT_FALSE(ParseSegmentsResponse(Anthropic(), 200, AnthropicAnswer(R"({"segments":["أ"]})"), 2, &error));
  EXPECT_NE(error.find("instead of 2"), std::string::npos);
  EXPECT_FALSE(ParseSegmentsResponse(Anthropic(), 200, AnthropicAnswer(R"({"segments":[1,2]})"), 2, &error));
}

// ---------------------------------------------------------------- selection markup and the session cache

TEST(TranslateMarkup, MarksAndParsesTheSelection) {
  EXPECT_EQ(MarkSelection("They sat on the river ", "bank", " & watched."),
            "They sat on the river <b>bank</b> &amp; watched.");
  std::vector<MarkedPart> parts = ParseMarked("جلسوا على <b>ضفة</b> النهر &amp; شاهدوا.");
  ASSERT_EQ(parts.size(), 3u);
  EXPECT_TRUE(parts[1].mark);
  EXPECT_EQ(MarkedText(parts), "ضفة");
  EXPECT_EQ(PlainText(parts), "جلسوا على ضفة النهر & شاهدوا.");
  // Split and nested marks, foreign tags dropped, no mark at all.
  parts = ParseMarked("<b>to the</b> x <b> bank </b><i>!</i>");
  EXPECT_EQ(MarkedText(parts), "to the bank");
  EXPECT_EQ(PlainText(parts), "to the x  bank !");
  EXPECT_EQ(MarkedText(ParseMarked("no tag here")), "");
  EXPECT_EQ(PlainText(ParseMarked("broken <b")), "broken <b");
}

TEST(TranslateMarkup, ContextMeaningNarrowsToTheWord) {
  // Word alignment marked a neighbour too: narrowed to the word's own translation, in the sentence's casing.
  EXPECT_EQ(ContextMeaning("bread from", "Bread."), "bread");
  EXPECT_EQ(ContextMeaning("the river bank", "bank"), "bank");
  // Only whole words; otherwise the marked words stay.
  EXPECT_EQ(ContextMeaning("breadth", "bread"), "breadth");
  EXPECT_EQ(ContextMeaning("البنك", "بنك"), "البنك");
  EXPECT_EQ(ContextMeaning("ضفة", "بنك"), "ضفة");
  // Nothing marked: the word alone; nothing alone: the marked words.
  EXPECT_EQ(ContextMeaning("", "bank"), "bank");
  EXPECT_EQ(ContextMeaning(" shore ", ""), "shore");
}

TEST(TranslateMarkup, Entities) {
  EXPECT_EQ(DecodeEntities("a &lt;b&gt; &#1576; &#x627; &nbsp;&unknown; & x"), "a <b> ب ا  &unknown; & x");
  EXPECT_EQ(EscapeHtml("<a href=\"x\">&</a>"), "&lt;a href=&quot;x&quot;&gt;&amp;&lt;/a&gt;");
}

TEST(TranslateMarkup, ShortSelections) {
  EXPECT_TRUE(IsShortSelection("bank"));
  EXPECT_TRUE(IsShortSelection("  back up "));
  EXPECT_TRUE(IsShortSelection("المنزل"));
  EXPECT_TRUE(IsShortSelection("etc."));
  EXPECT_FALSE(IsShortSelection("It was cold. We stayed home."));
  EXPECT_FALSE(IsShortSelection("one two three four five six seven"));
  EXPECT_FALSE(IsShortSelection(""));
  EXPECT_EQ(TrimSpace("  x y 　"), "x y");
}

TEST(TranslateMarkup, CacheIsBoundedLru) {
  // An entry costs its key (scope, newline, source: 13 bytes here) plus its value.
  TranslationCache cache(240);
  const std::string scope = TranslationCache::Scope("local", "en", "ar");
  cache.Put(scope, "a", std::string(40, 'x'));
  cache.Put(scope, "b", std::string(40, 'y'));
  EXPECT_EQ(*cache.Get(scope, "a"), std::string(40, 'x'));
  EXPECT_FALSE(cache.Get(TranslationCache::Scope("ai", "en", "ar"), "a"));
  cache.Put(scope, "c", std::string(45, 'z'));
  cache.Put(scope, "d", std::string(45, 'w'));
  EXPECT_EQ(cache.size(), 4u);
  cache.Put(scope, "e", std::string(45, 'v'));  // over 240 bytes: "b" (least recently used) goes
  EXPECT_FALSE(cache.Get(scope, "b"));
  EXPECT_TRUE(cache.Get(scope, "a"));
  EXPECT_EQ(cache.size(), 4u);
  EXPECT_LE(cache.bytes(), 240u);
  cache.Put(scope, "huge", std::string(200, 'h'));  // over a quarter of the budget: not kept
  EXPECT_FALSE(cache.Get(scope, "huge"));
  cache.Clear();
  EXPECT_EQ(cache.size(), 0u);
}
