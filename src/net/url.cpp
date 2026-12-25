#include "net/url.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace btui::net {
namespace {

bool ascii_alpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
bool ascii_digit(char c) { return c >= '0' && c <= '9'; }
bool ascii_alnum(char c) { return ascii_alpha(c) || ascii_digit(c); }
char ascii_lower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 32) : c; }
std::string lower_ascii(std::string_view s) {
  std::string out(s);
  for (char& c : out) c = ascii_lower(c);
  return out;
}

bool is_hex_digit(char c) {
  return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}
int hex_value(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  return c - 'A' + 10;
}

bool is_special_scheme(std::string_view s) {
  return s == "http" || s == "https" || s == "ws" || s == "wss" || s == "ftp" || s == "file";
}

// Leading/trailing C0 controls and spaces are trimmed; TAB/LF/CR are removed
// anywhere, as WHATWG URL requires.
std::string preprocess(std::string_view in) {
  size_t b = 0;
  size_t e = in.size();
  while (b < e && static_cast<unsigned char>(in[b]) <= 0x20) ++b;
  while (e > b && static_cast<unsigned char>(in[e - 1]) <= 0x20) --e;
  std::string out;
  out.reserve(e - b);
  for (size_t i = b; i < e; ++i) {
    const char c = in[i];
    if (c == '\t' || c == '\n' || c == '\r') continue;
    out.push_back(c);
  }
  return out;
}

// RFC 3492 punycode encoder (input already lowercased, all code points valid).
std::string punycode_encode(const std::u32string& input) {
  constexpr uint32_t kBase = 36, kTMin = 1, kTMax = 26, kSkew = 38, kDamp = 700, kInitBias = 72, kInitN = 128;
  auto digit = [](uint32_t d) -> char { return static_cast<char>(d < 26 ? 'a' + d : '0' + (d - 26)); };
  auto adapt = [](uint32_t delta, uint32_t numpoints, bool first) -> uint32_t {
    delta = first ? delta / kDamp : delta / 2;
    delta += delta / numpoints;
    uint32_t k = 0;
    while (delta > ((kBase - kTMin) * kTMax) / 2) {
      delta /= kBase - kTMin;
      k += kBase;
    }
    return k + (kBase - kTMin + 1) * delta / (delta + kSkew);
  };

  std::string out;
  uint32_t n = kInitN, delta = 0, bias = kInitBias;
  size_t basic = 0;
  for (const char32_t c : input) {
    if (c < 0x80) {
      out.push_back(static_cast<char>(c));
      ++basic;
    }
  }
  size_t handled = basic;
  if (basic > 0) out.push_back('-');
  while (handled < input.size()) {
    uint32_t m = 0xffffffffu;
    for (const char32_t c : input) {
      const uint32_t cp = static_cast<uint32_t>(c);
      if (cp >= n && cp < m) m = cp;
    }
    delta += (m - n) * static_cast<uint32_t>(handled + 1);
    n = m;
    for (const char32_t c : input) {
      const uint32_t cp = static_cast<uint32_t>(c);
      if (cp < n) ++delta;
      if (cp != n) continue;
      uint32_t q = delta;
      for (uint32_t k = kBase;; k += kBase) {
        const uint32_t t = k <= bias ? kTMin : (k >= bias + kTMax ? kTMax : k - bias);
        if (q < t) break;
        out.push_back(digit(t + (q - t) % (kBase - t)));
        q = (q - t) / (kBase - t);
      }
      out.push_back(digit(q));
      bias = adapt(delta, static_cast<uint32_t>(handled + 1), handled == basic);
      delta = 0;
      ++handled;
    }
    ++delta;
    ++n;
  }
  return out;
}

bool decode_utf8_strict(std::string_view s, size_t& i, char32_t& cp) {
  const unsigned char c = static_cast<unsigned char>(s[i]);
  if (c < 0x80) {
    cp = c;
    ++i;
    return true;
  }
  int extra = 0;
  char32_t v = 0;
  if ((c & 0xE0) == 0xC0) {
    extra = 1;
    v = c & 0x1F;
  } else if ((c & 0xF0) == 0xE0) {
    extra = 2;
    v = c & 0x0F;
  } else if ((c & 0xF8) == 0xF0) {
    extra = 3;
    v = c & 0x07;
  } else {
    return false;
  }
  if (i + static_cast<size_t>(extra) >= s.size()) return false;
  for (int k = 1; k <= extra; ++k) {
    const unsigned char cc = static_cast<unsigned char>(s[i + static_cast<size_t>(k)]);
    if ((cc & 0xC0) != 0x80) return false;
    v = static_cast<char32_t>((v << 6) | (cc & 0x3F));
  }
  if ((extra == 1 && v < 0x80) || (extra == 2 && v < 0x800) || (extra == 3 && v < 0x10000)) return false;
  if (v > 0x10FFFF || (v >= 0xD800 && v <= 0xDFFF)) return false;
  cp = v;
  i += static_cast<size_t>(extra) + 1;
  return true;
}

char32_t lower_cp(char32_t c) {
  if (c >= 'A' && c <= 'Z') return c + 32;
  // Latin-1 Supplement uppercase (À-Þ except ×): enough for common IDNs until
  // the full UTS #46 mapping table lands.
  if (c >= 0xC0 && c <= 0xDE && c != 0xD7) return c + 32;
  return c;
}

bool is_forbidden_host_char(unsigned char c) {
  if (c <= 0x20 || c == 0x7F) return true;
  switch (c) {
    case '#': case '/': case ':': case '<': case '>': case '?': case '@':
    case '[': case '\\': case ']': case '^': case '|': case '%':
      return true;
    default:
      return false;
  }
}

enum class Ipv4Result { NotNumeric, Valid, Invalid };

Ipv4Result parse_ipv4(std::string_view host, std::string& out) {
  std::vector<std::string_view> parts;
  size_t start = 0;
  for (;;) {
    const size_t dot = host.find('.', start);
    if (dot == std::string_view::npos) {
      parts.push_back(host.substr(start));
      break;
    }
    parts.push_back(host.substr(start, dot - start));
    start = dot + 1;
  }
  if (parts.size() > 1 && parts.back().empty()) parts.pop_back();

  auto is_number = [](std::string_view p) -> bool {
    if (p.empty()) return false;
    if (p.size() > 2 && p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
      for (size_t k = 2; k < p.size(); ++k) {
        if (!is_hex_digit(p[k])) return false;
      }
      return true;
    }
    for (const char c : p) {
      if (!ascii_digit(c)) return false;
    }
    return true;
  };
  if (parts.empty() || !is_number(parts.back())) return Ipv4Result::NotNumeric;
  if (parts.size() > 4) return Ipv4Result::Invalid;

  std::vector<uint64_t> nums;
  nums.reserve(parts.size());
  for (const std::string_view p : parts) {
    if (p.empty()) return Ipv4Result::Invalid;
    uint64_t v = 0;
    if (p.size() > 2 && p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
      for (size_t k = 2; k < p.size(); ++k) v = v * 16 + static_cast<uint64_t>(hex_value(p[k]));
    } else if (p.size() > 1 && p[0] == '0') {
      for (size_t k = 1; k < p.size(); ++k) {
        if (p[k] < '0' || p[k] > '7') return Ipv4Result::Invalid;
        v = v * 8 + static_cast<uint64_t>(p[k] - '0');
      }
    } else {
      for (const char c : p) v = v * 10 + static_cast<uint64_t>(c - '0');
    }
    if (v > 0xFFFFFFFFull) return Ipv4Result::Invalid;
    nums.push_back(v);
  }
  for (size_t k = 0; k + 1 < nums.size(); ++k) {
    if (nums[k] > 255) return Ipv4Result::Invalid;
  }
  const uint64_t last = nums.back();
  if (last >= (1ull << (8 * (5 - nums.size())))) return Ipv4Result::Invalid;
  uint64_t ip = last;
  for (size_t k = 0; k + 1 < nums.size(); ++k) ip += nums[k] << (8 * (3 - k));
  out = std::to_string((ip >> 24) & 0xFF) + "." + std::to_string((ip >> 16) & 0xFF) + "." +
        std::to_string((ip >> 8) & 0xFF) + "." + std::to_string(ip & 0xFF);
  return Ipv4Result::Valid;
}

bool is_single_dot(std::string_view seg) {
  return seg == "." || lower_ascii(seg) == "%2e";
}
bool is_double_dot(std::string_view seg) {
  const std::string l = lower_ascii(seg);
  return l == ".." || l == ".%2e" || l == "%2e." || l == "%2e%2e";
}

// RFC 3986 remove_dot_segments on a '/'-separated path.
std::string remove_dot_segments(std::string_view path) {
  std::vector<std::string> segs;
  size_t start = 0;
  for (;;) {
    const size_t slash = path.find('/', start);
    if (slash == std::string_view::npos) {
      segs.emplace_back(path.substr(start));
      break;
    }
    segs.emplace_back(path.substr(start, slash - start));
    start = slash + 1;
  }
  const bool absolute = !path.empty() && path[0] == '/';
  std::vector<std::string> out;
  out.reserve(segs.size());
  for (size_t k = 0; k < segs.size(); ++k) {
    const bool last = k + 1 == segs.size();
    if (is_single_dot(segs[k])) {
      if (last) out.emplace_back();
      continue;
    }
    if (is_double_dot(segs[k])) {
      if (out.size() > (absolute ? 1u : 0u)) out.pop_back();
      if (last) out.emplace_back();
      continue;
    }
    out.push_back(std::move(segs[k]));
  }
  std::string res;
  for (size_t k = 0; k < out.size(); ++k) {
    if (k > 0) res.push_back('/');
    res += out[k];
  }
  if (res.empty() && absolute) res = "/";
  return res;
}

struct Authority {
  std::string username;
  std::string password;
  std::string host;
  bool ipv6 = false;
  bool has_port = false;
  uint16_t port = 0;
};

bool parse_port(std::string_view p, Authority& a, std::string& err) {
  if (p.empty()) return true;
  uint32_t v = 0;
  for (const char c : p) {
    if (!ascii_digit(c)) {
      err = "invalid port";
      return false;
    }
    v = v * 10 + static_cast<uint32_t>(c - '0');
    if (v > 65535) {
      err = "port out of range";
      return false;
    }
  }
  a.has_port = true;
  a.port = static_cast<uint16_t>(v);
  return true;
}

bool parse_authority(std::string_view auth, bool special, bool file_scheme, Authority& a, std::string& err) {
  std::string_view hostport = auth;
  const size_t at = auth.rfind('@');
  if (at != std::string_view::npos) {
    const std::string_view ui = auth.substr(0, at);
    hostport = auth.substr(at + 1);
    const size_t colon = ui.find(':');
    if (colon == std::string_view::npos) {
      a.username = percent_encode(ui, " \"#<>?`{}/:@");
    } else {
      a.username = percent_encode(ui.substr(0, colon), " \"#<>?`{}/:@");
      a.password = percent_encode(ui.substr(colon + 1), " \"#<>?`{}/:@");
    }
  }

  if (!hostport.empty() && hostport.front() == '[') {
    const size_t close = hostport.find(']');
    if (close == std::string_view::npos) {
      err = "invalid URL: unterminated IPv6 address";
      return false;
    }
    const std::string_view h = hostport.substr(1, close - 1);
    if (h.empty()) {
      err = "invalid URL: empty IPv6 address";
      return false;
    }
    for (const char c : h) {
      if (!(is_hex_digit(c) || c == ':' || c == '.')) {
        err = "invalid URL: bad IPv6 address";
        return false;
      }
    }
    a.host = lower_ascii(h);
    a.ipv6 = true;
    const std::string_view rest = hostport.substr(close + 1);
    if (!rest.empty()) {
      if (rest.front() != ':') {
        err = "invalid URL: unexpected text after IPv6 address";
        return false;
      }
      if (!parse_port(rest.substr(1), a, err)) return false;
    }
    return true;
  }

  std::string_view host = hostport;
  const size_t colon = hostport.rfind(':');
  if (colon != std::string_view::npos) {
    if (!parse_port(hostport.substr(colon + 1), a, err)) return false;
    host = hostport.substr(0, colon);
  }

  // Percent-decode the host, then apply IDNA-lite / IPv4 rules.
  std::string decoded = percent_decode(host);
  if (special) {
    if (decoded.empty()) {
      if (!file_scheme) {
        err = "invalid URL: missing host";
        return false;
      }
      return true;
    }
    std::string ascii;
    if (!idna_to_ascii(decoded, ascii)) {
      err = "invalid URL: bad host name";
      return false;
    }
    std::string canon;
    const Ipv4Result v4 = parse_ipv4(ascii, canon);
    if (v4 == Ipv4Result::Invalid) {
      err = "invalid URL: bad IPv4 address";
      return false;
    }
    a.host = v4 == Ipv4Result::Valid ? canon : ascii;
    return true;
  }

  for (const char ch : decoded) {
    const unsigned char c = static_cast<unsigned char>(ch);
    if (c <= 0x20 || c == 0x7F || std::string_view("#/:<>?@[\\]^|").find(ch) != std::string_view::npos) {
      err = "invalid URL: bad host name";
      return false;
    }
  }
  a.host = lower_ascii(decoded);
  return true;
}

}  // namespace

// ---------------------------------------------------------------- helpers

bool host_is_ip(std::string_view host) {
  if (host.find(':') != std::string_view::npos) return true;
  if (host.empty()) return false;
  bool digits_only = true;
  for (const char c : host) {
    if (c == '.') continue;
    if (!ascii_digit(c)) {
      digits_only = false;
      break;
    }
  }
  if (!digits_only) return false;
  std::string canon;
  return parse_ipv4(host, canon) == Ipv4Result::Valid;
}

bool idna_to_ascii(std::string_view host, std::string& out) {
  out.clear();
  if (host.empty()) return true;
  std::u32string cps;
  cps.reserve(host.size());
  size_t i = 0;
  while (i < host.size()) {
    char32_t cp = 0;
    if (!decode_utf8_strict(host, i, cp)) return false;
    if (cp == 0x3002 || cp == 0xFF0E || cp == 0xFF61) cp = '.';
    cp = lower_cp(cp);
    const unsigned char ascii = cp < 0x80 ? static_cast<unsigned char>(cp) : 0;
    if (cp < 0x80 && is_forbidden_host_char(ascii) && ascii != '%') return false;
    if (cp == '%') return false;
    cps.push_back(cp);
  }

  std::vector<std::u32string> labels;
  std::u32string cur;
  for (const char32_t c : cps) {
    if (c == '.') {
      labels.push_back(cur);
      cur.clear();
    } else {
      cur.push_back(c);
    }
  }
  labels.push_back(cur);

  std::string result;
  for (size_t li = 0; li < labels.size(); ++li) {
    const std::u32string& label = labels[li];
    const bool last = li + 1 == labels.size();
    if (label.empty()) {
      if (last && li > 0) {
        result.push_back('.');  // trailing dot (fully qualified name) is kept
        break;
      }
      return false;
    }
    bool ascii_only = true;
    for (const char32_t c : label) {
      if (c >= 0x80) {
        ascii_only = false;
        break;
      }
    }
    std::string a;
    if (ascii_only) {
      for (const char32_t c : label) {
        const char ch = static_cast<char>(c);
        if (!(ascii_alnum(ch) || ch == '-' || ch == '_')) return false;
        a.push_back(ch);
      }
    } else {
      a = "xn--" + punycode_encode(label);
    }
    if (a.size() > 63) return false;
    if (!result.empty()) result.push_back('.');
    result += a;
  }
  if (result.size() > 253) return false;
  out = std::move(result);
  return true;
}

std::string percent_encode(std::string_view s, std::string_view extra_chars) {
  static constexpr char kHex[] = "0123456789ABCDEF";
  std::string out;
  out.reserve(s.size());
  for (const char ch : s) {
    const unsigned char c = static_cast<unsigned char>(ch);
    if (c < 0x20 || c > 0x7E || extra_chars.find(ch) != std::string_view::npos) {
      out.push_back('%');
      out.push_back(kHex[c >> 4]);
      out.push_back(kHex[c & 15]);
    } else {
      out.push_back(ch);
    }
  }
  return out;
}

std::string percent_decode(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '%' && i + 2 < s.size() && is_hex_digit(s[i + 1]) && is_hex_digit(s[i + 2])) {
      out.push_back(static_cast<char>((hex_value(s[i + 1]) << 4) | hex_value(s[i + 2])));
      i += 2;
    } else {
      out.push_back(s[i]);
    }
  }
  return out;
}

// ---------------------------------------------------------------- Url

bool Url::is_special() const { return is_special_scheme(scheme); }
bool Url::is_http() const { return scheme == "http" || scheme == "https"; }

uint16_t Url::default_port() const {
  if (scheme == "http" || scheme == "ws") return 80;
  if (scheme == "https" || scheme == "wss") return 443;
  if (scheme == "ftp") return 21;
  return 0;
}

uint16_t Url::effective_port() const { return has_port ? port : default_port(); }

std::string Url::host_serialized() const {
  if (ipv6) return "[" + host + "]";
  return host;
}

std::string Url::host_header() const {
  std::string out = host_serialized();
  if (has_port && port != default_port()) out += ":" + std::to_string(port);
  return out;
}

std::string Url::authority() const {
  std::string out;
  if (!username.empty() || !password.empty()) {
    out += username;
    if (!password.empty()) out += ":" + password;
    out += "@";
  }
  out += host_header();
  return out;
}

std::string Url::origin() const {
  if (host.empty() && !is_special()) return scheme + ":";
  return scheme + "://" + host_header();
}

std::string Url::path_query() const {
  std::string out = path.empty() && is_special() ? "/" : path;
  if (has_query) out += "?" + query;
  return out;
}

std::string Url::serialize(bool with_fragment) const {
  std::string out = scheme + ":";
  if (!host.empty() || is_special() || !username.empty() || !password.empty()) {
    out += "//";
    out += authority();
    if (is_special() && path.empty()) out += "/";
  }
  out += path;
  if (has_query) out += "?" + query;
  if (with_fragment && has_fragment) out += "#" + fragment;
  return out;
}

// ---------------------------------------------------------------- parser

std::optional<Url> parse_url(std::string_view input, const Url* base, std::string* err_out) {
  std::string err;
  auto fail = [&](std::string msg) -> std::optional<Url> {
    if (err_out != nullptr) *err_out = std::move(msg);
    return std::nullopt;
  };

  const std::string s = preprocess(input);

  // Scheme? (ALPHA *( ALPHA / DIGIT / "+" / "-" / "." ) ":")
  size_t scheme_len = 0;
  if (!s.empty() && ascii_alpha(s[0])) {
    size_t k = 1;
    while (k < s.size() && (ascii_alnum(s[k]) || s[k] == '+' || s[k] == '-' || s[k] == '.')) ++k;
    if (k < s.size() && s[k] == ':') scheme_len = k;
  }

  std::string absolute;
  if (scheme_len > 0) {
    absolute = s;
  } else {
    if (base == nullptr || !base->valid()) return fail("invalid URL: missing scheme");
    std::string ref = s;
    if (base->is_special()) {
      // Leading backslashes act as slashes (so "\\\\host" is scheme-relative);
      // later ones are handled as path separators by the absolute parse below.
      size_t lead = 0;
      while (lead < ref.size() && (ref[lead] == '/' || ref[lead] == '\\')) ++lead;
      for (size_t k = 0; k < lead; ++k) ref[k] = '/';
    }
    if (ref.empty()) {
      absolute = base->serialize(false);
    } else if (ref.rfind("//", 0) == 0) {
      absolute = base->scheme + ":" + ref;
    } else if (ref[0] == '/') {
      absolute = base->origin() + ref;
    } else if (ref[0] == '?') {
      absolute = base->origin() + base->path + ref;
    } else if (ref[0] == '#') {
      absolute = base->serialize(false) + ref;
    } else {
      std::string dir = base->path;
      const size_t slash = dir.rfind('/');
      dir = slash == std::string::npos ? std::string("/") : dir.substr(0, slash + 1);
      absolute = base->origin() + dir + ref;
    }
  }

  Url out;
  const size_t colon = absolute.find(':');
  out.scheme = lower_ascii(std::string_view(absolute).substr(0, colon));
  std::string rest = absolute.substr(colon + 1);
  const bool special = out.is_special();
  const bool file_scheme = out.scheme == "file";
  if (special && !file_scheme) {
    // Special schemes ignore any number of slashes/backslashes before the host.
    size_t k = 0;
    while (k < rest.size() && (rest[k] == '/' || rest[k] == '\\')) ++k;
    rest.erase(0, k);
  }

  bool has_authority = false;
  if (file_scheme) {
    has_authority = rest.rfind("//", 0) == 0;
    if (has_authority) rest.erase(0, 2);
  } else if (special) {
    has_authority = true;
  } else if (rest.rfind("//", 0) == 0) {
    has_authority = true;
    rest.erase(0, 2);
  }

  if (has_authority) {
    size_t end = rest.find_first_of(special ? "/\\?#" : "/?#");
    if (end == std::string::npos) end = rest.size();
    const std::string auth = rest.substr(0, end);
    rest.erase(0, end);
    Authority a;
    if (!parse_authority(auth, special, file_scheme, a, err)) return fail(err);
    out.username = std::move(a.username);
    out.password = std::move(a.password);
    out.host = std::move(a.host);
    out.ipv6 = a.ipv6;
    out.has_port = a.has_port;
    out.port = a.port;
  }

  // Fragment, then query, then the path.
  std::string_view tail(rest);
  const size_t hash = tail.find('#');
  if (hash != std::string_view::npos) {
    out.has_fragment = true;
    out.fragment = percent_encode(tail.substr(hash + 1), " \"<>`");
    tail = tail.substr(0, hash);
  }
  const size_t qmark = tail.find('?');
  if (qmark != std::string_view::npos) {
    out.has_query = true;
    out.query = percent_encode(tail.substr(qmark + 1), " \"#<>'");
    tail = tail.substr(0, qmark);
  }
  const std::string_view raw_path = tail;

  if (special) {
    std::string p = raw_path.empty() ? std::string("/") : std::string(raw_path);
    for (char& c : p) {
      if (c == '\\') c = '/';  // WHATWG: backslashes are path separators in special URLs
    }
    out.path = percent_encode(remove_dot_segments(p), " \"#<>?`{}");
    if (out.path.empty()) out.path = "/";
  } else if (has_authority) {
    // Non-special URLs keep an empty path empty: btui://capture has no "/".
    out.path = raw_path.empty() ? std::string() : percent_encode(remove_dot_segments(raw_path), " \"#<>?`{}");
  } else {
    out.path = percent_encode(raw_path, " \"<>`");
  }

  return out;
}

}  // namespace btui::net
