// Covers: AGT-030..AGT-034 (the Veyra-feature agent tools: settings catalog and validation, workspace document
// edits, the tools' JSON reader).

#include <set>
#include <string>

#include "app/features/agent/core/allowlist.h"
#include "app/features/agent/core/settings_catalog.h"
#include "app/features/agent/core/tool_json.h"
#include "app/features/agent/core/vault_content.h"
#include "app/features/agent/core/workspace_docs.h"
#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::agent {
namespace {

namespace sc = settings_catalog;
namespace wd = workspace_docs;
using json::Value;

Value J(const std::string& text) {
  std::optional<Value> v = tooljson::Parse(text);
  EXPECT_TRUE(v.has_value()) << text;
  return v ? *v : Value();
}

// Deterministic ids for the document edits.
wd::IdFn Counter() {
  auto n = std::make_shared<int>(0);
  return [n] { return "id" + std::to_string(++*n); };
}

// ------------------------------------------------------------------ tool JSON reader

TEST(AgentToolJson, DeepLargeAndDuplicates) {
  std::string deep;
  for (int i = 0; i < 40; ++i) deep += "[";
  for (int i = 0; i < 40; ++i) deep += "]";
  EXPECT_TRUE(tooljson::Parse(deep).has_value());  // The update reader stops at depth 8.
  std::string too_deep;
  for (int i = 0; i < 70; ++i) too_deep += "[";
  for (int i = 0; i < 70; ++i) too_deep += "]";
  EXPECT_FALSE(tooljson::Parse(too_deep).has_value());

  std::string big = "{\"a\":[";
  for (int i = 0; i < 5000; ++i) big += (i ? ",\"" : "\"") + std::to_string(i) + "\"";
  big += "]}";
  const Value v = J(big);
  EXPECT_EQ(v.Find("a")->array.size(), 5000u);

  const Value d = J(R"({"k":1,"k":2})");
  ASSERT_EQ(d.object.size(), 1u);
  EXPECT_EQ(*d.Find("k")->integer, 2);

  EXPECT_EQ(J(R"("😀 é")").string, "\xF0\x9F\x98\x80 \xC3\xA9");
  EXPECT_FALSE(tooljson::Parse("{\"a\":1,}").has_value());
  EXPECT_FALSE(tooljson::Parse("[1] x").has_value());
  EXPECT_FALSE(tooljson::Parse("\"a\nb\"").has_value());
  EXPECT_EQ(json::Write(J(R"({"a":[1,2.5,true,null,"x"]})")), R"({"a":[1,2.5,true,null,"x"]})");
}

// ------------------------------------------------------------------ settings catalog

TEST(AgentSettingsCatalog, EntriesAreWellFormed) {
  std::set<std::string> keys;
  for (const sc::Def& d : sc::All()) {
    SCOPED_TRACE(d.key);
    EXPECT_TRUE(keys.insert(d.key).second) << "duplicate key";
    EXPECT_NE(sc::FindSection(d.section), nullptr);
    EXPECT_FALSE(d.label.empty());
    EXPECT_GT(d.description.size(), 10u);
    // Never the connector's own settings, never secrets.
    EXPECT_NE(d.key.rfind("agent.", 0), 0u);
    for (const char* w : {"apikey", "apiKey", "secret", "token", "recovery", "feedUrl"}) {
      EXPECT_EQ(d.key.find(w), std::string::npos) << w;
    }
    EXPECT_TRUE(d.pref.empty() != d.getter.empty() || (d.pref.empty() && d.getter.empty() && d.writer == sc::Writer::kNone))
        << "a value comes from a pref or a getter";
    if (!d.getter.empty()) EXPECT_TRUE(IsBridgeCommandAllowed(d.getter)) << d.getter;
    if (d.writer == sc::Writer::kNone) {
      EXPECT_FALSE(d.read_only.empty()) << "read-only settings say why";
    } else {
      EXPECT_TRUE(IsBridgeCommandAllowed(d.setter)) << d.setter;
      if (d.writer == sc::Writer::kTemplate) {
        EXPECT_NE(d.args_template.find("$v"), std::string::npos);
        // The template with a sample value is valid JSON.
        Value sample;
        sample.type = Value::Type::kBool;
        EXPECT_TRUE(tooljson::Parse(sc::SetterArgs(d, sample)).has_value()) << d.args_template;
      }
    }
    if (d.type == sc::Type::kChoice) EXPECT_FALSE(d.choices.empty());
    if (d.type == sc::Type::kInt && d.int_choices.empty()) EXPECT_LT(d.min, d.max);
    for (const std::string& w : d.weaker) EXPECT_TRUE(tooljson::Parse(w).has_value()) << w;
    EXPECT_TRUE(d.platform.empty() || d.platform == "mac" || d.platform == "windows");
  }
  EXPECT_GT(sc::All().size(), 100u);
  EXPECT_NE(sc::Find("appearance.theme"), nullptr);
  EXPECT_EQ(sc::Find("agent.enabled"), nullptr);
  EXPECT_EQ(sc::Find("agent.policy.vaultContent"), nullptr);
  EXPECT_EQ(sc::Find("nope"), nullptr);
}

TEST(AgentSettingsCatalog, Validate) {
  const sc::Def* theme = sc::Find("appearance.theme");
  ASSERT_NE(theme, nullptr);
  EXPECT_EQ(sc::Validate(*theme, J("\"dark\"")), "");
  EXPECT_NE(sc::Validate(*theme, J("\"purple\"")), "");
  EXPECT_NE(sc::Validate(*theme, J("true")), "");

  const sc::Def* hold = sc::Find("wheel.holdMs");
  ASSERT_NE(hold, nullptr);
  EXPECT_EQ(sc::Validate(*hold, J("500")), "");
  EXPECT_NE(sc::Validate(*hold, J("501")), "");
  EXPECT_NE(sc::Validate(*hold, J("\"500\"")), "");

  const sc::Def* sleep = sc::Find("memory.sleepAfter");
  ASSERT_NE(sleep, nullptr);
  EXPECT_NE(sc::Validate(*sleep, J("true")), "");

  for (const sc::Def& d : sc::All()) {
    if (d.type != sc::Type::kBool || d.writer == sc::Writer::kNone) continue;
    EXPECT_EQ(sc::Validate(d, J("false")), "") << d.key;
    EXPECT_NE(sc::Validate(d, J("1")), "") << d.key;
  }
}

TEST(AgentSettingsCatalog, SetterArgsAndDns) {
  const sc::Def* theme = sc::Find("appearance.theme");
  ASSERT_NE(theme, nullptr);
  EXPECT_EQ(sc::SetterArgs(*theme, J("\"dark\"")), R"({"key":"appearance.theme","value":"dark"})");

  const sc::Def* dns = sc::Find("privacy.dns");
  ASSERT_NE(dns, nullptr);
  EXPECT_EQ(sc::SetterArgs(*dns, J("\"off\"")), R"({"mode":"off"})");
  EXPECT_EQ(sc::SetterArgs(*dns, J("\"quad9\"")), R"({"mode":"secure","provider":"quad9"})");
  EXPECT_TRUE(sc::IsWeaker(*dns, J("\"off\"")));
  EXPECT_FALSE(sc::IsWeaker(*dns, J("\"quad9\"")));

  const sc::Def* level = sc::Find("shields.level");
  ASSERT_NE(level, nullptr);
  EXPECT_TRUE(sc::IsWeaker(*level, J("\"off\"")));
  EXPECT_FALSE(sc::IsWeaker(*level, J("\"aggressive\"")));
}

TEST(AgentSettingsCatalog, LookupAndRead) {
  const Value root = J(R"({"a":{"b":3},"permissions":[{"name":"camera","value":"ask"},{"name":"sound","value":"allow"}]})");
  ASSERT_NE(sc::Lookup(root, "a.b"), nullptr);
  EXPECT_EQ(*sc::Lookup(root, "a.b")->integer, 3);
  ASSERT_NE(sc::Lookup(root, "permissions[name=sound].value"), nullptr);
  EXPECT_EQ(sc::Lookup(root, "permissions[name=sound].value")->string, "allow");
  EXPECT_EQ(sc::Lookup(root, "permissions[name=x].value"), nullptr);
  EXPECT_EQ(sc::Lookup(root, "a.c"), nullptr);

  const sc::Def* camera = sc::Find("privacy.default.camera");
  ASSERT_NE(camera, nullptr);
  EXPECT_EQ(sc::ReadFromReply(*camera, root).string, "ask");

  const sc::Def* dns = sc::Find("privacy.dns");
  EXPECT_EQ(sc::ReadFromReply(*dns, J(R"({"dns":{"mode":"secure","provider":"quad9"}})")).string, "quad9");
  EXPECT_EQ(sc::ReadFromReply(*dns, J(R"({"dns":{"mode":"automatic"}})")).string, "automatic");
}

TEST(AgentSettingsCatalog, Search) {
  std::vector<const sc::Def*> hits = sc::Search("dark mode", 5);
  ASSERT_FALSE(hits.empty());
  EXPECT_EQ(hits.front()->key, "appearance.theme");
  hits = sc::Search("sleep tabs", 5);
  ASSERT_FALSE(hits.empty());
  EXPECT_EQ(hits.front()->section, "memory");
  EXPECT_TRUE(sc::Search("zzqqxx", 5).empty());
  EXPECT_LE(sc::Search("a", 3).size(), 3u);
}

// ------------------------------------------------------------------ Kanban

TEST(AgentWorkspaceDocs, KanbanEdits) {
  wd::IdFn ids = Counter();
  Value board;
  wd::EnsureBoard(&board, ids);
  ASSERT_EQ(board.Find("columns")->array.size(), 3u);
  EXPECT_EQ(board.Find("columns")->array[1].Find("title")->string, "Doing");
  const std::string doing = wd::FindColumn(board, "doing");
  EXPECT_FALSE(doing.empty());
  EXPECT_EQ(wd::FindColumn(board, ""), board.Find("columns")->array[0].Find("id")->string);
  EXPECT_EQ(wd::FindColumn(board, "nope"), "");

  wd::CardFields f;
  f.title = "  Write report  ";
  f.prio = 3;
  f.due = "2026-12-24";
  f.labels = std::vector<std::string>{"Work", "work", "Urgent"};
  wd::Result r = wd::KanbanAddCard(&board, "Doing", f, -1, 1000, ids);
  ASSERT_TRUE(r.ok) << r.error;
  const std::string card = r.id;
  const Value* c = board.Find("cards")->Find(card);
  ASSERT_NE(c, nullptr);
  EXPECT_EQ(c->Find("title")->string, "Write report");
  EXPECT_EQ(*c->Find("prio")->integer, 3);
  EXPECT_EQ(c->Find("labels")->array.size(), 2u);  // "Work" and "work" are one label.
  EXPECT_EQ(board.Find("labels")->array.size(), 2u);

  wd::CardFields bad;
  bad.title = "x";
  bad.due = "2026-02-30";
  EXPECT_FALSE(wd::KanbanAddCard(&board, "", bad, -1, 0, ids).ok);
  bad.due = "";
  bad.color = "magenta";
  EXPECT_FALSE(wd::KanbanAddCard(&board, "", bad, -1, 0, ids).ok);
  EXPECT_FALSE(wd::KanbanAddCard(&board, "Nope", f, -1, 0, ids).ok);
  wd::CardFields untitled;
  EXPECT_FALSE(wd::KanbanAddCard(&board, "", untitled, -1, 0, ids).ok);

  // Second card at the top of Doing.
  wd::CardFields g;
  g.title = "First";
  r = wd::KanbanAddCard(&board, doing, g, 0, 0, ids);
  ASSERT_TRUE(r.ok);
  const Value* doing_col = nullptr;
  for (const Value& col : board.Find("columns")->array) {
    if (col.Find("id")->string == doing) doing_col = &col;
  }
  ASSERT_NE(doing_col, nullptr);
  EXPECT_EQ(doing_col->Find("cards")->array[0].string, r.id);

  // Move to Done, archive, bring back.
  ASSERT_TRUE(wd::KanbanMoveCard(&board, card, "Done", -1).ok);
  ASSERT_TRUE(wd::KanbanArchiveCard(&board, card).ok);
  EXPECT_EQ(board.Find("archive")->array[0].string, card);
  EXPECT_EQ(board.Find("cards")->Find(card)->Find("col")->string, wd::FindColumn(board, "Done"));
  EXPECT_FALSE(wd::KanbanArchiveCard(&board, card).ok);
  EXPECT_EQ(board.Find("archive")->array.size(), 1u);
  ASSERT_TRUE(wd::KanbanMoveCard(&board, card, "To do", 0).ok);
  EXPECT_TRUE(board.Find("archive")->array.empty());
  EXPECT_EQ(board.Find("cards")->Find(card)->Find("col"), nullptr);
  EXPECT_FALSE(wd::KanbanMoveCard(&board, "nope", "To do", 0).ok);

  // Checklist.
  r = wd::KanbanAddCheck(&board, card, "Outline", ids);
  ASSERT_TRUE(r.ok);
  ASSERT_TRUE(wd::KanbanSetCheck(&board, card, "outline", true).ok);
  EXPECT_TRUE(board.Find("cards")->Find(card)->Find("checks")->array[0].Find("done")->boolean);
  EXPECT_FALSE(wd::KanbanSetCheck(&board, card, "nothing", true).ok);

  // Update.
  wd::CardFields u;
  u.desc = "Q4 numbers";
  u.prio = 0;
  ASSERT_TRUE(wd::KanbanUpdateCard(&board, card, u, ids).ok);
  EXPECT_EQ(board.Find("cards")->Find(card)->Find("desc")->string, "Q4 numbers");
  EXPECT_EQ(board.Find("cards")->Find(card)->Find("title")->string, "Write report");

  // The view: names, not ids.
  const Value view = wd::KanbanView(board);
  const Value& todo = view.Find("columns")->array[0];
  EXPECT_EQ(todo.Find("title")->string, "To do");
  const Value& v = todo.Find("cards")->array[0];
  EXPECT_EQ(v.Find("priority")->string, "none");
  EXPECT_EQ(v.Find("labels")->array[0].string, "Work");
  EXPECT_EQ(*v.Find("done_checks")->integer, 1);

  // The result survives a write/parse round trip (what workspace.save gets).
  EXPECT_TRUE(tooljson::Parse(json::Write(board)).has_value());
}

TEST(AgentWorkspaceDocs, PriorityAndDates) {
  EXPECT_EQ(wd::ParsePriority("High"), 3);
  EXPECT_EQ(wd::ParsePriority("0"), 0);
  EXPECT_FALSE(wd::ParsePriority("asap").has_value());
  EXPECT_TRUE(wd::IsDueDate("2028-02-29"));
  EXPECT_FALSE(wd::IsDueDate("2027-02-29"));
  EXPECT_FALSE(wd::IsDueDate("2026-13-01"));
  EXPECT_FALSE(wd::IsDueDate("2026-1-01"));
}

TEST(AgentWorkspaceDocs, ExistingBoardIsKept) {
  Value board = J(R"({"v":2,"columns":[{"id":"c1","title":"Backlog","color":"","wip":0,"collapsed":false,"cards":[]}],
                      "cards":{},"labels":[],"archive":[]})");
  wd::EnsureBoard(&board, Counter());
  ASSERT_EQ(board.Find("columns")->array.size(), 1u);
  EXPECT_EQ(wd::FindColumn(board, "backlog"), "c1");
}

// ------------------------------------------------------------------ Mind map

TEST(AgentWorkspaceDocs, MindmapTopics) {
  wd::IdFn ids = Counter();
  Value map;
  wd::EnsureMap(&map, "Trip", ids);
  const std::string root = map.Find("root")->string;
  EXPECT_EQ(map.Find("nodes")->Find(root)->Find("text")->string, "Trip");
  wd::Result a = wd::MindmapAddTopic(&map, "", "Packing", "", ids);
  ASSERT_TRUE(a.ok);
  wd::Result b = wd::MindmapAddTopic(&map, "packing", "Socks", "wool", ids);
  ASSERT_TRUE(b.ok);
  EXPECT_EQ(map.Find("nodes")->Find(a.id)->Find("kids")->array[0].string, b.id);
  EXPECT_FALSE(wd::MindmapAddTopic(&map, "nowhere", "x", "", ids).ok);
  EXPECT_FALSE(wd::MindmapAddTopic(&map, "", "   ", "", ids).ok);

  const Value view = wd::MindmapView(map);
  EXPECT_EQ(view.Find("root")->Find("text")->string, "Trip");
  EXPECT_EQ(view.Find("root")->Find("children")->array[0].Find("children")->array[0].Find("note")->string, "wool");
  EXPECT_EQ(*view.Find("topics")->integer, 3);

  // A map with a broken root is replaced by a new one only when it has no usable root.
  Value kept = map;
  wd::EnsureMap(&kept, "Other", ids);
  EXPECT_EQ(kept.Find("root")->string, root);
}

// ------------------------------------------------------------------ Dashboard

TEST(AgentWorkspaceDocs, DashboardPlacement) {
  wd::IdFn ids = Counter();
  Value dash;
  ASSERT_TRUE(wd::DashboardAddWidget(&dash, "notes", "Ideas", J(R"({"html":"<p>x</p>"})"), ids).ok);
  ASSERT_TRUE(wd::DashboardAddWidget(&dash, "notes", "", Value(), ids).ok);
  ASSERT_TRUE(wd::DashboardAddWidget(&dash, "todo", "", Value(), ids).ok);
  ASSERT_TRUE(wd::DashboardAddWidget(&dash, "clock", "", Value(), ids).ok);
  const auto& w = dash.Find("widgets")->array;
  ASSERT_EQ(w.size(), 4u);
  EXPECT_EQ(*w[0].Find("x")->integer, 0);
  EXPECT_EQ(*w[1].Find("x")->integer, 4);  // Next to the first 4x4.
  EXPECT_EQ(*w[2].Find("x")->integer, 8);  // 3 wide fits in 8..11.
  EXPECT_EQ(*w[3].Find("y")->integer, 4);  // Row full: below.
  EXPECT_FALSE(wd::DashboardAddWidget(&dash, "nope", "", Value(), ids).ok);

  const Value view = wd::DashboardView(dash);
  EXPECT_EQ(view.Find("widgets")->array[0].Find("name")->string, "Notes");
  EXPECT_EQ(view.Find("widgets")->array[0].Find("title")->string, "Ideas");
  EXPECT_EQ(view.Find("widgets")->array[0].Find("cache"), nullptr);

  EXPECT_EQ(wd::NotesHtml("a <b>\nc\n\nd"), "<p>a &lt;b&gt;<br>c</p><p>d</p>");
}

// ------------------------------------------------------------------ Pomodoro and Canvas

TEST(AgentWorkspaceDocs, PomodoroView) {
  const Value running = J(R"({"v":1,"settings":{"focus":30,"short":5,"long":15,"every":4},
      "run":{"phase":"focus","state":"running","startMs":0,"endMs":61000,"leftMs":0,"cycle":2,"task":"Essay"},
      "log":[{"kind":"focus","start":0,"end":5000,"ms":1500000,"full":true},
             {"kind":"focus","start":0,"end":10,"ms":60000,"full":true}]})");
  const Value v = wd::PomodoroView(running, 1000, 100);
  EXPECT_EQ(v.Find("state")->string, "running");
  EXPECT_EQ(*v.Find("remaining_seconds")->integer, 60);
  EXPECT_EQ(*v.Find("phase_minutes")->integer, 30);
  EXPECT_EQ(v.Find("task")->string, "Essay");
  EXPECT_EQ(*v.Find("today")->Find("focus_sessions")->integer, 1);  // The other one ended before today.
  EXPECT_EQ(*v.Find("today")->Find("focus_minutes")->integer, 25);

  const Value idle = wd::PomodoroView(J("{}"), 0, 0);
  EXPECT_EQ(idle.Find("state")->string, "idle");
  EXPECT_EQ(*idle.Find("remaining_seconds")->integer, 25 * 60);
}

TEST(AgentWorkspaceDocs, CanvasView) {
  const Value canvas = J(R"({"v":1,"objects":[
      {"id":"a","type":"sticky","text":[{"k":"p","r":[{"t":"Buy "},{"t":"milk"}]},{"k":"p","r":[{"t":"today"}]}]},
      {"id":"b","type":"rect","text":[{"k":"p","r":[]}]},
      {"id":"c","type":"line"}]})");
  const Value v = wd::CanvasView(canvas);
  EXPECT_EQ(*v.Find("objects")->integer, 3);
  EXPECT_EQ(*v.Find("by_type")->Find("sticky")->integer, 1);
  ASSERT_EQ(v.Find("texts")->array.size(), 1u);
  EXPECT_EQ(v.Find("texts")->array[0].Find("text")->string, "Buy milk\ntoday");
}

// ---- Vault and Stash content while the user asks before content reads (security audit S6)

namespace vc = vault_content;

TEST(AgentVaultContent, StripsNotePreviewsAndStashText) {
  Value note = J(R"({"id":"n","kind":"note","name":"Bank","note_preview":"PIN 1234","tags":["x"]})");
  vc::StripItem(note);
  EXPECT_EQ(note.Find("note_preview"), nullptr);
  EXPECT_NE(note.Find("name"), nullptr);
  EXPECT_NE(note.Find("tags"), nullptr);

  Value text = J(R"({"id":"s","kind":"text","title":"PIN 1234","text":"PIN 1234\nmore","state":"ready"})");
  vc::StripStashItem(text);
  EXPECT_EQ(text.Find("text"), nullptr);
  EXPECT_EQ(text.Find("title"), nullptr);  // A text item's title is its first line.
  EXPECT_NE(text.Find("state"), nullptr);

  Value link = J(R"({"id":"l","kind":"link","title":"Example","url":"https://example.com/"})");
  vc::StripStashItem(link);
  EXPECT_NE(link.Find("title"), nullptr);  // A link's title is the page's title: metadata.
  EXPECT_NE(link.Find("url"), nullptr);
}

TEST(AgentVaultContent, TextWordsLeaveFiltersOut) {
  EXPECT_EQ(vc::TextWords(R"(Bank  "pin code" #money type:note ext:pdf type:bogus a:b)"),
            (std::vector<std::string>{"bank", "pin", "code", "type:bogus", "a:b"}));
  EXPECT_TRUE(vc::TextWords("  ").empty());
}

TEST(AgentVaultContent, SearchHitsWithoutNoteText) {
  const Value note = J(R"({"kind":"note","name":"Bank details","tags":["Money"]})");
  EXPECT_TRUE(vc::ItemMatchesWithoutNoteText(note, vc::TextWords("bank")));
  EXPECT_TRUE(vc::ItemMatchesWithoutNoteText(note, vc::TextWords("DET mon")));  // Word prefixes, any case.
  EXPECT_TRUE(vc::ItemMatchesWithoutNoteText(note, vc::TextWords("#money type:note")));  // Only filters.
  // A note that matched only on its text drops out: no prefix oracle over note text.
  EXPECT_FALSE(vc::ItemMatchesWithoutNoteText(note, vc::TextWords("1234")));
  EXPECT_FALSE(vc::ItemMatchesWithoutNoteText(note, vc::TextWords("ank")));  // Not a word start.
  EXPECT_FALSE(vc::ItemMatchesWithoutNoteText(note, vc::TextWords("bank 1234")));
  // Files, links and folders keep their hits (their searchable text is metadata).
  EXPECT_TRUE(vc::ItemMatchesWithoutNoteText(J(R"({"kind":"link","name":"x"})"), vc::TextWords("zzz")));

  EXPECT_FALSE(vc::StashMatchesWithoutText(J(R"({"kind":"text","title":"pin"})"), vc::TextWords("pin")));
  const Value link = J(R"({"kind":"link","title":"Docs","url":"https://example.com/a"})");
  EXPECT_TRUE(vc::StashMatchesWithoutText(link, vc::TextWords("example")));
  EXPECT_FALSE(vc::StashMatchesWithoutText(link, vc::TextWords("secret")));
  EXPECT_TRUE(vc::StashMatchesWithoutText(J(R"({"kind":"file","name":"Report.pdf"})"), vc::TextWords("report")));
}

}  // namespace
}  // namespace veyra::agent
