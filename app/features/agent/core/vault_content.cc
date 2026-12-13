#include "app/features/agent/core/vault_content.h"

#include <algorithm>
#include <cctype>

namespace veyra::agent::vault_content {
namespace {

std::string Lower(std::string_view s) {
  std::string out(s);
  for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return out;
}

void Erase(json::Value& v, std::string_view key) {
  if (!v.is_object()) return;
  std::erase_if(v.object, [key](const auto& member) { return member.first == key; });
}

std::string StringOf(const json::Value& v, std::string_view key) {
  const json::Value* m = v.is_object() ? v.Find(key) : nullptr;
  return m && m->is_string() ? m->string : std::string();
}

// Does |word| (lowercase) start a word of |hay| (lowercase)? The Vault's own rule (vault_store.cc MatchesQuery).
bool StartsAWord(const std::string& hay, const std::string& word) {
  for (size_t p = hay.find(word); p != std::string::npos; p = hay.find(word, p + 1)) {
    if (p == 0 || !std::isalnum(static_cast<unsigned char>(hay[p - 1]))) return true;
  }
  return false;
}

}  // namespace

void StripItem(json::Value& item) { Erase(item, "note_preview"); }

void StripStashItem(json::Value& item) {
  if (StringOf(item, "kind") == "text") Erase(item, "title");
  Erase(item, "text");
}

std::vector<std::string> TextWords(std::string_view query) {
  std::vector<std::string> words;
  size_t i = 0;
  while (i < query.size()) {
    while (i < query.size() && (query[i] == ' ' || query[i] == '\t' || query[i] == '"')) ++i;
    size_t end = i;
    while (end < query.size() && query[end] != ' ' && query[end] != '\t' && query[end] != '"') ++end;
    if (end > i) {
      const std::string word = Lower(query.substr(i, end - i));
      // #tag, type:x and ext:x filter on metadata (the bridge applies them); unknown "x:y" stays a word.
      static constexpr std::string_view kTypes[] = {"folder", "image", "video", "audio", "document",
                                                    "archive", "code", "note", "link", "other"};
      const bool tag = word.size() > 1 && word[0] == '#';
      const bool type = word.rfind("type:", 0) == 0 &&
                        std::find(std::begin(kTypes), std::end(kTypes), std::string_view(word).substr(5)) !=
                            std::end(kTypes);
      const bool ext = word.rfind("ext:", 0) == 0 && word.size() > 4 && !(word.size() == 5 && word[4] == '.');
      if (!tag && !type && !ext) words.push_back(word);
    }
    i = end;
  }
  return words;
}

bool ItemMatchesWithoutNoteText(const json::Value& item, const std::vector<std::string>& words) {
  if (StringOf(item, "kind") != "note") return true;
  std::string hay = StringOf(item, "name");
  if (const json::Value* tags = item.is_object() ? item.Find("tags") : nullptr;
      tags && tags->type == json::Value::Type::kArray) {
    for (const json::Value& t : tags->array) {
      if (t.is_string()) hay += " " + t.string;
    }
  }
  hay = Lower(hay);
  return std::all_of(words.begin(), words.end(), [&](const std::string& w) { return StartsAWord(hay, w); });
}

bool StashMatchesWithoutText(const json::Value& item, const std::vector<std::string>& words) {
  if (StringOf(item, "kind") == "text") return false;
  const std::string hay = Lower(StringOf(item, "title") + " " + StringOf(item, "url") + " " + StringOf(item, "name"));
  return std::all_of(words.begin(), words.end(), [&](const std::string& w) { return hay.find(w) != std::string::npos; });
}

}  // namespace veyra::agent::vault_content
