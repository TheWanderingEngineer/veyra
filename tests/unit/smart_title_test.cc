// Shorter tab titles (app/core/tabs/smart_title.h) on real-world titles.
// Covers: TAB-018

#include "app/core/tabs/smart_title.h"

#include <string>

#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::tabs {
namespace {

struct Case {
  const char* title;
  const char* url;
  const char* expected;
  bool search = false;
};

size_t CodePoints(const std::string& s) {
  size_t n = 0;
  for (unsigned char c : s) n += (c & 0xC0) != 0x80 ? 1 : 0;
  return n;
}

void Check(const Case& c) {
  const SmartTitle t = ShortenTitle(c.title, c.url);
  EXPECT_EQ(t.text, c.expected) << "title: " << c.title << "  url: " << c.url;
  EXPECT_EQ(t.search, c.search) << c.title;
  EXPECT_EQ(t.changed, std::string(c.expected) != c.title) << c.title;
  EXPECT_LE(CodePoints(t.text), kSmartTitleMax) << c.title;
}

TEST(SmartTitle, YouTube) {
  const Case cases[] = {
      {"(236) Lo-fi beats to relax/study to - YouTube", "https://www.youtube.com/watch?v=jfKfPfyJRdk",
       "Lo-fi beats to relax/study to"},
      {"(12) YouTube", "https://www.youtube.com/", "YouTube"},
      {"YouTube", "https://www.youtube.com/", "YouTube"},
      {"Rick Astley - Never Gonna Give You Up (Official Music Video) - YouTube",
       "https://www.youtube.com/watch?v=dQw4w9WgXcQ", "Rick Astley - Never Gonna Give You Up"},
      {"▶ How CPUs work - YouTube", "https://www.youtube.com/watch?v=abc", "How CPUs work"},
      {"cats - YouTube", "https://www.youtube.com/results?search_query=funny+cats", "funny cats", true},
      {"Subscriptions - YouTube", "https://www.youtube.com/feed/subscriptions", "Subscriptions"},
      {"🔴 LIVE: Lofi Girl radio 📚 - YouTube", "https://www.youtube.com/watch?v=x", "LIVE: Lofi Girl radio"},
  };
  for (const Case& c : cases) Check(c);
}

TEST(SmartTitle, Medium) {
  const Case cases[] = {
      {"The Future of Browsers | by Jane Doe | Medium", "https://medium.com/@jane/the-future-of-browsers-123",
       "The Future of Browsers"},
      {"Medium", "https://medium.com/", "Medium"},
      {"Why We Moved to Rust | by Sam Lee | Better Programming", "https://betterprogramming.pub/why-rust-1",
       "Why We Moved to Rust"},
      {"Understanding Svelte 5 runes | by Ana | Medium", "https://blog.example.dev/understanding-runes",
       "Understanding Svelte 5 runes"},
  };
  for (const Case& c : cases) Check(c);
}

TEST(SmartTitle, GitHub) {
  const Case cases[] = {
      {"GitHub - torvalds/linux: Linux kernel source tree", "https://github.com/torvalds/linux",
       "torvalds/linux: Linux kernel source tree"},
      {"GitHub - sveltejs/svelte: web development for the rest of us", "https://github.com/sveltejs/svelte",
       "sveltejs/svelte"},
      {"Fix crash on startup · Issue #123 · owner/repo · GitHub", "https://github.com/owner/repo/issues/123",
       "Fix crash on startup · Issue #123"},
      {"Add dark mode by alice · Pull Request #45 · owner/repo · GitHub", "https://github.com/owner/repo/pull/45",
       "Add dark mode by alice"},
      {"GitHub: Let’s build from here · GitHub", "https://github.com/", "GitHub"},
      {"Notifications", "https://github.com/notifications", "Notifications"},
      {"Releases · chromiumembedded/cef · GitHub", "https://github.com/chromiumembedded/cef/releases",
       "Releases · chromiumembedded/cef"},
  };
  for (const Case& c : cases) Check(c);
}

TEST(SmartTitle, GoogleApps) {
  const Case cases[] = {
      {"Project plan - Google Docs", "https://docs.google.com/document/d/abc/edit", "Project plan"},
      {"Budget 2027 - Google Sheets", "https://docs.google.com/spreadsheets/d/abc/edit", "Budget 2027"},
      {"Team offsite - Google Slides", "https://docs.google.com/presentation/d/abc/edit", "Team offsite"},
      {"Inbox (3) - someone@gmail.com - Gmail", "https://mail.google.com/mail/u/0/#inbox", "Inbox"},
      {"My Drive - Google Drive", "https://drive.google.com/drive/my-drive", "My Drive"},
      {"Google", "https://www.google.com/", "Google"},
  };
  for (const Case& c : cases) Check(c);
}

TEST(SmartTitle, SearchPages) {
  const Case cases[] = {
      {"medium - Brave Search", "https://search.brave.com/search?q=medium&source=web", "medium", true},
      {"svelte runes - Google Search", "https://www.google.com/search?q=svelte+runes&hl=en", "svelte runes", true},
      {"rust async at DuckDuckGo", "https://duckduckgo.com/?q=rust+async&ia=web", "rust async", true},
      {"cef chrome runtime - Search", "https://www.bing.com/search?q=cef%20chrome%20runtime", "cef chrome runtime",
       true},
      {"Startpage Search Results", "https://www.startpage.com/sp/search?query=privacy+browser", "privacy browser", true},
      {"weather - Ecosia", "https://www.ecosia.org/search?q=weather", "weather", true},
      {"الطقس في القاهرة - بحث Google", "https://www.google.com/search?q=%D8%A7%D9%84%D8%B7%D9%82%D8%B3",
       "الطقس", true},
      {"kagi", "https://kagi.com/search?q=how+to+make+a+really+long+search+query+that+keeps+going",
       "how to make a really long search query…", true},
  };
  for (const Case& c : cases) Check(c);
}

TEST(SmartTitle, Wikipedia) {
  const Case cases[] = {
      {"Albert Einstein - Wikipedia", "https://en.wikipedia.org/wiki/Albert_Einstein", "Albert Einstein"},
      {"Wikipedia, the free encyclopedia", "https://en.wikipedia.org/wiki/Main_Page",
       "Wikipedia, the free encyclopedia"},
      {"ألبرت أينشتاين - ويكيبيديا", "https://ar.wikipedia.org/wiki/%D8%A3", "ألبرت أينشتاين"},
      {"List of programming languages - Wikipedia", "https://en.wikipedia.org/wiki/List_of_programming_languages",
       "List of programming languages"},
      {"Chromium (web browser) — Wikipédia", "https://fr.wikipedia.org/wiki/Chromium", "Chromium (web browser)"},
  };
  for (const Case& c : cases) Check(c);
}

TEST(SmartTitle, News) {
  const Case cases[] = {
      {"Scientists discover a new species in the Amazon rainforest | CNN", "https://edition.cnn.com/2026/12/01/x",
       "Scientists discover a new species…"},
      {"Markets rally as inflation cools - BBC News", "https://www.bbc.com/news/business-1", "Markets rally as inflation cools"},
      {"The best laptops of 2026 | The Verge", "https://www.theverge.com/laptops", "The best laptops of 2026"},
      {"Opinion | Why cities need more trees - The New York Times", "https://www.nytimes.com/2026/12/01/opinion/x",
       "Opinion | Why cities need more trees"},
      {"Apple unveils new chips (and a surprise) — The Guardian", "https://www.theguardian.com/tech/x",
       "Apple unveils new chips (and a surprise)"},
      {"Breaking: Major storm hits the coast!!! | Local News 24", "https://localnews24.example/storm",
       "Breaking: Major storm hits the coast!"},
      {"Ars Technica", "https://arstechnica.com/", "Ars Technica"},
  };
  for (const Case& c : cases) Check(c);
}

TEST(SmartTitle, ArabicSites) {
  const Case cases[] = {
      {"عاجل: انطلاق القمة العربية في الرياض | الجزيرة نت", "https://www.aljazeera.net/news/2026/12/1/x",
       "عاجل: انطلاق القمة العربية في الرياض"},
      {"الأخبار - العربية", "https://www.alarabiya.net/news", "الأخبار"},
      {"أسعار الذهب اليوم في مصر - اليوم السابع", "https://www.youm7.com/story/2026/12/1/x",
       "أسعار الذهب اليوم في مصر"},
      {"كيف تتعلم البرمجة من الصفر خطوة بخطوة دليل شامل للمبتدئين - موضوع", "https://mawdoo3.com/x",
       "كيف تتعلم البرمجة من الصفر خطوة بخطوة…"},
      {"(5) الرئيسية / X", "https://x.com/home", "الرئيسية"},
      {"BBC News عربي", "https://www.bbc.com/arabic", "BBC News عربي"},
      {"اقتصاد - BBC News عربي", "https://www.bbc.com/arabic/business", "اقتصاد"},
  };
  for (const Case& c : cases) Check(c);
}

TEST(SmartTitle, CountersAndClutter) {
  const Case cases[] = {
      {"(1) Slack | general | Acme", "https://app.slack.com/client/T1/C1", "general | Acme"},
      {"[3] Chat", "https://chat.example.org/", "Chat"},
      {"(99+) Facebook", "https://www.facebook.com/", "Facebook"},
      {"Inbox (1,234) - Outlook", "https://outlook.live.com/mail/0/", "Inbox"},
      {"✨✨✨ New release notes ✨✨✨", "https://example.org/notes", "New release notes"},
      {"I ❤️❤️❤️ this song", "https://example.org/song", "I ❤️ this song"},
      {"   Lots    of   spaces   ", "https://example.org/spaces", "Lots of spaces"},
      {"Wait what???", "https://example.org/what", "Wait what?"},
      {"• Notion – Weekly notes", "https://www.notion.so/Weekly-notes-1", "Weekly notes"},
  };
  for (const Case& c : cases) Check(c);
}

TEST(SmartTitle, LongTitles) {
  const Case cases[] = {
      {"How to Build a Browser: A Complete Guide for Beginners in 2026", "https://blog.example.com/how-to",
       "How to Build a Browser"},
      {"A very long title without any separators that just keeps on going forever and ever",
       "https://example.org/long", "A very long title without any…"},
      {"Supercalifragilisticexpialidociouswordthatneverendsanywhereatall", "https://example.org/word",
       "Supercalifragilisticexpialidociouswordt…"},
      {"Never Gonna Give You Up but it is the extended remix [10 hours]", "https://example.org/remix",
       "Never Gonna Give You Up but it…"},
      {"Short and fine", "https://example.org/short", "Short and fine"},
      {"Exactly forty characters long title here", "https://example.org/40", "Exactly forty characters long title here"},
  };
  for (const Case& c : cases) Check(c);
}

// The owner's tab (0.3.1): a place list kept "Unayzah, Al-Qassim, Saudi Arabia…". Places keep their first name and
// what the page is about; a headline with commas is not a place list; long sentences end at a clause.
TEST(SmartTitle, PlacesAndSentences) {
  const Case cases[] = {
      {"Unayzah, Al-Qassim, Saudi Arabia Weather Forecast | AccuWeather",
       "https://www.accuweather.com/en/sa/unayzah/1-299893_1_al/weather-forecast/1-299893_1_al",
       "Unayzah Weather Forecast"},
      {"Unayzah, Al-Qassim, Saudi Arabia 10-Day Weather Forecast - The Weather Channel | Weather.com",
       "https://weather.com/weather/tenday/l/x", "Unayzah 10-Day Weather Forecast"},
      {"Weather for Unayzah, Al Qassim, Saudi Arabia", "https://www.timeanddate.com/weather/saudi-arabia/unayzah",
       "Weather for Unayzah, Al Qassim"},
      {"Paris, Île-de-France, France Hourly Weather | AccuWeather", "https://www.accuweather.com/en/fr/paris/x",
       "Paris Hourly Weather"},
      {"Trump, Putin, Xi meet in Beijing to discuss trade and tariffs today", "https://news.example.org/a",
       "Trump, Putin, Xi meet in Beijing…"},
      {"After a long night of talks, leaders agreed on a new climate deal in Dubai", "https://news.example.org/b",
       "After a long night of talks…"},
      {"Riyadh, Saudi Arabia", "https://example.org/place", "Riyadh, Saudi Arabia"},
  };
  for (const Case& c : cases) Check(c);
}

TEST(SmartTitle, LeavesAloneWhatItShould) {
  const Case cases[] = {
      {"", "https://example.org/", ""},
      {"New Tab", "veyra://newtab/", "New Tab"},
      {"127.0.0.1:8080/page", "http://127.0.0.1:8080/page", "127.0.0.1:8080/page"},
      {"example.org/docs/a.pdf", "https://example.org/docs/a.pdf", "example.org/docs/a.pdf"},
      {"Settings", "veyra://settings/", "Settings"},
      {"Spider-Man: Far From Home", "https://example.org/film", "Spider-Man: Far From Home"},
      {"AC/DC - Back in Black", "https://example.org/acdc", "AC/DC - Back in Black"},
      {"2020 - 2024", "https://example.org/years", "2020 - 2024"},
      {"🎉", "https://example.org/party", "🎉"},
      {"Stack Overflow", "https://stackoverflow.com/", "Stack Overflow"},
  };
  for (const Case& c : cases) Check(c);
}

TEST(SmartTitle, DeveloperSites) {
  const Case cases[] = {
      {"javascript - How do I return the response from an asynchronous call? - Stack Overflow",
       "https://stackoverflow.com/questions/14220321/x", "javascript - How do I return…"},
      {"Array.prototype.map() - JavaScript | MDN", "https://developer.mozilla.org/en-US/docs/Web/x",
       "Array.prototype.map() - JavaScript"},
      {"svelte - npm", "https://www.npmjs.com/package/svelte", "svelte"},
      {"Show HN: I made a tiny browser | Hacker News", "https://news.ycombinator.com/item?id=1",
       "Show HN: I made a tiny browser"},
      {"r/programming", "https://www.reddit.com/r/programming/", "r/programming"},
      {"Reddit - Dive into anything", "https://www.reddit.com/", "Reddit"},
      {"What is the best browser? : r/browsers", "https://www.reddit.com/r/browsers/comments/x",
       "What is the best browser? : r/browsers"},
  };
  for (const Case& c : cases) Check(c);
}

TEST(SmartTitle, NeverLongerAndStable) {
  // Shortening a short title again changes nothing.
  for (const char* t : {"Albert Einstein", "medium", "Project plan", "How to Build a Browser"}) {
    const SmartTitle once = ShortenTitle(t, "https://example.org/x");
    EXPECT_EQ(once.text, t);
    EXPECT_FALSE(once.changed);
  }
  // Invalid UTF-8 never crashes and never grows the title.
  const std::string bad = "Bad \xff\xfe title \xe2\x82 - YouTube";
  const SmartTitle t = ShortenTitle(bad, "https://www.youtube.com/watch?v=1");
  EXPECT_LE(CodePoints(t.text), kSmartTitleMax);
  EXPECT_FALSE(t.text.empty());
}

}  // namespace
}  // namespace veyra::tabs
