#include "app/features/translate/core/languages.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace veyra::translate {
namespace {

// Sorted by English name.
const std::vector<Language>& Table() {
  static const std::vector<Language> kTable = {
      {"ar", "Arabic", "\xD8\xA7\xD9\x84\xD8\xB9\xD8\xB1\xD8\xA8\xD9\x8A\xD8\xA9", true},
      {"zh", "Chinese", "\xE4\xB8\xAD\xE6\x96\x87", false},
      {"nl", "Dutch", "Nederlands", false},
      {"en", "English", "English", false},
      {"fr", "French", "Fran\xC3\xA7" "ais", false},
      {"de", "German", "Deutsch", false},
      {"el", "Greek", "\xCE\x95\xCE\xBB\xCE\xBB\xCE\xB7\xCE\xBD\xCE\xB9\xCE\xBA\xCE\xAC", false},
      {"he", "Hebrew", "\xD7\xA2\xD7\x91\xD7\xA8\xD7\x99\xD7\xAA", true},
      {"hi", "Hindi", "\xE0\xA4\xB9\xE0\xA4\xBF\xE0\xA4\xA8\xE0\xA5\x8D\xE0\xA4\xA6\xE0\xA5\x80", false},
      {"id", "Indonesian", "Bahasa Indonesia", false},
      {"it", "Italian", "Italiano", false},
      {"ja", "Japanese", "\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E", false},
      {"ko", "Korean", "\xED\x95\x9C\xEA\xB5\xAD\xEC\x96\xB4", false},
      {"fa", "Persian", "\xD9\x81\xD8\xA7\xD8\xB1\xD8\xB3\xDB\x8C", true},
      {"pl", "Polish", "Polski", false},
      {"pt", "Portuguese", "Portugu\xC3\xAAs", false},
      {"ru", "Russian", "\xD0\xA0\xD1\x83\xD1\x81\xD1\x81\xD0\xBA\xD0\xB8\xD0\xB9", false},
      {"es", "Spanish", "Espa\xC3\xB1ol", false},
      {"sv", "Swedish", "Svenska", false},
      {"th", "Thai", "\xE0\xB9\x84\xE0\xB8\x97\xE0\xB8\xA2", false},
      {"tr", "Turkish", "T\xC3\xBCrk\xC3\xA7" "e", false},
      {"uk", "Ukrainian", "\xD0\xA3\xD0\xBA\xD1\x80\xD0\xB0\xD1\x97\xD0\xBD\xD1\x81\xD1\x8C\xD0\xBA\xD0\xB0", false},
      {"ur", "Urdu", "\xD8\xA7\xD8\xB1\xD8\xAF\xD9\x88", true},
  };
  return kTable;
}

// Decodes one UTF-8 code point at |i| (advanced); U+FFFD for malformed input.
char32_t Next(std::string_view s, size_t& i) {
  const auto b = static_cast<unsigned char>(s[i]);
  auto cont = [&](size_t k) -> int {
    if (i + k >= s.size()) return -1;
    const auto c = static_cast<unsigned char>(s[i + k]);
    return (c & 0xC0) == 0x80 ? (c & 0x3F) : -1;
  };
  if (b < 0x80) {
    ++i;
    return b;
  }
  if ((b & 0xE0) == 0xC0) {
    const int c1 = cont(1);
    if (c1 < 0) return ++i, 0xFFFD;
    i += 2;
    return static_cast<char32_t>(((b & 0x1F) << 6) | c1);
  }
  if ((b & 0xF0) == 0xE0) {
    const int c1 = cont(1), c2 = cont(2);
    if (c1 < 0 || c2 < 0) return ++i, 0xFFFD;
    i += 3;
    return static_cast<char32_t>(((b & 0x0F) << 12) | (c1 << 6) | c2);
  }
  if ((b & 0xF8) == 0xF0) {
    const int c1 = cont(1), c2 = cont(2), c3 = cont(3);
    if (c1 < 0 || c2 < 0 || c3 < 0) return ++i, 0xFFFD;
    i += 4;
    return static_cast<char32_t>(((b & 0x07) << 18) | (c1 << 12) | (c2 << 6) | c3);
  }
  ++i;
  return 0xFFFD;
}

enum Script { kNone, kLatin, kArabic, kHebrew, kCyrillic, kGreek, kHan, kKana, kHangul, kDevanagari, kThai, kScripts };

Script ScriptOf(char32_t c) {
  if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= 0xC0 && c <= 0x24F && c != 0xD7 && c != 0xF7) ||
      (c >= 0x1E00 && c <= 0x1EFF)) {
    return kLatin;
  }
  if ((c >= 0x0620 && c <= 0x064A) || (c >= 0x066E && c <= 0x06D3) || (c >= 0x06FA && c <= 0x06FF) ||
      (c >= 0x0750 && c <= 0x077F) || (c >= 0x08A0 && c <= 0x08FF) || (c >= 0xFB50 && c <= 0xFDFF) ||
      (c >= 0xFE70 && c <= 0xFEFF)) {
    return kArabic;
  }
  if (c >= 0x05D0 && c <= 0x05EA) return kHebrew;
  if (c >= 0x0400 && c <= 0x04FF) return kCyrillic;
  if (c >= 0x0370 && c <= 0x03FF) return kGreek;
  if ((c >= 0x4E00 && c <= 0x9FFF) || (c >= 0x3400 && c <= 0x4DBF)) return kHan;
  if (c >= 0x3040 && c <= 0x30FF) return kKana;
  if ((c >= 0xAC00 && c <= 0xD7AF) || (c >= 0x1100 && c <= 0x11FF)) return kHangul;
  if (c >= 0x0900 && c <= 0x097F) return kDevanagari;
  if (c >= 0x0E00 && c <= 0x0E7F) return kThai;
  return kNone;
}

// The script a language is written in (Latin for everything not listed).
Script ScriptOfLanguage(std::string_view code) {
  if (code == "ar" || code == "fa" || code == "ur") return kArabic;
  if (code == "he") return kHebrew;
  if (code == "ru" || code == "uk") return kCyrillic;
  if (code == "el") return kGreek;
  if (code == "zh") return kHan;
  if (code == "ja") return kKana;
  if (code == "ko") return kHangul;
  if (code == "hi") return kDevanagari;
  if (code == "th") return kThai;
  return kLatin;
}

const char* ScriptName(Script s) {
  static const char* const kNames[] = {"", "Latn", "Arab", "Hebr", "Cyrl", "Grek", "Hani", "Jpan", "Hang", "Deva", "Thai"};
  return s >= 0 && s < kScripts ? kNames[s] : "";
}

// Lower-case ASCII and the Latin-1 / Latin Extended-A letters the stop words use.
char32_t Lower(char32_t c) {
  if (c >= 'A' && c <= 'Z') return c + 32;
  if (c >= 0xC0 && c <= 0xDE && c != 0xD7) return c + 32;
  if (c >= 0x100 && c <= 0x17F && (c % 2) == 0) return c + 1;
  return c;
}

void AppendUtf8(std::string& out, char32_t c) {
  if (c < 0x80) {
    out += static_cast<char>(c);
  } else if (c < 0x800) {
    out += static_cast<char>(0xC0 | (c >> 6));
    out += static_cast<char>(0x80 | (c & 0x3F));
  } else if (c < 0x10000) {
    out += static_cast<char>(0xE0 | (c >> 12));
    out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (c & 0x3F));
  } else {
    out += static_cast<char>(0xF0 | (c >> 18));
    out += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
    out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (c & 0x3F));
  }
}

// Common function words of the Latin-script languages Veyra tells apart. A word counts for every language that
// lists it; the language with the most hits wins if it is clearly ahead.
const std::unordered_map<std::string, std::vector<std::string_view>>& StopWords() {
  static const auto* kWords = [] {
    const std::pair<std::string_view, std::string_view> kLists[] = {
        {"en", "the and of to is in that it for you was with on are this be as have not but they from at by an or "
               "we his her which will would has can were been their there what about if when who more also"},
        {"fr", "le la les des et est une un du que qui dans pour pas sur au avec ce il elle sont nous vous aux mais "
               "cette ou par plus son ses leur \xC3\xA0 \xC3\xA9t\xC3\xA9 sont"},
        {"es", "el la los las de que y en un una es por con para del se no al lo como m\xC3\xA1s pero sus est\xC3\xA1 "
               "este esta son tambi\xC3\xA9n fue muy hay"},
        {"de", "der die das und ist nicht ein eine zu den mit von sich auf f\xC3\xBCr dem des auch es ich wir sie "
               "wird sind im noch nach wie aus bei oder"},
        {"it", "il la di che e \xC3\xA8 per un una non del della con sono gli le nel alla ma come anche questo "
               "dei delle pi\xC3\xB9 lo"},
        {"pt", "o a os as de que e do da em um uma para com n\xC3\xA3o no na por se mais dos das \xC3\xA9 ao "
               "como foi s\xC3\xA3o tamb\xC3\xA9m"},
        {"nl", "de het een en van is dat niet op te zijn met voor er maar ook die wordt aan bij ik je we"},
        {"tr", "ve bir bu i\xC3\xA7in ile da de olarak \xC3\xA7ok daha ne gibi olan ama de\xC4\x9Fil var ben "
               "sen o"},
        {"id", "dan yang di ini itu dengan untuk tidak dari dalam akan pada juga adalah ke ada saya kami mereka"},
        {"pl", "i w z na si\xC4\x99 nie to \xC5\xBC" "e do jest jak po co ale od przez dla jego s\xC4\x85"},
        {"sv", "och att det som en \xC3\xA4r p\xC3\xA5 av f\xC3\xB6r med till den inte har om ett jag de var"},
    };
    auto* map = new std::unordered_map<std::string, std::vector<std::string_view>>();
    for (const auto& [lang, words] : kLists) {
      size_t start = 0;
      while (start < words.size()) {
        size_t end = words.find(' ', start);
        if (end == std::string_view::npos) end = words.size();
        if (end > start) {
          std::vector<std::string_view>& langs = (*map)[std::string(words.substr(start, end - start))];
          if (std::find(langs.begin(), langs.end(), lang) == langs.end()) langs.push_back(lang);
        }
        start = end + 1;
      }
    }
    return map;
  }();
  return *kWords;
}

}  // namespace

const std::vector<Language>& KnownLanguages() { return Table(); }

std::string NormalizeLanguageCode(std::string_view tag) {
  while (!tag.empty() && (tag.front() == ' ' || tag.front() == '\t')) tag.remove_prefix(1);
  while (!tag.empty() && (tag.back() == ' ' || tag.back() == '\t')) tag.remove_suffix(1);
  std::string out;
  for (char c : tag) {
    if (c == '-' || c == '_') break;
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    if (c < 'a' || c > 'z') return {};
    out += c;
  }
  if (out.size() < 2 || out.size() > 3) return {};
  // Old codes some sites still use.
  if (out == "iw") return "he";
  if (out == "in") return "id";
  return out;
}

const Language* FindLanguage(std::string_view code) {
  const std::string norm = NormalizeLanguageCode(code);
  if (norm.empty()) return nullptr;
  for (const Language& l : Table()) {
    if (l.code == norm) return &l;
  }
  return nullptr;
}

bool IsRtlLanguage(std::string_view code) {
  const Language* l = FindLanguage(code);
  return l && l->rtl;
}

std::string LanguageName(std::string_view code) {
  const Language* l = FindLanguage(code);
  return l ? std::string(l->name) : std::string(code);
}

Detection DetectLanguage(std::string_view text, std::string_view hint) {
  constexpr size_t kMaxBytes = 16 * 1024;
  if (text.size() > kMaxBytes) {
    size_t cut = kMaxBytes;
    while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80) --cut;
    text = text.substr(0, cut);
  }
  std::array<int, kScripts> scripts{};
  int letters = 0;
  // Arabic script: letters only Persian or Urdu use, and the Arabic vs. Persian forms of yeh / kaf.
  int persian = 0, urdu = 0, arabic_forms = 0, persian_forms = 0;
  int ukrainian = 0;
  // Latin: words (lower case) and diacritic hints.
  std::vector<std::string> words;
  std::map<std::string, int> diacritics;
  std::string word;
  auto end_word = [&] {
    if (!word.empty() && words.size() < 4000) words.push_back(word);
    word.clear();
  };
  for (size_t i = 0; i < text.size();) {
    const char32_t c = Next(text, i);
    const Script s = ScriptOf(c);
    if (s != kNone) {
      ++scripts[s];
      ++letters;
    }
    if (s == kLatin) {
      const char32_t l = Lower(c);
      AppendUtf8(word, l);
      switch (l) {
        case 0xF1: ++diacritics["es"]; break;                       // n tilde
        case 0xE3: case 0xF5: case 0xE7: ++diacritics["pt"]; break; // a/o tilde, c cedilla (also fr/tr)
        case 0xDF: case 0xE4: case 0xF6: case 0xFC: ++diacritics["de"]; break;
        case 0xE5: ++diacritics["sv"]; break;
        case 0x131: case 0x15F: case 0x11F: ++diacritics["tr"]; break;
        case 0x142: case 0x105: case 0x119: case 0x15B: case 0x17C: case 0x17A: case 0x107: case 0x144:
          ++diacritics["pl"];
          break;
        case 0xE8: case 0xEA: case 0xEB: case 0xE0: case 0xE2: case 0xEE: case 0xEF: case 0xF4: case 0xF9:
        case 0xFB:
          ++diacritics["fr"];
          break;
        default: break;
      }
    } else if (c == '\'' || c == 0x2019) {
      // "don't", "l'eau": keep the part before the apostrophe as the word.
      end_word();
    } else {
      end_word();
    }
    if (s == kArabic) {
      if (c == 0x067E || c == 0x0686 || c == 0x0698 || c == 0x06AF) ++persian;
      if (c == 0x0679 || c == 0x0688 || c == 0x0691 || c == 0x06D2 || c == 0x06BA || c == 0x06C1 || c == 0x06BE) {
        ++urdu;
      }
      if (c == 0x064A || c == 0x0643 || c == 0x0629) ++arabic_forms;  // yeh, kaf, teh marbuta
      if (c == 0x06CC || c == 0x06A9) ++persian_forms;
    }
    if (s == kCyrillic && (c == 0x0456 || c == 0x0457 || c == 0x0454 || c == 0x0491 || c == 0x0406 ||
                           c == 0x0407 || c == 0x0404)) {
      ++ukrainian;
    }
  }
  end_word();

  Detection out;
  const std::string hinted = NormalizeLanguageCode(hint);
  if (letters == 0) {
    return out;
  }
  // Japanese text mixes kana and Han: any kana makes it Japanese.
  if (scripts[kKana] > 0) scripts[kKana] += scripts[kHan];
  int best = kNone;
  for (int s = 1; s < kScripts; ++s) {
    if (s == kHan && scripts[kKana] > 0) continue;
    if (scripts[s] > scripts[best]) best = s;
  }
  const double share = static_cast<double>(scripts[best]) / letters;
  out.script = ScriptName(static_cast<Script>(best));

  auto with_hint = [&](const std::string& fallback, double confidence) {
    // The page's lang attribute settles what the script alone cannot, if it fits the script.
    if (!hinted.empty() && ScriptOfLanguage(hinted) == best) {
      out.code = hinted;
      out.confidence = std::max(confidence, 0.6);
    } else {
      out.code = fallback;
      out.confidence = confidence;
    }
  };

  switch (best) {
    case kArabic: {
      const int n = scripts[kArabic];
      if (urdu * 100 >= n * 2 && urdu >= 2) {
        out.code = "ur";
      } else if ((persian * 100 >= n * 2 && persian >= 2) || (persian_forms > arabic_forms * 2 && persian_forms >= 3)) {
        out.code = "fa";
      } else if (persian > 0 || persian_forms > arabic_forms) {
        // A few Persian letters: Persian if the page says so, else Arabic with less certainty.
        with_hint("ar", 0.55);
        if (out.code != "ar" && out.code != "fa" && out.code != "ur") out.code = "ar";
        break;
      } else {
        out.code = "ar";
      }
      out.confidence = share;
      break;
    }
    case kHebrew: out.code = "he"; out.confidence = share; break;
    case kCyrillic: out.code = ukrainian > 0 ? "uk" : "ru"; out.confidence = share * (ukrainian > 0 ? 0.95 : 0.85); break;
    case kGreek: out.code = "el"; out.confidence = share; break;
    case kHan: with_hint("zh", share * 0.9); break;
    case kKana: out.code = "ja"; out.confidence = share; break;
    case kHangul: out.code = "ko"; out.confidence = share; break;
    case kDevanagari: with_hint("hi", share * 0.8); break;
    case kThai: out.code = "th"; out.confidence = share; break;
    case kLatin: {
      const auto& stop = StopWords();
      std::map<std::string, double> votes;
      int hits = 0;
      for (const std::string& w : words) {
        auto it = stop.find(w);
        if (it == stop.end()) continue;
        ++hits;
        for (std::string_view lang : it->second) votes[std::string(lang)] += 1.0 / it->second.size();
      }
      for (const auto& [lang, n] : diacritics) votes[lang] += 0.3 * n;
      std::string top, second;
      for (const auto& [lang, v] : votes) {
        if (top.empty() || v > votes[top]) {
          second = top;
          top = lang;
        } else if (second.empty() || v > votes[second]) {
          second = lang;
        }
      }
      if (top.empty()) {
        with_hint("", 0.2);
        if (!out.code.empty()) out.confidence = 0.6;
        break;
      }
      const double v1 = votes[top];
      const double v2 = second.empty() ? 0 : votes[second];
      const double margin = v1 > 0 ? (v1 - v2) / v1 : 0;
      const double coverage = words.empty() ? 0 : static_cast<double>(hits) / static_cast<double>(words.size());
      double confidence = std::min(1.0, 0.35 + 0.4 * margin + 0.6 * std::min(coverage, 0.4) / 0.4 * 0.5);
      if (hits < 3) confidence = std::min(confidence, 0.45);
      out.code = top;
      out.confidence = confidence * share;
      // A hint for another Latin language wins over a weak vote.
      if (!hinted.empty() && hinted != top && ScriptOfLanguage(hinted) == kLatin && out.confidence < 0.6) {
        out.code = hinted;
        out.confidence = 0.6;
      }
      break;
    }
    default: break;
  }
  out.reliable = !out.code.empty() && out.confidence >= 0.6 && letters >= 2;
  return out;
}

}  // namespace veyra::translate
