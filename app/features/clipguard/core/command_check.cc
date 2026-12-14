// Clipboard command warning (SAFE-004): see command_check.h. Hand-written scanners (no std::regex: copied text is
// untrusted and can be several KB of base64; MSVC's recursive regex engine would be slow and could exhaust the
// stack).

#include "app/features/clipguard/core/command_check.h"

#include <algorithm>
#include <array>
#include <cstdint>

#include "app/core/tabs/tab_sleep.h"

namespace veyra::clipguard {
namespace {

constexpr size_t npos = std::string_view::npos;

bool IsAlpha(char c) { return c >= 'a' && c <= 'z'; }
bool IsDigit(char c) { return c >= '0' && c <= '9'; }
bool IsHex(char c) { return IsDigit(c) || (c >= 'a' && c <= 'f'); }
bool IsWordChar(char c) { return IsAlpha(c) || IsDigit(c) || c == '_'; }
bool IsB64(char c) { return IsAlpha(c) || IsDigit(c) || c == '+' || c == '/' || c == '='; }

bool Has(std::string_view s, std::string_view sub) { return s.find(sub) != npos; }

// |w| with no letter, digit or '_' right before or after it.
bool HasWord(std::string_view s, std::string_view w) {
  for (size_t p = s.find(w); p != npos; p = s.find(w, p + 1)) {
    const bool left = p == 0 || !IsWordChar(s[p - 1]);
    const bool right = p + w.size() >= s.size() || !IsWordChar(s[p + w.size()]);
    if (left && right) return true;
  }
  return false;
}

template <size_t N>
bool HasAnyWord(std::string_view s, const std::array<std::string_view, N>& words) {
  return std::any_of(words.begin(), words.end(), [&](std::string_view w) { return HasWord(s, w); });
}
template <size_t N>
bool HasAny(std::string_view s, const std::array<std::string_view, N>& subs) {
  return std::any_of(subs.begin(), subs.end(), [&](std::string_view w) { return Has(s, w); });
}
template <size_t N>
bool OneOf(std::string_view s, const std::array<std::string_view, N>& set) {
  return std::find(set.begin(), set.end(), s) != set.end();
}

// ---------------------------------------------------------------- preparing the text

struct Prepared {
  std::string s;  // lowercase (ASCII), invisible characters dropped, other spaces -> ' ', runs collapsed
  size_t command_lines = 0;
};

// Appends one character to |out| with the collapsing rules.
void Put(std::string& out, char c) {
  if (c == ' ') {
    if (out.empty() || out.back() == ' ' || out.back() == '\n') return;
  } else if (c == '\n') {
    while (!out.empty() && out.back() == ' ') out.pop_back();
    if (out.empty() || out.back() == '\n') return;
  } else if (c >= 'A' && c <= 'Z') {
    c = static_cast<char>(c - 'A' + 'a');
  }
  out.push_back(c);
}

bool IsCommentLine(std::string_view line) {
  return line.starts_with("#") || line.starts_with("::") || line.starts_with("rem ") || line == "rem" ||
         line.starts_with("//");
}

Prepared Prepare(std::string_view text) {
  Prepared p;
  std::string& out = p.s;
  out.reserve(std::min(text.size(), kScanBytes) + 4);
  for (size_t i = 0; i < text.size() && out.size() < kScanBytes; ++i) {
    const auto c = static_cast<unsigned char>(text[i]);
    const auto at = [&](size_t k) { return i + k < text.size() ? static_cast<unsigned char>(text[i + k]) : 0; };
    if (c == 0xC2 && (at(1) == 0xA0 || at(1) == 0xAD)) {  // no-break space -> ' ', soft hyphen dropped
      if (at(1) == 0xA0) Put(out, ' ');
      ++i;
      continue;
    }
    if (c == 0xE2 && at(1) == 0x80 && at(2) >= 0x80 && at(2) <= 0x8A) {  // en quad .. hair space
      Put(out, ' ');
      i += 2;
      continue;
    }
    if (c == 0xE2 && at(1) == 0x80 && (at(2) == 0xA8 || at(2) == 0xA9)) {  // line / paragraph separator
      Put(out, '\n');
      i += 2;
      continue;
    }
    if (c == 0xE2 && ((at(1) == 0x80 && at(2) == 0xAF) || (at(1) == 0x81 && at(2) == 0x9F))) {
      Put(out, ' ');
      i += 2;
      continue;
    }
    if (c == 0xE3 && at(1) == 0x80 && at(2) == 0x80) {  // ideographic space
      Put(out, ' ');
      i += 2;
      continue;
    }
    if ((c == 0xE2 && at(1) == 0x80 && at(2) >= 0x8B && at(2) <= 0x8F) ||  // zero width, LRM / RLM
        (c == 0xE2 && at(1) == 0x81 && at(2) >= 0xA0 && at(2) <= 0xA4) ||  // word joiner, invisible operators
        (c == 0xEF && at(1) == 0xBB && at(2) == 0xBF)) {                    // BOM
      i += 2;
      continue;
    }
    if (c == '\r' || c == '\n') {
      Put(out, '\n');
    } else if (c == '\t' || c == '\v' || c == '\f' || c == ' ') {
      Put(out, ' ');
    } else if (c == 0) {
      Put(out, ' ');
    } else {
      Put(out, static_cast<char>(c));
    }
  }
  while (!out.empty() && (out.back() == ' ' || out.back() == '\n')) out.pop_back();
  size_t pos = 0;
  while (pos < out.size()) {
    size_t end = out.find('\n', pos);
    if (end == npos) end = out.size();
    std::string_view line(out.data() + pos, end - pos);
    while (!line.empty() && line.front() == ' ') line.remove_prefix(1);
    if (!line.empty() && !IsCommentLine(line)) ++p.command_lines;
    pos = end + 1;
  }
  return p;
}

// Caret (cmd), backtick (PowerShell) and empty-quote ("") obfuscation removed: p^o^w^e^r^s^h^e^l^l -> powershell.
std::string Deobfuscate(std::string_view s) {
  std::string d;
  d.reserve(s.size());
  for (size_t i = 0; i < s.size(); ++i) {
    const char c = s[i];
    if (c == '^' || c == '`') continue;
    if (c == '"' && i + 1 < s.size() && s[i + 1] == '"') {
      ++i;
      continue;
    }
    d.push_back(c);
  }
  return d;
}

// ---------------------------------------------------------------- commands in the text

std::string_view Trim(std::string_view w) {
  while (!w.empty() && w.front() == ' ') w.remove_prefix(1);
  while (!w.empty() && w.back() == ' ') w.remove_suffix(1);
  return w;
}

// A word without the quotes, brackets and separators around it.
std::string_view CleanWord(std::string_view w) {
  while (!w.empty() && (w.front() == '(' || w.front() == '{' || w.front() == '"' || w.front() == '\'' ||
                        w.front() == '[' || w.front() == '@')) {
    w.remove_prefix(1);
  }
  while (!w.empty() && (w.back() == ')' || w.back() == '}' || w.back() == '"' || w.back() == '\'' ||
                        w.back() == ';' || w.back() == ',' || w.back() == ']')) {
    w.remove_suffix(1);
  }
  return w;
}

std::vector<std::string_view> Words(std::string_view s) {
  std::vector<std::string_view> out;
  size_t i = 0;
  while (i < s.size()) {
    while (i < s.size() && (s[i] == ' ' || s[i] == '\n')) ++i;
    size_t j = i;
    while (j < s.size() && s[j] != ' ' && s[j] != '\n') ++j;
    if (j > i) {
      std::string_view w = CleanWord(s.substr(i, j - i));
      if (!w.empty()) out.push_back(w);
    }
    i = j;
  }
  return out;
}

// The program name of a command word: no folder, no ".exe" (c:\windows\system32\cmd.exe -> cmd, /bin/bash -> bash).
std::string_view ProgramName(std::string_view w) {
  if (const size_t slash = w.find_last_of("/\\"); slash != npos) w.remove_prefix(slash + 1);
  if (w.ends_with(".exe")) w.remove_suffix(4);
  return w;
}

struct Command {
  std::string_view word;   // the command word (cleaned), e.g. "curl", "%w%%s%", "/tmp/x"
  std::string_view args;   // the rest of the segment
  bool piped = false;      // the segment follows a single '|'
};

// Splits |d| into simple commands at && || & ; | newlines, $( <( and the words "do" / "then" (cmd's for loops,
// shell ifs), skips prefixes that only change how the command runs (sudo, call, start, nohup, ...) and returns
// each command's first word (cmd /c is skipped too: |cmd_run|). Quotes are ignored on purpose: powershell -c
// "irm x | iex" is split too.
std::vector<Command> Commands(std::string_view d, bool* start_hidden, bool* cmd_run) {
  std::vector<Command> out;
  size_t seg_start = 0;
  bool piped = false;
  auto flush = [&](size_t end, bool next_piped) {
    std::string_view seg = Trim(d.substr(seg_start, end - seg_start));
    std::vector<std::string_view> words = Words(seg);
    size_t k = 0;
    while (k < words.size()) {
      const std::string_view w = words[k];
      if (w == "sudo" || w == "doas" || w == "nohup" || w == "exec" || w == "time" || w == "env" ||
          w == "command" || w == "call" || w == "then" || w == "do" || w == "else" || w == "&" || w == "." ||
          w == "!") {
        ++k;
        // sudo -E / env FOO=bar: their options and assignments.
        while (k < words.size() && (words[k].starts_with("-") || Has(words[k], "="))) ++k;
        continue;
      }
      // cmd /c <command>: the command it runs is the one that matters (cmd itself is noted as a launcher).
      if (ProgramName(w) == "cmd" && k + 1 < words.size() && words[k + 1].starts_with("/")) {
        *cmd_run = true;
        ++k;
        while (k < words.size() && words[k].starts_with("/")) ++k;
        continue;
      }
      if (w == "start") {
        ++k;
        while (k < words.size() && (words[k].starts_with("/") || words[k].empty())) {
          if (words[k] == "/min" || words[k] == "/b") *start_hidden = true;
          ++k;
        }
        continue;
      }
      break;
    }
    if (k < words.size()) {
      Command c;
      c.word = words[k];
      const size_t at = static_cast<size_t>(words[k].data() - d.data()) + words[k].size();
      c.args = at < end ? d.substr(at, end - at) : std::string_view();
      c.piped = piped;
      out.push_back(c);
    }
    piped = next_piped;
  };
  size_t i = 0;
  while (i < d.size()) {
    const char c = d[i];
    const char n = i + 1 < d.size() ? d[i + 1] : '\0';
    size_t sep = 0;
    bool next_piped = false;
    if ((c == '&' && n == '&') || (c == '|' && n == '|')) {
      sep = 2;
    } else if ((c == '$' || c == '<') && n == '(') {
      sep = 2;
    } else if (c == '&' || c == ';' || c == '\n') {
      sep = 1;
    } else if (c == '|') {
      sep = 1;
      next_piped = true;
    } else if (c == ' ' && (d.substr(i, 4) == " do " || d.substr(i, 6) == " then ")) {
      sep = 1;  // "do" / "then" itself is skipped as a prefix word
    }
    if (sep) {
      flush(i, next_piped);
      i += sep;
      seg_start = i;
      continue;
    }
    ++i;
  }
  flush(d.size(), false);
  return out;
}

constexpr std::array<std::string_view, 17> kInterpreters = {
    "bash", "sh", "zsh", "dash", "ksh", "fish", "python", "python3", "perl",
    "ruby", "node", "osascript", "iex", "invoke-expression", "powershell", "pwsh", "cmd"};
constexpr std::array<std::string_view, 7> kDownloadWords = {
    "curl", "wget", "iwr", "irm", "invoke-webrequest", "invoke-restmethod", "start-bitstransfer"};
constexpr std::array<std::string_view, 12> kDownloadParts = {
    "downloadstring", "downloadfile", "downloaddata", "net.webclient", "webclient)", "httpclient",
    "xmlhttp", "winhttp", "/dev/tcp/", "urlcache", "urllib.request", "openreadasync"};
constexpr std::array<std::string_view, 13> kWinTempParts = {
    "%tmp%", "%temp%", "$env:temp", "$env:tmp", "%appdata%", "%localappdata%", "$env:appdata",
    "$env:localappdata", "%public%", "$env:public", "%programdata%", "$env:programdata", "gettemppath"};
constexpr std::array<std::string_view, 5> kUnixTempDirs = {"/tmp/", "/var/tmp/", "/private/tmp/", "/users/shared/",
                                                           "/dev/shm/"};
// Keywords that, when they only appear once carets, backticks and empty quotes are removed, were hidden on purpose.
constexpr std::array<std::string_view, 16> kHiddenKeywords = {
    "powershell", "iex", "invoke-expression", "irm", "iwr", "invoke-webrequest", "invoke-restmethod", "curl",
    "mshta", "downloadstring", "net.webclient", "frombase64string", "start-process", "bitsadmin", "certutil",
    "hidden"};
// Environment variables whose %VAR:~n,m% substrings are everyday batch-file use (dates, times, the folder).
constexpr std::array<std::string_view, 5> kPlainSubstringVars = {"date", "time", "random", "cd", "errorlevel"};
// %VAR% names that are folders or programs, not a hidden command name.
constexpr std::array<std::string_view, 16> kKnownVars = {
    "tmp", "temp", "appdata", "localappdata", "public", "programdata", "userprofile", "systemroot", "windir",
    "comspec", "programfiles", "homedrive", "homepath", "cd", "systemdrive", "programfiles(x86)"};

bool IsVarName(std::string_view n) {
  if (n.empty() || !(IsAlpha(n[0]) || n[0] == '_')) return false;
  return std::all_of(n.begin(), n.end(), [](char c) { return IsWordChar(c) || c == '(' || c == ')'; });
}

// "%a%%b%", "%x%" or "%w%%s%.exe": a command word made only of %VAR% references. |hidden| when one is not a known
// folder / program variable (a command name assembled from variables, the ClickFix "call %w%%s%" trick).
bool IsVarCommand(std::string_view w, bool* hidden) {
  if (w.ends_with(".exe")) w.remove_suffix(4);
  if (w.size() < 3 || w[0] != '%') return false;
  *hidden = false;
  size_t i = 0;
  int count = 0;
  while (i < w.size()) {
    if (w[i] != '%') return false;
    const size_t close = w.find('%', i + 1);
    if (close == npos) return false;
    const std::string_view name = w.substr(i + 1, close - i - 1);
    if (!IsVarName(name)) return false;
    if (!OneOf(name, kKnownVars)) *hidden = true;
    ++count;
    i = close + 1;
  }
  return count > 0;
}

// A command word that runs a file: ./x, .\x, a temp folder path, $env:..., or a name ending in a program type.
bool IsFileRun(std::string_view w) {
  if (w.starts_with("./") || w.starts_with(".\\") || w.starts_with("~/") || w.starts_with("$env:") ||
      w.starts_with("$home")) {
    return true;
  }
  if (HasAny(w, kUnixTempDirs) && w.front() == '/') return true;
  if (w.front() == '%' && HasAny(w, kWinTempParts)) return true;
  for (std::string_view ext : {".exe", ".bat", ".cmd", ".vbs", ".vbe", ".js", ".jse", ".hta", ".ps1", ".msi",
                               ".scr", ".pif", ".sh", ".command"}) {
    if (w.ends_with(ext) && w.size() > ext.size()) {
      const std::string_view name = ProgramName(w);
      if (OneOf(name, kInterpreters) || name == "msiexec" || name == "rundll32" || name == "regsvr32" ||
          name == "mshta" || name == "wscript" || name == "cscript" || name == "conhost" || name == "forfiles" ||
          name == "certutil" || name == "bitsadmin" || name == "curl" || name == "wget" || name == "finger") {
        return false;  // a launcher, handled by name
      }
      return true;
    }
  }
  return false;
}

// ---------------------------------------------------------------- hosts

bool IsPrivateIpv4(const std::array<uint32_t, 4>& a) {
  return a[0] == 0 || a[0] == 10 || a[0] == 127 || (a[0] == 169 && a[1] == 254) || (a[0] == 192 && a[1] == 168) ||
         (a[0] == 172 && a[1] >= 16 && a[1] <= 31) || (a[0] == 100 && a[1] >= 64 && a[1] <= 127);
}

// Parses one dotted part: decimal, 0x hex or 0-leading octal. |odd| is set for hex and octal.
bool ParseIpPart(std::string_view p, uint64_t* v, bool* odd) {
  if (p.empty() || p.size() > 12) return false;
  uint64_t x = 0;
  if (p.size() > 2 && p[0] == '0' && p[1] == 'x') {
    for (char c : p.substr(2)) {
      if (!IsHex(c)) return false;
      x = x * 16 + static_cast<uint64_t>(IsDigit(c) ? c - '0' : c - 'a' + 10);
    }
    *odd = true;
  } else if (p.size() > 1 && p[0] == '0') {
    for (char c : p.substr(1)) {
      if (c < '0' || c > '7') return false;
      x = x * 8 + static_cast<uint64_t>(c - '0');
    }
    *odd = true;
  } else {
    for (char c : p) {
      if (!IsDigit(c)) return false;
      x = x * 10 + static_cast<uint64_t>(c - '0');
    }
  }
  *v = x;
  return true;
}

// Hosts written as numbers: a whole IPv4 address as one decimal / hex number (1441424588, 0x55ea64cc) or dotted
// with hex / octal parts (|numeric|, always a trick), and plain public dotted IPv4 addresses (|raw_ip|). Looked at
// after "//" and "@", and at the start of a word when "/", ":" or "?" follows (curl accepts 1441424588/138).
void ScanHosts(std::string_view d, bool* numeric, bool* raw_ip) {
  for (size_t i = 0; i < d.size(); ++i) {
    if (!IsDigit(d[i])) continue;
    const bool after_slashes = i >= 2 && d[i - 1] == '/' && d[i - 2] == '/';
    const char before = i ? d[i - 1] : ' ';
    const bool word_start = before == ' ' || before == '"' || before == '\'' || before == '(' || before == '=' ||
                            before == '\n' || before == '@';
    if (!after_slashes && !word_start) continue;
    size_t j = i;
    while (j < d.size() && (IsHex(d[j]) || d[j] == 'x' || d[j] == '.')) ++j;
    const std::string_view host = d.substr(i, j - i);
    const char delim = j < d.size() ? d[j] : '\0';
    const bool path_follows = delim == '/' || delim == ':' || delim == '?';
    if (!after_slashes && before != '@' && !path_follows) {
      i = j;
      continue;
    }
    std::vector<std::string_view> parts;
    size_t a = 0;
    while (a <= host.size()) {
      size_t b = host.find('.', a);
      if (b == npos) b = host.size();
      parts.push_back(host.substr(a, b - a));
      a = b + 1;
    }
    bool odd = false;
    bool ok = parts.size() <= 4;
    std::array<uint64_t, 4> v = {0, 0, 0, 0};
    for (size_t k = 0; ok && k < parts.size(); ++k) ok = ParseIpPart(parts[k], &v[k], &odd);
    if (ok) {
      if (parts.size() == 1) {
        // One number for the whole address: at least 1.0.0.0, and long enough not to be a port or a count.
        if (v[0] >= 16777216 && v[0] <= 0xFFFFFFFFull && (odd || host.size() >= 8)) *numeric = true;
      } else if (odd) {
        *numeric = true;
      } else if (parts.size() == 4 && v[0] <= 255 && v[1] <= 255 && v[2] <= 255 && v[3] <= 255) {
        const std::array<uint32_t, 4> q = {static_cast<uint32_t>(v[0]), static_cast<uint32_t>(v[1]),
                                           static_cast<uint32_t>(v[2]), static_cast<uint32_t>(v[3])};
        if (!IsPrivateIpv4(q)) *raw_ip = true;
      }
    }
    i = j;
  }
}

// ---------------------------------------------------------------- hallmarks

// A fake verification line: "# I am not a robot - reCAPTCHA Verification ID: 1234", "::Cloudflare check" and a
// check mark.
bool FakeVerification(std::string_view s) {
  constexpr std::array<std::string_view, 6> kAnywhere = {"not a robot",       "captcha",
                                                         "verification id",   "human verification",
                                                         "verify you are human", "i am human"};
  if (HasAny(s, kAnywhere)) return true;
  constexpr std::array<std::string_view, 8> kInComment = {
      "verification", "cloudflare", "robot", "security check", "\xE2\x9C\x85" /* check mark button */,
      "\xE2\x9C\x94" /* heavy check */, "\xE2\x9C\x93" /* check */, "\xE2\x98\x91" /* ballot box */};
  // Comments: " #" (PowerShell, shells), "::" and "rem" (cmd), at a line start or after a space / '&'.
  for (size_t i = 0; i < s.size(); ++i) {
    size_t body = npos;
    const bool line_start = i == 0 || s[i - 1] == '\n' || s[i - 1] == ' ' || s[i - 1] == '&';
    if (s[i] == '#' && line_start) {
      body = i + 1;
    } else if (s[i] == ':' && i + 1 < s.size() && s[i + 1] == ':' && line_start) {
      body = i + 2;
    } else if (line_start && s.substr(i, 4) == "rem ") {
      body = i + 4;
    }
    if (body == npos) continue;
    size_t end = s.find('\n', body);
    if (end == npos) end = s.size();
    if (HasAny(s.substr(body, end - body), kInComment)) return true;
  }
  return false;
}

// -EncodedCommand (any prefix PowerShell accepts: -e, -en, -enc, ..., or -ec) followed by long base64.
bool EncodedCommand(const std::vector<std::string_view>& words) {
  constexpr std::string_view kFull = "-encodedcommand";
  for (size_t k = 0; k + 1 < words.size(); ++k) {
    std::string_view w = words[k];
    if (w.starts_with("/")) w = w.substr(1);
    else if (w.starts_with("-")) w = w.substr(1);
    else continue;
    const bool flag = w == "ec" || (!w.empty() && w[0] == 'e' && kFull.substr(1, w.size()) == w);
    if (!flag) continue;
    const std::string_view next = words[k + 1];
    if (next.size() >= 40 && std::all_of(next.begin(), next.end(), IsB64)) return true;
  }
  return false;
}

// PowerShell window style hidden / minimized: -w h, -w hidden, -w 1, -win hid, -windowstyle minimized.
bool HiddenWindow(const std::vector<std::string_view>& words) {
  constexpr std::string_view kFull = "-windowstyle";
  for (size_t k = 0; k + 1 < words.size(); ++k) {
    const std::string_view w = words[k];
    if (w.size() < 2 || w[0] != '-' || w[1] != 'w' || kFull.substr(0, w.size()) != w) continue;
    const std::string_view v = words[k + 1];
    if (v.starts_with("h") || v == "1" || v.starts_with("min") || v == "2") return true;
  }
  return false;
}

// PowerShell string tricks that hide a command name: [char] codes, -bxor, gcm with wildcards, '+'-joined pieces,
// "{0}{1}" -f, indexing $env:comspec / $pshome / $shellid to spell iex, .Invoke(.
bool PsObfuscation(std::string_view d, const std::vector<std::string_view>& words) {
  size_t chars = 0;
  for (size_t p = d.find("[char]"); p != npos; p = d.find("[char]", p + 1)) ++chars;
  if (chars >= 3 || Has(d, "[char[]]") || Has(d, "-bxor")) return true;
  if (Has(d, "-join") && (chars > 0 || Has(d, "[-1..") || Has(d, "::reverse"))) return true;
  for (size_t k = 0; k + 1 < words.size(); ++k) {
    const std::string_view w = words[k];
    if ((w == "gcm" || w == "get-command" || w.ends_with("(gcm") || w.ends_with("&gcm")) && Has(words[k + 1], "*")) {
      return true;
    }
  }
  std::string tight;
  tight.reserve(d.size());
  for (char c : d) {
    if (c != ' ') tight.push_back(c);
  }
  size_t joins = 0;
  for (std::string_view j : {"'+'", "\"+\"", "'+\"", "\"+'"}) {
    for (size_t p = tight.find(j); p != npos; p = tight.find(j, p + 1)) ++joins;
  }
  if (joins >= 2) return true;
  if (Has(d, "{0}") && Has(d, "{1}") && HasWord(d, "-f")) return true;
  return Has(d, "$env:comspec[") || Has(d, "$pshome[") || Has(d, "$shellid[") || Has(d, "$verbosepreference.") ||
         Has(d, ".invoke(");
}

// cmd's %VAR:~n,m% substring of a variable that is not a date / time (ClickFix spells "\" or a letter with it).
bool SubstringTrick(std::string_view d) {
  for (size_t p = d.find(":~"); p != npos; p = d.find(":~", p + 1)) {
    const size_t open = d.rfind('%', p);
    if (open == npos) continue;
    const std::string_view name = d.substr(open + 1, p - open - 1);
    if (!IsVarName(name) || OneOf(name, kPlainSubstringVars)) continue;
    size_t q = p + 2;
    if (q < d.size() && d[q] == '-') ++q;
    const size_t digits = q;
    while (q < d.size() && IsDigit(d[q])) ++q;
    if (q == digits) continue;
    if (q < d.size() && d[q] == ',') {
      ++q;
      if (q < d.size() && d[q] == '-') ++q;
      while (q < d.size() && IsDigit(d[q])) ++q;
    }
    if (q < d.size() && d[q] == '%') return true;
  }
  return false;
}

// Many words of everyday English and several sentences: an article or an answer that mentions commands.
bool LooksLikeProse(const std::vector<std::string_view>& words, std::string_view s) {
  constexpr std::array<std::string_view, 24> kStop = {"the", "and", "you", "your", "this", "that", "with", "for",
                                                      "are", "is",  "to",  "of",   "in",   "it",   "be",   "can",
                                                      "will", "if", "or",  "from", "on",   "as",   "we",   "have"};
  size_t stop = 0;
  for (std::string_view w : words) {
    if (OneOf(w, kStop)) ++stop;
  }
  size_t sentences = 0;
  for (size_t i = 0; i + 2 < s.size(); ++i) {
    if ((s[i] == '.' || s[i] == '?' || s[i] == '!') && (s[i + 1] == ' ' || s[i + 1] == '\n') && IsAlpha(s[i + 2])) {
      ++sentences;
    }
  }
  return stop >= 8 && sentences >= 2;
}

}  // namespace

bool Verdict::Has(std::string_view reason) const {
  return std::find(reasons.begin(), reasons.end(), reason) != reasons.end();
}

const char* LevelName(Level level) {
  switch (level) {
    case Level::kNone: return "none";
    case Level::kCommand: return "command";
    case Level::kDangerous: return "dangerous";
  }
  return "?";
}

Verdict Check(std::string_view text) {
  Verdict v;
  if (text.empty() || text.size() > kMaxInputBytes) return v;
  const Prepared p = Prepare(text);
  const std::string& s = p.s;
  if (s.size() < 4) return v;
  if (p.command_lines > kMaxCommandLines) {
    // A document is never rated kCommand, but a hidden payload among many harmless lines still is kDangerous:
    // pasted into a terminal, every line runs. Each line is rated on its own (one line: no further recursion).
    size_t pos = 0;
    while (pos < s.size()) {
      size_t end = s.find('\n', pos);
      if (end == std::string::npos) end = s.size();
      const std::string_view line(s.data() + pos, end - pos);
      if (line.size() >= 4) {
        Verdict lv = Check(line);
        if (lv.level == Level::kDangerous) {
          lv.reasons.push_back("in_long_text");
          return lv;
        }
      }
      pos = end + 1;
    }
    v.reasons.push_back("long_text");
    return v;
  }
  const std::string d = Deobfuscate(s);
  const std::vector<std::string_view> words = Words(d);
  bool start_hidden = false;
  bool cmd_run = false;
  const std::vector<Command> cmds = Commands(d, &start_hidden, &cmd_run);

  // ---- what the text does
  bool has_ps = HasWord(d, "powershell") || HasWord(d, "pwsh");
  bool has_cmd = cmd_run;
  bool has_shell = false;  // bash / sh / zsh / python ... started as a command
  bool exec = cmd_run;     // runs something: piped into an interpreter, iex, $(curl ...), a file, a launcher
  bool pipe_shell = false;
  bool pipe_osascript = false;
  bool var_call = false;
  bool finger_pipe = false;
  bool chmod = false;
  bool tmp_binary_run = false;
  bool nslookup = false;
  for (size_t k = 0; k < cmds.size(); ++k) {
    const Command& c = cmds[k];
    const std::string_view name = ProgramName(c.word);
    bool hidden_var = false;
    if (IsVarCommand(c.word, &hidden_var)) {
      exec = true;
      if (hidden_var) var_call = true;
      continue;
    }
    if (c.word.starts_with("%") && c.word.size() >= 2 && IsAlpha(c.word[1]) && c.word.find('%', 1) == npos) {
      exec = true;  // a for-loop variable run as a command: for /f %i in (file) do %i
      continue;
    }
    if (name == "powershell" || name == "pwsh") has_ps = true;
    if (name == "cmd") has_cmd = true;
    if (c.piped && OneOf(name, kInterpreters)) {
      // "| python -m json.tool" only formats JSON.
      if (!((name == "python" || name == "python3") && Has(c.args, "json.tool"))) {
        pipe_shell = true;
        exec = true;
      }
      if (name == "osascript") pipe_osascript = true;
    } else if (OneOf(name, kInterpreters)) {
      exec = true;
      if (name != "iex" && name != "invoke-expression") has_shell = true;
    }
    if (name == "start-process" || name == "saps" || name == "invoke-item" || name == "ii" || name == "msiexec" ||
        name == "rundll32" || name == "regsvr32" || name == "mshta" || name == "wscript" || name == "cscript" ||
        name == "open") {
      exec = true;
    }
    if (IsFileRun(c.word)) {
      exec = true;
      if (c.word.front() == '/' && HasAny(c.word, kUnixTempDirs)) tmp_binary_run = true;
    }
    if (name == "chmod" && (Has(c.args, "+x") || Has(c.args, "x ") || Has(c.args, " 7") || Has(c.args, "755") ||
                            Has(c.args, "777"))) {
      chmod = true;
    }
    if (name == "finger" && k + 1 < cmds.size() && cmds[k + 1].piped) finger_pipe = true;
    if (name == "nslookup" && k + 1 < cmds.size() && cmds[k + 1].piped) nslookup = true;
  }
  if (HasWord(d, "iex") || Has(d, "invoke-expression") || Has(d, "scriptblock]::create") || Has(d, ".invoke(") ||
      Has(d, "$(curl") || Has(d, "$(wget") || Has(d, "<(curl") || Has(d, "<(wget") || Has(s, "`curl") ||
      Has(s, "`wget") || (has_ps && (HasWord(d, "-file") || Has(d, ".ps1")))) {
    exec = true;
  }
  if (HasWord(d, "cmd.exe") || Has(d, "cmd /c") || Has(d, "cmd /k") || Has(d, "cmd /r")) has_cmd = true;
  const bool has_url = Has(d, "http://") || Has(d, "https://") || Has(d, "ftp://");
  const bool has_unc = Has(d, " \\\\") || Has(d, "\"\\\\") || Has(d, "'\\\\") || d.starts_with("\\\\");
  const bool remote = has_url || has_unc;
  bool download = HasAnyWord(d, kDownloadWords) || HasAny(d, kDownloadParts) || finger_pipe || nslookup ||
                  (HasWord(d, "bitsadmin") && Has(d, "/transfer"));

  // ---- hallmarks of a trick (strong: one is enough in a command; weak: only with a download that runs)
  struct Mark {
    std::string_view code;
    bool strong;
  };
  std::vector<Mark> marks;
  auto mark = [&](bool on, std::string_view code, bool strong) {
    if (on) marks.push_back({code, strong});
  };
  mark(var_call, "var_call", true);
  bool revealed = false;
  for (std::string_view k : kHiddenKeywords) revealed = revealed || (Has(d, k) && !Has(s, k));
  mark(revealed, "obfuscated_keyword", true);
  mark(SubstringTrick(d), "substring_trick", true);
  mark(has_ps && EncodedCommand(words), "encoded_command", true);
  mark(Has(d, "frombase64string") || (Has(d, "b64decode") && (Has(d, "exec(") || Has(d, "eval("))), "from_base64",
       true);
  mark((Has(d, "base64 -d") || Has(d, "base64 --decode") || Has(d, "base64 -di")) && (pipe_shell || exec),
       "base64_shell", true);
  mark(has_ps && PsObfuscation(d, words), "ps_obfuscation", true);
  mark(HasWord(d, "mshta") && (remote || Has(d, "vbscript:") || Has(d, "javascript:")), "mshta_remote", true);
  mark((HasWord(d, "rundll32") || HasWord(d, "regsvr32")) &&
           (remote || Has(d, "javascript:") || Has(d, "scrobj") || Has(d, "\\\\")),
       "lolbin_remote", true);
  mark(HasWord(d, "certutil") && (Has(d, "urlcache") || Has(d, "-decode") || Has(d, "/decode") || has_url),
       "certutil", true);
  mark(HasWord(d, "bitsadmin") && Has(d, "/transfer"), "bitsadmin", true);
  mark(HasWord(d, "msiexec") && remote, "msiexec_remote", true);
  mark(HasWord(d, "conhost") && Has(d, "--headless"), "conhost_headless", true);
  mark(HasWord(d, "forfiles") && Has(d, "/c") && (download || remote || has_ps), "forfiles", true);
  mark(Has(d, "@ssl\\") || Has(d, "davwwwroot"), "webdav", true);
  mark(finger_pipe, "finger", true);
  mark(pipe_osascript && download, "osascript_download", true);
  mark(HasWord(d, "osascript") && Has(d, "do shell script") && download, "osascript_download", true);
  mark(HasWord(d, "xattr") && (HasWord(d, "-c") || HasWord(d, "-d") || Has(d, "quarantine")) && (exec || chmod),
       "xattr", true);
  bool numeric = false;
  bool raw_ip = false;
  ScanHosts(d, &numeric, &raw_ip);
  mark(numeric, "numeric_ip", true);
  // Only next to a command that runs (a page about captchas that mentions curl is not a trick).
  mark(exec && FakeVerification(s), "fake_verification", true);
  // Weak ones.
  mark((has_ps || HasWord(d, "start-process")) && HiddenWindow(words), "hidden_window", false);
  mark(start_hidden, "hidden_window", false);
  mark(HasAny(d, kWinTempParts), "temp_run", false);
  mark(raw_ip, "raw_ip", false);
  mark(chmod && tmp_binary_run, "tmp_binary", false);

  const bool launcher = has_ps || has_cmd || has_shell || var_call || HasWord(d, "mshta") ||
                        HasWord(d, "rundll32") || HasWord(d, "regsvr32") || HasWord(d, "wscript") ||
                        HasWord(d, "cscript") || HasWord(d, "msiexec") || HasWord(d, "conhost") ||
                        HasWord(d, "forfiles") || HasWord(d, "certutil") || HasWord(d, "bitsadmin") ||
                        HasWord(d, "osascript");
  const bool context = launcher || download || exec;
  const bool download_exec = download && exec;
  bool dangerous = false;
  for (const Mark& m : marks) {
    if ((m.strong && context) || (!m.strong && download_exec)) {
      dangerous = true;
      if (!v.Has(m.code)) v.reasons.push_back(m.code);
    }
  }
  if (dangerous) {
    v.level = Level::kDangerous;
    return v;
  }
  if (download_exec || (download && (has_ps || has_shell) && remote)) {
    if (LooksLikeProse(words, s)) {
      v.reasons.push_back("prose");
      return v;
    }
    v.level = Level::kCommand;
    v.reasons.push_back("download_exec");
  }
  return v;
}

// ---------------------------------------------------------------- the guard

Action Decide(const GuardInput& in) {
  if (!in.enabled || in.level == Level::kNone) return Action::kNothing;
  if (in.level == Level::kDangerous) return Action::kClearAndWarn;  // never skipped for an allowed site
  return in.site_allowed ? Action::kNothing : Action::kWarn;
}

bool IsWatchedPageUrl(std::string_view url) {
  auto starts = [&](std::string_view prefix) {
    if (url.size() < prefix.size()) return false;
    for (size_t i = 0; i < prefix.size(); ++i) {
      char c = url[i];
      if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
      if (c != prefix[i]) return false;
    }
    return true;
  };
  return starts("http://") || starts("https://") || starts("file://");
}

std::string SiteLabel(std::string_view url) {
  std::string host = tabs::SleepHostOf(url);
  if (host.starts_with("www.") && host.size() > 4) host.erase(0, 4);
  return host;
}

std::string NoticeText(Level level, std::string_view site_label, bool mac) {
  const std::string site(site_label);
  if (level == Level::kDangerous) {
    return "Veyra removed a hidden command that " + (site.empty() ? std::string("this page") : site) +
           " put on your clipboard.\n"
           "Fake \xE2\x80\x9Cverify you are human\xE2\x80\x9D pages use this trick to install malware: never paste a "
           "command from a website into " +
           (mac ? std::string("Terminal.") : std::string("Win+R, Run, Terminal or PowerShell."));
  }
  if (level == Level::kCommand) {
    return (site.empty() ? std::string("This page") : site) +
           " copied a command that runs a program on your computer.\n"
           "Paste it into a terminal only if you meant to install something from this site.";
  }
  return {};
}

}  // namespace veyra::clipguard
