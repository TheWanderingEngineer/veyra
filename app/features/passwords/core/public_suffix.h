// Registrable domains from the Public Suffix List (https://publicsuffix.org), for the password
// manager's same-site rule (origin_match.h, PWD-002). No CEF dependency (unit tested:
// tests/unit/passwords_psl_test.cc, with the list's own checkPublicSuffix cases).
//
// The list is compiled in: resources/publicsuffix/public_suffix_list.dat, SHA-256 pinned and
// verified at configure time, turned into one entry per rule by cmake/PublicSuffixList.cmake. The
// first lookup builds a sorted table of the rules (about 10 300; IDN rules converted to punycode),
// later lookups are binary searches.
//
// Rules follow the list's algorithm: the matching rule with the most labels prevails, an exception
// rule ("!www.ck") always wins, "*" wildcards match one label, and a host no rule matches has its
// last label as public suffix. The ICANN section is always used; the private section (hosting
// suffixes such as github.io, where every subdomain belongs to someone else) only with
// |include_private|, which is what the password manager uses (as Chromium's does).

#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace veyra::passwords {

// The registrable domain ("example.co.uk" for "a.b.example.co.uk"): the public suffix plus one
// label. "" for a public suffix itself ("co.uk", "github.io"), a single label ("localhost"), an IP
// literal, an empty host or one with empty labels (".example.com", "a..b"). ASCII letters are
// compared without case and the result is lowercase; one trailing dot is ignored. Hosts are
// normally punycode already (URLs); UTF-8 labels are converted for the lookup and returned as given.
std::string PslRegistrableDomain(std::string_view host, bool include_private = true);

// The public suffix of |host| ("co.uk" for "a.example.co.uk"; "" where PslRegistrableDomain gives up
// for an invalid host).
std::string PslPublicSuffix(std::string_view host, bool include_private = true);

// One UTF-8 label in its ASCII form: the label itself when it is ASCII, "xn--" + punycode (RFC 3492)
// otherwise. No IDNA mapping (case folding, normalization) of non-ASCII characters: the list's rules
// are already in normalized form. nullopt for invalid UTF-8 or a result over 63 characters.
std::optional<std::string> PunycodeLabel(std::string_view utf8_label);

// How many rules the compiled-in list holds (after merging "x", "*.x" and "!x" of one name).
size_t PslRuleCount();

}  // namespace veyra::passwords
