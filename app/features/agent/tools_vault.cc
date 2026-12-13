// Agent tools: Veyra Vault (end-to-end encrypted files, notes, links on the user's own server) and Stash (a
// short-lived inbox between the user's devices). docs/bridge/vault.md. Never keys: the tools only see what the
// Vault page shows. Signed out: every call fails with a sentence telling the user to sign in to Sync in Veyra.

#include <string>

#include "app/features/agent/agent_tool.h"
#include "app/features/agent/core/vault_content.h"
#include "app/features/agent/tools_util.h"

namespace veyra::agent {
namespace {

using json::Value;
using tools::FailWith;

Value Str(std::string s) {
  Value v;
  v.type = Value::Type::kString;
  v.string = std::move(s);
  return v;
}

Value ItemView(const Value& i) {
  Value v = tools::Pick(i, {"id", "parentId:folder_id", "kind", "name", "category", "size", "childCount:child_count",
                           "tags", "pinned", "url", "notePreview:note_preview", "state", "viewable"});
  if (const double t = tools::GetNumber(i, "modifiedMs"); t > 0) v.object.emplace_back("modified", Str(tools::IsoTime(t)));
  if (const double t = tools::GetNumber(i, "createdMs"); t > 0) v.object.emplace_back("created", Str(tools::IsoTime(t)));
  if (const double t = tools::GetNumber(i, "trashedMs"); t > 0) v.object.emplace_back("trashed", Str(tools::IsoTime(t)));
  return v;
}

// |content|: keep note previews (the user lets Claude read Vault content, or approved this call; S6).
Value ItemView(const Value& i, bool content) {
  Value v = ItemView(i);
  if (!content) vault_content::StripItem(v);
  return v;
}

Value ItemsView(const Value& reply, const char* key, bool content) {
  Value out;
  out.type = Value::Type::kArray;
  if (const Value* list = tools::Get(reply, key); list && list->type == Value::Type::kArray) {
    for (const Value& i : list->array) out.array.push_back(ItemView(i, content));
  }
  return out;
}

Value StashView(const Value& i) {
  Value v = tools::Pick(i, {"id", "kind", "title", "text", "url", "name", "size", "state", "viewable"});
  if (const Value* d = tools::Get(i, "device"); d && d->is_object()) {
    v.object.emplace_back("from_device", Str(tools::GetString(*d, "name")));
  }
  if (const double t = tools::GetNumber(i, "createdMs"); t > 0) v.object.emplace_back("added", Str(tools::IsoTime(t)));
  if (const double t = tools::GetNumber(i, "expiresMs"); t > 0) v.object.emplace_back("expires", Str(tools::IsoTime(t)));
  return v;
}

Value StashView(const Value& i, bool content) {
  Value v = StashView(i);
  if (!content) vault_content::StripStashItem(v);
  return v;
}

// Does this call see Vault/Stash content? Only while the user allows it without asking, or when the call itself
// asked (reads_vault_content) and was allowed.
bool ContentAllowed(const std::shared_ptr<ToolCall>& call, bool approved = false) {
  if (approved) return true;
  ToolContext* ctx = call->ctx();
  return ctx && ctx->VaultContentAllowed();
}

constexpr char kContentHidden[] =
    "Note text and Stash text are left out: the user asked to approve each time you read Vault or Stash content. "
    "Use get_vault_item for a note, list_stash with include_text, or search_vault with search_note_text (each "
    "asks the user in Veyra first).";

Value Crumbs(const Value& reply) {
  Value out;
  out.type = Value::Type::kArray;
  if (const Value* p = tools::Get(reply, "path"); p && p->type == Value::Type::kArray) {
    for (const Value& c : p->array) out.array.push_back(tools::Pick(c, {"id", "name"}));
  }
  return out;
}

constexpr char kVaultId[] = R"({"type":"string","maxLength":22,"description":"A Vault id (22 characters); \"\" = the Vault's top level."})";
constexpr char kVaultIds[] =
    R"({"type":"array","items":{"type":"string","minLength":22,"maxLength":22},"minItems":1,"maxItems":1000})";

std::string IdsJson(const std::shared_ptr<ToolCall>& call, const char* key) {
  return tools::StringArrayJson(call->StringList(key));
}

void RegisterVaultTools(ToolRegistry& r) {
  r.Add({
      .name = "vault_status",
      .title = "Vault status",
      .description =
          "Whether Veyra Vault is usable: state (ready | syncing | offline | signed_out | unavailable | loading | "
          "error), message, connected, last sync, pending changes, storage use, trash and Stash counts. "
          "signed_out: the user must sign in to Sync in Veyra (Settings > Sync) first.",
      .input_schema = R"({"type":"object","properties":{}})",
      .risk = Risk::kRead,
      .group = "vault",
      .run =
          [](std::shared_ptr<ToolCall> call) {
            call->Bridge("vault.status", CefDictionaryValue::Create(), [call](BridgeResult res) {
              if (!res.ok) return FailWith(call, "Reading the Vault status", res);
              const Value v = tools::ValueOf(res);
              Value out = tools::Pick(v, {"state", "message", "serverHost:server", "connected", "pendingOps:pending_changes",
                                          "trashCount:trash_count", "stashCount:stash_count", "storageFull:storage_full"});
              if (const double t = tools::GetNumber(v, "lastSyncMs"); t > 0) out.object.emplace_back("last_sync", Str(tools::IsoTime(t)));
              if (const Value* u = tools::Get(v, "usage"); u && u->is_object()) {
                out.object.emplace_back("usage", tools::Pick(*u, {"usedBytes:used_bytes", "vaultBytes:vault_bytes",
                                                                  "trashBytes:trash_bytes", "availableBytes:available_bytes",
                                                                  "quotaBytes:quota_bytes"}));
              }
              call->Reply(tools::JsonResult(out));
            });
          },
      .idempotent = true,
  });

  r.Add({
      .name = "list_vault",
      .title = "List a Vault folder",
      .description =
          "The items of a Vault folder (folder_id \"\" = the top level), folders first: id, folder_id, kind (folder "
          "| file | note | link), name, category, size, child_count, tags, pinned, url (links), state, modified, "
          "and note_preview (the first 200 characters of a note) only if the user lets you read Vault content "
          "without asking. trash: true lists the Trash instead. Also total and path (breadcrumbs). Page with "
          "offset/limit.",
      .input_schema = std::string(R"({"type":"object","properties":{"folder_id":)") + kVaultId + R"(,
          "trash":{"type":"boolean"},
          "sort":{"type":"string","enum":["name","modified","added","size","kind"]},
          "desc":{"type":"boolean"},
          "offset":{"type":"integer","minimum":0},
          "limit":{"type":"integer","minimum":1,"maximum":1000,"description":"Default 200."}}})",
      .risk = Risk::kRead,
      .group = "vault",
      .run =
          [](std::shared_ptr<ToolCall> call) {
            CefRefPtr<CefDictionaryValue> a = CefDictionaryValue::Create();
            a->SetString("folderId", call->String("folder_id"));
            if (call->Bool("trash")) a->SetBool("trash", true);
            if (call->Has("sort")) a->SetString("sort", call->String("sort"));
            if (call->Has("desc")) a->SetBool("desc", call->Bool("desc"));
            a->SetInt("offset", call->Int("offset"));
            a->SetInt("limit", call->Int("limit", 200));
            call->Bridge("vault.list", a, [call](BridgeResult res) {
              if (!res.ok) return FailWith(call, "Listing the Vault", res);
              const Value v = tools::ValueOf(res);
              Value out;
              out.type = Value::Type::kObject;
              out.object.emplace_back("items", ItemsView(v, "items", ContentAllowed(call)));
              if (const Value* t = tools::Get(v, "total")) out.object.emplace_back("total", *t);
              out.object.emplace_back("path", Crumbs(v));
              call->Reply(tools::JsonResult(out));
            });
          },
      .idempotent = true,
  });

  r.Add({
      .name = "search_vault",
      .title = "Search the Vault",
      .description =
          "Finds Vault items: words match names, tags and link addresses; #tag, type:image|video|audio|"
          "document|archive|code|note|link|folder, ext:pdf and \"quoted phrases\" work too. Optional folder_id "
          "limits it to a folder; include_stash also searches the Stash. Note text (and Stash text) is searched "
          "only if the user lets you read Vault content without asking, or with search_note_text: true, which "
          "asks the user in Veyra first. Returns items (as list_vault), total and note_text_searched.",
      .input_schema = std::string(R"({"type":"object","properties":{
          "query":{"type":"string","maxLength":512},
          "folder_id":)") + kVaultId + R"(,
          "tags":{"type":"array","items":{"type":"string","maxLength":64},"maxItems":10},
          "include_trash":{"type":"boolean"},
          "include_stash":{"type":"boolean"},
          "search_note_text":{"type":"boolean","description":"Also match note text and Stash text (may ask the user first)."},
          "limit":{"type":"integer","minimum":1,"maximum":500}},"required":["query"]})",
      .risk = Risk::kRead,
      .group = "vault",
      .reads_vault_content = [](const ToolCall& c) { return c.Bool("search_note_text"); },
      .describe =
          [](const ToolCall& c) {
            return ApprovalAsk{"Search the text of your Vault notes",
                               "Claude wants to search the text of your Vault notes" +
                                   std::string(c.Bool("include_stash") ? " and Stash" : "") + " for " +
                                   tools::CardName(c.String("query")) + " and see what matches."};
          },
      .run =
          [](std::shared_ptr<ToolCall> call) {
            std::string a = "{\"query\":" + json::Quote(call->String("query")) +
                            ",\"limit\":" + std::to_string(call->Int("limit", 100));
            if (call->Has("folder_id")) a += ",\"folderId\":" + json::Quote(call->String("folder_id"));
            if (call->Has("tags")) a += ",\"tags\":" + IdsJson(call, "tags");
            if (call->Bool("include_trash")) a += ",\"includeTrash\":true";
            if (call->Bool("include_stash")) a += ",\"includeStash\":true";
            call->Bridge("vault.search", tools::ArgsFromJson(a + "}"), [call](BridgeResult res) {
              if (!res.ok) return FailWith(call, "Searching the Vault", res);
              const Value v = tools::ValueOf(res);
              // Without content access the hits are cut to what names, tags and addresses match: a search over
              // note text would tell Claude what a note says, a word prefix at a time (S6).
              const bool content = ContentAllowed(call, call->Bool("search_note_text"));
              const std::vector<std::string> words = vault_content::TextWords(call->String("query"));
              Value items;
              items.type = Value::Type::kArray;
              if (const Value* list = tools::Get(v, "items"); list && list->type == Value::Type::kArray) {
                for (const Value& i : list->array) {
                  Value item = ItemView(i, content);
                  if (content || vault_content::ItemMatchesWithoutNoteText(item, words)) {
                    items.array.push_back(std::move(item));
                  }
                }
              }
              Value out;
              out.type = Value::Type::kObject;
              const size_t shown = items.array.size();
              out.object.emplace_back("items", std::move(items));
              if (const Value* t = tools::Get(v, "total"); t && content) {
                out.object.emplace_back("total", *t);
              } else {
                Value n;
                n.type = Value::Type::kNumber;
                n.number = static_cast<double>(shown);
                n.integer = static_cast<int64_t>(shown);
                out.object.emplace_back("total", std::move(n));
              }
              Value searched;
              searched.type = Value::Type::kBool;
              searched.boolean = content;
              out.object.emplace_back("note_text_searched", std::move(searched));
              Value stash;
              stash.type = Value::Type::kArray;
              if (const Value* s = tools::Get(v, "stash"); s && s->type == Value::Type::kArray) {
                for (const Value& i : s->array) {
                  Value item = StashView(i, content);
                  if (content || vault_content::StashMatchesWithoutText(StashView(i), words)) {
                    stash.array.push_back(std::move(item));
                  }
                }
              }
              if (!stash.array.empty()) out.object.emplace_back("stash", std::move(stash));
              if (!content) out.object.emplace_back("note", Str(kContentHidden));
              call->Reply(tools::JsonResult(out));
            });
          },
      .idempotent = true,
  });

  r.Add({
      .name = "list_vault_folders",
      .title = "Vault folders",
      .description = "The folders inside a Vault folder (parent_id \"\" = the top level): id, name, child_count. Use "
                     "it to find a folder_id for saving or moving.",
      .input_schema = std::string(R"({"type":"object","properties":{"parent_id":)") + kVaultId + "}}",
      .risk = Risk::kRead,
      .group = "vault",
      .run =
          [](std::shared_ptr<ToolCall> call) {
            CefRefPtr<CefDictionaryValue> a = CefDictionaryValue::Create();
            a->SetString("parentId", call->String("parent_id"));
            call->Bridge("vault.folders", a, [call](BridgeResult res) {
              if (!res.ok) return FailWith(call, "Listing Vault folders", res);
              Value out;
              out.type = Value::Type::kObject;
              out.object.emplace_back("folders", ItemsView(tools::ValueOf(res), "folders", false));
              call->Reply(tools::JsonResult(out));
            });
          },
      .idempotent = true,
  });

  r.Add({
      .name = "get_vault_item",
      .title = "Vault item details",
      .description = "One Vault item with its location (path); for a note also its full text (when cached or "
                     "online). Reading an item may need the user's approval in Veyra first (their setting "
                     "\"Reading Vault and Stash content\"): for names and other details only, use list_vault or "
                     "search_vault instead.",
      .input_schema = R"({"type":"object","properties":{"item_id":{"type":"string","minLength":22,"maxLength":22}},"required":["item_id"]})",
      .risk = Risk::kRead,
      .group = "vault",
      .reads_vault_content = [](const ToolCall&) { return true; },
      .describe =
          [](const ToolCall& c) {
            return ApprovalAsk{"Read a Vault note",
                               "Claude wants to read the Vault item " + c.String("item_id") +
                                   " (for a note: its text)."};
          },
      .prepare =
          [](std::shared_ptr<ToolCall> call, std::function<void(ApprovalAsk)> ready) {
            const std::string id = call->String("item_id");
            tools::BridgeAll(call, {{"vault.get", "{\"id\":" + json::Quote(id) + "}"}},
                             [ready](std::vector<BridgeResult> r) {
                               const Value v = tools::ValueOf(r.front());
                               const Value* item = r.front().ok ? tools::Get(v, "item") : nullptr;
                               if (!item || !item->is_object()) return ready(ApprovalAsk{});
                               const std::string name = tools::CardName(tools::GetString(*item, "name"));
                               if (tools::GetString(*item, "kind") == "note") {
                                 return ready(ApprovalAsk{"Read a Vault note",
                                                          "Claude wants to read the Vault note " + name + "."});
                               }
                               ready(ApprovalAsk{"Read a Vault item",
                                                 "Claude wants to see the details of the Vault " +
                                                     tools::GetString(*item, "kind") + " " + name + "."});
                             });
          },
      .run =
          [](std::shared_ptr<ToolCall> call) {
            CefRefPtr<CefDictionaryValue> a = CefDictionaryValue::Create();
            const std::string id = call->String("item_id");
            a->SetString("id", id);
            call->Bridge("vault.get", a, [call, id](BridgeResult res) {
              if (!res.ok) return FailWith(call, "Reading the Vault item", res);
              const Value v = tools::ValueOf(res);
              Value out;
              out.type = Value::Type::kObject;
              const Value* item = tools::Get(v, "item");
              out.object.emplace_back("item", item ? ItemView(*item) : Value());
              out.object.emplace_back("path", Crumbs(v));
              if (!item || tools::GetString(*item, "kind") != "note") return call->Reply(tools::JsonResult(out));
              CefRefPtr<CefDictionaryValue> n = CefDictionaryValue::Create();
              n->SetString("id", id);
              call->Bridge("vault.note", n, [call, out](BridgeResult nr) mutable {
                if (nr.ok) {
                  const Value note = tools::ValueOf(nr);
                  out.object.emplace_back("note_title", Str(tools::GetString(note, "title")));
                  out.object.emplace_back("note_text", Str(tools::GetString(note, "text")));
                } else {
                  out.object.emplace_back("note_text_unavailable", Str(nr.error));
                }
                call->Reply(tools::JsonResult(out));
              });
            });
          },
      .idempotent = true,
  });

  r.Add({
      .name = "save_to_vault",
      .title = "Save to the Vault",
      .description =
          "Saves into the user's Vault (end-to-end encrypted, on every device): kind \"page\" = a link to an open "
          "page (tab_id; default your working tab), \"link\" = url (+ title), \"note\" = a note with title and text "
          "(e.g. text you read from a page or the user dictated), or selection: true = a note of the text the user "
          "selected in a page (tab_id; default your working tab; the note ends with the page's address). folder_id: "
          "where (default the top level; list_vault_folders). Works offline (queued). Returns the new item.",
      .input_schema = std::string(R"({"type":"object","properties":{
          "kind":{"type":"string","enum":["page","link","note"]},
          "folder_id":)") + kVaultId + R"(,
          "tab_id":{"type":"integer","minimum":1},
          "url":{"type":"string","minLength":1,"maxLength":8192},
          "title":{"type":"string","maxLength":1024},
          "text":{"type":"string","maxLength":4000000},
          "selection":{"type":"boolean","description":"kind note: use the user's selected text instead of text."}},
          "required":["kind"]})",
      .risk = Risk::kAct,
      .group = "vault",
      .run =
          [](std::shared_ptr<ToolCall> call) {
            const std::string kind = call->String("kind");
            CefRefPtr<CefDictionaryValue> a = CefDictionaryValue::Create();
            a->SetString("parentId", call->String("folder_id"));
            // Creates the item; |untrusted|: the page the content came from (selection mode).
            auto create = [call](const std::string& cmd, CefRefPtr<CefDictionaryValue> args, std::string untrusted) {
              call->Bridge(cmd, args, [call, untrusted](BridgeResult res) {
                if (!res.ok) return FailWith(call, "Saving to the Vault", res);
                const Value v = tools::ValueOf(res);
                const Value* item = tools::Get(v, "item");
                ToolResult out = tools::JsonResult(item ? ItemView(*item) : v);
                if (!untrusted.empty()) out.MarkUntrusted(untrusted);
                call->Reply(std::move(out));
              });
            };
            if (kind == "note" && call->Bool("selection")) {
              TabInfo tab;
              if (!tools::TabFor(call, &tab)) return;
              call->ctx()->GetSelection(tab.tab_id, [call, a, tab, create](std::string text, std::string error) {
                if (!call->alive()) return;
                if (!error.empty()) return call->Fail("Could not read the selection: " + error);
                if (text.empty()) return call->Fail("Nothing is selected in that tab: ask the user to select text first.");
                a->SetString("title", call->Has("title") ? call->String("title") : "From " + tab.title);
                a->SetString("text", text + "\n\n" + tab.url);
                create("vault.createNote", a, tab.url);
              });
              return;
            }
            std::string cmd = "vault.createLink";
            if (kind == "note") {
              if (!call->Has("text")) return call->Fail("A note needs text (or selection: true).");
              cmd = "vault.createNote";
              a->SetString("title", call->String("title"));
              a->SetString("text", call->String("text"));
            } else if (kind == "link") {
              if (!call->Has("url")) return call->Fail("A link needs url.");
              a->SetString("url", call->String("url"));
              if (call->Has("title")) a->SetString("title", call->String("title"));
            } else {
              TabInfo tab;
              if (!tools::TabFor(call, &tab)) return;
              if (tab.url.rfind("http://", 0) != 0 && tab.url.rfind("https://", 0) != 0) {
                return call->Fail("Only web pages (http/https) can be saved as Vault links; this tab shows " + tab.url +
                                  ".");
              }
              a->SetString("url", tab.url);
              a->SetString("title", call->Has("title") ? call->String("title") : tab.title);
            }
            create(cmd, a, {});
          },
  });

  r.Add({
      .name = "create_vault_folder",
      .title = "Create a Vault folder",
      .description = "Creates a folder in the Vault (parent_id \"\" = the top level). Fails if the name is taken.",
      .input_schema = std::string(R"({"type":"object","properties":{"parent_id":)") + kVaultId +
                      R"(,"name":{"type":"string","minLength":1,"maxLength":255}},"required":["name"]})",
      .risk = Risk::kAct,
      .group = "vault",
      .run =
          [](std::shared_ptr<ToolCall> call) {
            CefRefPtr<CefDictionaryValue> a = CefDictionaryValue::Create();
            a->SetString("parentId", call->String("parent_id"));
            a->SetString("name", call->String("name"));
            call->Bridge("vault.createFolder", a, [call](BridgeResult res) {
              if (!res.ok) return FailWith(call, "Creating the folder", res);
              const Value v = tools::ValueOf(res);
              const Value* item = tools::Get(v, "item");
              call->Reply(tools::JsonResult(item ? ItemView(*item) : v));
            });
          },
  });

  r.Add({
      .name = "rename_vault_item",
      .title = "Rename a Vault item",
      .description = "Renames a Vault file, note, link or folder.",
      .input_schema = R"({"type":"object","properties":{"item_id":{"type":"string","minLength":22,"maxLength":22},
          "name":{"type":"string","minLength":1,"maxLength":255}},"required":["item_id","name"]})",
      .risk = Risk::kAct,
      .group = "vault",
      .run =
          [](std::shared_ptr<ToolCall> call) {
            CefRefPtr<CefDictionaryValue> a = CefDictionaryValue::Create();
            a->SetString("id", call->String("item_id"));
            a->SetString("name", call->String("name"));
            call->Bridge("vault.rename", a, [call](BridgeResult res) {
              if (!res.ok) return FailWith(call, "Renaming", res);
              call->Reply(ToolResult::Text("Renamed."));
            });
          },
      .idempotent = true,
  });

  r.Add({
      .name = "move_vault_items",
      .title = "Move Vault items",
      .description = "Moves Vault items into folder_id (\"\" = the top level). Name clashes keep both (renamed); a "
                     "folder cannot go into itself. Returns done, renamed, failed.",
      .input_schema = std::string(R"({"type":"object","properties":{"item_ids":)") + kVaultIds +
                      R"(,"folder_id":)" + kVaultId + R"(},"required":["item_ids","folder_id"]})",
      .risk = Risk::kAct,
      .group = "vault",
      .run =
          [](std::shared_ptr<ToolCall> call) {
            const std::string a = "{\"ids\":" + IdsJson(call, "item_ids") +
                                  ",\"folderId\":" + json::Quote(call->String("folder_id")) + "}";
            call->Bridge("vault.move", tools::ArgsFromJson(a), [call](BridgeResult res) {
              if (!res.ok) return FailWith(call, "Moving", res);
              call->Reply(ToolResult::JsonText(res.json));
            });
          },
  });

  r.Add({
      .name = "tag_vault_items",
      .title = "Tag Vault items",
      .description = "Adds and/or removes tags on Vault items (tags are searchable with #tag).",
      .input_schema = std::string(R"({"type":"object","properties":{"item_ids":)") + kVaultIds + R"(,
          "add":{"type":"array","items":{"type":"string","minLength":1,"maxLength":64},"maxItems":32},
          "remove":{"type":"array","items":{"type":"string","minLength":1,"maxLength":64},"maxItems":32}},
          "required":["item_ids"]})",
      .risk = Risk::kAct,
      .group = "vault",
      .run =
          [](std::shared_ptr<ToolCall> call) {
            if (call->StringList("add").empty() && call->StringList("remove").empty()) {
              return call->Fail("Pass add and/or remove.");
            }
            const std::string a = "{\"ids\":" + IdsJson(call, "item_ids") + ",\"add\":" + IdsJson(call, "add") +
                                  ",\"remove\":" + IdsJson(call, "remove") + "}";
            call->Bridge("vault.setTags", tools::ArgsFromJson(a), [call](BridgeResult res) {
              if (!res.ok) return FailWith(call, "Tagging", res);
              call->Reply(ToolResult::JsonText(res.json));
            });
          },
  });

  r.Add({
      .name = "delete_vault_items",
      .title = "Delete Vault items",
      .description = "Moves Vault items to the Vault's Trash on every device (restorable for 30 days with "
                     "restore_vault_items). The user approves first.",
      .input_schema = std::string(R"({"type":"object","properties":{"item_ids":)") + kVaultIds +
                      R"(},"required":["item_ids"]})",
      .risk = Risk::kSensitive,
      .group = "vault",
      .describe =
          [](const ToolCall& c) {
            const size_t n = c.StringList("item_ids").size();
            return ApprovalAsk{n == 1 ? "Delete a Vault item" : "Delete " + std::to_string(n) + " Vault items",
                               "Moves " + std::to_string(n) +
                                   " Vault item(s) to the Trash on every device (restorable for 30 days)."};
          },
      .prepare =
          [](std::shared_ptr<ToolCall> call, std::function<void(ApprovalAsk)> ready) {
            const std::vector<std::string> ids = call->StringList("item_ids");
            std::vector<std::pair<std::string, std::string>> asks;
            for (size_t i = 0; i < ids.size() && i < 10; ++i) {
              asks.emplace_back("vault.get", "{\"id\":" + json::Quote(ids[i]) + "}");
            }
            tools::BridgeAll(call, std::move(asks), [ids, ready](std::vector<BridgeResult> results) {
              std::vector<std::string> names;
              for (size_t i = 0; i < ids.size(); ++i) {
                std::string name = ids[i];
                if (i < results.size() && results[i].ok) {
                  const Value v = tools::ValueOf(results[i]);
                  if (const Value* item = tools::Get(v, "item"); item && item->is_object()) {
                    name = tools::CardName(tools::GetString(*item, "name"));
                    if (tools::GetString(*item, "kind") == "folder") name = "folder " + name + " (and everything in it)";
                  }
                }
                names.push_back(name);
              }
              ready(ApprovalAsk{ids.size() == 1 ? "Delete a Vault item"
                                                : "Delete " + std::to_string(ids.size()) + " Vault items",
                                "Moves " + tools::ListText(names, 10) +
                                    " to the Vault's Trash on every device (restorable for 30 days)."});
            });
          },
      .run =
          [](std::shared_ptr<ToolCall> call) {
            call->Bridge("vault.trash", tools::ArgsFromJson("{\"ids\":" + IdsJson(call, "item_ids") + "}"),
                         [call](BridgeResult res) {
                           if (!res.ok) return FailWith(call, "Deleting", res);
                           call->Reply(ToolResult::JsonText(res.json));
                         });
          },
  });

  r.Add({
      .name = "restore_vault_items",
      .title = "Restore from the Vault Trash",
      .description = "Puts items from the Vault's Trash back (ids from list_vault with trash: true).",
      .input_schema = std::string(R"({"type":"object","properties":{"item_ids":)") + kVaultIds +
                      R"(},"required":["item_ids"]})",
      .risk = Risk::kAct,
      .group = "vault",
      .run =
          [](std::shared_ptr<ToolCall> call) {
            call->Bridge("vault.restore", tools::ArgsFromJson("{\"ids\":" + IdsJson(call, "item_ids") + "}"),
                         [call](BridgeResult res) {
                           if (!res.ok) return FailWith(call, "Restoring", res);
                           call->Reply(ToolResult::JsonText(res.json));
                         });
          },
  });

  r.Add({
      .name = "open_vault_item",
      .title = "Open a Vault item",
      .description = "Opens a Vault item for the user in a new tab: a link opens its address, a viewable file "
                     "(picture, PDF, video, text, ...) opens in Veyra's viewer. background (default true).",
      .input_schema = R"({"type":"object","properties":{"item_id":{"type":"string","minLength":22,"maxLength":22},
          "background":{"type":"boolean"}},"required":["item_id"]})",
      .risk = Risk::kAct,
      .group = "vault",
      .run =
          [](std::shared_ptr<ToolCall> call) {
            CefRefPtr<CefDictionaryValue> a = CefDictionaryValue::Create();
            a->SetString("id", call->String("item_id"));
            a->SetBool("background", call->Bool("background", true));
            call->Bridge("vault.open", a, [call](BridgeResult res) {
              if (!res.ok) return FailWith(call, "Opening", res);
              call->Reply(ToolResult::Text("Opened. Call list_tabs for its tab."));
            });
          },
  });
}

void RegisterStashTools(ToolRegistry& r) {
  r.Add({
      .name = "list_stash",
      .title = "List the Stash",
      .description =
          "The Stash: a short-lived inbox shared by the user's devices (items expire, default after 24 h). Items "
          "newest first: id, kind (text | link | image | file), title, url, name, size, from_device, added, "
          "expires. The text of text items (and their title, its first line) is included only if the user lets "
          "you read Stash content without asking, or with include_text: true, which may ask the user in Veyra "
          "first. Needs the user's Sync account.",
      .input_schema = R"({"type":"object","properties":{"include_text":{"type":"boolean","description":"Include the text of text items (may ask the user first)."}}})",
      .risk = Risk::kRead,
      .group = "stash",
      .reads_vault_content = [](const ToolCall& c) { return c.Bool("include_text"); },
      .describe =
          [](const ToolCall&) {
            return ApprovalAsk{"Read your Stash text", "Claude wants to read the text items in your Stash."};
          },
      .run =
          [](std::shared_ptr<ToolCall> call) {
            call->Bridge("stash.list", CefDictionaryValue::Create(), [call](BridgeResult res) {
              if (!res.ok) return FailWith(call, "Listing the Stash", res);
              const Value v = tools::ValueOf(res);
              const bool content = ContentAllowed(call, call->Bool("include_text"));
              Value items;
              items.type = Value::Type::kArray;
              if (const Value* list = tools::Get(v, "items"); list && list->type == Value::Type::kArray) {
                for (const Value& i : list->array) items.array.push_back(StashView(i, content));
              }
              Value out;
              out.type = Value::Type::kObject;
              out.object.emplace_back("items", std::move(items));
              if (const Value* t = tools::Get(v, "ttlSeconds")) out.object.emplace_back("lifetime_seconds", *t);
              if (!content) out.object.emplace_back("note", Str(kContentHidden));
              call->Reply(tools::JsonResult(out));
            });
          },
      .idempotent = true,
  });

  r.Add({
      .name = "add_to_stash",
      .title = "Add to the Stash",
      .description = "Puts something in the Stash so the user has it on their other devices: kind \"page\" = an open "
                     "page's address (tab_id; default your working tab), \"link\" = url, \"text\" = text, or with "
                     "selection: true the text the user selected in a page (tab_id; default your working tab). "
                     "Returns the item.",
      .input_schema = R"({"type":"object","properties":{
          "kind":{"type":"string","enum":["page","link","text"]},
          "tab_id":{"type":"integer","minimum":1},
          "url":{"type":"string","minLength":1,"maxLength":8192},
          "text":{"type":"string","minLength":1,"maxLength":4000000},
          "selection":{"type":"boolean","description":"kind text: use the user's selected text instead of text."}},
          "required":["kind"]})",
      .risk = Risk::kAct,
      .group = "stash",
      .run =
          [](std::shared_ptr<ToolCall> call) {
            const std::string kind = call->String("kind");
            auto add = [call](const std::string& text, const std::string& untrusted) {
              CefRefPtr<CefDictionaryValue> a = CefDictionaryValue::Create();
              a->SetString("text", text);
              call->Bridge("stash.addText", a, [call, untrusted](BridgeResult res) {
                if (!res.ok) return FailWith(call, "Adding to the Stash", res);
                const Value v = tools::ValueOf(res);
                const Value* item = tools::Get(v, "item");
                ToolResult out = tools::JsonResult(item ? StashView(*item) : v);
                if (!untrusted.empty()) out.MarkUntrusted(untrusted);
                call->Reply(std::move(out));
              });
            };
            if (kind == "text" && call->Bool("selection")) {
              TabInfo tab;
              if (!tools::TabFor(call, &tab)) return;
              call->ctx()->GetSelection(tab.tab_id, [call, tab, add](std::string text, std::string error) {
                if (!call->alive()) return;
                if (!error.empty()) return call->Fail("Could not read the selection: " + error);
                if (text.empty()) return call->Fail("Nothing is selected in that tab: ask the user to select text first.");
                add(text, tab.url);
              });
              return;
            }
            std::string text;
            if (kind == "text") {
              text = call->String("text");
              if (text.empty()) return call->Fail("kind \"text\" needs text (or selection: true).");
            } else if (kind == "link") {
              text = call->String("url");
              if (text.rfind("http://", 0) != 0 && text.rfind("https://", 0) != 0) {
                return call->Fail("kind \"link\" needs an http(s) url.");
              }
            } else {
              TabInfo tab;
              if (!tools::TabFor(call, &tab)) return;
              if (tab.url.rfind("http://", 0) != 0 && tab.url.rfind("https://", 0) != 0) {
                return call->Fail("Only web pages (http/https) can go to the Stash as links; this tab shows " + tab.url +
                                  ".");
              }
              text = tab.url;
            }
            add(text, {});
          },
  });

  r.Add({
      .name = "open_stash_item",
      .title = "Open a Stash item",
      .description = "Opens a Stash link or viewable file in a new tab (background by default).",
      .input_schema = R"({"type":"object","properties":{"item_id":{"type":"string","minLength":1,"maxLength":64},
          "background":{"type":"boolean"}},"required":["item_id"]})",
      .risk = Risk::kAct,
      .group = "stash",
      .run =
          [](std::shared_ptr<ToolCall> call) {
            CefRefPtr<CefDictionaryValue> a = CefDictionaryValue::Create();
            a->SetString("id", call->String("item_id"));
            a->SetBool("background", call->Bool("background", true));
            call->Bridge("stash.open", a, [call](BridgeResult res) {
              if (!res.ok) return FailWith(call, "Opening", res);
              call->Reply(ToolResult::Text("Opened. Call list_tabs for its tab."));
            });
          },
  });

  r.Add({
      .name = "move_stash_item_to_vault",
      .title = "Keep a Stash item in the Vault",
      .description = "Moves a Stash item into the Vault for good (folder_id; default the folder used last). It "
                     "leaves the Stash on every device. An item still on its way (state pending or uploading) cannot move yet: wait until list_stash shows it ready.",
      .input_schema = std::string(R"({"type":"object","properties":{"item_id":{"type":"string","minLength":1,"maxLength":64},
          "folder_id":)") + kVaultId + R"(},"required":["item_id"]})",
      .risk = Risk::kAct,
      .group = "stash",
      .run =
          [](std::shared_ptr<ToolCall> call) {
            CefRefPtr<CefDictionaryValue> a = CefDictionaryValue::Create();
            a->SetString("id", call->String("item_id"));
            if (call->Has("folder_id")) a->SetString("folderId", call->String("folder_id"));
            call->Bridge("stash.toVault", a, [call](BridgeResult res) {
              if (!res.ok) return FailWith(call, "Moving to the Vault", res);
              const Value v = tools::ValueOf(res);
              const Value* item = tools::Get(v, "item");
              // A Stash text becomes a note: its preview is Stash content.
              if (!item) return call->Reply(ToolResult::Text("Moved to the Vault."));
              call->Reply(tools::JsonResult(ItemView(*item, ContentAllowed(call))));
            });
          },
  });

  r.Add({
      .name = "remove_stash_item",
      .title = "Remove a Stash item",
      .description = "Deletes a Stash item on every device. The user approves first.",
      .input_schema = R"({"type":"object","properties":{"item_id":{"type":"string","minLength":1,"maxLength":64}},"required":["item_id"]})",
      .risk = Risk::kSensitive,
      .group = "stash",
      .describe =
          [](const ToolCall& c) {
            return ApprovalAsk{"Remove a Stash item",
                               "Deletes Stash item " + c.String("item_id") + " on every device."};
          },
      .prepare =
          [](std::shared_ptr<ToolCall> call, std::function<void(ApprovalAsk)> ready) {
            const std::string id = call->String("item_id");
            tools::BridgeAll(call, {{"stash.list", "{}"}}, [id, ready](std::vector<BridgeResult> r) {
              const Value v = tools::ValueOf(r.front());
              if (const Value* list = tools::Get(v, "items"); list && list->type == Value::Type::kArray) {
                for (const Value& i : list->array) {
                  if (tools::GetString(i, "id") != id) continue;
                  std::string what = tools::GetString(i, "title");
                  if (what.empty()) what = tools::GetString(i, "name");
                  if (what.empty()) what = tools::GetString(i, "url");
                  if (what.empty()) what = tools::GetString(i, "text");
                  return ready(ApprovalAsk{"Remove a Stash item",
                                           "Deletes the Stash " + tools::GetString(i, "kind") + " " +
                                               tools::CardName(what) + " on every device."});
                }
              }
              ready(ApprovalAsk{});
            });
          },
      .run =
          [](std::shared_ptr<ToolCall> call) {
            CefRefPtr<CefDictionaryValue> a = CefDictionaryValue::Create();
            a->SetString("id", call->String("item_id"));
            call->Bridge("stash.delete", a, [call](BridgeResult res) {
              if (!res.ok) return FailWith(call, "Removing", res);
              call->Reply(ToolResult::Text("Removed."));
            });
          },
  });
}

VEYRA_AGENT_TOOLS(150, RegisterVaultTools);
VEYRA_AGENT_TOOLS(160, RegisterStashTools);

}  // namespace
}  // namespace veyra::agent
