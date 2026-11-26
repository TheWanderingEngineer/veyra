#include "app/features/passwords/core/csv.h"

#include <initializer_list>
#include <optional>

#include "app/features/passwords/core/origin_match.h"

namespace veyra::passwords {
namespace {

std::string Lower(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (char c : s) out.push_back((c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c);
  // Trim spaces.
  while (!out.empty() && out.back() == ' ') out.pop_back();
  size_t start = 0;
  while (start < out.size() && out[start] == ' ') ++start;
  return out.substr(start);
}

int Find(const std::vector<std::string>& header, std::initializer_list<std::string_view> names) {
  for (std::string_view name : names) {
    for (size_t i = 0; i < header.size(); ++i) {
      if (header[i] == name) return static_cast<int>(i);
    }
  }
  return -1;
}

bool Has(const std::vector<std::string>& header, std::string_view name) {
  return Find(header, {name}) >= 0;
}

std::string Field(const std::vector<std::string>& row, int index) {
  return index >= 0 && static_cast<size_t>(index) < row.size() ? row[index] : std::string();
}

bool NeedsQuotes(const std::string& s) {
  if (s.empty()) return false;
  if (s.front() == ' ' || s.back() == ' ' || s.front() == '\t' || s.back() == '\t') return true;
  return s.find_first_of(",\"\r\n") != std::string::npos;
}

void AppendField(std::string& out, const std::string& s) {
  if (!NeedsQuotes(s)) {
    out += s;
    return;
  }
  out.push_back('"');
  for (char c : s) {
    if (c == '"') out.push_back('"');
    out.push_back(c);
  }
  out.push_back('"');
}

}  // namespace

std::vector<std::vector<std::string>> ParseCsv(std::string_view text) {
  if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
      static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF) {
    text.remove_prefix(3);
  }
  std::vector<std::vector<std::string>> rows;
  std::vector<std::string> row;
  std::string field;
  bool quoted = false;
  bool fresh = true;     // Nothing read yet for the current field (a quote may open it).
  bool row_has = false;  // Anything read on the current line.
  auto end_field = [&] {
    row.push_back(std::move(field));
    field.clear();
    fresh = true;
  };
  auto end_row = [&] {
    if (row_has) end_field();
    const bool blank = row.size() == 1 && row[0].empty();
    if (!row.empty() && !blank) rows.push_back(std::move(row));
    row.clear();
    field.clear();
    fresh = true;
    row_has = false;
  };
  for (size_t i = 0; i < text.size(); ++i) {
    const char c = text[i];
    if (quoted) {
      if (c == '"') {
        if (i + 1 < text.size() && text[i + 1] == '"') {
          field.push_back('"');
          ++i;
        } else {
          quoted = false;
        }
      } else {
        field.push_back(c);
      }
      continue;
    }
    if (c == '"' && fresh) {
      quoted = true;
      fresh = false;
      row_has = true;
    } else if (c == ',') {
      end_field();
      row_has = true;
    } else if (c == '\r' || c == '\n') {
      if (c == '\r' && i + 1 < text.size() && text[i + 1] == '\n') ++i;
      end_row();
    } else {
      field.push_back(c);
      fresh = false;
      row_has = true;
    }
  }
  end_row();
  return rows;
}

const char* CsvFormatName(CsvFormat format) {
  switch (format) {
    case CsvFormat::kChrome: return "chrome";
    case CsvFormat::kFirefox: return "firefox";
    case CsvFormat::kBitwarden: return "bitwarden";
    case CsvFormat::kOnePassword: return "1password";
    case CsvFormat::kSafari: return "safari";
    case CsvFormat::kGeneric: return "generic";
    default: return "unknown";
  }
}

CsvImport ImportCsv(std::string_view text) {
  CsvImport out;
  std::vector<std::vector<std::string>> rows = ParseCsv(text);
  if (rows.empty()) return out;
  std::vector<std::string> header;
  for (const std::string& h : rows[0]) header.push_back(Lower(h));

  int url = Find(header, {"url", "login_uri", "uri", "website", "web site", "login url", "origin",
                          "hostname", "address"});
  int user = Find(header, {"username", "login_username", "user name", "login", "user", "email",
                           "e-mail"});
  int pass = Find(header, {"password", "login_password", "pass"});
  int notes = Find(header, {"note", "notes", "comment", "comments", "extra"});
  const int type = Find(header, {"type"});
  if (url < 0 || pass < 0) return out;

  if (Has(header, "login_uri")) {
    out.format = CsvFormat::kBitwarden;
  } else if (Has(header, "httprealm") || Has(header, "formactionorigin")) {
    out.format = CsvFormat::kFirefox;
  } else if (Has(header, "otpauth") && (Has(header, "archived") || Has(header, "tags"))) {
    out.format = CsvFormat::kOnePassword;
  } else if (Has(header, "otpauth") && Has(header, "title")) {
    out.format = CsvFormat::kSafari;
  } else if (Has(header, "name") && Has(header, "url") && Has(header, "note") && header.size() <= 6) {
    out.format = CsvFormat::kChrome;
  } else {
    out.format = CsvFormat::kGeneric;
  }

  for (size_t r = 1; r < rows.size(); ++r) {
    const std::vector<std::string>& row = rows[r];
    if (out.format == CsvFormat::kBitwarden && type >= 0) {
      const std::string t = Lower(Field(row, type));
      if (!t.empty() && t != "login") continue;  // Notes, cards, identities: not passwords.
    }
    CsvLogin login;
    const std::string address = Field(row, url);
    login.password = Field(row, pass);
    std::optional<std::string> origin = WebOriginOfUrl(address);
    if (!origin) {
      // A bare host ("example.com") is accepted as https; other schemes are not web logins.
      if (!address.empty() && address.find("://") == std::string::npos) {
        origin = OriginFromUserInput(address);
      }
    }
    if (!origin || login.password.empty() || login.password.size() > 1024) {
      ++out.failed;
      continue;
    }
    login.origin = *origin;
    login.username = Field(row, user);
    login.notes = Field(row, notes);
    if (login.username.size() > 1024) {
      ++out.failed;
      continue;
    }
    if (login.notes.size() > 4096) login.notes.resize(4096);
    out.logins.push_back(std::move(login));
  }
  return out;
}

std::string ExportCsv(const std::vector<CsvLogin>& logins) {
  std::string out = "name,url,username,password,note\r\n";
  for (const CsvLogin& l : logins) {
    AppendField(out, OriginHost(l.origin));
    out.push_back(',');
    AppendField(out, l.origin);
    out.push_back(',');
    AppendField(out, l.username);
    out.push_back(',');
    AppendField(out, l.password);
    out.push_back(',');
    AppendField(out, l.notes);
    out += "\r\n";
  }
  return out;
}

}  // namespace veyra::passwords
