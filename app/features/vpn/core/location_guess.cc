#include "app/features/vpn/core/location_guess.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <type_traits>
#include <vector>

namespace veyra::vpn {

namespace {

struct Country {
  const char* code;
  const char* name;  // lower case, ASCII
};

// ISO 3166-1 alpha-2 (plus XK, Kosovo, which VPN providers use).
constexpr Country kCountries[] = {
    {"AD", "andorra"}, {"AE", "united arab emirates"}, {"AF", "afghanistan"}, {"AG", "antigua and barbuda"},
    {"AI", "anguilla"}, {"AL", "albania"}, {"AM", "armenia"}, {"AO", "angola"}, {"AQ", "antarctica"},
    {"AR", "argentina"}, {"AS", "american samoa"}, {"AT", "austria"}, {"AU", "australia"}, {"AW", "aruba"},
    {"AX", "aland islands"}, {"AZ", "azerbaijan"}, {"BA", "bosnia and herzegovina"}, {"BB", "barbados"},
    {"BD", "bangladesh"}, {"BE", "belgium"}, {"BF", "burkina faso"}, {"BG", "bulgaria"}, {"BH", "bahrain"},
    {"BI", "burundi"}, {"BJ", "benin"}, {"BL", "saint barthelemy"}, {"BM", "bermuda"}, {"BN", "brunei"},
    {"BO", "bolivia"}, {"BQ", "caribbean netherlands"}, {"BR", "brazil"}, {"BS", "bahamas"}, {"BT", "bhutan"},
    {"BV", "bouvet island"}, {"BW", "botswana"}, {"BY", "belarus"}, {"BZ", "belize"}, {"CA", "canada"},
    {"CC", "cocos islands"}, {"CD", "democratic republic of the congo"}, {"CF", "central african republic"},
    {"CG", "congo"}, {"CH", "switzerland"}, {"CI", "cote d ivoire"}, {"CK", "cook islands"}, {"CL", "chile"},
    {"CM", "cameroon"}, {"CN", "china"}, {"CO", "colombia"}, {"CR", "costa rica"}, {"CU", "cuba"},
    {"CV", "cape verde"}, {"CW", "curacao"}, {"CX", "christmas island"}, {"CY", "cyprus"}, {"CZ", "czechia"},
    {"DE", "germany"}, {"DJ", "djibouti"}, {"DK", "denmark"}, {"DM", "dominica"}, {"DO", "dominican republic"},
    {"DZ", "algeria"}, {"EC", "ecuador"}, {"EE", "estonia"}, {"EG", "egypt"}, {"EH", "western sahara"},
    {"ER", "eritrea"}, {"ES", "spain"}, {"ET", "ethiopia"}, {"FI", "finland"}, {"FJ", "fiji"},
    {"FK", "falkland islands"}, {"FM", "micronesia"}, {"FO", "faroe islands"}, {"FR", "france"}, {"GA", "gabon"},
    {"GB", "united kingdom"}, {"GD", "grenada"}, {"GE", "georgia"}, {"GF", "french guiana"}, {"GG", "guernsey"},
    {"GH", "ghana"}, {"GI", "gibraltar"}, {"GL", "greenland"}, {"GM", "gambia"}, {"GN", "guinea"},
    {"GP", "guadeloupe"}, {"GQ", "equatorial guinea"}, {"GR", "greece"}, {"GS", "south georgia"},
    {"GT", "guatemala"}, {"GU", "guam"}, {"GW", "guinea bissau"}, {"GY", "guyana"}, {"HK", "hong kong"},
    {"HM", "heard island"}, {"HN", "honduras"}, {"HR", "croatia"}, {"HT", "haiti"}, {"HU", "hungary"},
    {"ID", "indonesia"}, {"IE", "ireland"}, {"IL", "israel"}, {"IM", "isle of man"}, {"IN", "india"},
    {"IO", "british indian ocean territory"}, {"IQ", "iraq"}, {"IR", "iran"}, {"IS", "iceland"}, {"IT", "italy"},
    {"JE", "jersey"}, {"JM", "jamaica"}, {"JO", "jordan"}, {"JP", "japan"}, {"KE", "kenya"}, {"KG", "kyrgyzstan"},
    {"KH", "cambodia"}, {"KI", "kiribati"}, {"KM", "comoros"}, {"KN", "saint kitts and nevis"},
    {"KP", "north korea"}, {"KR", "south korea"}, {"KW", "kuwait"}, {"KY", "cayman islands"},
    {"KZ", "kazakhstan"}, {"LA", "laos"}, {"LB", "lebanon"}, {"LC", "saint lucia"}, {"LI", "liechtenstein"},
    {"LK", "sri lanka"}, {"LR", "liberia"}, {"LS", "lesotho"}, {"LT", "lithuania"}, {"LU", "luxembourg"},
    {"LV", "latvia"}, {"LY", "libya"}, {"MA", "morocco"}, {"MC", "monaco"}, {"MD", "moldova"},
    {"ME", "montenegro"}, {"MF", "saint martin"}, {"MG", "madagascar"}, {"MH", "marshall islands"},
    {"MK", "north macedonia"}, {"ML", "mali"}, {"MM", "myanmar"}, {"MN", "mongolia"}, {"MO", "macao"},
    {"MP", "northern mariana islands"}, {"MQ", "martinique"}, {"MR", "mauritania"}, {"MS", "montserrat"},
    {"MT", "malta"}, {"MU", "mauritius"}, {"MV", "maldives"}, {"MW", "malawi"}, {"MX", "mexico"},
    {"MY", "malaysia"}, {"MZ", "mozambique"}, {"NA", "namibia"}, {"NC", "new caledonia"}, {"NE", "niger"},
    {"NF", "norfolk island"}, {"NG", "nigeria"}, {"NI", "nicaragua"}, {"NL", "netherlands"}, {"NO", "norway"},
    {"NP", "nepal"}, {"NR", "nauru"}, {"NU", "niue"}, {"NZ", "new zealand"}, {"OM", "oman"}, {"PA", "panama"},
    {"PE", "peru"}, {"PF", "french polynesia"}, {"PG", "papua new guinea"}, {"PH", "philippines"},
    {"PK", "pakistan"}, {"PL", "poland"}, {"PM", "saint pierre and miquelon"}, {"PN", "pitcairn islands"},
    {"PR", "puerto rico"}, {"PS", "palestine"}, {"PT", "portugal"}, {"PW", "palau"}, {"PY", "paraguay"},
    {"QA", "qatar"}, {"RE", "reunion"}, {"RO", "romania"}, {"RS", "serbia"}, {"RU", "russia"}, {"RW", "rwanda"},
    {"SA", "saudi arabia"}, {"SB", "solomon islands"}, {"SC", "seychelles"}, {"SD", "sudan"}, {"SE", "sweden"},
    {"SG", "singapore"}, {"SH", "saint helena"}, {"SI", "slovenia"}, {"SJ", "svalbard and jan mayen"},
    {"SK", "slovakia"}, {"SL", "sierra leone"}, {"SM", "san marino"}, {"SN", "senegal"}, {"SO", "somalia"},
    {"SR", "suriname"}, {"SS", "south sudan"}, {"ST", "sao tome and principe"}, {"SV", "el salvador"},
    {"SX", "sint maarten"}, {"SY", "syria"}, {"SZ", "eswatini"}, {"TC", "turks and caicos islands"},
    {"TD", "chad"}, {"TF", "french southern territories"}, {"TG", "togo"}, {"TH", "thailand"},
    {"TJ", "tajikistan"}, {"TK", "tokelau"}, {"TL", "timor leste"}, {"TM", "turkmenistan"}, {"TN", "tunisia"},
    {"TO", "tonga"}, {"TR", "turkiye"}, {"TT", "trinidad and tobago"}, {"TV", "tuvalu"}, {"TW", "taiwan"},
    {"TZ", "tanzania"}, {"UA", "ukraine"}, {"UG", "uganda"}, {"UM", "us outlying islands"},
    {"US", "united states"}, {"UY", "uruguay"}, {"UZ", "uzbekistan"}, {"VA", "vatican city"},
    {"VC", "saint vincent and the grenadines"}, {"VE", "venezuela"}, {"VG", "british virgin islands"},
    {"VI", "us virgin islands"}, {"VN", "vietnam"}, {"VU", "vanuatu"}, {"WF", "wallis and futuna"},
    {"WS", "samoa"}, {"XK", "kosovo"}, {"YE", "yemen"}, {"YT", "mayotte"}, {"ZA", "south africa"},
    {"ZM", "zambia"}, {"ZW", "zimbabwe"},
};

constexpr Country kAliases[] = {
    {"GB", "uk"}, {"GB", "great britain"}, {"GB", "britain"}, {"GB", "england"}, {"GB", "scotland"},
    {"GB", "wales"}, {"US", "usa"}, {"US", "united states of america"}, {"US", "america"},
    {"NL", "holland"}, {"NL", "the netherlands"}, {"CZ", "czech republic"}, {"CZ", "czech"}, {"TR", "turkey"},
    {"KR", "korea"}, {"RU", "russian federation"}, {"AE", "uae"}, {"AE", "emirates"}, {"CI", "ivory coast"},
    {"MK", "macedonia"}, {"MM", "burma"}, {"VN", "viet nam"}, {"BA", "bosnia"}, {"VA", "vatican"},
    {"TL", "east timor"}, {"CD", "drc"}, {"SZ", "swaziland"}, {"CV", "cabo verde"}, {"MO", "macau"},
};

struct City {
  const char* country;
  const char* key;   // lower case: a 3-letter code (matched only after its country) or a name
  const char* name;  // display
  bool code;
};

// Provider city codes (Mullvad, Surfshark, IVPN: "<cc>-<city>") and English names of common VPN cities.
constexpr City kCities[] = {
    {"AE", "dxb", "Dubai", true}, {"AL", "tia", "Tirana", true}, {"AR", "bue", "Buenos Aires", true},
    {"AT", "vie", "Vienna", true}, {"AU", "adl", "Adelaide", true}, {"AU", "bne", "Brisbane", true},
    {"AU", "mel", "Melbourne", true}, {"AU", "per", "Perth", true}, {"AU", "syd", "Sydney", true},
    {"BE", "bru", "Brussels", true}, {"BG", "sof", "Sofia", true}, {"BR", "sao", "Sao Paulo", true},
    {"CA", "mtr", "Montreal", true}, {"CA", "mtl", "Montreal", true}, {"CA", "tor", "Toronto", true},
    {"CA", "van", "Vancouver", true}, {"CA", "yyc", "Calgary", true}, {"CH", "zrh", "Zurich", true},
    {"CH", "gva", "Geneva", true}, {"CL", "scl", "Santiago", true}, {"CO", "bog", "Bogota", true},
    {"CY", "nic", "Nicosia", true}, {"CZ", "prg", "Prague", true}, {"DE", "ber", "Berlin", true},
    {"DE", "dus", "Dusseldorf", true}, {"DE", "fra", "Frankfurt", true}, {"DE", "muc", "Munich", true},
    {"DE", "ham", "Hamburg", true}, {"DK", "cph", "Copenhagen", true}, {"EE", "tll", "Tallinn", true},
    {"ES", "bcn", "Barcelona", true}, {"ES", "mad", "Madrid", true}, {"ES", "vlc", "Valencia", true},
    {"FI", "hel", "Helsinki", true}, {"FR", "bod", "Bordeaux", true}, {"FR", "mrs", "Marseille", true},
    {"FR", "par", "Paris", true}, {"GB", "glw", "Glasgow", true}, {"GB", "lon", "London", true},
    {"GB", "mnc", "Manchester", true}, {"GB", "man", "Manchester", true}, {"GR", "ath", "Athens", true},
    {"HK", "hkg", "Hong Kong", true}, {"HR", "zag", "Zagreb", true}, {"HU", "bud", "Budapest", true},
    {"ID", "jpu", "Jakarta", true}, {"ID", "jkt", "Jakarta", true}, {"IE", "dub", "Dublin", true},
    {"IL", "tlv", "Tel Aviv", true}, {"IN", "bom", "Mumbai", true}, {"IT", "mil", "Milan", true},
    {"IT", "pmo", "Palermo", true}, {"IT", "rom", "Rome", true}, {"JP", "osa", "Osaka", true},
    {"JP", "tyo", "Tokyo", true}, {"MX", "qro", "Queretaro", true}, {"MY", "kul", "Kuala Lumpur", true},
    {"NG", "los", "Lagos", true}, {"NL", "ams", "Amsterdam", true}, {"NO", "osl", "Oslo", true},
    {"NO", "svg", "Stavanger", true}, {"NZ", "akl", "Auckland", true}, {"PE", "lim", "Lima", true},
    {"PH", "mnl", "Manila", true}, {"PL", "waw", "Warsaw", true}, {"PT", "lis", "Lisbon", true},
    {"RO", "buh", "Bucharest", true}, {"RO", "buc", "Bucharest", true}, {"RS", "beg", "Belgrade", true},
    {"SE", "got", "Gothenburg", true}, {"SE", "mma", "Malmo", true}, {"SE", "sto", "Stockholm", true},
    {"SG", "sin", "Singapore", true}, {"SI", "lju", "Ljubljana", true}, {"SK", "bts", "Bratislava", true},
    {"TH", "bkk", "Bangkok", true}, {"TR", "ist", "Istanbul", true}, {"UA", "iev", "Kyiv", true},
    {"US", "atl", "Atlanta", true}, {"US", "bos", "Boston", true}, {"US", "chi", "Chicago", true},
    {"US", "dal", "Dallas", true}, {"US", "den", "Denver", true}, {"US", "det", "Detroit", true},
    {"US", "hou", "Houston", true}, {"US", "lax", "Los Angeles", true}, {"US", "mia", "Miami", true},
    {"US", "nyc", "New York", true}, {"US", "phx", "Phoenix", true}, {"US", "qas", "Ashburn", true},
    {"US", "rag", "Raleigh", true}, {"US", "sea", "Seattle", true}, {"US", "sjc", "San Jose", true},
    {"US", "slc", "Salt Lake City", true}, {"US", "uyk", "Secaucus", true}, {"US", "was", "Washington", true},
    {"ZA", "jnb", "Johannesburg", true},
    // Names.
    {"NL", "amsterdam", "Amsterdam", false}, {"NL", "rotterdam", "Rotterdam", false},
    {"DE", "frankfurt", "Frankfurt", false}, {"DE", "berlin", "Berlin", false}, {"DE", "munich", "Munich", false},
    {"DE", "hamburg", "Hamburg", false}, {"DE", "dusseldorf", "Dusseldorf", false},
    {"DE", "nuremberg", "Nuremberg", false}, {"GB", "london", "London", false},
    {"GB", "manchester", "Manchester", false}, {"GB", "glasgow", "Glasgow", false},
    {"GB", "edinburgh", "Edinburgh", false}, {"FR", "paris", "Paris", false}, {"FR", "marseille", "Marseille", false},
    {"FR", "bordeaux", "Bordeaux", false}, {"FR", "lyon", "Lyon", false}, {"CH", "zurich", "Zurich", false},
    {"CH", "geneva", "Geneva", false}, {"SE", "stockholm", "Stockholm", false},
    {"SE", "gothenburg", "Gothenburg", false}, {"SE", "malmo", "Malmo", false}, {"NO", "oslo", "Oslo", false},
    {"DK", "copenhagen", "Copenhagen", false}, {"FI", "helsinki", "Helsinki", false},
    {"AT", "vienna", "Vienna", false}, {"BE", "brussels", "Brussels", false}, {"CZ", "prague", "Prague", false},
    {"PL", "warsaw", "Warsaw", false}, {"ES", "madrid", "Madrid", false}, {"ES", "barcelona", "Barcelona", false},
    {"IT", "milan", "Milan", false}, {"IT", "rome", "Rome", false}, {"PT", "lisbon", "Lisbon", false},
    {"IE", "dublin", "Dublin", false}, {"RO", "bucharest", "Bucharest", false}, {"BG", "sofia", "Sofia", false},
    {"HU", "budapest", "Budapest", false}, {"RS", "belgrade", "Belgrade", false}, {"GR", "athens", "Athens", false},
    {"UA", "kyiv", "Kyiv", false}, {"UA", "kiev", "Kyiv", false}, {"TR", "istanbul", "Istanbul", false},
    {"IL", "tel aviv", "Tel Aviv", false}, {"AE", "dubai", "Dubai", false}, {"US", "new york", "New York", false},
    {"US", "los angeles", "Los Angeles", false}, {"US", "chicago", "Chicago", false},
    {"US", "dallas", "Dallas", false}, {"US", "miami", "Miami", false}, {"US", "seattle", "Seattle", false},
    {"US", "atlanta", "Atlanta", false}, {"US", "denver", "Denver", false}, {"US", "phoenix", "Phoenix", false},
    {"US", "san jose", "San Jose", false}, {"US", "san francisco", "San Francisco", false},
    {"US", "silicon valley", "Silicon Valley", false}, {"US", "boston", "Boston", false},
    {"US", "washington", "Washington", false}, {"US", "ashburn", "Ashburn", false},
    {"US", "las vegas", "Las Vegas", false}, {"US", "salt lake city", "Salt Lake City", false},
    {"CA", "toronto", "Toronto", false}, {"CA", "montreal", "Montreal", false},
    {"CA", "vancouver", "Vancouver", false}, {"MX", "mexico city", "Mexico City", false},
    {"BR", "sao paulo", "Sao Paulo", false}, {"AR", "buenos aires", "Buenos Aires", false},
    {"JP", "tokyo", "Tokyo", false}, {"JP", "osaka", "Osaka", false}, {"SG", "singapore", "Singapore", false},
    {"HK", "hong kong", "Hong Kong", false}, {"AU", "sydney", "Sydney", false},
    {"AU", "melbourne", "Melbourne", false}, {"AU", "brisbane", "Brisbane", false}, {"AU", "perth", "Perth", false},
    {"NZ", "auckland", "Auckland", false}, {"IN", "mumbai", "Mumbai", false}, {"KR", "seoul", "Seoul", false},
    {"TW", "taipei", "Taipei", false}, {"ZA", "johannesburg", "Johannesburg", false},
    {"MY", "kuala lumpur", "Kuala Lumpur", false}, {"TH", "bangkok", "Bangkok", false},
};

// Words that name the provider or the protocol, never a place.
constexpr const char* kNoise[] = {"mullvad", "mlvd",   "protonvpn", "proton", "pvpn",  "ivpn", "airvpn",
                                  "windscribe", "surfshark", "nordvpn", "nord",  "pia",  "wg",   "wireguard",
                                  "vpn",     "conf",   "udp",    "tcp",       "free",  "plus", "server"};

std::string Lower(std::string_view s) {
  std::string out(s);
  for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return out;
}

std::string Upper(std::string_view s) {
  std::string out(s);
  for (char& c : out) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  return out;
}

bool IsNoise(const std::string& word) {
  return std::any_of(std::begin(kNoise), std::end(kNoise), [&](const char* n) { return word == n; });
}

bool AllDigits(std::string_view s) {
  return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; });
}

// The file name without folders and extension.
std::string_view Stem(std::string_view file_name) {
  const size_t slash = file_name.find_last_of("/\\");
  if (slash != std::string_view::npos) file_name.remove_prefix(slash + 1);
  const size_t dot = file_name.rfind('.');
  if (dot != std::string_view::npos && dot > 0) {
    const std::string ext = Lower(file_name.substr(dot + 1));
    if (ext == "conf" || ext == "txt") file_name = file_name.substr(0, dot);
  }
  return file_name;
}

std::vector<std::string> Words(std::string_view s) {
  std::vector<std::string> out;
  std::string cur;
  for (char c : s) {
    if (std::isalnum(static_cast<unsigned char>(c))) {
      cur += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    } else if (!cur.empty()) {
      out.push_back(cur);
      cur.clear();
    }
  }
  if (!cur.empty()) out.push_back(cur);
  return out;
}

const City* FindCityCode(std::string_view country, std::string_view word) {
  for (const City& c : kCities) {
    if (c.code && country == c.country && word == c.key) return &c;
  }
  return nullptr;
}

// The longest country name / alias / city name made of consecutive |words|; |index| gets where it starts.
template <typename T, size_t N>
const T* FindPhrase(const T (&table)[N], const std::vector<std::string>& words, size_t* index,
                    const char* T::*key, bool skip_codes = false) {
  const T* best = nullptr;
  size_t best_len = 0;
  for (size_t i = 0; i < words.size(); ++i) {
    std::string phrase;
    for (size_t j = i; j < words.size() && j < i + 6; ++j) {
      if (j > i) phrase += ' ';
      phrase += words[j];
      for (const T& entry : table) {
        if constexpr (std::is_same_v<T, City>) {
          if (skip_codes && entry.code) continue;
        }
        if (phrase == entry.*key && phrase.size() > best_len) {
          best = &entry;
          best_len = phrase.size();
          *index = i;
        }
      }
    }
  }
  return best;
}

}  // namespace

bool IsCountryCode(std::string_view code) {
  if (code.size() != 2) return false;
  const std::string up = Upper(code);
  return std::any_of(std::begin(kCountries), std::end(kCountries), [&](const Country& c) { return up == c.code; });
}

std::string CountryFromName(std::string_view name) {
  const std::vector<std::string> words = Words(name);
  if (words.empty()) return {};
  std::string phrase;
  for (size_t i = 0; i < words.size(); ++i) {
    if (i) phrase += ' ';
    phrase += words[i];
  }
  if (words.size() == 1 && words[0].size() == 2 && IsCountryCode(words[0])) return Upper(words[0]);
  if (phrase == "uk") return "GB";
  for (const Country& c : kCountries) {
    if (phrase == c.name) return c.code;
  }
  for (const Country& c : kAliases) {
    if (phrase == c.name) return c.code;
  }
  return {};
}

std::string_view CountryName(std::string_view code) {
  const std::string up = Upper(code);
  for (const Country& c : kCountries) {
    if (up == c.code) return c.name;
  }
  return {};
}

namespace {

struct Found {
  std::string country;
  std::string city;
  std::string number;  // a server number from the name ("001", "12"), for the display name
};

Found FromName(std::string_view raw) {
  Found f;
  const bool hash = raw.find('#') != std::string_view::npos;
  std::vector<std::string> words = Words(raw);
  // Leading provider / protocol words ("mullvad", "AirVPN", "wg", "ProtonVPN") say nothing about the place.
  size_t first = 0;
  while (first < words.size() && IsNoise(words[first])) ++first;
  std::vector<std::string> w(words.begin() + static_cast<long>(first), words.end());
  for (size_t i = 0; i < w.size() && f.number.empty(); ++i) {
    // "UDP-1637" (AirVPN) is a port, not a server number.
    const bool port = i > 0 && (w[i - 1] == "udp" || w[i - 1] == "tcp");
    if (AllDigits(w[i]) && !port) f.number = w[i];
  }
  if (w.empty()) return f;

  // Proton Secure Core "IS-DE#1": entry country (IS, CH, SE) then the exit country.
  if (hash && w.size() >= 2 && w[0].size() == 2 && w[1].size() == 2 && IsCountryCode(w[1]) &&
      (w[0] == "is" || w[0] == "ch" || w[0] == "se")) {
    f.country = Upper(w[1]);
    return f;
  }

  // "nl1", "se4", "us12" (IVPN, older Mullvad, NordVPN-style host names).
  auto code_with_number = [](const std::string& s, std::string* number) {
    if (s.size() < 3 || s.size() > 6 || !std::isalpha(static_cast<unsigned char>(s[0])) ||
        !std::isalpha(static_cast<unsigned char>(s[1])) || !AllDigits(std::string_view(s).substr(2))) {
      return false;
    }
    if (!IsCountryCode(s.substr(0, 2))) return false;
    if (number->empty()) *number = s.substr(2);
    return true;
  };

  if (w[0].size() == 2 && IsCountryCode(w[0])) {
    const std::string cc = Upper(w[0]);
    const City* city = w.size() > 1 ? FindCityCode(cc, w[1]) : nullptr;
    size_t at = 0;
    const City* named = w.size() > 1 ? FindPhrase(kCities, w, &at, &City::key, /*skip_codes=*/true) : nullptr;
    const bool plausible = w.size() == 1 || hash || city || (named && cc == named->country) ||
                           AllDigits(w[1]) || w[1] == "free" || w[1] == "wg" || w[1] == "udp" ||
                           w[1].size() == 2 ||  // Proton "US-NY#44", also without the '#'
                           code_with_number(w[1], &f.number);
    if (plausible) {
      f.country = cc;
      if (city) f.city = city->name;
    }
  } else if (std::string n; code_with_number(w[0], &n)) {
    f.country = Upper(w[0].substr(0, 2));
    if (f.number.empty()) f.number = n;
  }

  if (f.country.empty()) {
    size_t at = 0;
    if (const Country* c = FindPhrase(kCountries, w, &at, &Country::name)) {
      f.country = c->code;
    } else if (const Country* a = FindPhrase(kAliases, w, &at, &Country::name)) {
      f.country = a->code;
    }
  }
  if (f.city.empty()) {
    size_t at = 0;
    if (const City* c = FindPhrase(kCities, w, &at, &City::key, /*skip_codes=*/true)) {
      if (f.country.empty() || f.country == c->country) {
        f.city = c->name;
        if (f.country.empty()) f.country = c->country;
      }
    }
    // A city code anywhere after a known country ("AirVPN_DE-Frankfurt" is covered by names; "de-fra" by codes).
    if (f.city.empty() && !f.country.empty()) {
      for (const std::string& x : w) {
        if (const City* c = FindCityCode(f.country, x)) {
          f.city = c->name;
          break;
        }
      }
    }
  }
  return f;
}

std::string CleanName(std::string_view stem) {
  std::string out;
  for (char c : stem) {
    const unsigned char u = static_cast<unsigned char>(c);
    if (u < 0x20 || u == 0x7f) continue;
    out += c;
  }
  if (out.size() > 60) out.resize(60);
  return out;
}

}  // namespace

LocationGuess GuessLocation(std::string_view file_name, std::string_view hint_country, std::string_view hint_city,
                            std::string_view endpoint_host) {
  LocationGuess g;
  const std::string_view stem = Stem(file_name);
  Found f = FromName(stem);
  if (f.country.empty() && !endpoint_host.empty()) {
    // "se-got-wg-001.relays.mullvad.net", "nl1.wg.ivpn.net": the first label is named like a file.
    Found e = FromName(endpoint_host.substr(0, endpoint_host.find('.')));
    if (!e.country.empty()) f = e;
  }
  if (f.country.empty() && !hint_country.empty()) {
    f.country = CountryFromName(hint_country);
  }
  if (f.city.empty() && !hint_city.empty()) {
    std::string city;
    for (char c : hint_city) {
      if (static_cast<unsigned char>(c) >= 0x20) city += c;
    }
    if (city.size() > 40) city.resize(40);
    f.city = city;
  }
  g.country = f.country;
  g.city = f.city;
  // Display name: "Stockholm 001" for a recognized city with a server number, else the file name as given.
  if (!f.city.empty() && !f.number.empty()) {
    g.name = f.city + " " + f.number;
  } else {
    g.name = CleanName(stem);
    if (g.name.empty()) g.name = f.city.empty() ? "WireGuard" : f.city;
  }
  return g;
}

}  // namespace veyra::vpn
