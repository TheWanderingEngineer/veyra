#include "app/features/translate/core/headword.h"

#include <algorithm>
#include <cctype>
#include <initializer_list>

namespace veyra::translate {
namespace {

// ------------------------------------------------------------------------------------------------ text helpers

std::u32string Decode(std::string_view s) {
  std::u32string out;
  out.reserve(s.size());
  for (size_t i = 0; i < s.size();) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    int n = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : (c >> 3) == 0x1E ? 4 : 0;
    if (n == 0 || i + n > s.size()) {
      out.push_back(0xFFFD);
      ++i;
      continue;
    }
    char32_t cp = n == 1 ? c : n == 2 ? (c & 0x1F) : n == 3 ? (c & 0x0F) : (c & 0x07);
    for (int k = 1; k < n; ++k) cp = (cp << 6) | (static_cast<unsigned char>(s[i + k]) & 0x3F);
    out.push_back(cp);
    i += n;
  }
  return out;
}

std::string Encode(std::u32string_view s) {
  std::string out;
  for (char32_t c : s) {
    if (c < 0x80) {
      out.push_back(static_cast<char>(c));
    } else if (c < 0x800) {
      out.push_back(static_cast<char>(0xC0 | (c >> 6)));
      out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    } else if (c < 0x10000) {
      out.push_back(static_cast<char>(0xE0 | (c >> 12)));
      out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    } else {
      out.push_back(static_cast<char>(0xF0 | (c >> 18)));
      out.push_back(static_cast<char>(0x80 | ((c >> 12) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    }
  }
  return out;
}

std::u32string U(std::string_view s) { return Decode(s); }

bool IsSpace(char32_t c) { return c == U' ' || c == U'\t' || c == U'\n' || c == U'\r' || c == 0xA0 || c == 0x200F || c == 0x200E; }

// Harakat, tanwin, shadda, sukun, superscript alif, tatweel.
bool IsMark(char32_t c) { return (c >= 0x064B && c <= 0x0652) || c == 0x0670 || c == 0x0640; }

bool IsPunct(char32_t c) {
  return c == U'.' || c == U',' || c == U'!' || c == U'?' || c == U';' || c == U':' || c == U'"' || c == U'(' ||
         c == U')' || c == U'[' || c == U']' || c == 0x060C /* ، */ || c == 0x061B /* ؛ */ || c == 0x061F /* ؟ */ ||
         c == 0x00AB || c == 0x00BB || c == 0x201C || c == 0x201D;
}

// Words without marks and without punctuation at either end.
std::vector<std::u32string> Words(std::string_view s) {
  std::vector<std::u32string> out;
  std::u32string cur;
  auto flush = [&] {
    while (!cur.empty() && IsPunct(cur.front())) cur.erase(cur.begin());
    while (!cur.empty() && IsPunct(cur.back())) cur.pop_back();
    if (!cur.empty()) out.push_back(cur);
    cur.clear();
  };
  for (char32_t c : Decode(s)) {
    if (IsSpace(c)) flush();
    else if (!IsMark(c)) cur.push_back(c);
  }
  flush();
  return out;
}

std::string Join(const std::vector<std::u32string>& words) {
  std::u32string out;
  for (const auto& w : words) {
    if (!out.empty()) out.push_back(U' ');
    out += w;
  }
  return Encode(out);
}

std::string Lower(std::string_view s) {
  std::string out(s);
  for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return out;
}

bool In(std::string_view w, std::initializer_list<std::string_view> list) {
  return std::find(list.begin(), list.end(), w) != list.end();
}

bool StartsWith(std::u32string_view s, std::u32string_view p) { return s.size() >= p.size() && s.substr(0, p.size()) == p; }
bool EndsWith(std::u32string_view s, std::u32string_view p) {
  return s.size() >= p.size() && s.substr(s.size() - p.size()) == p;
}

// ------------------------------------------------------------------------------------------------ Arabic

constexpr char32_t kAlif = 0x0627, kTaMarbuta = 0x0629, kTa = 0x062A, kYa = 0x064A;

// Words that begin with "ال" of their own: never the article.
bool OwnAl(std::u32string_view w) {
  static const std::u32string kWords[] = {U("الله"), U("التزام"), U("التقاء"), U("التحاق"), U("التفات"),
                                          U("التهاب"), U("التقاط"),  U("التماس"), U("الذي"),   U("التي"),
                                          U("الذين"),  U("اللذان"),  U("اللتان"), U("اللاتي"), U("الآن")};
  return std::find(std::begin(kWords), std::end(kWords), w) != std::end(kWords);
}

// Proclitic runs that end in the article (always safe to strip, given a stem of 3 letters).
const std::vector<std::u32string>& ArticleRuns() {
  static const std::vector<std::u32string> kRuns = {U("وبال"), U("فبال"), U("وكال"), U("فكال"), U("ولل"), U("فلل"),
                                                     U("وال"),  U("فال"),  U("بال"),  U("كال"),  U("لل"),  U("ال")};
  return kRuns;
}

constexpr size_t kMinStem = 3;

std::u32string StripArticleRun(std::u32string_view w) {
  if (OwnAl(w)) return std::u32string(w);
  for (const std::u32string& run : ArticleRuns()) {
    if (StartsWith(w, run) && w.size() >= run.size() + kMinStem) {
      const std::u32string_view stem = w.substr(run.size());
      if (OwnAl(std::u32string(U("ال")) + std::u32string(stem))) continue;  // "والتزام" is و + التزام.
      return std::u32string(stem);
    }
  }
  return std::u32string(w);
}

// What the English around the word says about the clitics its Arabic form carries.
struct Hints {
  bool conj = false;                      // "and", "so": و / ف
  bool prep_b = false, prep_l = false, prep_k = false;
  std::vector<std::u32string> suffixes;  // pronoun suffixes the English calls for ("your" -> ك كم كن كما)
};

Hints EnglishHints(std::string_view before, std::string_view after) {
  Hints h;
  std::vector<std::string> prev;
  for (const auto& w : Words(before)) prev.push_back(Lower(Encode(w)));
  std::string next;
  if (auto a = Words(after); !a.empty()) next = Lower(Encode(a.front()));
  const std::string p1 = prev.empty() ? "" : prev.back();
  const std::string p2 = prev.size() < 2 ? "" : prev[prev.size() - 2];
  const std::string p3 = prev.size() < 3 ? "" : prev[prev.size() - 3];
  auto determiner = [](const std::string& w) {
    return In(w, {"the", "a", "an", "my", "your", "his", "her", "its", "our", "their", "this", "that", "these", "those"});
  };
  auto any = [&](std::initializer_list<std::string_view> list) {
    return In(p1, list) || (determiner(p1) && In(p2, list)) || (determiner(p1) && determiner(p2) && In(p3, list));
  };
  h.conj = any({"and", "so", "then"});
  h.prep_b = any({"with", "by", "in", "at", "using", "via"});
  h.prep_l = any({"to", "for"});
  h.prep_k = any({"as", "like"});
  auto add = [&](std::initializer_list<const char*> list) {
    for (const char* s : list) h.suffixes.push_back(U(s));
  };
  if (p1 == "my") add({"ي", "ني"});
  if (p1 == "your") add({"كما", "كم", "كن", "ك"});
  if (p1 == "his") add({"ه"});
  if (p1 == "her") add({"ها"});
  if (p1 == "its") add({"ها", "ه"});
  if (p1 == "our") add({"نا"});
  if (p1 == "their") add({"هما", "هم", "هن"});
  if (next == "it") add({"ها", "ه"});
  if (next == "him") add({"ه"});
  if (next == "her") add({"ها"});
  if (next == "them") add({"هما", "هم", "هن"});
  if (next == "me") add({"ني"});
  if (next == "us") add({"نا"});
  if (next == "you") add({"كما", "كم", "كن", "ك"});
  // Longest first.
  std::stable_sort(h.suffixes.begin(), h.suffixes.end(), [](const auto& a, const auto& b) { return a.size() > b.size(); });
  return h;
}

// Every reading of |w| as proclitics + stem + pronoun suffix (stems of 2+ letters), for matching the word alone.
std::vector<std::u32string> Readings(std::u32string_view w) {
  static const std::vector<std::u32string> kPre = [] {
    std::vector<std::u32string> v = ArticleRuns();
    for (const char* s : {"وب", "ول", "وك", "فب", "فل", "فك", "و", "ف", "ب", "ل", "ك"}) v.push_back(U(s));
    v.push_back(U(""));
    return v;
  }();
  static const std::vector<std::u32string> kSuf = [] {
    std::vector<std::u32string> v;
    for (const char* s : {"كما", "هما", "كم", "كن", "هم", "هن", "ها", "نا", "ني", "ك", "ه", "ي"}) v.push_back(U(s));
    v.push_back(U(""));
    return v;
  }();
  std::vector<std::u32string> out;
  for (const auto& p : kPre) {
    if (!StartsWith(w, p)) continue;
    const std::u32string_view rest = w.substr(p.size());
    for (const auto& s : kSuf) {
      if (!EndsWith(rest, s) || rest.size() < s.size() + 2) continue;
      std::u32string stem(rest.substr(0, rest.size() - s.size()));
      out.push_back(stem);
      if (!s.empty() && stem.back() == kTa) {
        stem.back() = kTaMarbuta;
        out.push_back(stem);
      }
    }
  }
  return out;
}

// |stem| is |base| with a feminine or plural ending (هادئة / هادئ, معلمون / معلم).
bool GenderNumberVariant(std::u32string_view stem, std::u32string_view base) {
  if (stem.size() <= base.size() || !StartsWith(stem, base)) return false;
  const std::u32string_view end = stem.substr(base.size());
  return end == U("ة") || end == U("ات") || end == U("ون") || end == U("ين") || end == U("ان") || end == U("تان") ||
         end == U("تين");
}

// The base form of one Arabic word of the translated sentence.
std::u32string ArabicWordBase(std::u32string_view w, const Hints& h, std::u32string_view alone) {
  if (!alone.empty()) {
    for (const std::u32string& r : Readings(w)) {
      if (r == alone || GenderNumberVariant(r, alone)) return std::u32string(alone);
    }
  }
  // The article and what comes with it.
  std::u32string stem = StripArticleRun(w);
  if (stem.size() == w.size()) {
    // Bare proclitics only where the English has the word they stand for.
    std::vector<std::u32string> allowed;
    if (h.conj && (h.prep_b || h.prep_l || h.prep_k)) {
      for (const char* s : {"وب", "ول", "وك", "فب", "فل", "فك"}) allowed.push_back(U(s));
    }
    if (h.conj) {
      allowed.push_back(U("و"));
      allowed.push_back(U("ف"));
    }
    if (h.prep_b) allowed.push_back(U("ب"));
    if (h.prep_l) allowed.push_back(U("ل"));
    if (h.prep_k) allowed.push_back(U("ك"));
    for (const auto& p : allowed) {
      if (StartsWith(w, p) && w.size() >= p.size() + kMinStem) {
        stem = w.substr(p.size());
        break;
      }
    }
  }
  for (const auto& s : h.suffixes) {
    if (EndsWith(stem, s) && stem.size() >= s.size() + 2) {
      stem.resize(stem.size() - s.size());
      // ة is written ت before a suffix (كتابتك -> كتابة); short words keep their own ت (بيتك -> بيت).
      if (stem.size() >= 4 && stem.back() == kTa) stem.back() = kTaMarbuta;
      break;
    }
  }
  return stem;
}

bool IsArabicFunctionWord(std::u32string_view w) {
  static const std::u32string kWords[] = {U("في"), U("من"), U("إلى"), U("الى"), U("على"), U("عن"),  U("مع"),
                                          U("أن"), U("ان"), U("إن"),  U("و"),   U("أو"),  U("ثم"),  U("قد"),
                                          U("لا"), U("ما"), U("هذا"), U("هذه"), U("ذلك"), U("تلك"), U("لقد")};
  return std::find(std::begin(kWords), std::end(kWords), w) != std::end(kWords);
}

std::u32string ArabicPhraseBase(std::string_view phrase, const Hints& h, std::u32string_view alone) {
  std::vector<std::u32string> words = Words(phrase);
  if (words.size() > 1) {
    std::vector<std::u32string> content;
    for (const auto& w : words) {
      if (!IsArabicFunctionWord(w)) content.push_back(w);
    }
    if (!content.empty()) words = content;
  }
  if (words.empty()) return {};
  if (words.size() == 1) return ArabicWordBase(words[0], h, alone);
  for (auto& w : words) w = StripArticleRun(w);
  return Decode(Join(words));
}

std::u32string Skeleton(std::u32string_view w) {
  std::u32string out;
  for (char32_t c : w) {
    if (IsMark(c)) continue;
    // Long vowels, hamza and its seats, alif maqsura, ta marbuta.
    if (c == kAlif || c == 0x0623 || c == 0x0625 || c == 0x0622 || c == 0x0621 || c == 0x0624 || c == 0x0626 ||
        c == 0x0648 || c == kYa || c == 0x0649 || c == kTaMarbuta) {
      continue;
    }
    out.push_back(c);
  }
  return out;
}

bool IsSubsequence(std::u32string_view small, std::u32string_view big) {
  size_t j = 0;
  for (char32_t c : big) {
    if (j < small.size() && small[j] == c) ++j;
  }
  return j == small.size();
}

bool ImperativeShaped(std::u32string_view w) {
  if (w.empty() || w[0] != kAlif) return false;
  if (w.size() < 4 || w.size() > 6) return false;
  if (w.back() == kTaMarbuta || w.back() == 0x0649) return false;
  if (StartsWith(w, U("ال"))) return false;
  if (std::find(w.begin() + 1, w.end(), kAlif) != w.end()) return false;  // استخدام, انتظار: nouns.
  if (w.size() == 6 && !StartsWith(w, U("است"))) return false;              // انترنت, اكسجين.
  return true;
}

// ------------------------------------------------------------------------------------------------ English

bool EnglishFunctionLead(const std::string& w) {
  return In(w, {"and", "or", "but", "so", "then", "the", "a", "an", "to", "for", "with", "by", "in", "on", "at", "of",
                "from", "as", "like", "my", "your", "his", "her", "its", "our", "their", "this", "that", "these",
                "those", "some", "is", "are", "was", "were", "be", "i", "he", "she", "we", "they"});
}

bool EnglishObjectTail(const std::string& w) { return In(w, {"it", "him", "her", "them", "me", "us", "you"}); }

std::vector<std::string> ContentWords(const std::string& gloss) {
  std::vector<std::string> out;
  for (const auto& w : Words(gloss)) {
    const std::string l = Lower(Encode(w));
    if (!EnglishFunctionLead(l) && !EnglishObjectTail(l)) out.push_back(l);
  }
  return out;
}

// The glosses share a word stem ("write" / "writing", "understanding" / "understand").
bool SameEnglishStem(const std::string& a, const std::string& b) {
  for (const std::string& x : ContentWords(a)) {
    for (const std::string& y : ContentWords(b)) {
      const size_t n = std::min<size_t>({x.size(), y.size(), 4});
      if (n >= 3 && x.compare(0, n, y, 0, n) == 0) return true;
    }
  }
  return false;
}

bool SameIgnoringCase(std::string_view a, std::string_view b) { return Lower(a) == Lower(b); }

std::string Trim(std::string_view s) {
  std::vector<std::u32string> words;
  std::u32string cur;
  for (char32_t c : Decode(s)) {
    if (IsSpace(c)) {
      if (!cur.empty()) words.push_back(cur);
      cur.clear();
    } else {
      cur.push_back(c);
    }
  }
  if (!cur.empty()) words.push_back(cur);
  return Join(words);
}

// The English word stands where an adjective does: right before a noun ("Quiet hours") or after a copula or an
// intensifier ("is quiet", "very big"); not with a noun's own ending ("operation room").
bool EnglishAdjectivePlace(const HeadwordInput& in) {
  const std::vector<std::u32string> word = Words(in.word);
  if (word.size() != 1) return false;
  const std::string w = Lower(Encode(word[0]));
  for (std::string_view end : {"ity", "ment", "tion", "sion", "ness", "ance", "ence", "ship", "ism", "hood", "er", "or"}) {
    if (w.size() > end.size() + 2 && w.compare(w.size() - end.size(), end.size(), end) == 0) return false;
  }
  const std::vector<std::u32string> prev = Words(in.before);
  const std::string p1 = prev.empty() ? "" : Lower(Encode(prev.back()));
  if (In(p1, {"is", "are", "was", "were", "be", "been", "being", "am", "seems", "seem", "looks", "look", "feels",
              "feel", "became", "become", "becomes", "very", "so", "too", "quite", "really", "more", "most", "less",
              "least", "rather", "extremely"})) {
    return true;
  }
  const std::u32string after = Decode(in.after);
  size_t i = 0;
  while (i < after.size() && IsSpace(after[i])) ++i;
  if (i == 0 || i == after.size() || IsPunct(after[i])) return false;  // Not one space and a word.
  const std::vector<std::u32string> next = Words(in.after);
  const std::string n = Lower(Encode(next.front()));
  return !EnglishFunctionLead(n) && !EnglishObjectTail(n) &&
         !In(n, {"of", "will", "would", "can", "could", "should", "must", "has", "have", "had", "do", "does", "did"});
}

// A feminine adjective (agreeing with a feminine or a non-human plural noun: "ساعات هادئة"), as its masculine
// dictionary form: فاعلة, فعيلة, مفعولة and the nisba ـية; empty when |w| is not one. Common nouns of these shapes
// keep their ة.
std::u32string MasculineAdjective(std::u32string_view w) {
  static const std::u32string kNouns[] = {
      U("جامعة"), U("قائمة"), U("عائلة"), U("عاصمة"), U("فائدة"), U("قاعدة"), U("دائرة"), U("طاولة"), U("حادثة"),
      U("ثانية"), U("فاكهة"), U("خاتمة"), U("رابطة"), U("ناحية"), U("زاوية"), U("ضاحية"), U("حاوية"), U("خارطة"),
      U("مدينة"), U("حديقة"), U("جزيرة"), U("سفينة"), U("قصيدة"), U("صحيفة"), U("حقيبة"), U("دقيقة"), U("وظيفة"),
      U("طريقة"), U("حقيقة"), U("نتيجة"), U("وسيلة"), U("قبيلة"), U("خريطة"), U("شريحة"), U("عقيدة"), U("فضيلة"),
      U("كنيسة"), U("مجموعة"), U("موسوعة"), U("معلومة"), U("منظومة"), U("عملية"), U("أهمية"), U("ميزانية"),
      U("اتفاقية"), U("مسؤولية"), U("نظرية"), U("أغنية"), U("أمنية"), U("أولوية"), U("عضوية"), U("إمكانية"),
      U("جنسية"), U("غالبية"), U("أقلية"), U("كمية"), U("نوعية")};
  if (w.size() < 5 || w.back() != kTaMarbuta) return {};
  if (std::find(std::begin(kNouns), std::end(kNouns), w) != std::end(kNouns)) return {};
  const std::u32string s(w.substr(0, w.size() - 1));
  const bool faail = s.size() == 4 && s[1] == kAlif;                      // هادئة, كاتبة
  const bool faiil = s.size() == 4 && s[2] == kYa;                        // كبيرة, جميلة
  const bool mafuul = s.size() == 5 && s[0] == 0x0645 && s[3] == 0x0648;  // مشهورة
  // عربية, رسمية; not فعاية / فعالية nouns (بداية, فعالية).
  const bool nisba = s.size() >= 4 && s.back() == kYa && s[s.size() - 2] != kAlif && s[s.size() - 2] != 0x0648;
  return faail || faiil || mafuul || nisba ? s : std::u32string();
}

void AddAlternative(Headword& h, const std::string& alt) {
  const std::string a = Trim(alt);
  if (a.empty() || SameIgnoringCase(a, h.headline) || h.alternatives.size() >= 2) return;
  for (const auto& x : h.alternatives) {
    if (SameIgnoringCase(x, a)) return;
  }
  h.alternatives.push_back(a);
}

Headword ToArabic(const HeadwordInput& in) {
  const Hints hints = EnglishHints(in.before, in.after);
  const std::u32string a = ArabicPhraseBase(in.alone, Hints{}, {});
  const std::u32string c = ArabicPhraseBase(in.context, hints, a);
  const bool single_word = Words(in.word).size() == 1;
  std::u32string a_head = single_word && ImperativeShaped(a) ? Decode(ImperativeToPresent(Encode(a))) : a;
  // An adjective translated feminine (the engine agrees it with a noun even for the word alone): masculine.
  const bool adjective = EnglishAdjectivePlace(in);
  if (adjective) {
    if (std::u32string m = MasculineAdjective(a_head); !m.empty()) {
      a_head = m;
      if (c == a) return Headword{Encode(m), {}};
    }
  }
  Headword h;
  if (c.empty()) {
    h.headline = Encode(a_head);
    return h;
  }
  if (a.empty()) {
    const std::u32string m = adjective ? MasculineAdjective(c) : std::u32string();
    h.headline = Encode(m.empty() ? c : m);
    return h;
  }
  if (c == a || c == a_head) {
    h.headline = Encode(a_head);
    return h;
  }
  const bool one_word = c.find(U' ') == std::u32string::npos && a.find(U' ') == std::u32string::npos;
  if (one_word && SameArabicRoot(Encode(c), Encode(a))) {
    // The same word in another form: the dictionary form leads; the sentence's form when it is more than a
    // feminine / plural of it.
    h.headline = Encode(a_head);
    if (!GenderNumberVariant(c, a)) AddAlternative(h, Encode(c));
    return h;
  }
  if (Words(Encode(c)).size() <= 2) {
    // Another word: the sense this sentence means.
    h.headline = Encode(c);
    AddAlternative(h, Encode(a_head));
  } else {
    h.headline = Encode(a_head);
    AddAlternative(h, Encode(c));
  }
  return h;
}

Headword FromText(const HeadwordInput& in, bool english) {
  auto clean = [&](const std::string& s) { return english ? CleanEnglishGloss(s) : Trim(s); };
  std::string alone = clean(in.stripped);
  if (alone.empty()) alone = clean(in.alone);
  const std::string context = clean(in.context);
  Headword h;
  if (context.empty() || alone.empty() || SameIgnoringCase(context, alone)) {
    // The sentence's casing: an engine capitalizes a word translated on its own ("Writing").
    h.headline = context.empty() ? alone : context;
    return h;
  }
  // Lower case unless the sentence writes it capitalized too (a name).
  if (english && std::isupper(static_cast<unsigned char>(alone[0])) &&
      std::islower(static_cast<unsigned char>(context[0]))) {
    alone[0] = static_cast<char>(std::tolower(static_cast<unsigned char>(alone[0])));
  }
  if (SameEnglishStem(alone, context)) {
    h.headline = alone;
    AddAlternative(h, context);
  } else {
    h.headline = context;
    AddAlternative(h, alone);
  }
  return h;
}

}  // namespace

std::string StripArabicProclitics(std::string_view word) {
  const std::vector<std::u32string> words = Words(word);
  if (words.size() != 1) return std::string(word);
  return Encode(StripArticleRun(words[0]));
}

std::string CleanEnglishGloss(std::string_view gloss) {
  std::vector<std::u32string> words = Words(gloss);
  size_t first = 0;
  while (first + 1 < words.size() && EnglishFunctionLead(Lower(Encode(words[first])))) ++first;
  size_t last = words.size();
  if (last > first + 1 && EnglishObjectTail(Lower(Encode(words[last - 1])))) --last;
  return Join(std::vector<std::u32string>(words.begin() + first, words.begin() + last));
}

bool SameArabicRoot(std::string_view a, std::string_view b) {
  const std::u32string x = Skeleton(StripArticleRun(Decode(a)));
  const std::u32string y = Skeleton(StripArticleRun(Decode(b)));
  if (x.size() < 2 || y.size() < 2) return x == y && !x.empty();
  const auto& small = x.size() <= y.size() ? x : y;
  const auto& big = x.size() <= y.size() ? y : x;
  // A derived form adds at most two letters (مكتبة / كتب; استخدام / خدم).
  return big.size() - small.size() <= 2 && IsSubsequence(small, big);
}

std::string ImperativeToPresent(std::string_view word) {
  std::u32string w = Decode(word);
  if (!ImperativeShaped(w)) return std::string(word);
  w[0] = kYa;
  return Encode(w);
}

std::string DictionaryHeadline(std::string_view dictionary, std::string_view to) {
  const std::string d = Trim(dictionary);
  if (d.empty() || d.size() > 64) return {};
  for (char32_t c : Decode(d)) {
    if (c == U'.' || c == U'!' || c == U'?' || c == U';' || c == U'<' || c == U'>' || c == U'"' || c == U'\n' ||
        c == 0x061F || c == 0xFFFD) {
      return {};
    }
  }
  if (Words(d).size() > 3) return {};
  if (to == "ar") return Words(d).size() == 1 ? StripArabicProclitics(d) : d;
  if (to == "en") return CleanEnglishGloss(d);
  return d;
}

Headword ChooseHeadword(const HeadwordInput& in) {
  if (in.to == "ar") return ToArabic(in);
  return FromText(in, in.to == "en");
}

}  // namespace veyra::translate
