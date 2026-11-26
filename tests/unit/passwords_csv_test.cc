// Covers: PWD-005 (CSV import of Chrome / Firefox / Bitwarden / 1Password / Safari exports, export round trip)

#include "app/features/passwords/core/csv.h"

#include <string>
#include <vector>

#include "tests/gtest/include/gtest/gtest.h"

using namespace veyra::passwords;

TEST(PasswordsCsv, ParseQuotingAndLineBreaks) {
  const auto rows = ParseCsv("\xEF\xBB\xBF" "a,b,c\r\n\"x,1\",\"he said \"\"hi\"\"\",\"two\nlines\"\n\n,,\nlast,row");
  ASSERT_EQ(rows.size(), 4u);
  EXPECT_EQ(rows[0], (std::vector<std::string>{"a", "b", "c"}));
  EXPECT_EQ(rows[1], (std::vector<std::string>{"x,1", "he said \"hi\"", "two\nlines"}));
  EXPECT_EQ(rows[2], (std::vector<std::string>{"", "", ""}));
  EXPECT_EQ(rows[3], (std::vector<std::string>{"last", "row"}));
}

TEST(PasswordsCsv, Chrome) {
  const CsvImport r = ImportCsv(
      "name,url,username,password,note\n"
      "example.com,https://example.com/login,alice,pa$$word,my note\n"
      "x,https://login.example.org:8443/,bob,\"p,w\"\"1\",\n"
      "bad,chrome://settings,carol,pw,\n"
      "nopw,https://a.example,dave,,\n");
  EXPECT_EQ(r.format, CsvFormat::kChrome);
  ASSERT_EQ(r.logins.size(), 2u);
  EXPECT_EQ(r.logins[0].origin, "https://example.com");
  EXPECT_EQ(r.logins[0].username, "alice");
  EXPECT_EQ(r.logins[0].password, "pa$$word");
  EXPECT_EQ(r.logins[0].notes, "my note");
  EXPECT_EQ(r.logins[1].origin, "https://login.example.org:8443");
  EXPECT_EQ(r.logins[1].password, "p,w\"1");
  EXPECT_EQ(r.failed, 2);
}

TEST(PasswordsCsv, Firefox) {
  const CsvImport r = ImportCsv(
      "\"url\",\"username\",\"password\",\"httpRealm\",\"formActionOrigin\",\"guid\",\"timeCreated\","
      "\"timeLastUsed\",\"timePasswordChanged\"\r\n"
      "\"https://www.mozilla.org\",\"fox\",\"s3cret\",,\"https://www.mozilla.org\",\"{1}\",\"1\",\"2\",\"3\"\r\n");
  EXPECT_EQ(r.format, CsvFormat::kFirefox);
  ASSERT_EQ(r.logins.size(), 1u);
  EXPECT_EQ(r.logins[0].origin, "https://www.mozilla.org");
  EXPECT_EQ(r.logins[0].username, "fox");
}

TEST(PasswordsCsv, Bitwarden) {
  const CsvImport r = ImportCsv(
      "folder,favorite,type,name,notes,fields,reprompt,login_uri,login_username,login_password,login_totp\n"
      ",1,login,Site,a note,,0,https://bw.example/path,warden,Bw-pass-1,\n"
      ",,note,Secure note,text,,0,,,,\n");
  EXPECT_EQ(r.format, CsvFormat::kBitwarden);
  ASSERT_EQ(r.logins.size(), 1u);  // The secure note is not a login (and not a failure).
  EXPECT_EQ(r.logins[0].origin, "https://bw.example");
  EXPECT_EQ(r.logins[0].username, "warden");
  EXPECT_EQ(r.logins[0].password, "Bw-pass-1");
  EXPECT_EQ(r.logins[0].notes, "a note");
  EXPECT_EQ(r.failed, 0);
}

TEST(PasswordsCsv, OnePasswordAndSafari) {
  const CsvImport one = ImportCsv(
      "Title,Url,Username,Password,OTPAuth,Favorite,Archived,Tags,Notes\n"
      "Shop,shop.example,me@mail.example,1p-Pass,,false,false,,n\n");
  EXPECT_EQ(one.format, CsvFormat::kOnePassword);
  ASSERT_EQ(one.logins.size(), 1u);
  EXPECT_EQ(one.logins[0].origin, "https://shop.example");  // A bare host is taken as https.
  const CsvImport safari = ImportCsv("Title,URL,Username,Password,Notes,OTPAuth\nA,https://a.example/,u,p,,\n");
  EXPECT_EQ(safari.format, CsvFormat::kSafari);
  ASSERT_EQ(safari.logins.size(), 1u);
}

TEST(PasswordsCsv, GenericAndUnknown) {
  const CsvImport g = ImportCsv("Website,Login,Pass\nhttps://g.example,u,p\n");
  EXPECT_EQ(g.format, CsvFormat::kGeneric);
  ASSERT_EQ(g.logins.size(), 1u);
  EXPECT_EQ(g.logins[0].username, "u");
  const CsvImport u = ImportCsv("a,b\n1,2\n");
  EXPECT_EQ(u.format, CsvFormat::kUnknown);
  EXPECT_TRUE(u.logins.empty());
  EXPECT_EQ(ImportCsv("").format, CsvFormat::kUnknown);
}

TEST(PasswordsCsv, ExportRoundTrip) {
  const std::vector<CsvLogin> logins = {
      {"https://example.com", "alice", "plain", ""},
      {"https://a.example:8443", "bob, jr", "q\"uote", "line1\nline2"},
      {"http://127.0.0.1:5", "", " lead and trail ", "=SUM(A1)"},
      {"https://b.example", "\xC3\xA9milie", "=cmd|' /C calc'!A0", "comma,\r\nCRLF"},
  };
  const std::string csv = ExportCsv(logins);
  EXPECT_EQ(csv.rfind("name,url,username,password,note\r\n", 0), 0u);
  EXPECT_NE(csv.find("\"bob, jr\""), std::string::npos);
  const CsvImport back = ImportCsv(csv);
  EXPECT_EQ(back.format, CsvFormat::kChrome);
  ASSERT_EQ(back.logins.size(), logins.size());
  for (size_t i = 0; i < logins.size(); ++i) {
    EXPECT_EQ(back.logins[i].origin, logins[i].origin) << i;
    EXPECT_EQ(back.logins[i].username, logins[i].username) << i;
    EXPECT_EQ(back.logins[i].password, logins[i].password) << i;  // Never altered.
    EXPECT_EQ(back.logins[i].notes, logins[i].notes) << i;
  }
}
