// Agent Connector: keeping Vault and Stash *content* out of plain reads (security audit S6, setting
// "Reading Vault and Stash content", Policy::vault_content). While that setting asks, list and search results
// carry names and metadata only: no note previews, no Stash text (a Stash text item's title is its first line,
// so that goes too), and a Vault search does not match on note text (a word-prefix search over note text is an
// oracle: "sk-a", "sk-b", ... reads a secret one character at a time). The tools that do return content
// (get_vault_item, list_stash include_text, search_vault search_note_text) ask first instead.
//
// Works on the tools' own output shape (tools_vault.cc ItemView / StashView). CEF-free; unit tested in
// tests/unit/agent_tools_test.cc.

#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "app/features/agent/core/json_write.h"

namespace veyra::agent::vault_content {

// Removes note_preview from a Vault item (as tools_vault.cc shows it).
void StripItem(json::Value& item);
// Removes text from a Stash item, and title too for a text item (its title is the text's first line).
void StripStashItem(json::Value& item);

// The words of a Vault search query that are matched against text (vault_store.cc MatchesQuery): split at
// spaces and quotes, without #tags and type:/ext: filters (the bridge applies those to metadata). Lowercased.
std::vector<std::string> TextWords(std::string_view query);

// Would a Vault item still be a hit if note text were not searched? Every word must start a word of the item's
// name, tags or link address (ASCII case-insensitive, as the Vault matches). Items that are not notes always
// stay (their searchable text is their name, tags and link: metadata).
bool ItemMatchesWithoutNoteText(const json::Value& item, const std::vector<std::string>& words);
// The same for a Stash hit: text items never stay (their title is their text); links and files stay when every
// word occurs in their title, url or name.
bool StashMatchesWithoutText(const json::Value& item, const std::vector<std::string>& words);

}  // namespace veyra::agent::vault_content
