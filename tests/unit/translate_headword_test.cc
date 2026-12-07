// Covers: TRN-006 (the word card's headline is the dictionary meaning of the word alone, in base form: no و/ال or
// pronoun clitics, masculine singular; the sentence only picks the sense). Owner's 0.2.9 report: "write" showed
// "والكتابة", "understanding" "فهمك", "Quiet" "الهادئة".

#include "app/features/translate/core/headword.h"

#include <string>
#include <vector>

#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::translate {
namespace {

struct Case {
  const char* before;
  const char* word;
  const char* after;
  const char* alone;
  const char* context;
  const char* headline;
  std::vector<std::string> alternatives;
};

Headword EnAr(const Case& c) {
  HeadwordInput in;
  in.from = "en";
  in.to = "ar";
  in.before = c.before;
  in.word = c.word;
  in.after = c.after;
  in.alone = c.alone;
  in.context = c.context;
  return ChooseHeadword(in);
}

Headword ArEn(const char* word, const char* alone, const char* stripped, const char* context) {
  HeadwordInput in;
  in.from = "ar";
  in.to = "en";
  in.word = word;
  in.alone = alone;
  in.stripped = stripped;
  in.context = context;
  return ChooseHeadword(in);
}

TEST(TranslateHeadword, OwnersReport) {
  // "write" in "learn to read and write": the sentence says "and the writing"; the dictionary form is the verb.
  Headword w = EnAr({"I want to learn to read and ", "write", " well.", "اكتب", "والكتابة", "", {}});
  EXPECT_EQ(w.headline, "يكتب");
  EXPECT_EQ(w.alternatives, std::vector<std::string>{"كتابة"});
  // "your understanding" -> "فهمك" (with "your"): the noun alone.
  Headword u = EnAr({"Thank you for your ", "understanding", ".", "فهم", "فهمك", "", {}});
  EXPECT_EQ(u.headline, "فهم");
  EXPECT_TRUE(u.alternatives.empty());
  // "Quiet" -> the feminine definite "الهادئة": masculine, indefinite.
  Headword q = EnAr({"", "Quiet", " hours start at ten.", "هادئ", "الهادئة", "", {}});
  EXPECT_EQ(q.headline, "هادئ");
  EXPECT_TRUE(q.alternatives.empty());
}

TEST(TranslateHeadword, EnglishToArabicCases) {
  const Case cases[] = {
      // Article and prepositions with it.
      {"He wrote with ", "the pen", ".", "القلم", "بالقلم", "قلم", {}},
      {"Books for ", "students", "", "طلاب", "للطلاب", "طلاب", {}},
      {"She went to ", "the house", "", "المنزل", "إلى المنزل", "منزل", {}},
      {"We sat in ", "the garden", "", "حديقة", "في الحديقة", "حديقة", {}},
      {"and ", "the work", " was done", "العمل", "وبالعمل", "عمل", {}},
      // Pronoun suffixes the English calls for; ة written ت before them.
      {"Where is your ", "book", "?", "كتاب", "كتابك", "كتاب", {}},
      {"I like your ", "car", "", "سيارة", "سيارتك", "سيارة", {}},
      {"and your ", "writing", " is clear", "كتابة", "وكتابتك", "كتابة", {}},
      {"This is our ", "school", "", "مدرسة", "مدرستنا", "مدرسة", {}},
      {"I read their ", "letters", "", "رسائل", "رسائلهم", "رسائل", {}},
      {"Please ", "write", " it down", "اكتب", "اكتبه", "يكتب", {}},
      // A synonym in the sentence: its base form leads, the word alone follows.
      {"Welcome to your ", "house", "", "منزل", "بيتك", "بيت", {"منزل"}},
      {"We walked along the river ", "bank", "", "بنك", "ضفة", "ضفة", {"بنك"}},
      {"a book and ", "pen", "", "يراع", "وقلم", "قلم", {"يراع"}},
      // No "and" in the English: a leading و is the word's own.
      {"The ", "minister", " spoke", "سياسي", "وزير", "وزير", {"سياسي"}},
      {"", "father", " of two", "أب", "والد", "والد", {"أب"}},
      // Gender and number of the same word: the dictionary form alone.
      {"a ", "quiet", " room", "هادئ", "هادئة", "هادئ", {}},
      {"the ", "teachers", " left", "معلم", "المعلمون", "معلم", {}},
      {"", "Beautiful", " gardens", "جميل", "الجميلة", "جميل", {}},
      // The engine gives the feminine for the word alone too: an adjective's place makes it masculine.
      {"", "Quiet", " hours start at ten.", "هادئة", "هادئة", "هادئ", {}},
      {"The room is ", "quiet", ".", "هادئة", "الهادئة", "هادئ", {}},
      {"a ", "big", " city", "كبيرة", "كبيرة", "كبير", {}},
      {"the ", "official", " language", "رسمية", "الرسمية", "رسمي", {}},
      {"a ", "famous", " song", "مشهورة", "", "مشهور", {}},
      {"a ", "famous", " song", "", "مشهورة", "مشهور", {}},
      // Nouns of those shapes keep their ة; no adjective's place, no change.
      {"the ", "university", " library", "جامعة", "الجامعة", "جامعة", {}},
      {"in the ", "city", " center", "مدينة", "المدينة", "مدينة", {}},
      {"a ", "budget", " plan", "ميزانية", "ميزانية", "ميزانية", {}},
      {"I speak ", "Arabic", ".", "العربية", "العربية", "عربية", {}},
      {"the ", "beginning", " of the film", "بداية", "بداية", "بداية", {}},
      {"She is a ", "writer", ".", "كاتبة", "كاتبة", "كاتبة", {}},
      // Another form of the same root: the dictionary form leads.
      {"Books for ", "students", "", "طالب", "للطلاب", "طالب", {"طلاب"}},
      {"", "Write", " your name", "اكتب", "اكتب", "يكتب", {}},
      {"You should ", "use", " it", "استخدم", "استخدامه", "يستخدم", {"استخدام"}},
      // Missing pieces.
      {"", "book", "", "الكتاب", "", "كتاب", {}},
      {"", "book", "", "", "الكتاب", "كتاب", {}},
      // Words that start with "ال" of their own.
      {"a firm ", "commitment", "", "التزام", "الالتزام", "التزام", {}},
      {"", "God", "", "الله", "الله", "الله", {}},
  };
  for (const Case& c : cases) {
    const Headword h = EnAr(c);
    EXPECT_EQ(h.headline, c.headline) << c.word << " / " << c.context;
    EXPECT_EQ(h.alternatives, c.alternatives) << c.word << " / " << c.context;
  }
}

TEST(TranslateHeadword, ArabicToEnglishCases) {
  struct ArCase {
    const char* word;
    const char* alone;
    const char* stripped;
    const char* context;
    const char* headline;
    std::vector<std::string> alternatives;
  };
  const ArCase cases[] = {
      {"والكتابة", "And writing", "Writing", "and writing", "writing", {}},
      {"فهمك", "Your understanding", "", "your understanding", "understanding", {}},
      {"الهادئة", "The quiet", "Quiet", "quiet", "quiet", {}},
      {"كتبها", "He wrote it", "", "wrote", "wrote", {}},
      {"بالقلم", "With the pen", "Pen", "with a pen", "pen", {}},
      {"عين", "Eye", "", "spring", "spring", {"eye"}},
      {"والكتب", "And books", "Books", "the books", "books", {}},
      {"القاهرة", "Cairo", "Cairo", "Cairo", "Cairo", {}},
      {"كاتب", "Writer", "", "writing", "writer", {"writing"}},
      {"منزل", "House", "", "", "House", {}},
      {"منزل", "", "", "home", "home", {}},
  };
  for (const ArCase& c : cases) {
    const Headword h = ArEn(c.word, c.alone, c.stripped, c.context);
    EXPECT_EQ(h.headline, c.headline) << c.word;
    EXPECT_EQ(h.alternatives, c.alternatives) << c.word;
  }
}

TEST(TranslateHeadword, StripArabicProclitics) {
  const std::pair<const char*, const char*> cases[] = {
      {"والكتابة", "كتابة"}, {"للطلاب", "طلاب"},   {"بالقلم", "قلم"},     {"فالبيت", "بيت"},   {"وبالعمل", "عمل"},
      {"الكتاب", "كتاب"},    {"كالبحر", "بحر"},    {"والد", "والد"},      {"بالغ", "بالغ"},    {"التزام", "التزام"},
      {"الله", "الله"},      {"كتاب", "كتاب"},     {"الكِتَابُ", "كتاب"}, {"وزير", "وزير"},    {"الذي", "الذي"},
      {"two words", "two words"},
  };
  for (const auto& [in, out] : cases) EXPECT_EQ(StripArabicProclitics(in), out) << in;
}

TEST(TranslateHeadword, CleanEnglishGloss) {
  const std::pair<const char*, const char*> cases[] = {
      {"And writing", "writing"},        {"the quiet", "quiet"},       {"your understanding", "understanding"},
      {"wrote it", "wrote"},             {"The", "The"},               {"to the house", "house"},
      {"New York", "New York"},          {"and the writing.", "writing"}, {"He wrote it", "wrote"},
      {"  spaced   out  ", "spaced out"}, {"", ""},
  };
  for (const auto& [in, out] : cases) EXPECT_EQ(CleanEnglishGloss(in), out) << in;
}

TEST(TranslateHeadword, ImperativeToPresent) {
  const std::pair<const char*, const char*> cases[] = {
      {"اكتب", "يكتب"},     {"استخدم", "يستخدم"}, {"انتظر", "ينتظر"}, {"اجلس", "يجلس"},   {"افهم", "يفهم"},
      {"استخدام", "استخدام"}, {"انترنت", "انترنت"}, {"الكتاب", "الكتاب"}, {"أكل", "أكل"}, {"اسم", "اسم"},
      {"امرأة", "امرأة"},   {"كتب", "كتب"},
  };
  for (const auto& [in, out] : cases) EXPECT_EQ(ImperativeToPresent(in), out) << in;
}

TEST(TranslateHeadword, SameArabicRoot) {
  EXPECT_TRUE(SameArabicRoot("كتابة", "اكتب"));
  EXPECT_TRUE(SameArabicRoot("يكتب", "كتاب"));
  EXPECT_TRUE(SameArabicRoot("هادئة", "هادئ"));
  EXPECT_TRUE(SameArabicRoot("هدوء", "هادئ"));
  EXPECT_TRUE(SameArabicRoot("مكتبة", "كتب"));
  EXPECT_TRUE(SameArabicRoot("الطلاب", "طالب"));
  EXPECT_FALSE(SameArabicRoot("ضفة", "بنك"));
  EXPECT_FALSE(SameArabicRoot("بيت", "منزل"));
  EXPECT_FALSE(SameArabicRoot("قلم", "كتاب"));
}

TEST(TranslateHeadword, DictionaryHeadlineFromTheAi) {
  EXPECT_EQ(DictionaryHeadline("الكتابة", "ar"), "كتابة");
  EXPECT_EQ(DictionaryHeadline(" كَتَبَ ", "ar"), "كتب");
  EXPECT_EQ(DictionaryHeadline("write", "en"), "write");
  EXPECT_EQ(DictionaryHeadline("to write", "en"), "write");
  EXPECT_EQ(DictionaryHeadline("ice cream", "en"), "ice cream");
  EXPECT_EQ(DictionaryHeadline("This is a whole sentence.", "en"), "");
  EXPECT_EQ(DictionaryHeadline("one two three four", "en"), "");
  EXPECT_EQ(DictionaryHeadline("<b>x</b>", "en"), "");
  EXPECT_EQ(DictionaryHeadline("", "ar"), "");
  EXPECT_EQ(DictionaryHeadline(std::string(80, 'a'), "en"), "");
  EXPECT_EQ(DictionaryHeadline("écrire", "fr"), "écrire");
}

TEST(TranslateHeadword, OtherLanguages) {
  HeadwordInput in;
  in.from = "en";
  in.to = "fr";
  in.word = "write";
  in.alone = "écrire";
  in.context = "écrit";
  Headword h = ChooseHeadword(in);
  EXPECT_EQ(h.headline, "écrire");
  EXPECT_EQ(h.alternatives, std::vector<std::string>{"écrit"});
  in.context = "rédiger";
  h = ChooseHeadword(in);
  EXPECT_EQ(h.headline, "rédiger");
  EXPECT_EQ(h.alternatives, std::vector<std::string>{"écrire"});
}

}  // namespace
}  // namespace veyra::translate
