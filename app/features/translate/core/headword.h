// The word card's headline (TRN-006, 0.2.9): the dictionary meaning of the selected word on its own, in its base
// form, not the inflected form it takes in the translated sentence. CEF-free, unit tested
// (tests/unit/translate_headword_test.cc).
//
// The engine gives two things for a word in a sentence: its translation alone (the dictionary sense, though in an
// arbitrary form: "write" -> the imperative "اكتب") and the words it was aligned to in the translated sentence (the
// sense the sentence means, in the sentence's form: "write" -> "والكتابة" = "and the writing"; "your understanding"
// -> "فهمك"; "Quiet" -> the feminine definite "الهادئة"). The headline is
//   - Arabic target: the word's base form, masculine singular indefinite, without the conjunctions و/ف, the
//     prepositions ب/ل/ك, the article ال or a pronoun suffix (stripped only where the English sentence calls for them
//     or the translation alone shows the bare form). A bare-verb imperative becomes the present tense ("اكتب" ->
//     "يكتب") when the English uses the word as a verb (after "to", "can", "will"...).
//   - English target: the gloss without function words ("and the writing" -> "writing", "your understanding" ->
//     "understanding", "wrote it" -> "wrote").
// The sentence only picks the sense: if its form shares the root (Arabic) or the stem (English) with the word
// alone, the word alone (in base form) is the headline and the sentence's form an alternative when it differs by
// more than gender or number; if it is another word altogether (a different sense: "bank" of a river), the
// sentence's word (in base form) is the headline and the word alone the alternative.
//
// Arabic source: the selected word loses its proclitics before it is translated alone (StripArabicProclitics:
// "والكتابة" -> "كتابة"), so the engine sees the dictionary word.
//
// The AI engine returns the dictionary form and part of speech itself (core/ai_prompt.h); DictionaryHeadline only
// cleans what it returns.
//
// Covers: TRN-006

#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace veyra::translate {

struct HeadwordInput {
  std::string from, to;     // language codes
  std::string word;         // the selected words, in the source language
  std::string before;       // the source text before the selection (same sentence)
  std::string after;
  std::string alone;        // the engine's translation of the word alone
  std::string stripped;     // Arabic source: the translation of StripArabicProclitics(word), if it differs
  std::string context;      // the selection's meaning in the translated sentence (ContextMeaning)
};

struct Headword {
  std::string headline;
  std::vector<std::string> alternatives;  // at most 2, none equal to the headline
};

Headword ChooseHeadword(const HeadwordInput& in);

// Arabic: the word without leading و/ف + ب/ل/ك + ال when the article is part of it ("والكتابة" -> "كتابة",
// "للطلاب" -> "طلاب"); a stem keeps at least 3 letters ("والد", "بالغ" stay). Anything else is returned unchanged.
std::string StripArabicProclitics(std::string_view word);

// English gloss without leading articles, conjunctions, prepositions, possessives and a trailing object pronoun.
std::string CleanEnglishGloss(std::string_view gloss);

// The two Arabic words share their root consonants (long vowels, hamza seats, ta marbuta and diacritics ignored).
bool SameArabicRoot(std::string_view a, std::string_view b);

// A bare-ا imperative ("اكتب", "استخدم") as the present tense ("يكتب", "يستخدم"); anything else unchanged.
std::string ImperativeToPresent(std::string_view word);

// The AI engine's dictionary form, trimmed and checked (one to three words, no sentence punctuation); "" if unusable.
std::string DictionaryHeadline(std::string_view dictionary, std::string_view to);

}  // namespace veyra::translate
