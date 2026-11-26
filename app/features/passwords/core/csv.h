// CSV password import and export (PWD-005). No CEF dependency (unit tested:
// tests/unit/passwords_csv_test.cc).
//
// Import reads RFC 4180 CSV (quoted fields, doubled quotes, CR/LF/CRLF, line breaks inside quotes,
// a UTF-8 byte order mark) and finds the columns from the header row, case-insensitively:
//   Chrome / Edge   name,url,username,password,note
//   Firefox         url,username,password,httpRealm,formActionOrigin,guid,timeCreated,...
//   Bitwarden       folder,favorite,type,name,notes,fields,reprompt,login_uri,login_username,
//                   login_password,login_totp   (only rows of type "login")
//   1Password       Title,Url,Username,Password,OTPAuth,Favorite,Archived,Tags,Notes
//   Safari          Title,URL,Username,Password,Notes,OTPAuth
//   generic         any header with a URL-like column (url, uri, website, login_uri, origin) and a
//                   password column.
// Rows without a web address (http/https) or without a password are counted as failed.
//
// Export writes the Chrome format (name,url,username,password,note), every field quoted when it
// holds a comma, quote, line break or leading/trailing space; values are never altered (a password
// that starts with "=" stays as it is), so an export imports back unchanged.

#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace veyra::passwords {

// Splits CSV text into rows of fields. Empty lines are skipped.
std::vector<std::vector<std::string>> ParseCsv(std::string_view text);

enum class CsvFormat { kChrome, kFirefox, kBitwarden, kOnePassword, kSafari, kGeneric, kUnknown };
const char* CsvFormatName(CsvFormat format);

struct CsvLogin {
  std::string origin;  // Normalized (origin_match.h).
  std::string username;
  std::string password;
  std::string notes;
};

struct CsvImport {
  CsvFormat format = CsvFormat::kUnknown;
  std::vector<CsvLogin> logins;
  int failed = 0;  // Rows that could not be used.
};

// kUnknown with no logins if the header is not recognized.
CsvImport ImportCsv(std::string_view text);

std::string ExportCsv(const std::vector<CsvLogin>& logins);

}  // namespace veyra::passwords
