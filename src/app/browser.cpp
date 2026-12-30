#include "app/browser.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <unistd.h>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "html/font_face.hpp"
#include "image/art.hpp"
#include "net/url.hpp"
#include "image/png.hpp"
#include "version.hpp"

namespace btui::app {
namespace {

using term::Style;
using term::Color;

Style S(int fg, int bg, bool bold = false, bool dim = false, bool underline = false, bool reverse = false) {
  Style s;
  s.fg.v = fg;
  s.bg.v = bg;
  s.bold = bold;
  s.dim = dim;
  s.underline = underline;
  s.reverse = reverse;
  return s;
}

int disp_width(std::string_view s) {
  int w = 0;
  size_t i = 0;
  while (i < s.size()) {
    const char32_t cp = term::next_cp(s, i);
    w += term::char_width(cp);
  }
  return w;
}

// Column (display cells) at which byte offset idx starts.
int col_of_byte(std::string_view s, size_t idx) {
  int col = 0;
  size_t i = 0;
  while (i < s.size() && i < idx) {
    const size_t before = i;
    const char32_t cp = term::next_cp(s, i);
    col += term::char_width(cp);
    if (i > idx) {
      (void)before;
      break;
    }
  }
  return col;
}

// Byte range [begin,end) of the substring visible from display column start
// up to at most max_w cells.
std::pair<size_t, size_t> byte_range_cols(std::string_view s, int start_col, int max_w) {
  size_t begin = s.size();
  size_t end = s.size();
  int col = 0;
  int used = 0;
  size_t i = 0;
  while (i < s.size()) {
    const size_t before = i;
    const char32_t cp = term::next_cp(s, i);
    const int cw = term::char_width(cp);
    if (cw == 0) continue;
    if (col >= start_col) {
      if (begin == s.size()) begin = before;
      if (used + cw > max_w) {
        end = before;
        return {begin, end};
      }
      used += cw;
      end = i;
    }
    col += cw;
  }
  if (begin == s.size()) return {s.size(), s.size()};
  return {begin, end};
}

size_t prev_boundary(std::string_view s, size_t i) {
  if (i == 0) return 0;
  --i;
  while (i > 0 && (static_cast<unsigned char>(s[i]) & 0xc0) == 0x80) --i;
  return i;
}

size_t next_boundary(std::string_view s, size_t i) {
  if (i >= s.size()) return s.size();
  ++i;
  while (i < s.size() && (static_cast<unsigned char>(s[i]) & 0xc0) == 0x80) ++i;
  return i;
}

void insert_cp(std::string& s, size_t& cursor, char32_t cp) {
  std::string tmp;
  term::append_utf8(tmp, cp);
  s.insert(cursor, tmp);
  cursor += tmp.size();
}

int utf8_cells(std::string_view s) {
  int w = 0;
  size_t i = 0;
  while (i < s.size()) {
    const char32_t cp = term::next_cp(s, i);
    const int cw = term::char_width(cp);
    if (cw > 0) w += cw;
  }
  return w;
}

int utf8_prefix_cells(std::string_view s, size_t n) {
  n = std::min(n, s.size());
  int w = 0;
  size_t i = 0;
  while (i < n) {
    const char32_t cp = term::next_cp(s, i);
    const int cw = term::char_width(cp);
    if (cw > 0) w += cw;
  }
  return w;
}

std::string utf8_fit_cells(std::string_view s, int want) {
  std::string out;
  int w = 0;
  size_t i = 0;
  while (i < s.size()) {
    const size_t start = i;
    const char32_t cp = term::next_cp(s, i);
    const int cw = term::char_width(cp);
    if (cw <= 0) continue;
    if (w + cw > want) break;
    out.append(s.substr(start, i - start));
    w += cw;
  }
  if (w < want) out.append(static_cast<size_t>(want - w), ' ');
  return out;
}

std::string utf8_cell_slice(std::string_view fitted, int from, int to) {
  std::string out;
  int w = 0;
  size_t i = 0;
  while (i < fitted.size()) {
    const size_t start = i;
    const char32_t cp = term::next_cp(fitted, i);
    const int cw = std::max(1, term::char_width(cp));
    if (w >= from && w + cw <= to) out.append(fitted.substr(start, i - start));
    w += cw;
    if (w >= to) break;
  }
  while (utf8_cells(out) < to - from) out.push_back(' ');
  return out;
}

std::string password_bullets_sv(std::string_view text) {
  std::string bullets;
  size_t i = 0;
  while (i < text.size()) {
    (void)term::next_cp(text, i);
    bullets += "\xE2\x80\xA2";
  }
  return bullets;
}

void append_page_run(std::vector<html::PageRun>& out, html::PageRun r) {
  if (r.text.empty()) return;
  if (!out.empty() && out.back().style == r.style && out.back().link == r.link &&
      out.back().control == r.control && out.back().widget == r.widget &&
      out.back().field_text == r.field_text && out.back().caret == r.caret) {
    out.back().text += r.text;
    return;
  }
  out.push_back(std::move(r));
}

std::string trim_ascii(std::string s) {
  size_t a = 0;
  size_t b = s.size();
  while (a < b && std::isspace(static_cast<unsigned char>(s[a])) != 0) ++a;
  while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1])) != 0) --b;
  return s.substr(a, b - a);
}

std::string url_encode(std::string_view s) {
  static constexpr char kHex[] = "0123456789ABCDEF";
  std::string out;
  for (const char ch : s) {
    const auto c = static_cast<unsigned char>(ch);
    if (std::isalnum(static_cast<int>(c)) != 0 || c == '-' || c == '_' || c == '.' || c == '~') {
      out.push_back(static_cast<char>(c));
    } else if (c == ' ') {
      out.push_back('+');
    } else {
      out.push_back('%');
      out.push_back(kHex[c >> 4]);
      out.push_back(kHex[c & 0x0f]);
    }
  }
  return out;
}

std::string display_url(const std::string& url) {
  // Show the URL as-is; btui internal pages read better without the scheme.
  return url;
}

// Substring of s covering display columns [c0, c1).
std::string slice_cols(std::string_view s, int c0, int c1) {
  std::string out;
  int col = 0;
  size_t i = 0;
  while (i < s.size()) {
    const size_t before = i;
    const char32_t cp = term::next_cp(s, i);
    const int cw = term::char_width(cp);
    if (cw <= 0) continue;
    if (col >= c1) break;
    if (col >= c0) out.append(s.substr(before, i - before));
    col += cw;
  }
  return out;
}

int count_cps(std::string_view s) {
  int n = 0;
  size_t i = 0;
  while (i < s.size()) {
    (void)term::next_cp(s, i);
    ++n;
  }
  return n;
}

std::string base64(std::string_view in) {
  static constexpr char kTable[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve((in.size() + 2) / 3 * 4);
  size_t i = 0;
  while (i + 2 < in.size()) {
    const uint32_t v = (static_cast<uint32_t>(static_cast<unsigned char>(in[i])) << 16) |
                       (static_cast<uint32_t>(static_cast<unsigned char>(in[i + 1])) << 8) |
                       static_cast<uint32_t>(static_cast<unsigned char>(in[i + 2]));
    out.push_back(kTable[(v >> 18) & 63]);
    out.push_back(kTable[(v >> 12) & 63]);
    out.push_back(kTable[(v >> 6) & 63]);
    out.push_back(kTable[v & 63]);
    i += 3;
  }
  const size_t rest = in.size() - i;
  if (rest == 1) {
    const uint32_t v = static_cast<uint32_t>(static_cast<unsigned char>(in[i])) << 16;
    out.push_back(kTable[(v >> 18) & 63]);
    out.push_back(kTable[(v >> 12) & 63]);
    out += "==";
  } else if (rest == 2) {
    const uint32_t v = (static_cast<uint32_t>(static_cast<unsigned char>(in[i])) << 16) |
                       (static_cast<uint32_t>(static_cast<unsigned char>(in[i + 1])) << 8);
    out.push_back(kTable[(v >> 18) & 63]);
    out.push_back(kTable[(v >> 12) & 63]);
    out.push_back(kTable[(v >> 6) & 63]);
    out.push_back('=');
  }
  return out;
}

void write_stdout_all(std::string_view s) {
  size_t off = 0;
  while (off < s.size()) {
    const ssize_t n = ::write(STDOUT_FILENO, s.data() + off, s.size() - off);
    if (n < 0) {
      if (errno == EINTR) continue;
      break;
    }
    off += static_cast<size_t>(n);
  }
}

// Put text on the terminal clipboard with OSC 52 (supported by most modern
// terminals: kitty, foot, wezterm, alacritty, iTerm2, Windows Terminal).
void copy_to_clipboard(const std::string& text) {
  std::string seq = "\x1b]52;c;";
  seq += base64(text);
  seq.push_back('\x07');
  write_stdout_all(seq);
}

// Draw one page row: the text, then any selection cells [hl0, hl1) and the
// cursor cell (cur_col < 0 means no cursor). Columns are relative to the row.
void draw_page_row(term::Screen& s, const Palette& p, int x, int y, int tw, std::string_view text,
                   const Style& base, int hl0, int hl1, int cur_col, int skip_cols = 0) {
  int col = 0;
  size_t i = 0;
  while (i < text.size()) {
    const char32_t cp = term::next_cp(text, i);
    const int cw = term::char_width(cp);
    if (cw <= 0) continue;
    if (col + cw <= skip_cols) { col += cw; continue; }
    const int vcol = col - skip_cols;
    if (vcol + cw > tw) break;
    Style st = base;
    if (hl1 > hl0 && col >= hl0 && col < hl1) st = p.page_selection;
    if (cur_col >= col && cur_col < col + cw) {
      st = base;
      st.reverse = !st.reverse;
    }
    s.set(x + vcol, y, cp, st);
    if (cw == 2) s.set(x + vcol + 1, y, 0, st);
    col += cw;
  }
  for (int vcol = std::max(0, col - skip_cols); vcol < tw; ++vcol) {
    const int lcol = vcol + skip_cols;
    const bool cur = lcol == cur_col;
    const bool hl = hl1 > hl0 && lcol >= hl0 && lcol < hl1;
    if (!cur && !hl) {
      if (cur_col < 0 || lcol > cur_col) break;  // nothing left to draw
      continue;
    }
    Style st = cur ? base : p.page_selection;
    if (cur) st.reverse = !st.reverse;
    s.set(x + vcol, y, U' ', st);
  }
}


// Draws one row made of styled runs (an HTML document line). focus_ctl is the
// focused control index or -1: a focused control's frame and caret cell are
// drawn reversed. mono strips CSS colours (the Mono theme is monochrome).
void draw_page_runs(term::Screen& s, const Palette& p, int x, int y, int tw, const std::vector<html::PageRun>& runs,
                    int hl0, int hl1, int cur_col, int focus_ctl, bool mono, int skip_cols = 0) {
  int col = 0;
  bool full = false;
  for (const html::PageRun& run : runs) {
    term::Style base = run.style;
    if (mono) {
      base.fg.v = -1;
      base.bg.v = -1;
      base.decoration_color.v = -1;
    }
    size_t i = 0;
    while (i < run.text.size()) {
      const char32_t cp = term::next_cp(run.text, i);
      const int cw = term::char_width(cp);
      if (cw <= 0) continue;
      if (col + cw <= skip_cols) { col += cw; continue; }
      const int vcol = col - skip_cols;
      if (vcol + cw > tw) {
        full = true;
        break;
      }
      term::Style st = base;
      if (focus_ctl >= 0 && run.control == focus_ctl && (run.caret || (run.widget && !run.field_text))) {
        st.reverse = !st.reverse;
      }
      if (hl1 > hl0 && col >= hl0 && col < hl1) st = p.page_selection;
      if (cur_col >= col && cur_col < col + cw) {
        st = base;
        st.reverse = !st.reverse;
      }
      s.set(x + vcol, y, cp, st);
      if (cw == 2) s.set(x + vcol + 1, y, 0, st);
      col += cw;
    }
    if (full) break;
  }
  for (int vcol = std::max(0, col - skip_cols); vcol < tw; ++vcol) {
    const int lcol = vcol + skip_cols;
    const bool cur = lcol == cur_col;
    const bool hl = hl1 > hl0 && lcol >= hl0 && lcol < hl1;
    if (!cur && !hl) {
      if (cur_col < 0 || lcol > cur_col) break;
      continue;
    }
    term::Style st = cur ? p.page : p.page_selection;
    if (cur) st.reverse = !st.reverse;
    s.set(x + vcol, y, U' ', st);
  }
}

// ---- response body to display lines -------------------------------------

// Makes one logical line of response bytes safe for the terminal: valid UTF-8
// is kept, invalid bytes and control characters become U+FFFD, tabs expand to
// the next 8-column stop.
std::string sanitize_page_line(std::string_view raw) {
  std::string clean;
  clean.reserve(raw.size());
  int cells = 0;
  size_t i = 0;
  while (i < raw.size()) {
    const unsigned char c = static_cast<unsigned char>(raw[i]);
    if (c < 0x20 || c == 0x7f) {
      if (c == '\t') {
        const int spaces = 8 - (cells % 8);
        clean.append(static_cast<size_t>(spaces), ' ');
        cells += spaces;
      } else {
        term::append_utf8(clean, 0xFFFD);
        cells += 1;
      }
      ++i;
      continue;
    }
    if (c < 0x80) {
      clean.push_back(static_cast<char>(c));
      cells += 1;
      ++i;
      continue;
    }
    size_t len = 0;
    char32_t cp = 0;
    if ((c & 0xE0) == 0xC0) {
      len = 2;
      cp = c & 0x1F;
    } else if ((c & 0xF0) == 0xE0) {
      len = 3;
      cp = c & 0x0F;
    } else if ((c & 0xF8) == 0xF0) {
      len = 4;
      cp = c & 0x07;
    }
    bool ok = len != 0 && i + len <= raw.size();
    for (size_t k = 1; ok && k < len; ++k) {
      const unsigned char cc = static_cast<unsigned char>(raw[i + k]);
      if ((cc & 0xC0) != 0x80) ok = false;
      else cp = (cp << 6) | (cc & 0x3F);
    }
    if (ok) {
      const bool overlong = (len == 2 && cp < 0x80) || (len == 3 && cp < 0x800) || (len == 4 && cp < 0x10000);
      if (overlong || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) ok = false;
    }
    if (!ok) {
      term::append_utf8(clean, 0xFFFD);
      cells += 1;
      ++i;
      continue;
    }
    if (cp >= 0x80 && cp <= 0x9F) {
      // C1 control characters have no business reaching the terminal.
      term::append_utf8(clean, 0xFFFD);
      cells += 1;
    } else {
      const int cw = term::char_width(cp);
      clean.append(raw.substr(i, len));
      cells += std::max(0, cw);
    }
    i += len;
  }
  return clean;
}

// Word-wraps clean text to width cells, appending lines to out. Returns false
// when the output hit max_lines before all text was placed.
bool wrap_page_line(const std::string& clean, int width, size_t max_lines, std::vector<std::string>& out) {
  if (clean.empty()) {
    if (out.size() >= max_lines) return false;
    out.emplace_back();
    return true;
  }
  const size_t start_lines = out.size();
  const size_t n = clean.size();
  size_t i = 0;
  while (i < n) {
    size_t j = i;
    int col = 0;
    size_t last_space = std::string::npos;
    while (j < n) {
      const size_t k = j;
      const char32_t cp = term::next_cp(clean, j);
      const int cw = term::char_width(cp);
      if (col + cw > width) {
        j = k;
        break;
      }
      col += cw;
      if (cp == U' ') last_space = j;
    }
    if (j >= n) {
      if (out.size() >= max_lines) return false;
      out.push_back(clean.substr(i));
      i = n;
      break;
    }
    if (j == i) {
      // A single code point wider than the line: emit it alone to make progress.
      size_t k = i;
      term::next_cp(clean, k);
      if (out.size() >= max_lines) return false;
      out.push_back(clean.substr(i, k - i));
      i = k;
      continue;
    }
    size_t cut = j;
    size_t next = j;
    if (last_space != std::string::npos && last_space > i) {
      cut = last_space;
      next = last_space;
      while (cut > i && clean[cut - 1] == ' ') --cut;
    }
    while (next < n && clean[next] == ' ') ++next;
    if (cut > i) {
      if (out.size() >= max_lines) return false;
      out.push_back(clean.substr(i, cut - i));
    }
    i = next;
    if (i < n && out.size() >= max_lines) return false;
  }
  if (out.size() == start_lines) {
    // Only spaces: keep the blank line so the shape of the body survives.
    if (out.size() >= max_lines) return false;
    out.emplace_back();
  }
  return true;
}

// Splits a response body into wrapped, display-safe lines, at most max_lines.
std::vector<std::string> body_to_page_lines(std::string_view body, int width, size_t max_lines, bool& truncated) {
  truncated = false;
  std::vector<std::string> out;
  if (width < 1) width = 1;
  const size_t n = body.size();
  size_t i = 0;
  while (i < n) {
    size_t e = i;
    while (e < n && body[e] != '\n' && body[e] != '\r') ++e;
    const std::string clean = sanitize_page_line(body.substr(i, e - i));
    if (!wrap_page_line(clean, width, max_lines, out)) {
      truncated = true;
      return out;
    }
    if (e >= n) break;
    if (body[e] == '\r' && e + 1 < n && body[e + 1] == '\n') {
      i = e + 2;
    } else {
      i = e + 1;
    }
    if (i >= n) break;  // a final newline does not add a blank line
    if (out.size() >= max_lines) {
      truncated = true;
      return out;
    }
  }
  return out;
}

}  // namespace

const Palette& Browser::palette() const {
  static const Palette kDefault = [] {
    Palette p;
    p.tabbar = S(250, 235);
    p.tab = S(250, 235);
    p.tab_active = S(16, 255, true);
    p.plus = S(45, 235, true);
    p.toolbar = S(252, 238);
    p.btn = S(252, 238, true);
    p.btn_disabled = S(240, 238);
    p.btn_active = S(16, 45, true);
    p.address = S(252, 234);
    p.address_focus = S(16, 255, true);
    p.address_placeholder = S(245, 234, false, true);
    p.page = S(-1, -1);
    p.page_heading = S(45, -1, true);
    p.page_strong = S(255, -1, true);
    p.page_dim = S(245, -1);
    p.page_accent = S(39, -1, true);
    p.page_selection = S(16, 153);
    p.status_lock = S(231, 160, true);
    p.menu_border = S(39, 237);
    p.menu_bg = S(252, 237);
    p.menu_title = S(45, 237, true);
    p.menu_sel = S(16, 45, true);
    p.menu_value = S(255, 237, true);
    p.modal_border = S(45, 237);
    p.modal_bg = S(252, 237);
    p.modal_title = S(45, 237, true);
    return p;
  }();
  static const Palette kHighContrast = [] {
    Palette p;
    p.tabbar = S(231, 16);
    p.tab = S(231, 16);
    p.tab_active = S(16, 226, true);
    p.plus = S(226, 16, true);
    p.toolbar = S(231, 16);
    p.btn = S(231, 16, true);
    p.btn_disabled = S(244, 16);
    p.btn_active = S(16, 226, true);
    p.address = S(231, 16, false, false, true);
    p.address_focus = S(16, 231, true);
    p.address_placeholder = S(250, 16, false, true, true);
    p.page = S(231, 16);
    p.page_heading = S(226, 16, true);
    p.page_strong = S(231, 16, true);
    p.page_dim = S(250, 16);
    p.page_accent = S(226, 16, true);
    p.page_selection = S(16, 226);
    p.status_lock = S(16, 226, true);
    p.menu_border = S(231, 16);
    p.menu_bg = S(231, 16);
    p.menu_title = S(226, 16, true);
    p.menu_sel = S(16, 226, true);
    p.menu_value = S(226, 16, true);
    p.modal_border = S(231, 16);
    p.modal_bg = S(231, 16);
    p.modal_title = S(226, 16, true);
    return p;
  }();
  static const Palette kMono = [] {
    Palette p;
    p.tabbar = S(-1, -1);
    p.tab = S(-1, -1, false, true);
    p.tab_active = S(-1, -1, true, false, false, true);
    p.plus = S(-1, -1, true);
    p.toolbar = S(-1, -1);
    p.btn = S(-1, -1, true);
    p.btn_disabled = S(-1, -1, false, true);
    p.btn_active = S(-1, -1, true, false, false, true);
    p.address = S(-1, -1, false, false, true);
    p.address_focus = S(-1, -1, true, false, true);
    p.address_placeholder = S(-1, -1, false, true, true);
    p.page = S(-1, -1);
    p.page_heading = S(-1, -1, true, false, true);
    p.page_strong = S(-1, -1, true);
    p.page_dim = S(-1, -1, false, true);
    p.page_accent = S(-1, -1, true, false, true);
    p.page_selection = S(-1, -1, false, false, false, true);
    p.status_lock = S(-1, -1, true, false, false, true);
    p.menu_border = S(-1, -1, true);
    p.menu_bg = S(-1, -1);
    p.menu_title = S(-1, -1, true, false, true);
    p.menu_sel = S(-1, -1, true, false, false, true);
    p.menu_value = S(-1, -1, true, false, true);
    p.modal_border = S(-1, -1, true);
    p.modal_bg = S(-1, -1);
    p.modal_title = S(-1, -1, true, false, true);
    return p;
  }();
  switch (theme_) {
    case ThemeKind::HighContrast: return kHighContrast;
    case ThemeKind::Mono: return kMono;
    case ThemeKind::Default: break;
  }
  return kDefault;
}

const char* Browser::theme_name() const {
  switch (theme_) {
    case ThemeKind::HighContrast: return "High contrast";
    case ThemeKind::Mono: return "Mono";
    case ThemeKind::Default: break;
  }
  return "Default";
}

std::string Browser::search_url(const std::string& query) const {
  const std::string& prefix = search_engines_[search_idx_].second;
  return prefix + url_encode(query);
}

std::string Browser::normalize_input(const std::string& raw) const {
  const std::string s = trim_ascii(raw);
  if (s.empty()) return home_;

  if (s == "btui" || s == "btui:") return "btui://newtab";
  if (s.rfind("btui://", 0) == 0) return s;
  if (s.rfind("btui:", 0) == 0) return "btui://" + s.substr(5);

  bool has_space = false;
  for (const char c : s) {
    if (std::isspace(static_cast<unsigned char>(c)) != 0) {
      has_space = true;
      break;
    }
  }
  if (!has_space) {
    const size_t p = s.find("://");
    if (p != std::string::npos && p > 0) {
      bool ok = std::isalpha(static_cast<unsigned char>(s[0])) != 0;
      for (size_t i = 1; i < p && ok; ++i) {
        const char c = s[i];
        if (!(std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '+' || c == '-' || c == '.')) ok = false;
      }
      if (ok) return s;
    }
    if (s.rfind("localhost", 0) == 0 || s.rfind("127.", 0) == 0 || s.rfind("[::1]", 0) == 0) {
      return "http://" + s;
    }
    if (s.find('.') != std::string::npos) return "https://" + s;
  }
  return search_url(s);
}

bool Browser::is_network_url(const std::string& url) {
  return url.rfind("http://", 0) == 0 || url.rfind("https://", 0) == 0;
}

void Browser::start_entry_load(HistoryEntry& e) {
  page_press_ = {};
  dragging_ = false;
  e.resource_pending = false;
  e.resource_pending_css = false;
  e.resource_pending_images = false;
  e.resource_pending_since = {};
  e.resource_last_update = {};
  e.doc.reset();
  e.job.reset();
  e.loading = false;
  e.session.reset();
  e.frames.clear();
  e.session_rev = 0;
  e.scripting_checked = false;
  e.scripting_needed = false;
  e.initial_paint_done = false;
  // A load starts with a fresh document state and layout; the old rendered
  // page must not be used with the new document.
  e.state.reset();
  e.resources.reset();
  e.resources_rev = 0;
  e.resource_pending = false;
  e.resource_pending_css = false;
  e.resource_pending_images = false;
  e.resource_pending_since = {};
  e.resource_last_update = {};
  e.rendered.reset();
  e.rendered_base.reset();
  e.rendered_line0 = 0;
  e.rendered_w = -1;
  e.rendered_h = -1;
  e.rendered_dirty = true;
  if (is_network_url(e.url)) {
    e.loading = true;
    if (e.post) e.job = start_fetch_post(e.url, e.post_body);
    else e.job = start_fetch(e.url);
  }
}

void Browser::navigate_input(const std::string& text) { navigate_to(normalize_input(text), false, std::string()); }

void Browser::navigate_to(const std::string& url, bool use_post, const std::string& post_body) {
  navigate_tab(cur_, url, use_post, post_body, false);
}

void Browser::navigate_tab(size_t ti, const std::string& url, bool use_post,
                           const std::string& post_body, bool replace) {
  if (ti >= tabs_.size()) return;
  Tab& t = tabs_[ti];
  if (t.entries.empty()) {
    t.entries.push_back(HistoryEntry{});
    t.entries.back().url = home_;
    t.hist = 0;
  }
  if (!replace && !use_post && t.url() == url) return;
  if (replace) {
    HistoryEntry& e = t.entry();
    e.url = url;
    e.post = use_post;
    e.post_body = use_post ? post_body : std::string();
    e.view = PageView{};
    start_entry_load(e);
  } else {
    if (t.hist + 1 < t.entries.size()) t.entries.resize(t.hist + 1);
    HistoryEntry e;
    e.url = url;
    e.post = use_post;
    if (use_post) e.post_body = post_body;
    t.entries.push_back(std::move(e));
    t.hist = t.entries.size() - 1;
    // A new document starts with no scroll, cursor or selection, and any input
    // the previous page had locked is released.
    t.lock_keys = false;
    t.lock_mouse = false;
    if (ti == cur_) dragging_ = false;
    start_entry_load(t.entry());
  }
  if (url == "btui://capture") {
    t.lock_keys = true;
    t.lock_mouse = true;
    if (ti == cur_) notice_ = "Page locked input — Shift+Esc releases";
  }
}

void Browser::reload_tab(size_t ti) {
  if (ti >= tabs_.size()) return;
  Tab& t = tabs_[ti];
  if (ti == cur_) dragging_ = false;
  if (t.url() == "btui://capture") {
    if (ti == cur_) {
      t.lock_keys = true;
      t.lock_mouse = true;
      t.view() = PageView{};
      notice_ = "Page locked input — Shift+Esc releases";
    }
    return;
  }
  if (t.entries.empty() || !is_network_url(t.url())) return;
  HistoryEntry& e = t.entry();
  e.view = PageView{};
  start_entry_load(e);
  if (ti == cur_) notice_ = "Reloading " + e.url;
}


namespace {

// Stable identity of a form control across re-layouts, used to move live
// values/focus when progressive CSS changes which controls are rendered.
std::string control_key(const html::ControlInfo& c) {
  std::string s;
  auto add = [&](std::string_view v) {
    s += std::to_string(v.size());
    s += ':';
    s.append(v);
  };
  s += std::to_string(static_cast<int>(c.kind));
  s += ';';
  s += std::to_string(c.form);
  s += ';';
  s += c.disabled ? '1' : '0';
  s += c.default_checked ? '1' : '0';
  s += std::to_string(c.default_selected);
  s += ';';
  add(c.name);
  add(c.value);
  add(c.placeholder);
  add(c.default_text);
  s += std::to_string(c.options.size());
  s += ';';
  for (const std::string& o : c.options) add(o);
  for (const std::string& o : c.option_values) add(o);
  return s;
}

html::PageState::Value control_default(const html::ControlInfo& c) {
  html::PageState::Value v;
  if (c.kind == html::ControlInfo::Kind::Text || c.kind == html::ControlInfo::Kind::Password ||
      c.kind == html::ControlInfo::Kind::Textarea || c.kind == html::ControlInfo::Kind::Hidden) {
    v.text = c.default_text;
    v.caret = v.text.size();
  } else if (c.kind == html::ControlInfo::Kind::Checkbox || c.kind == html::ControlInfo::Kind::Radio) {
    v.checked = c.default_checked;
  } else if (c.kind == html::ControlInfo::Kind::Select) {
    v.selected = c.default_selected;
  }
  return v;
}

std::string link_key(const html::LinkInfo& l) {
  std::string s;
  s += std::to_string(l.href.size());
  s += ':';
  s.append(l.href);
  s += std::to_string(l.resolved.size());
  s += ':';
  s.append(l.resolved);
  return s;
}

bool starts_with_js_url(const std::string& v) {
  size_t i = 0;
  while (i < v.size() && std::isspace(static_cast<unsigned char>(v[i])) != 0) ++i;
  static constexpr std::string_view kPrefix = "javascript:";
  if (v.size() - i < kPrefix.size()) return false;
  for (size_t j = 0; j < kPrefix.size(); ++j) {
    unsigned char c = static_cast<unsigned char>(v[i + j]);
    if (c >= 'A' && c <= 'Z') c = static_cast<unsigned char>(c - 'A' + 'a');
    if (c != static_cast<unsigned char>(kPrefix[j])) return false;
  }
  return true;
}

bool is_inline_handler_attr(const std::string& name) {
  if (name.size() <= 2) return false;
  const char a = name[0], b = name[1];
  return (a == 'o' || a == 'O') && (b == 'n' || b == 'N');
}

bool css_needs_animation_runtime(std::string_view css) {
  // Strip comments and lowercase. Only real @keyframes or non-none animation
  // declarations should opt a page into the scripting animation runtime.
  std::string s;
  s.reserve(css.size());
  for (size_t i = 0; i < css.size(); ++i) {
    if (css[i] == '/' && i + 1 < css.size() && css[i + 1] == '*') {
      i += 2;
      while (i + 1 < css.size() && !(css[i] == '*' && css[i + 1] == '/')) ++i;
      ++i;
      continue;
    }
    s.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(css[i]))));
  }
  auto is_id = [](char c) {
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
  };
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '@' && i + 10 <= s.size() && s.compare(i, 10, "@keyframes") == 0 &&
        (i + 10 == s.size() || !is_id(s[i + 10]))) {
      return true;
    }
  }
  char prev_sig = 0;
  for (size_t i = 0; i < s.size();) {
    if (s[i] == '/' && i + 1 < s.size() && s[i + 1] == '*') {
      i += 2;
      while (i + 1 < s.size() && !(s[i] == '*' && s[i + 1] == '/')) ++i;
      i += 2;
      continue;
    }
    if (s[i] == '{' || s[i] == '}' || s[i] == ';') {
      prev_sig = s[i];
      ++i;
      continue;
    }
    if (!is_id(s[i]) || s[i] == '-' || (s[i] >= '0' && s[i] <= '9')) {
      if (s[i] != ' ' && s[i] != '\t' && s[i] != '\n' && s[i] != '\r') prev_sig = s[i];
      ++i;
      continue;
    }
    const size_t start = i;
    while (i < s.size() && is_id(s[i])) ++i;
    const size_t ident_end = i;
    size_t j = i;
    while (j < s.size() && (s[j] == ' ' || s[j] == '\t' || s[j] == '\n' || s[j] == '\r')) ++j;
    if (j < s.size() && s[j] == ':' && (prev_sig == 0 || prev_sig == '{' || prev_sig == ';')) {
      const std::string_view prop(s.data() + start, ident_end - start);
      const bool anim = prop == "animation" || prop.rfind("animation-", 0) == 0 ||
                        prop == "transition" || prop.rfind("transition-", 0) == 0;
      const bool motion = prop == "offset-path" || prop == "offset-distance" ||
                          prop == "offset-rotate" || prop == "offset-anchor" ||
                          prop == "offset-position" || prop == "view-transition-name" ||
                          prop == "scroll-timeline" || prop == "scroll-timeline-name" ||
                          prop == "scroll-timeline-axis" || prop == "view-timeline" ||
                          prop == "view-timeline-name" || prop == "view-timeline-axis" ||
                          prop == "view-timeline-inset";
      if (anim || motion) {
        size_t k = j + 1;
        while (k < s.size() && s[k] != ';' && s[k] != '}') ++k;
        size_t vs = j + 1, ve = k;
        while (vs < ve && (s[vs] == ' ' || s[vs] == '\t' || s[vs] == '\n' || s[vs] == '\r')) ++vs;
        while (ve > vs && (s[ve - 1] == ' ' || s[ve - 1] == '\t' || s[ve - 1] == '\n' || s[ve - 1] == '\r')) --ve;
        const std::string_view val(s.data() + vs, ve - vs);
        if (!val.empty() && val != "none" && val != "initial" && val != "inherit" && val != "unset" &&
            val != "revert" && val != "revert-layer" && val != "0s" && val != "0ms" &&
            val != "auto" && val != "normal" && val != "0px" && val != "0%") {
          return true;
        }
      }
      prev_sig = ':'; // skip the declaration value below
      i = j + 1;
      continue;
    }
    prev_sig = s[ident_end - 1];
  }
  if (s.find("::view-transition") != std::string::npos ||
      s.find("::highlight(") != std::string::npos ||
      s.find("@font-face") != std::string::npos) {
    return true;
  }
  return false;
}

void collect_node_text(const html::Node* n, std::string& out) {
  if (n == nullptr) return;
  if (n->type == html::NodeType::Text) { out += n->text; return; }
  for (const auto& c : n->children) if (c) collect_node_text(c.get(), out);
}

bool document_needs_scripting(const html::Document& doc) {
  if (!doc.root) return false;
  std::vector<const html::Node*> stack;
  stack.push_back(doc.root.get());
  while (!stack.empty()) {
    const html::Node* n = stack.back();
    stack.pop_back();
    if (n == nullptr) continue;
    if (n->type == html::NodeType::Element) {
      if (n->name == "script" || n->name == "SCRIPT") return true;
      if (n->name == "style" || n->name == "STYLE") {
        std::string css;
        collect_node_text(n, css);
        if (css_needs_animation_runtime(css)) return true;
      }
      for (const html::Attr& a : n->attrs) {
        if (is_inline_handler_attr(a.name)) return true;
        if (a.name == "style" && css_needs_animation_runtime(a.value)) return true;
        if ((a.name == "href" || a.name == "src" || a.name == "action" || a.name == "formaction") &&
            starts_with_js_url(a.value)) {
          return true;
        }
      }
    }
    for (const auto& c : n->children) {
      if (c) stack.push_back(c.get());
    }
  }
  return false;
}

}  // namespace

int Browser::document_viewport_rows(const HistoryEntry& e) const {
  const int page_rows = layout_.page_rows > 0 ? layout_.page_rows : std::max(1, layout_.h - 3);
  int line0 = e.rendered_line0;
  if (line0 <= 0 && e.doc != nullptr && e.doc->ok && e.doc->page.is_html) {
    // Before the first render, assume the same HTTP status/URL header rows
    // that append_loaded_page adds, so session-driven layout uses the same
    // viewport height as render_page.
    line0 = 3;
    if (!e.url.empty() && e.doc->response.url.serialize() != e.url) ++line0;
  }
  return std::max(1, page_rows - std::max(0, line0));
}

void Browser::sync_session_scroll(const HistoryEntry& e, int viewport_cols, int viewport_rows) const {
  if (e.session == nullptr) return;
  const int cols = std::max(1, viewport_cols);
  const int rows = std::max(1, viewport_rows);
  const int vw = cols * cell_w_px_;
  const int vh = rows * cell_h_px_;
  int content_lines = rows;
  if (e.rendered != nullptr && !e.rendered->lines.empty()) {
    // The status/URL header lines sit above the document viewport.  Only the
    // rendered lines form the document's scrollable content; the viewport is
    // the visible page rows minus those header rows.
    content_lines = std::max(rows, static_cast<int>(e.rendered->lines.size()));
  }
  const int content_h = std::max(vh, content_lines * cell_h_px_);
  int content_cols = cols;
  if (e.rendered != nullptr) content_cols = std::max(content_cols, e.rendered->content_width);
  if (e.rendered == nullptr && layout_.page_content_w > 0) content_cols = std::max(content_cols, layout_.page_content_w);
  const int content_w = std::max(vw, content_cols * cell_w_px_);
  e.session->set_scroll_state(std::max(0, e.view.scroll_x) * cell_w_px_,
                              std::max(0, e.view.scroll) * cell_h_px_, vw, vh, content_h, content_w);
}

void Browser::ensure_rendered(const HistoryEntry& e, int tw, int rows) const {
  if (e.doc == nullptr || !e.doc->ok || !e.doc->page.is_html) return;
  if (e.state == nullptr) e.state = std::make_shared<html::PageState>();
  const bool scroll_layout = e.rendered != nullptr && e.rendered_scroll != e.view.scroll &&
                             e.rendered->scroll_dependent;
  if (e.rendered != nullptr && e.rendered_w == tw && e.rendered_h == rows &&
      !e.rendered_dirty) {
    if (!scroll_layout) return;
    if (e.rendered_base != nullptr) {
      e.rendered = std::make_shared<html::RenderedPage>(html::compose_scroll(*e.rendered_base, e.view.scroll));
      e.rendered_scroll = e.view.scroll;
      e.rendered_at = std::chrono::steady_clock::now();
      ++e.rendered_generation;
      return;
    }
  }
  auto sess = e.initial_paint_done ? ensure_session(e) : nullptr;
  html::ScopedWebFontRegistry font_scope(sess ? sess->font_registry() : nullptr);
  if (sess) {
    sess->set_viewport(std::max(8, tw), std::max(1, rows));
    if (e.resources != nullptr) sess->set_external_css(e.resources->stylesheets, true);
    e.state->scroll_offsets = sess->scroll_offsets_cells();
  }
  // Scripted pages mirror CSS motion paths into inline transforms; layout
  // applies offset-path directly only when no script session owns them.
  e.state->runtime_motion_paths = sess != nullptr;
  const html::Document& source_doc = sess ? *sess->document() : e.doc->page.doc;
  const std::string final_url = sess ? sess->url() : e.doc->response.url.serialize();
  const std::map<std::string, html::ImageResource>* images = &e.doc->page.images;
  const std::map<std::string, std::string>* sheets = &e.doc->page.stylesheets;
  if (e.resources != nullptr) {
    images = &e.resources->images;
    sheets = &e.resources->stylesheets;
  }
  const std::map<const html::Node*, std::string>* node_sheets =
      sess != nullptr && !sess->link_css_overrides().empty() ? &sess->link_css_overrides() : nullptr;
  ensure_frames(e);
  html::FrameDocumentResolver frame_resolver = [this, &e](const html::Node* owner, const std::string& url,
                                                           int width, int height, html::FrameDocumentView& out) {
    return resolve_frame(e, owner, url, width, height, out);
  };
  const std::shared_ptr<const html::RenderedPage> old_render = e.rendered;
  std::vector<html::PageState::Value> old_values;
  int old_focus = -1;
  int old_focus_link = -1;
  const bool have_old = old_render != nullptr && !old_render->controls.empty();
  if (have_old) {
    old_values = e.state->values;
    old_focus = e.state->focus;
    old_focus_link = e.state->focus_link;
  }
  auto run_layout = [&]() {
    e.rendered_base = std::make_shared<html::RenderedPage>(html::layout_document_base(
        source_doc, *e.state, final_url, std::max(8, tw), images,
        html::ImageCellPixels{cell_w_px_, cell_h_px_}, sheets, std::max(1, rows), node_sheets,
        &frame_resolver));
    e.rendered = std::make_shared<html::RenderedPage>(html::compose_scroll(*e.rendered_base, e.view.scroll));
    e.rendered_scroll = e.view.scroll;
    e.rendered_at = std::chrono::steady_clock::now();
    ++e.rendered_generation;
  };
  run_layout();
  e.initial_paint_done = true;
  if (have_old && e.rendered != nullptr) {
    const std::vector<html::ControlInfo>& old_controls = old_render->controls;
    const std::vector<html::ControlInfo>& new_controls = e.rendered->controls;
    std::vector<std::string> old_keys;
    std::vector<std::string> new_keys;
    old_keys.reserve(old_controls.size());
    new_keys.reserve(new_controls.size());
    for (const html::ControlInfo& c : old_controls) old_keys.push_back(control_key(c));
    for (const html::ControlInfo& c : new_controls) new_keys.push_back(control_key(c));
    if (old_keys != new_keys) {
      {
        const std::vector<html::PageState::Value> after_layout_values = e.state->values;
        const int after_layout_focus = e.state->focus;
        const int after_layout_focus_link = e.state->focus_link;
        // Match controls by signature and occurrence order so values typed
        // before a stylesheet changed control visibility are not lost or moved
        // to a different control.
        std::unordered_map<std::string, std::vector<size_t>> old_groups;
        std::unordered_map<std::string, std::vector<size_t>> new_groups;
        for (size_t i = 0; i < old_keys.size(); ++i) old_groups[old_keys[i]].push_back(i);
        for (size_t i = 0; i < new_keys.size(); ++i) new_groups[new_keys[i]].push_back(i);
        std::vector<size_t> old_to_new(old_keys.size(), static_cast<size_t>(-1));
        std::unordered_map<std::string, size_t> seen_occ;
        for (size_t i = 0; i < old_keys.size(); ++i) {
          const size_t occ = seen_occ[old_keys[i]]++;
          const auto git = new_groups.find(old_keys[i]);
          if (git != new_groups.end() && occ < git->second.size()) old_to_new[i] = git->second[occ];
        }
        // New controls start from their markup defaults; only matching controls
        // inherit the live value from before the re-layout.
        std::vector<html::PageState::Value> merged;
        merged.reserve(new_controls.size());
        for (const html::ControlInfo& c : new_controls) merged.push_back(control_default(c));
        for (size_t i = 0; i < old_keys.size() && i < old_values.size(); ++i) {
          const size_t j = old_to_new[i];
          if (j < merged.size()) merged[j] = old_values[i];
        }
        e.state->values = std::move(merged);
        if (old_focus >= 0 && static_cast<size_t>(old_focus) < old_to_new.size()) {
          const size_t j = old_to_new[static_cast<size_t>(old_focus)];
          e.state->focus = j == static_cast<size_t>(-1) ? -1 : static_cast<int>(j);
        } else if (old_focus < 0) {
          e.state->focus = -1;
        }
        if (old_focus_link >= 0 && static_cast<size_t>(old_focus_link) < old_render->links.size()) {
          const std::string want = link_key(old_render->links[static_cast<size_t>(old_focus_link)]);
          size_t occ = 0;
          for (size_t i = 0; i < static_cast<size_t>(old_focus_link); ++i) {
            if (link_key(old_render->links[i]) == want) ++occ;
          }
          e.state->focus_link = -1;
          for (size_t j = 0; j < e.rendered->links.size(); ++j) {
            if (link_key(e.rendered->links[j]) == want) {
              if (occ == 0) {
                e.state->focus_link = static_cast<int>(j);
                break;
              }
              --occ;
            }
          }
        }
        bool state_changed = e.state->focus != after_layout_focus ||
                             e.state->focus_link != after_layout_focus_link ||
                             e.state->values.size() != after_layout_values.size();
        if (!state_changed) {
          for (size_t i = 0; i < after_layout_values.size(); ++i) {
            const html::PageState::Value& a = e.state->values[i];
            const html::PageState::Value& b = after_layout_values[i];
            if (a.text != b.text || a.checked != b.checked || a.selected != b.selected ||
                a.caret != b.caret) {
              state_changed = true;
              break;
            }
          }
        }
        // Lay out again only when remapping actually changed widget state.
        if (state_changed) run_layout();
      }
    }
  }
  e.rendered_w = tw;
  e.rendered_h = rows;
  e.rendered_dirty = false;
  ++e.rendered_generation;
  sync_session_scroll(e, std::max(8, tw), std::max(1, rows));
}

html::PageState* Browser::entry_state(const HistoryEntry& e) const { return e.state.get(); }

std::shared_ptr<dom::ScriptSession> Browser::ensure_session(const HistoryEntry& e) const {
  if (e.doc == nullptr || !e.doc->ok || !e.doc->page.is_html) return nullptr;
  if (e.session != nullptr) return e.session;
  if (!e.scripting_checked) {
    e.scripting_checked = true;
    e.scripting_needed = document_needs_scripting(e.doc->page.doc);
  }
  if (!e.scripting_needed && e.resources != nullptr) {
    for (const auto& kv : e.resources->stylesheets) {
      if (css_needs_animation_runtime(kv.second)) { e.scripting_needed = true; break; }
    }
  }
  if (!e.scripting_needed) return nullptr;
  const std::string url = e.doc->response.url.serialize();
  std::string origin = e.doc->response.url.origin();
  if (origin.empty()) origin = url;
  const Tab* owner_tab = nullptr;
  for (const Tab& tab : tabs_) {
    for (const HistoryEntry& he : tab.entries) {
      if (&he == &e) {
        owner_tab = &tab;
        break;
      }
    }
    if (owner_tab != nullptr) break;
  }
  std::shared_ptr<dom::StorageMap>& local = local_storage_[origin];
  if (!local) local = std::make_shared<dom::StorageMap>();
  std::shared_ptr<dom::StorageMap> session_storage;
  if (owner_tab != nullptr) {
    std::shared_ptr<dom::StorageMap>& sess_map = owner_tab->session_storage[origin];
    if (!sess_map) sess_map = std::make_shared<dom::StorageMap>();
    session_storage = sess_map;
  } else {
    session_storage = std::make_shared<dom::StorageMap>();
  }
  auto sess = std::make_shared<dom::ScriptSession>(e.doc->page.doc, url, local, session_storage);
  e.session = sess;
  e.session_rev = 0;
  sess->set_external_css(e.resources != nullptr ? e.resources->stylesheets : e.doc->page.stylesheets, true);
  sess->start();
  if (e.resources != nullptr) {
    for (const std::string& failed : e.resources->failed_stylesheets) {
      sess->notify_stylesheet_loaded(failed, false);
    }
  }
  e.session_rev = sess->revision();
  e.rendered_dirty = true;
  return sess;
}

namespace {
std::string trim_ws(std::string_view s) {
  size_t a = 0, b = s.size();
  while (a < b && std::isspace(static_cast<unsigned char>(s[a])) != 0) ++a;
  while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1])) != 0) --b;
  return std::string(s.substr(a, b - a));
}
std::string resolve_ref_url(const std::string& base, const std::string& raw) {
  const auto base_u = base.empty() ? std::nullopt : net::parse_url(base);
  if (const auto u = net::parse_url(trim_ws(raw), base_u ? &*base_u : nullptr)) return u->serialize();
  return trim_ws(raw);
}
int frame_base_top(const HistoryEntry& e, const html::FrameInfo& f) {
  if (e.rendered == nullptr) return f.y;
  // compose_scroll() shifts non-fixed boxes/frames only when the page has
  // overlay layers; without layers rendered frames stay in document rows.
  return f.y + (e.rendered->scroll_layers.empty() ? 0 : e.rendered_scroll);
}
void reset_frame_state(FrameState& fs) {
  fs.doc.reset();
  fs.job.reset();
  fs.loading = false;
  fs.resources.reset();
  fs.resources_rev = 0;
  fs.resource_pending = false;
  fs.state.reset();
  fs.session.reset();
  fs.session_rev = 0;
  fs.scripting_checked = false;
  fs.scripting_needed = false;
  fs.scroll_x = 0;
  fs.scroll_y = 0;
}
}  // namespace

std::shared_ptr<dom::ScriptSession> Browser::ensure_frame_session(const HistoryEntry& e, FrameState& fs,
                                                                  const std::string& url) const {
  (void)e;
  if (fs.doc == nullptr || !fs.doc->ok || !fs.doc->page.is_html) return nullptr;
  if (fs.session != nullptr) return fs.session;
  if (!fs.scripting_checked) {
    fs.scripting_checked = true;
    fs.scripting_needed = document_needs_scripting(fs.doc->page.doc);
  }
  if (!fs.scripting_needed && fs.resources != nullptr) {
    for (const auto& kv : fs.resources->stylesheets) {
      if (css_needs_animation_runtime(kv.second)) {
        fs.scripting_needed = true;
        break;
      }
    }
  }
  if (!fs.scripting_needed) return nullptr;
  const std::string final_url = url.empty() ? fs.doc->response.url.serialize() : url;
  auto sess = std::make_shared<dom::ScriptSession>(fs.doc->page.doc, final_url);
  fs.session = sess;
  fs.session_rev = 0;
  sess->set_viewport(std::max(1, fs.viewport_w), std::max(1, fs.viewport_h));
  sess->set_external_css(fs.resources != nullptr ? fs.resources->stylesheets : fs.doc->page.stylesheets, true);
  sess->start();
  if (fs.resources != nullptr) {
    for (const std::string& failed : fs.resources->failed_stylesheets) {
      sess->notify_stylesheet_loaded(failed, false);
    }
  }
  fs.session_rev = sess->revision();
  return sess;
}

void Browser::ensure_frames(const HistoryEntry& e) const {
  if (e.doc == nullptr || !e.doc->ok || !e.doc->page.is_html) return;
  struct DocEntry {
    const html::Document* doc = nullptr;
    std::string url;
    int depth = 0;
  };
  std::vector<DocEntry> queue;
  const html::Document* root_doc = e.session != nullptr ? e.session->document() : &e.doc->page.doc;
  const std::string root_url = e.session != nullptr ? e.session->url() : e.doc->response.url.serialize();
  if (root_doc == nullptr) return;
  queue.push_back(DocEntry{root_doc, root_url, 0});
  std::unordered_set<const html::Node*> reachable;
  size_t budget = 48;
  while (!queue.empty()) {
    const DocEntry de = queue.back();
    queue.pop_back();
    if (de.doc == nullptr || de.doc->root == nullptr) continue;
    std::vector<const html::Node*> stack;
    stack.push_back(de.doc->root.get());
    while (!stack.empty()) {
      const html::Node* n = stack.back();
      stack.pop_back();
      if (n == nullptr) continue;
      if (n->is_html("iframe")) {
        std::string raw;
        if (const std::string* s = n->attr("src")) raw = *s;
        const std::string resolved = raw.empty() ? std::string("about:blank") : resolve_ref_url(de.url, raw);
        reachable.insert(n);
        auto it = e.frames.find(n);
        std::shared_ptr<FrameState> fs;
        if (it == e.frames.end()) {
          fs = std::make_shared<FrameState>();
          fs->owner = n;
          e.frames[n] = fs;
        } else {
          fs = it->second;
        }
        if (fs->attr_src != resolved) {
          reset_frame_state(*fs);
          fs->owner = n;
          fs->attr_src = resolved;
          fs->src = resolved;
        }
        if (fs->doc == nullptr && fs->job == nullptr && !fs->loading && is_network_url(resolved) && budget > 0) {
          --budget;
          fs->job = start_fetch(resolved);
          fs->loading = true;
        }
        if (fs->doc != nullptr && fs->doc->ok) {
          if (fs->state == nullptr) fs->state = std::make_shared<html::PageState>();
          auto fsess = ensure_frame_session(e, *fs, fs->src);
          const html::Document* child_doc = fsess != nullptr ? fsess->document() : &fs->doc->page.doc;
          const std::string child_url = fsess != nullptr ? fsess->url() : fs->doc->response.url.serialize();
          if (de.depth < 6 && child_doc != nullptr) queue.push_back(DocEntry{child_doc, child_url, de.depth + 1});
        }
      }
      for (const auto& c : n->children) {
        if (c != nullptr) stack.push_back(c.get());
      }
    }
  }
  for (auto it = e.frames.begin(); it != e.frames.end();) {
    if (reachable.count(it->first) == 0) it = e.frames.erase(it);
    else ++it;
  }
}

bool Browser::poll_frames(HistoryEntry& e) const {
  bool dirty = false;
  std::vector<std::shared_ptr<FrameState>> list;
  list.reserve(e.frames.size());
  for (auto& kv : e.frames) list.push_back(kv.second);
  for (const std::shared_ptr<FrameState>& fsp : list) {
    FrameState& fs = *fsp;
    if (fs.job != nullptr) {
      if (fs.doc == nullptr) {
        FetchResult fr;
        if (take_fetch(*fs.job, fr)) {
          fs.doc = std::make_shared<const FetchResult>(std::move(fr));
          fs.state = std::make_shared<html::PageState>();
          fs.session.reset();
          fs.session_rev = 0;
          fs.scripting_checked = false;
          fs.scripting_needed = false;
          fs.scroll_x = 0;
          fs.scroll_y = 0;
          dirty = true;
        }
      }
      auto pull_resources = [&]() -> bool {
        std::vector<ResourceUpdate> updates;
        if (!take_resources(*fs.job, fs.resources_rev, updates)) return false;
        if (fs.resources == nullptr) fs.resources = std::make_shared<PageResources>();
        for (ResourceUpdate& up : updates) {
          if (up.is_stylesheet) {
            if (up.failed) {
              fs.resources->stylesheets.erase(up.url);
              fs.resources->failed_stylesheets.push_back(up.url);
              if (fs.session != nullptr) fs.session->notify_stylesheet_loaded(up.url, false);
            } else {
              fs.resources->stylesheets[up.url] = std::move(up.css);
            }
          } else {
            fs.resources->images[up.url] = std::move(up.image);
          }
        }
        return !updates.empty();
      };
      bool got = pull_resources();
      const bool done = fetch_done(*fs.job);
      if (done) got = pull_resources() || got;
      const auto now = std::chrono::steady_clock::now();
      if (got && !fs.resource_pending) {
        fs.resource_pending = true;
        fs.resource_pending_since = now;
      }
      const bool window_elapsed =
          std::chrono::duration_cast<std::chrono::milliseconds>(now - fs.resource_pending_since).count() >= 120;
      if (fs.resource_pending && (done || fs.doc == nullptr || window_elapsed)) {
        fs.resource_pending = false;
        dirty = true;
      }
      if (done) {
        fs.job.reset();
        fs.loading = false;
        dirty = true;
      }
    }
    if (fs.doc != nullptr && fs.doc->ok && fs.doc->page.is_html) {
      if (fs.state == nullptr) fs.state = std::make_shared<html::PageState>();
      auto sess = ensure_frame_session(e, fs, fs.src);
      if (sess != nullptr) {
        const html::FrameInfo* fi = nullptr;
        if (e.rendered != nullptr) {
          for (const html::FrameInfo& cand : e.rendered->frames) {
            if (cand.owner != fs.owner) continue;
            if (fi == nullptr || cand.width * cand.height < fi->width * fi->height) fi = &cand;
          }
        }
        if (fi != nullptr) {
          fs.viewport_w = std::max(1, fi->width);
          fs.viewport_h = std::max(1, fi->height);
          fs.content_w = std::max(fs.viewport_w, fi->content_width);
          fs.content_h = std::max(fs.viewport_h, fi->content_height);
        }
        const int vw = std::max(1, fs.viewport_w);
        const int vh = std::max(1, fs.viewport_h);
        sess->set_viewport(vw, vh);
        if (fs.resources != nullptr) sess->set_external_css(fs.resources->stylesheets, true);
        sess->set_scroll_state(fs.scroll_x * cell_w_px_, fs.scroll_y * cell_h_px_, vw * cell_w_px_, vh * cell_h_px_,
                               fs.content_h * cell_h_px_, fs.content_w * cell_w_px_);
        sess->tick();
        const uint64_t rev = sess->revision();
        if (rev != fs.session_rev) {
          fs.session_rev = rev;
          dirty = true;
        }
        if (fi != nullptr) {
          int req_x = 0;
          int req_y = 0;
          if (sess->take_page_scroll_request(req_x, req_y)) {
            const int nx = std::clamp(req_x / std::max(1, cell_w_px_), 0, std::max(0, fs.content_w - fs.viewport_w));
            const int ny = std::clamp(req_y / std::max(1, cell_h_px_), 0, std::max(0, fs.content_h - fs.viewport_h));
            if (nx != fs.scroll_x || ny != fs.scroll_y) {
              fs.scroll_x = nx;
              fs.scroll_y = ny;
              dirty = true;
            }
          }
        }
        std::vector<dom::Navigation> navs = sess->take_navigations();
        for (const dom::Navigation& nav : navs) {
          if (nav.kind == dom::NavKind::Navigate || nav.kind == dom::NavKind::Reload) {
            navigate_frame(e, fs, nav.kind == dom::NavKind::Reload ? fs.src : nav.url);
            dirty = true;
            break;
          }
          if (nav.kind == dom::NavKind::PushState || nav.kind == dom::NavKind::ReplaceState) {
            if (sess != nullptr) sess->set_document_url(nav.url);
            dirty = true;
          }
        }
      }
    }
  }
  return dirty;
}

bool Browser::resolve_frame(const HistoryEntry& e, const html::Node* owner, const std::string& url, int width,
                            int height, html::FrameDocumentView& out) const {
  auto it = e.frames.find(owner);
  if (it == e.frames.end() || it->second == nullptr) return false;
  FrameState& fs = *it->second;
  if (fs.doc == nullptr || !fs.doc->ok || !fs.doc->page.is_html) return false;
  fs.viewport_w = std::max(1, width);
  fs.viewport_h = std::max(1, height);
  if (fs.state == nullptr) fs.state = std::make_shared<html::PageState>();
  auto sess = ensure_frame_session(e, fs, url.empty() ? fs.src : url);
  if (sess != nullptr) {
    sess->set_viewport(std::max(1, width), std::max(1, height));
    out.url = sess->url();
  } else {
    out.url = fs.doc->response.url.serialize();
  }
  out.doc = sess != nullptr ? sess->document() : &fs.doc->page.doc;
  if (out.doc == nullptr) return false;
  out.images = fs.resources != nullptr ? &fs.resources->images : &fs.doc->page.images;
  out.stylesheets = fs.resources != nullptr ? &fs.resources->stylesheets : &fs.doc->page.stylesheets;
  out.node_stylesheets = sess != nullptr && !sess->link_css_overrides().empty() ? &sess->link_css_overrides() : nullptr;
  out.state = fs.state.get();
  out.scroll_x = fs.scroll_x;
  out.scroll_y = fs.scroll_y;
  out.loaded = true;
  return true;
}

bool Browser::flush_frame_session(HistoryEntry& e, FrameState& fs) const {
  if (fs.session == nullptr) return false;
  const uint64_t rev = fs.session->revision();
  if (rev != fs.session_rev) {
    fs.session_rev = rev;
    e.rendered_dirty = true;
  }
  std::vector<dom::Navigation> navs = fs.session->take_navigations();
  for (const dom::Navigation& nav : navs) {
    if (nav.kind == dom::NavKind::Navigate) {
      navigate_frame(e, fs, nav.url);
      return true;
    }
    if (nav.kind == dom::NavKind::Reload) {
      navigate_frame(e, fs, fs.src);
      return true;
    }
    if (nav.kind == dom::NavKind::PushState || nav.kind == dom::NavKind::ReplaceState) {
      fs.session->set_document_url(nav.url);
      e.rendered_dirty = true;
    }
  }
  return false;
}

void Browser::navigate_frame(HistoryEntry& e, FrameState& fs, const std::string& url, bool post,
                             const std::string& post_body) const {
  reset_frame_state(fs);
  fs.src = url;
  e.rendered_dirty = true;
  if (is_network_url(url)) {
    fs.job = post ? start_fetch_post(url, post_body) : start_fetch(url);
    fs.loading = true;
  }
}

FrameState* Browser::frame_for_node(const HistoryEntry& e, const html::Node* node) const {
  if (node == nullptr) return nullptr;
  const html::Node* top = node;
  while (top->parent != nullptr) top = top->parent;
  for (const auto& kv : e.frames) {
    FrameState* fs = kv.second.get();
    if (fs == nullptr || fs->doc == nullptr || !fs->doc->ok) continue;
    const html::Document* d = fs->session != nullptr ? fs->session->document() : &fs->doc->page.doc;
    if (d != nullptr && d->root.get() == top) return fs;
  }
  return nullptr;
}

html::PageState* Browser::control_state_for(HistoryEntry& e, int ctl, int& local_ctl, FrameState** out_frame) const {
  if (out_frame != nullptr) *out_frame = nullptr;
  local_ctl = ctl;
  if (e.rendered == nullptr || ctl < 0 || ctl >= static_cast<int>(e.rendered->controls.size())) return nullptr;
  const html::ControlInfo& c = e.rendered->controls[static_cast<size_t>(ctl)];
  FrameState* fs = nullptr;
  if (c.frame_owner != nullptr) {
    auto it = e.frames.find(c.frame_owner);
    if (it != e.frames.end()) fs = it->second.get();
  }
  if (fs == nullptr && c.node != nullptr) fs = frame_for_node(e, c.node);
  if (fs != nullptr) {
    if (fs->state == nullptr) fs->state = std::make_shared<html::PageState>();
    local_ctl = c.frame_ctl >= 0 ? c.frame_ctl : ctl;
    if (local_ctl < 0 || local_ctl >= static_cast<int>(fs->state->values.size())) return nullptr;
    if (out_frame != nullptr) *out_frame = fs;
    return fs->state.get();
  }
  if (e.state == nullptr || local_ctl < 0 || local_ctl >= static_cast<int>(e.state->values.size())) return nullptr;
  return e.state.get();
}

const html::FrameInfo* Browser::frame_info_for(const HistoryEntry& e, const html::Node* owner) const {
  if (e.rendered == nullptr || owner == nullptr) return nullptr;
  const html::FrameInfo* best = nullptr;
  for (const html::FrameInfo& f : e.rendered->frames) {
    if (f.owner != owner) continue;
    if (best == nullptr || f.width * f.height < best->width * best->height) best = &f;
  }
  return best;
}

bool Browser::frame_event_coords(const HistoryEntry& e, const html::Node* owner, int mx, int my, int& out_x,
                                 int& out_y) const {
  const html::FrameInfo* fi = frame_info_for(e, owner);
  if (fi == nullptr || fi->width <= 0 || fi->height <= 0) return false;
  const PagePos pt = page_hit(mx, my);
  const int docrow = pt.line - e.rendered_line0;
  const int frame_top = frame_base_top(e, *fi);
  const int col = std::clamp(pt.col - fi->x, 0, fi->width - 1);
  const int row = std::clamp(docrow - frame_top, 0, fi->height - 1);
  out_x = col * cell_w_px_;
  out_y = row * cell_h_px_;
  return true;
}

bool Browser::scroll_frame_at(HistoryEntry& e, int viewport_row, int col, int dx, int dy) const {
  if (e.rendered == nullptr) return false;
  const html::FrameInfo* hit = nullptr;
  int best_area = 0;
  for (const html::FrameInfo& f : e.rendered->frames) {
    if (f.width <= 0 || f.height <= 0) continue;
    const int top = frame_base_top(e, f);
    if (col < f.x || col >= f.x + f.width || viewport_row < top || viewport_row >= top + f.height) continue;
    const int area = f.width * f.height;
    if (hit == nullptr || area < best_area) {
      hit = &f;
      best_area = area;
    }
  }
  if (hit == nullptr) return false;
  auto it = e.frames.find(hit->owner);
  if (it == e.frames.end() || it->second == nullptr) return false;
  FrameState& fs = *it->second;
  const int max_x = std::max(0, hit->content_width - hit->width);
  const int max_y = std::max(0, hit->content_height - hit->height);
  const int nx = dx != 0 ? std::clamp(fs.scroll_x + dx, 0, max_x) : fs.scroll_x;
  const int ny = dy != 0 ? std::clamp(fs.scroll_y + dy, 0, max_y) : fs.scroll_y;
  if (nx == fs.scroll_x && ny == fs.scroll_y) return false;
  fs.scroll_x = nx;
  fs.scroll_y = ny;
  if (fs.session != nullptr) {
    fs.session->set_scroll_state(fs.scroll_x * cell_w_px_, fs.scroll_y * cell_h_px_, fs.viewport_w * cell_w_px_,
                                 fs.viewport_h * cell_h_px_, hit->content_height * cell_h_px_,
                                 hit->content_width * cell_w_px_);
  }
  e.rendered_dirty = true;
  return true;
}

void Browser::sync_session_revision(HistoryEntry& e) const {
  if (e.session == nullptr) return;
  const uint64_t rev = e.session->revision();
  if (rev != e.session_rev) {
    e.session_rev = rev;
    e.rendered_dirty = true;
  }
}

bool Browser::flush_session(HistoryEntry& e) {
  if (e.session == nullptr) return false;
  sync_session_revision(e);
  std::vector<dom::Navigation> navs = e.session->take_navigations();
  if (navs.empty()) return false;
  process_session_navigations(cur_, navs);
  return true;
}

void Browser::push_state_tab(size_t ti, const std::string& url, bool replace) {
  if (ti >= tabs_.size()) return;
  Tab& t = tabs_[ti];
  if (t.entries.empty()) return;
  const size_t hi = t.hist;
  if (replace) {
    t.entries[hi].url = url;
    t.entries[hi].rendered_dirty = true;
    return;
  }
  HistoryEntry ne = t.entries[hi];
  ne.url = url;
  ne.rendered_dirty = true;
  if (hi + 1 < t.entries.size()) t.entries.resize(hi + 1);
  t.entries.push_back(std::move(ne));
  t.hist = t.entries.size() - 1;
  if (ti == cur_) {
    t.lock_keys = false;
    t.lock_mouse = false;
    dragging_ = false;
  }
}

void Browser::process_session_navigations(size_t ti, const std::vector<dom::Navigation>& navs) {
  for (const dom::Navigation& nav : navs) {
    if (ti >= tabs_.size()) return;
    switch (nav.kind) {
      case dom::NavKind::Navigate:
        navigate_tab(ti, nav.url, false, std::string(), nav.replace);
        break;
      case dom::NavKind::Reload:
        reload_tab(ti);
        break;
      case dom::NavKind::PushState:
        push_state_tab(ti, nav.url, false);
        break;
      case dom::NavKind::ReplaceState:
        push_state_tab(ti, nav.url, true);
        break;
      case dom::NavKind::Back:
      case dom::NavKind::Forward: {
        Tab& t = tabs_[ti];
        if (t.entries.empty()) break;
        const long long target = static_cast<long long>(t.hist) + nav.delta;
        if (target < 0 || target >= static_cast<long long>(t.entries.size())) break;
        t.hist = static_cast<size_t>(target);
        if (ti == cur_) {
          t.lock_keys = false;
          t.lock_mouse = false;
          dragging_ = false;
        }
        HistoryEntry& e = t.entry();
        if (e.session != nullptr && e.session->url() != e.url) {
          e.session->set_document_url(e.url);
          e.rendered_dirty = true;
        }
        break;
      }
    }
  }
}

void Browser::mark_rendered_dirty() { tabs_[cur_].entry().rendered_dirty = true; }

void Browser::mark_all_rendered_dirty() {
  for (Tab& t : tabs_) {
    for (HistoryEntry& e : t.entries) e.rendered_dirty = true;
  }
  for (Tab& t : closed_) {
    for (HistoryEntry& e : t.entries) e.rendered_dirty = true;
  }
}

std::string Browser::page_title_from_url(const std::string& url) {
  if (url.empty() || url == "btui://newtab") return "New Tab";
  if (url == "btui://about") return "About btui";
  if (url == "btui://capture") return "Capture demo";
  if (url.rfind("btui://", 0) == 0) return url.substr(7);
  std::string rest = url;
  const size_t scheme = rest.find("://");
  if (scheme != std::string::npos) rest = rest.substr(scheme + 3);
  const size_t cut = rest.find_first_of("/?#");
  if (cut != std::string::npos) rest = rest.substr(0, cut);
  const size_t at = rest.rfind('@');
  if (at != std::string::npos) rest = rest.substr(at + 1);
  if (rest.rfind("www.", 0) == 0) rest = rest.substr(4);
  if (rest.empty()) return "New Tab";
  return rest;
}

std::string Browser::tab_title(size_t idx) const {
  const HistoryEntry& e = tabs_[idx].entry();
  if (e.session != nullptr) {
    const std::string live = e.session->title();
    if (!live.empty()) return sanitize_page_line(live);
  } else if (e.doc != nullptr && e.doc->ok && (e.doc->page.is_html || e.doc->page.is_svg) &&
             !e.doc->page.title.empty()) {
    return sanitize_page_line(e.doc->page.title);
  }
  return page_title_from_url(tabs_[idx].url());
}

Browser::Browser(std::optional<std::string> start_url) {
  dom::prewarm_script_runtime();
  search_engines_ = {
      {"DuckDuckGo", "https://html.duckduckgo.com/html/?q="},
      {"Google", "https://www.google.com/search?q="},
      {"Bing", "https://www.bing.com/search?q="},
      {"Startpage", "https://www.startpage.com/sp/search?query="},
  };
  if (std::getenv("NO_COLOR") != nullptr) theme_ = ThemeKind::Mono;

  Tab t;
  t.entries.emplace_back();
  t.entries.back().url = home_;
  t.hist = 0;
  tabs_.push_back(std::move(t));

  if (start_url.has_value() && !start_url->empty()) navigate_input(*start_url);
}

// ---------------------------------------------------------------- navigation

void Browser::go_history(int delta) {
  Tab& t = tabs_[cur_];
  const int n = static_cast<int>(t.hist) + delta;
  if (n < 0 || n >= static_cast<int>(t.entries.size())) return;
  page_press_ = {};
  t.hist = static_cast<size_t>(n);
  // Each history entry keeps its own scroll/cursor/selection and document;
  // going back or forward never refetches.
  t.lock_keys = false;
  t.lock_mouse = false;
  dragging_ = false;
  HistoryEntry& e = t.entry();
  if (e.session != nullptr && e.session->url() != e.url) {
    e.session->set_document_url(e.url);
    e.rendered_dirty = true;
  }
}

void Browser::reload() { reload_tab(cur_); }

bool Browser::tick() {
  bool changed = false;
  for (size_t ti = 0; ti < tabs_.size(); ++ti) {
    Tab& tab = tabs_[ti];
    for (size_t ei = 0; ei < tab.entries.size(); ++ei) {
      HistoryEntry& e = tab.entries[ei];
      if (!e.loading || e.job == nullptr) continue;
      if (e.doc == nullptr) {
        FetchResult fr;
        if (take_fetch(*e.job, fr)) {
          changed = true;
          e.doc = std::make_shared<const FetchResult>(std::move(fr));
          if (e.doc->ok) {
            const std::string final_url = e.doc->response.url.serialize();
            if (!final_url.empty() && final_url != e.url) {
              e.url = final_url;
              e.rendered_dirty = true;
            }
            if (e.post) {
              for (const auto& r : e.doc->response.redirects) {
                if (r.first == 301 || r.first == 302 || r.first == 303) {
                  e.post = false;
                  e.post_body.clear();
                  break;
                }
              }
            }
          }
          e.state.reset();
          e.rendered.reset();
          e.rendered_base.reset();
          e.rendered_w = -1;
          e.rendered_h = -1;
          e.rendered_dirty = true;
          e.initial_paint_done = false;
          e.view = PageView{};
          if (ti == cur_ && ei == tab.hist) {
            const FetchResult& d = *e.doc;
            if (d.ok) {
              notice_ = "Loaded HTTP " + std::to_string(d.response.status) + " · " +
                        std::to_string(d.response.body.size()) + " bytes";
            } else {
              notice_ = "Load failed: " + d.error.message;
            }
          }
        }
      }
      bool got_css = false;
      bool got_images = false;
      auto pull_resources = [&]() -> bool {
        std::vector<ResourceUpdate> updates;
        if (!take_resources(*e.job, e.resources_rev, updates)) return false;
        if (e.resources == nullptr) e.resources = std::make_shared<PageResources>();
        for (ResourceUpdate& up : updates) {
          if (up.is_stylesheet) {
            got_css = true;
            if (up.failed) {
              e.resources->stylesheets.erase(up.url);
              e.resources->failed_stylesheets.push_back(up.url);
              if (e.session != nullptr) e.session->notify_stylesheet_loaded(up.url, false);
            } else {
              e.resources->stylesheets[up.url] = std::move(up.css);
            }
          } else {
            got_images = true;
            e.resources->images[up.url] = std::move(up.image);
          }
        }
        return !updates.empty();
      };
      bool got = pull_resources();
      const bool done = fetch_done(*e.job);
      if (done) got = pull_resources() || got;
      const auto now = std::chrono::steady_clock::now();
      if (got) {
        if (!e.resource_pending) {
          e.resource_pending = true;
          e.resource_pending_since = now;
          e.resource_pending_css = false;
          e.resource_pending_images = false;
        }
        if (got_css) e.resource_pending_css = true;
        if (got_images) e.resource_pending_images = true;
        e.resource_last_update = now;
      }
      // Coalesce resource updates into one relayout. Stylesheets settle for a
      // short quiet window so parallel CSS files share one styled paint;
      // images wait for the load to finish (or a longer quiet period) so each
      // background image arrival does not stall the UI with a full relayout.
      bool apply_resources = false;
      if (e.resource_pending) {
        if (done || e.rendered == nullptr) {
          apply_resources = true;
        } else {
          const auto quiet = std::chrono::duration_cast<std::chrono::milliseconds>(now - e.resource_last_update).count();
          const auto waited = std::chrono::duration_cast<std::chrono::milliseconds>(now - e.resource_pending_since).count();
          if (e.resource_pending_css && quiet >= 60) apply_resources = true;
          else if (!e.resource_pending_css && e.resource_pending_images && quiet >= 500) apply_resources = true;
          else if (waited >= 1500) apply_resources = true;
        }
      }
      if (apply_resources) {
        e.rendered_dirty = true;
        e.resource_pending = false;
        e.resource_pending_css = false;
        e.resource_pending_images = false;
        if (ti == cur_ && ei == tab.hist) changed = true;
      }
      if (done) {
        e.job.reset();
        e.loading = false;
      }
    }
  }
  // Run scripting for each tab's active document. Hidden history entries keep
  // their state but their timers and network callbacks stay paused.
  for (size_t ti = 0; ti < tabs_.size(); ++ti) {
    Tab& tab = tabs_[ti];
    if (tab.entries.empty() || tab.hist >= tab.entries.size()) continue;
    HistoryEntry& e = tab.entries[tab.hist];
    if (e.doc == nullptr || !e.doc->ok || !e.doc->page.is_html) continue;
    const int vw_cols = layout_.page_tw > 0 ? layout_.page_tw : std::max(8, layout_.w);
    const int page_rows = layout_.page_rows > 0 ? layout_.page_rows : std::max(1, layout_.h - 3);
    int vh_rows = document_viewport_rows(e);
    auto sess = e.initial_paint_done ? ensure_session(e) : nullptr;
    const bool active = (ti == cur_ && tab.hist < tab.entries.size());
    ensure_frames(e);
    if (poll_frames(e)) e.rendered_dirty = true;
    const bool was_dirty = e.rendered_dirty;
    const html::RenderedPage* before_render = e.rendered.get();
    const uint64_t before_gen = e.rendered_generation;
    if (sess != nullptr) {
      sess->set_viewport(std::max(8, vw_cols), std::max(1, vh_rows));
      if (e.resources != nullptr) sess->set_external_css(e.resources->stylesheets, true);
      // Before the first layout of a new or dirty page, leave scroll metrics
      // unknown so script scrollTo requests are queued unclamped and applied
      // after the upcoming layout supplies the real content width/height.
      if (e.rendered != nullptr && !e.rendered_dirty) {
        sync_session_scroll(e, vw_cols, vh_rows);
      }
      sess->tick();
      sync_session_revision(e);
    }
    // Lay out after running scripts so DOM changes from the same tick are
    // included in this single layout pass instead of forcing a second one.
    ensure_rendered(e, vw_cols, vh_rows);
    // A frame script session may be created during layout resolution; run it
    // and apply any scroll/DOM change before the frame is shown.
    if (poll_frames(e)) {
      e.rendered_dirty = true;
      ensure_rendered(e, vw_cols, vh_rows);
    }
    if (active && (e.rendered.get() != before_render || e.rendered_generation != before_gen ||
                   e.rendered_dirty != was_dirty)) {
      changed = true;
    }
    if (e.rendered != nullptr) vh_rows = document_viewport_rows(e);
    if (sess == nullptr) continue;
    sync_session_scroll(e, vw_cols, vh_rows);
    int req_x = 0, req_y = 0;
    if (sess->take_page_scroll_request(req_x, req_y)) {
      const int content_cols = e.rendered != nullptr ? std::max(vw_cols, e.rendered->content_width) : vw_cols;
      const int content_lines = e.rendered != nullptr ? e.rendered_line0 + static_cast<int>(e.rendered->lines.size()) : page_rows;
      const int old_x = e.view.scroll_x;
      const int old_y = e.view.scroll;
      e.view.scroll_x = std::clamp(req_x / cell_w_px_, 0, std::max(0, content_cols - vw_cols));
      e.view.scroll = std::clamp(req_y / cell_h_px_, 0, std::max(0, content_lines - page_rows));
      sync_session_scroll(e, vw_cols, vh_rows);
      e.rendered_dirty = true;
      if (active && (e.view.scroll_x != old_x || e.view.scroll != old_y)) changed = true;
    }
    sync_session_revision(e);
    std::vector<dom::Navigation> navs = sess->take_navigations();
    if (!navs.empty()) {
      process_session_navigations(ti, navs);
      changed = true;
    }
  }
  return changed;
}

int Browser::poll_timeout_ms() const {
  int best = -1;
  auto consider = [&](int ms) {
    if (ms < 0) return;
    if (ms == 0) ms = 1;
    if (best < 0 || ms < best) best = ms;
  };
  for (const Tab& tab : tabs_) {
    for (const HistoryEntry& e : tab.entries) {
      if (e.loading && e.job != nullptr) consider(e.doc == nullptr ? 10 : 25);
      for (const auto& kv : e.frames) {
        const FrameState* fs = kv.second.get();
        if (fs == nullptr) continue;
        if (fs->loading && fs->job != nullptr) consider(fs->doc == nullptr ? 10 : 25);
        if (fs->session != nullptr && fs->session->has_pending_work()) consider(fs->session->next_timeout_ms());
        if (fs->resource_pending) consider(120);
      }
    }
    if (!tab.entries.empty()) {
      const HistoryEntry& e = tab.entry();
      if (e.session != nullptr && e.session->has_pending_work()) {
        consider(e.session->next_timeout_ms());
      } else if (e.session == nullptr && !e.scripting_checked && e.doc != nullptr && e.doc->ok &&
                 e.doc->page.is_html) {
        consider(1);
      }
    }
  }
  return best;
}

void Browser::new_tab() {
  Tab t;
  t.entries.emplace_back();
  t.entries.back().url = home_;
  t.hist = 0;
  const size_t pos = cur_ + 1;
  tabs_.insert(tabs_.begin() + static_cast<std::ptrdiff_t>(pos), std::move(t));
  cur_ = pos;
  editing_ = false;
  menu_open_ = false;
  dragging_ = false;
  page_press_ = {};
}

void Browser::close_tab(size_t idx) {
  if (idx >= tabs_.size()) return;
  dragging_ = false;
  page_press_ = {};
  if (tabs_.size() <= 1) {
    pending_quit_ = true;
    return;
  }
  closed_.push_back(tabs_[idx]);
  if (closed_.size() > 20) closed_.erase(closed_.begin());
  tabs_.erase(tabs_.begin() + static_cast<std::ptrdiff_t>(idx));
  if (cur_ > idx) {
    --cur_;
  } else if (cur_ >= tabs_.size()) {
    cur_ = tabs_.size() - 1;
  }
  editing_ = false;
  menu_open_ = false;
}

void Browser::reopen_tab() {
  if (closed_.empty()) return;
  Tab t = closed_.back();
  closed_.pop_back();
  if (t.entries.empty()) {
    t.entries.emplace_back();
    t.entries.back().url = home_;
    t.hist = 0;
  }
  const size_t pos = std::min(cur_ + 1, tabs_.size());
  tabs_.insert(tabs_.begin() + static_cast<std::ptrdiff_t>(pos), std::move(t));
  cur_ = pos;
  editing_ = false;
  dragging_ = false;
  page_press_ = {};
}

void Browser::switch_tab(size_t idx) {
  if (idx >= tabs_.size()) return;
  cur_ = idx;
  editing_ = false;
  addr_select_all_ = false;
  dragging_ = false;
  page_press_ = {};
}

void Browser::step_tab(int delta) {
  const int n = static_cast<int>(tabs_.size());
  if (n <= 0) return;
  const int c = static_cast<int>(cur_);
  cur_ = static_cast<size_t>((c + delta % n + n) % n);
  editing_ = false;
  addr_select_all_ = false;
  dragging_ = false;
}

void Browser::set_home_to_current() {
  home_ = tabs_[cur_].url();
  if (home_.empty()) home_ = "btui://newtab";
  notice_ = "Home page set to " + home_;
  menu_open_ = false;
}

void Browser::toggle_menu() {
  menu_open_ = !menu_open_;
  menu_sel_ = 0;
  editing_ = false;
}

void Browser::open_about() {
  menu_open_ = false;
  about_open_ = true;
}

void Browser::focus_address() {
  editing_ = true;
  addr_buf_ = tabs_[cur_].url();
  addr_cursor_ = addr_buf_.size();
  addr_select_all_ = !addr_buf_.empty();
  menu_open_ = false;
}

// ------------------------------------------------------------------ page view

void Browser::page_clamp(PageView& v) const {
  const Layout& l = layout_;
  const int n = l.page_nlines;
  const int vh = std::max(1, l.page_rows);
  const int max_line = std::max(0, n - 1);
  const int max_col = std::max(0, l.page_tw - 1);
  v.cur_line = std::clamp(v.cur_line, 0, max_line);
  v.cur_col = std::clamp(v.cur_col, 0, max_col);
  v.anchor_line = std::clamp(v.anchor_line, 0, max_line);
  v.anchor_col = std::clamp(v.anchor_col, 0, max_col);
  // Scrolling is independent of the cursor: keep the viewport within the
  // document here. Cursor movement re-checks visibility separately so that
  // wheel/Space scrolling is not pulled back to the cursor line.
  const int max_scroll = std::max(0, n - vh);
  v.scroll = std::clamp(v.scroll, 0, max_scroll);
  if (l.page_content_w > 0) {
    const int max_scroll_x = std::max(0, l.page_content_w - l.page_tw);
    v.scroll_x = std::clamp(v.scroll_x, 0, max_scroll_x);
  } else if (v.scroll_x < 0) {
    v.scroll_x = 0;
  }
}

void Browser::page_keep_cursor_visible(PageView& v) const {
  const int n = layout_.page_nlines;
  const int vh = std::max(1, layout_.page_rows);
  const int max_scroll = std::max(0, n - vh);
  if (v.cur_line < v.scroll) v.scroll = v.cur_line;
  if (v.cur_line >= v.scroll + vh) v.scroll = v.cur_line - vh + 1;
  v.scroll = std::clamp(v.scroll, 0, max_scroll);
}

void Browser::page_move_cursor(int dline, int dcol, bool extend) {
  PageView& v = tabs_[cur_].view();
  page_clamp(v);
  if (extend) {
    if (!v.sel) {
      v.sel = true;
      v.anchor_line = v.cur_line;
      v.anchor_col = v.cur_col;
    }
  } else {
    v.sel = false;
  }
  const int max_line = std::max(0, layout_.page_nlines - 1);
  const int max_col = std::max(0, layout_.page_tw - 1);
  v.cur_line = std::clamp(v.cur_line + dline, 0, max_line);
  v.cur_col = std::clamp(v.cur_col + dcol, 0, max_col);
  page_keep_cursor_visible(v);
}

void Browser::page_move_line_edge(bool to_end, bool extend) {
  PageView& v = tabs_[cur_].view();
  page_clamp(v);
  if (extend) {
    if (!v.sel) {
      v.sel = true;
      v.anchor_line = v.cur_line;
      v.anchor_col = v.cur_col;
    }
  } else {
    v.sel = false;
  }
  const int max_col = std::max(0, layout_.page_tw - 1);
  int target = 0;
  if (to_end) {
    const size_t li = static_cast<size_t>(v.cur_line);
    if (li < layout_.page_line_w.size()) target = std::min(layout_.page_line_w[li], max_col);
  }
  v.cur_col = target;
  page_keep_cursor_visible(v);
}

void Browser::page_scroll_by(int delta) {
  PageView& v = tabs_[cur_].view();
  v.scroll += delta;
  page_clamp(v);
  apply_page_snap(v);
  const HistoryEntry& e = tabs_[cur_].entry();
  sync_session_scroll(e, layout_.page_tw > 0 ? layout_.page_tw : 80, document_viewport_rows(e));
}

void Browser::page_scroll_x_by(int delta) {
  PageView& v = tabs_[cur_].view();
  v.scroll_x += delta;
  page_clamp(v);
  apply_page_snap(v);
  const HistoryEntry& e = tabs_[cur_].entry();
  sync_session_scroll(e, layout_.page_tw > 0 ? layout_.page_tw : 80, document_viewport_rows(e));
}

static bool box_is_descendant(const html::Node* child, const html::Node* anc) {
  if (child == nullptr || anc == nullptr) return false;
  for (const html::Node* p = child; p != nullptr; p = p->parent) {
    if (p == anc) return true;
    if (p->type == html::NodeType::Document) break;
  }
  return false;
}

int Browser::scroll_snap_offset(const html::BoxInfo& container, bool horizontal, int desired) {
  Tab& t = tabs_[cur_];
  HistoryEntry& e = t.entry();
  if (e.rendered == nullptr) return desired;
  const bool snap_axis = horizontal ? container.snap_x : container.snap_y;
  if (!snap_axis) return desired;
  const int view_size = horizontal ? container.width : container.height;
  const int max_scroll = std::max(0, (horizontal ? container.scroll_width : container.scroll_height) - view_size);
  const int cur_scroll = horizontal ? container.scroll_left : container.scroll_top;
  const int pad_lo = horizontal ? container.scroll_pad_left : container.scroll_pad_top;
  const int pad_hi = horizontal ? container.scroll_pad_right : container.scroll_pad_bottom;
  const bool mandatory = horizontal ? container.snap_mandatory_x : container.snap_mandatory_y;
  int best = desired;
  int best_dist = 1 << 30;
  for (const html::BoxInfo& c : e.rendered->boxes) {
    if (c.node == nullptr || c.node == container.node) continue;
    if (!box_is_descendant(c.node, container.node)) continue;
    const int align = horizontal ? c.snap_align_x : c.snap_align_y;
    if (align == 0) continue;
    const int base_pos = horizontal ? c.x - container.x : c.y - container.y;
    const int margin_lo = horizontal ? c.scroll_margin_left : c.scroll_margin_top;
    const int margin_hi = horizontal ? c.scroll_margin_right : c.scroll_margin_bottom;
    const int size = horizontal ? c.width : c.height;
    const int content_lo = base_pos + cur_scroll + margin_lo;
    const int content_hi = base_pos + cur_scroll + size - margin_hi;
    const int view_hi = std::max(1, view_size - pad_lo - pad_hi);
    int snap = desired;
    if (align == 1) snap = content_lo - pad_lo;
    else if (align == 2) snap = content_lo + (content_hi - content_lo) / 2 - view_hi / 2 - pad_lo;
    else snap = content_hi - view_hi - pad_lo;
    snap = std::clamp(snap, 0, max_scroll);
    const int dist = std::abs(snap - desired);
    if (dist < best_dist) { best_dist = dist; best = snap; }
  }
  if (best_dist == 1 << 30) return desired;
  if (mandatory) return best;
  const int tolerance = std::max(1, view_size / 2);
  return best_dist <= tolerance ? best : desired;
}

void Browser::apply_page_snap(PageView& v) {
  HistoryEntry& e = tabs_[cur_].entry();
  if (e.rendered == nullptr) return;
  for (const html::BoxInfo& b : e.rendered->boxes) {
    if (!b.scroll_container || b.node == nullptr || b.node->type != html::NodeType::Element ||
        b.node->ns != html::Namespace::Html || (b.node->name != "html" && b.node->name != "body")) continue;
    if (b.snap_x) v.scroll_x = scroll_snap_offset(b, true, v.scroll_x);
    if (b.snap_y) v.scroll = scroll_snap_offset(b, false, v.scroll);
  }
}

bool Browser::scroll_nested_xy_at(int row, int col, int dx, int dy, int* rem_x, int* rem_y) {
  Tab& t = tabs_[cur_];
  HistoryEntry& e = t.entry();
  if (e.rendered == nullptr || e.state == nullptr || (dx == 0 && dy == 0)) return false;
  row -= e.rendered_line0;
  row += e.view.scroll - e.rendered_scroll;
  const int base_row = row + e.rendered_scroll;
  if (scroll_frame_at(e, base_row, col, dx, dy)) {
    if (rem_x != nullptr) *rem_x = 0;
    if (rem_y != nullptr) *rem_y = 0;
    return true;
  }
  const html::BoxInfo* target = nullptr;
  int best_area = 0;
  for (const html::BoxInfo& b : e.rendered->boxes) {
    if (!b.scroll_container || b.width <= 0 || b.height <= 0) continue;
    const bool can_y = dy != 0 && b.scroll_height > b.height;
    const bool can_x = dx != 0 && b.scroll_width > b.width;
    if (!can_y && !can_x) continue;
    if (col < b.x || col >= b.x + b.width || row < b.y || row >= b.y + b.height) continue;
    const int area = b.width * b.height;
    if (target == nullptr || area < best_area) {
      target = &b;
      best_area = area;
    }
  }
  if (target == nullptr) {
    if (rem_x != nullptr) *rem_x = dx;
    if (rem_y != nullptr) *rem_y = dy;
    return false;
  }
  int cur_x = target->scroll_left;
  int cur_y = target->scroll_top;
  const auto it = e.state->scroll_offsets.find(target->node);
  if (it != e.state->scroll_offsets.end()) {
    cur_x = it->second.first;
    cur_y = it->second.second;
  }
  const int max_x = std::max(0, target->scroll_width - target->width);
  const int max_y = std::max(0, target->scroll_height - target->height);
  int new_x = dx != 0 ? std::clamp(cur_x + dx, 0, max_x) : cur_x;
  int new_y = dy != 0 ? std::clamp(cur_y + dy, 0, max_y) : cur_y;
  bool snap_applied_x = false, snap_applied_y = false;
  if (dx != 0 && target->snap_x) {
    const int snapped_x = scroll_snap_offset(*target, true, new_x);
    snap_applied_x = snapped_x != new_x;
    new_x = snapped_x;
  }
  if (dy != 0 && target->snap_y) {
    const int snapped_y = scroll_snap_offset(*target, false, new_y);
    snap_applied_y = snapped_y != new_y;
    new_y = snapped_y;
  }
  const bool moved_x = new_x != cur_x;
  const bool moved_y = new_y != cur_y;
  int left_x = dx, left_y = dy;
  if (dx != 0) {
    if (target->overscroll_contain_x || target->overscroll_none_x) left_x = 0;
    else if (snap_applied_x) left_x = 0;
    else left_x = dx - (new_x - cur_x);
  }
  if (dy != 0) {
    if (target->overscroll_contain_y || target->overscroll_none_y) left_y = 0;
    else if (snap_applied_y) left_y = 0;
    else left_y = dy - (new_y - cur_y);
  }
  if (!moved_x && !moved_y) {
    // Boundary: contain/none consumes the delta; auto chains the remainder.
    if (dy != 0 && (target->overscroll_contain_y || target->overscroll_none_y)) {
      if (rem_x != nullptr) *rem_x = 0;
      if (rem_y != nullptr) *rem_y = 0;
      return true;
    }
    if (dx != 0 && (target->overscroll_contain_x || target->overscroll_none_x)) {
      if (rem_x != nullptr) *rem_x = 0;
      if (rem_y != nullptr) *rem_y = 0;
      return true;
    }
    if (rem_x != nullptr) *rem_x = left_x;
    if (rem_y != nullptr) *rem_y = left_y;
    return false;
  }
  if (e.session != nullptr) {
    e.session->set_scroll_offset_node(target->node, new_x * 8, new_y * 18);
    e.session_rev = e.session->revision();
  } else {
    e.state->scroll_offsets[target->node] = {new_x, new_y};
  }
  e.rendered_dirty = true;
  if (rem_x != nullptr) *rem_x = left_x;
  if (rem_y != nullptr) *rem_y = left_y;
  return true;
}

bool Browser::scroll_nested_at(int row, int col, int delta) {
  return scroll_nested_xy_at(row, col, 0, delta);
}

void Browser::page_wheel_xy(int dx, int dy, int mx, int my, bool shift) {
  Tab& t = tabs_[cur_];
  if (t.lock_mouse) {
    notice_ = "Mouse locked by page — Shift+Esc releases";
    return;
  }
  dragging_ = false;
  if (shift && dx == 0) { dx = dy; dy = 0; }
  if (mx >= 0 && my >= layout_.page_y0) {
    const int row = my - layout_.page_y0;
    const int col = mx - layout_.page_x0 + (tabs_[cur_].entry().view.scroll_x);
    int rem_x = dx, rem_y = dy;
    if (scroll_nested_xy_at(row, col, dx, dy, &rem_x, &rem_y)) {
      dx = rem_x;
      dy = rem_y;
      if (dx == 0 && dy == 0) return;
    }
  }
  if (dy != 0) page_scroll_by(dy);
  if (dx != 0) page_scroll_x_by(dx);
}

void Browser::page_wheel(int delta, int mx, int my) {
  page_wheel_xy(0, delta, mx, my, false);
}

PagePos Browser::page_hit(int mx, int my) const {
  const Layout& l = layout_;
  const Tab& t = tabs_[cur_];
  const int n = std::max(1, l.page_nlines);
  const int vh = std::max(1, l.page_rows);
  const int row = std::clamp(my - l.page_y0, 0, vh - 1);
  PagePos pt;
  pt.line = std::clamp(t.view().scroll + row, 0, n - 1);
  pt.col = std::clamp(mx - l.page_x0 + t.view().scroll_x, 0, std::max(0, l.page_content_w - 1));
  return pt;
}


const html::PageRun* Browser::run_at(int line, int col) const {
  const HistoryEntry& e = tabs_[cur_].entry();
  line -= e.rendered_line0;
  if (e.rendered == nullptr || line < 0 || line >= static_cast<int>(e.rendered->lines.size())) return nullptr;
  const html::PageLine& ln = e.rendered->lines[static_cast<size_t>(line)];
  int c = 0;
  for (const html::PageRun& r : ln.runs) {
    const int w = disp_width(r.text);
    if (w <= 0) continue;
    if (col >= c && col < c + w) return &r;
    c += w;
  }
  return nullptr;
}

bool Browser::page_target_at(int line, int col, int& link, int& ctl, const html::Node*& node) const {
  link = -1;
  ctl = -1;
  node = nullptr;
  const HistoryEntry& e = tabs_[cur_].entry();
  if (e.rendered == nullptr) return false;
  auto link_for_node = [&](const html::Node* n) {
    for (const html::Node* q = n; q != nullptr; q = q->parent) {
      for (size_t i = 0; i < e.rendered->links.size(); ++i) {
        if (e.rendered->links[i].node == q) return static_cast<int>(i);
      }
    }
    return -1;
  };
  if (const html::PageRun* run = run_at(line, col)) {
    if (run->link >= 0 && run->link < static_cast<int>(e.rendered->links.size())) {
      link = run->link;
      node = run->node != nullptr ? run->node : e.rendered->links[static_cast<size_t>(link)].node;
      return true;
    }
    if (run->control >= 0 && run->control < static_cast<int>(e.rendered->controls.size())) {
      ctl = run->control;
      node = run->node != nullptr ? run->node : e.rendered->controls[static_cast<size_t>(ctl)].node;
      return true;
    }
    if (run->node != nullptr) {
      node = run->node;
      const int ancestor_link = link_for_node(node);
      if (ancestor_link >= 0) link = ancestor_link;
      return true;
    }
  }
  // Plain elements (for example <div onclick>) also receive mouse events.
  // Pick the smallest laid-out box containing the clicked cell.
  const int docrow = line - e.rendered_line0;
  int best_area = 0;
  for (const html::BoxInfo& b : e.rendered->boxes) {
    if (b.node == nullptr || b.width <= 0 || b.height <= 0) continue;
    const int top = b.y + e.rendered_scroll;
    if (docrow < top || docrow >= top + b.height || col < b.x || col >= b.x + b.width) continue;
    const int area = b.width * b.height;
    if (node == nullptr || area < best_area) {
      node = b.node;
      best_area = area;
    }
  }
  if (node != nullptr) link = link_for_node(node);
  return node != nullptr;
}

void Browser::follow_link(int link, int client_x, int client_y, int button, bool shift, bool ctrl, bool alt) {
  HistoryEntry& e = tabs_[cur_].entry();
  if (e.rendered == nullptr || link < 0 || link >= static_cast<int>(e.rendered->links.size())) return;
  const html::LinkInfo li = e.rendered->links[static_cast<size_t>(link)];
  FrameState* lfs = frame_for_node(e, li.node);
  if (lfs != nullptr && li.node != nullptr) {
    if (lfs->session != nullptr) {
      if (!lfs->session->click_node(li.node, client_x, client_y, button, shift, ctrl, alt)) return;
      if (flush_frame_session(e, *lfs)) return;
    }
    if (li.resolved.empty()) {
      notice_ = "This link has no web address";
      return;
    }
    if (is_network_url(li.resolved)) navigate_frame(e, *lfs, li.resolved);
    else notice_ = "Can't open link: " + (li.href.empty() ? li.resolved : li.href);
    return;
  }
  if (e.session != nullptr && li.node != nullptr) {
    // Click event listeners run first; click_node also runs the default
    // action (href navigation or javascript: URL) unless it was cancelled.
    if (!e.session->click_node(li.node, client_x, client_y, button, shift, ctrl, alt)) return;
    if (flush_session(e)) return;
    if (li.resolved.empty()) {
      notice_ = "This link has no web address";
      return;
    }
    if (is_network_url(li.resolved) || li.resolved.rfind("btui://", 0) == 0) {
      navigate_to(li.resolved, false, std::string());
    } else {
      notice_ = "Can't open link: " + (li.href.empty() ? li.resolved : li.href);
    }
    return;
  }
  if (li.resolved.empty()) {
    notice_ = "This link has no web address";
    return;
  }
  if (is_network_url(li.resolved) || li.resolved.rfind("btui://", 0) == 0) {
    navigate_to(li.resolved, false, std::string());
  } else {
    notice_ = "Can't open link: " + (li.href.empty() ? li.resolved : li.href);
  }
}

void Browser::activate_control(int ctl, int client_x, int client_y, int button, bool shift, bool ctrl,
                               bool alt) {
  HistoryEntry& e = tabs_[cur_].entry();
  if (e.state == nullptr || e.rendered == nullptr) return;
  if (ctl < 0 || ctl >= static_cast<int>(e.rendered->controls.size()) || ctl >= static_cast<int>(e.state->values.size())) return;
  const html::ControlInfo c = e.rendered->controls[static_cast<size_t>(ctl)];
  if (c.kind == html::ControlInfo::Kind::Hidden) return;
  if (c.disabled) {
    notice_ = "This control is disabled";
    return;
  }
  int local = ctl;
  FrameState* cfs = nullptr;
  html::PageState* state = control_state_for(e, ctl, local, &cfs);
  if (cfs == nullptr && c.node != nullptr) cfs = frame_for_node(e, c.node);
  if (cfs != nullptr && c.node != nullptr) {
    if (cfs->session != nullptr) {
      const bool ok = client_x >= 0
                          ? cfs->session->dispatch_mouse_event(c.node, "click", client_x, client_y, button, 0,
                                                               shift, ctrl, alt, true, true)
                          : cfs->session->dispatch_event(c.node, "click", true, true);
      if (!ok) return;
      if (flush_frame_session(e, *cfs)) return;
    }
  } else if (e.session != nullptr && c.node != nullptr) {
    const bool ok = client_x >= 0
                        ? e.session->dispatch_mouse_event(c.node, "click", client_x, client_y, button, 0,
                                                          shift, ctrl, alt, true, true)
                        : e.session->dispatch_event(c.node, "click", true, true);
    if (!ok) return;
    if (flush_session(e)) return;
  }
  if (state == nullptr) state = control_state_for(e, ctl, local, &cfs);
  if (state == nullptr || local < 0 || local >= static_cast<int>(state->values.size())) return;
  html::PageState::Value& v = state->values[static_cast<size_t>(local)];
  auto mirror = [&]() {
    if (state != e.state.get() && static_cast<size_t>(ctl) < e.state->values.size()) {
      e.state->values[static_cast<size_t>(ctl)] = v;
    }
  };
  auto fire_events = [&]() {
    if (c.node == nullptr) return;
    std::shared_ptr<dom::ScriptSession> sess = cfs != nullptr ? cfs->session : e.session;
    if (sess == nullptr) return;
    sess->dispatch_event(c.node, "input", true, false);
    sess->dispatch_event(c.node, "change", true, false);
    if (cfs != nullptr) flush_frame_session(e, *cfs);
    else flush_session(e);
  };
  const int old_focus = e.state->focus;
  e.state->focus = ctl;
  e.state->focus_link = -1;
  if (cfs != nullptr && cfs->state != nullptr) cfs->state->focus = local;
  auto sync_dom_checked = [](html::PageState* pst, FrameState* fs, const html::ControlInfo& info, bool checked) {
    if (info.node == nullptr) return;
    if (pst == nullptr || pst->values.empty()) return;
    (void)fs;
    auto* node = const_cast<html::Node*>(info.node);
    if (checked) html::set_attr(*node, "checked", "");
    else html::remove_attr(*node, "checked");
  };
  switch (c.kind) {
    case html::ControlInfo::Kind::Checkbox:
      v.checked = !v.checked;
      if (cfs != nullptr ? cfs->session != nullptr : e.session != nullptr) {
        sync_dom_checked(state, cfs, c, v.checked);
      }
      mirror();
      fire_events();
      e.rendered_dirty = true;
      break;
    case html::ControlInfo::Kind::Radio: {
      for (size_t i = 0; i < e.rendered->controls.size(); ++i) {
        const html::ControlInfo& o = e.rendered->controls[i];
        if (o.kind != html::ControlInfo::Kind::Radio || o.form != c.form || c.name.empty() || o.name != c.name) continue;
        int olocal = static_cast<int>(i);
        FrameState* ofs = nullptr;
        html::PageState* ost = control_state_for(e, static_cast<int>(i), olocal, &ofs);
        if (ost == nullptr || olocal < 0 || olocal >= static_cast<int>(ost->values.size())) continue;
        ost->values[static_cast<size_t>(olocal)].checked = false;
        if (ofs != nullptr ? ofs->session != nullptr : e.session != nullptr) sync_dom_checked(ost, ofs, o, false);
        if (ost != e.state.get() && i < e.state->values.size()) e.state->values[i].checked = false;
      }
      v.checked = true;
      if (cfs != nullptr ? cfs->session != nullptr : e.session != nullptr) {
        sync_dom_checked(state, cfs, c, true);
      }
      mirror();
      fire_events();
      e.rendered_dirty = true;
      break;
    }
    case html::ControlInfo::Kind::Select:
      if (!c.options.empty()) {
        const int cur = std::clamp(v.selected, 0, static_cast<int>(c.options.size()) - 1);
        v.selected = (cur + 1) % static_cast<int>(c.options.size());
      }
      mirror();
      fire_events();
      e.rendered_dirty = true;
      break;
    case html::ControlInfo::Kind::Submit:
      submit_form(c.form, ctl);
      return;
    case html::ControlInfo::Kind::Reset:
      reset_form(c.form);
      return;
    case html::ControlInfo::Kind::Button:
      notice_ = "Button: " + c.value;
      apply_focus_change(e, old_focus, ctl);
      break;
    default:  // text fields: focusing is the action
      v.caret = std::min(v.caret, v.text.size());
      mirror();
      apply_focus_change(e, old_focus, ctl);
      break;
  }
}

void Browser::submit_form(int form, int submitter) {
  HistoryEntry& e = tabs_[cur_].entry();
  if (form < 0 || e.state == nullptr || e.rendered == nullptr || form >= static_cast<int>(e.rendered->forms.size())) {
    notice_ = "This button is not in a form";
    return;
  }
  const html::FormInfo f = e.rendered->forms[static_cast<size_t>(form)];
  FrameState* ffs = nullptr;
  if (f.frame_owner != nullptr) {
    auto it = e.frames.find(f.frame_owner);
    if (it != e.frames.end()) ffs = it->second.get();
  }
  if (ffs == nullptr && f.node != nullptr) ffs = frame_for_node(e, f.node);
  if (ffs != nullptr && f.node != nullptr) {
    if (ffs->session != nullptr) {
      if (!ffs->session->dispatch_event(f.node, "submit", true, true)) return;
      if (flush_frame_session(e, *ffs)) return;
    }
  } else if (e.session != nullptr && f.node != nullptr) {
    if (!e.session->dispatch_event(f.node, "submit", true, true)) return;
    if (flush_session(e)) return;
  }
  auto value_for_control = [&](size_t i, html::PageState::Value& out) -> bool {
    int local = static_cast<int>(i);
    FrameState* cfs = nullptr;
    html::PageState* st = control_state_for(e, static_cast<int>(i), local, &cfs);
    if (st == nullptr || local < 0 || local >= static_cast<int>(st->values.size())) return false;
    out = st->values[static_cast<size_t>(local)];
    return true;
  };
  if (f.raw_query) {
    // <isindex>: the field's text becomes the query string, with no name.
    std::string val;
    for (size_t i = 0; i < e.rendered->controls.size(); ++i) {
      const html::ControlInfo& c = e.rendered->controls[i];
      if (c.form != form || c.disabled || c.kind != html::ControlInfo::Kind::Text) continue;
      html::PageState::Value v;
      if (value_for_control(i, v)) val = v.text;
      break;
    }
    std::string url = f.resolved_action;
    if (!val.empty()) {
      url += url.find('?') == std::string::npos ? "?" : "&";
      url += url_encode(val);
    }
    notice_ = "Submitting search";
    if (ffs != nullptr) navigate_frame(e, *ffs, url);
    else navigate_to(url, false, std::string());
    return;
  }
  std::string query;
  auto add_pair = [&](const std::string& k, const std::string& val) {
    if (k.empty()) return;
    if (!query.empty()) query.push_back('&');
    query += url_encode(k);
    query.push_back('=');
    query += url_encode(val);
  };
  for (size_t i = 0; i < e.rendered->controls.size(); ++i) {
    const html::ControlInfo& c = e.rendered->controls[i];
    if (c.form != form || c.disabled) continue;
    html::PageState::Value v;
    if (!value_for_control(i, v)) continue;
    switch (c.kind) {
      case html::ControlInfo::Kind::Text:
      case html::ControlInfo::Kind::Password:
      case html::ControlInfo::Kind::Textarea: add_pair(c.name, v.text); break;
      case html::ControlInfo::Kind::Hidden: add_pair(c.name, v.text); break;
      case html::ControlInfo::Kind::Checkbox:
      case html::ControlInfo::Kind::Radio:
        if (v.checked) add_pair(c.name, c.value.empty() ? std::string("on") : c.value);
        break;
      case html::ControlInfo::Kind::Select:
        if (!c.option_values.empty()) {
          const int si = std::clamp(v.selected, 0, static_cast<int>(c.option_values.size()) - 1);
          add_pair(c.name, c.option_values[static_cast<size_t>(si)]);
        }
        break;
      case html::ControlInfo::Kind::Submit:
        if (static_cast<int>(i) == submitter) add_pair(c.name, c.value);
        break;
      default: break;
    }
  }
  if (f.method == "post") {
    notice_ = "Submitting form (POST)";
    if (ffs != nullptr) navigate_frame(e, *ffs, f.resolved_action, true, query);
    else navigate_to(f.resolved_action, true, query);
  } else {
    std::string url = f.resolved_action;
    if (!query.empty()) {
      url += url.find('?') == std::string::npos ? "?" : "&";
      url += query;
    }
    notice_ = "Submitting form";
    if (ffs != nullptr) navigate_frame(e, *ffs, url);
    else navigate_to(url, false, std::string());
  }
}

void Browser::reset_form(int form) {
  HistoryEntry& e = tabs_[cur_].entry();
  if (form < 0 || e.state == nullptr || e.rendered == nullptr || form >= static_cast<int>(e.rendered->forms.size())) return;
  const html::FormInfo f = e.rendered->forms[static_cast<size_t>(form)];
  FrameState* ffs = nullptr;
  if (f.frame_owner != nullptr) {
    auto it = e.frames.find(f.frame_owner);
    if (it != e.frames.end()) ffs = it->second.get();
  }
  if (ffs == nullptr && f.node != nullptr) ffs = frame_for_node(e, f.node);
  if (ffs != nullptr && f.node != nullptr) {
    if (ffs->session != nullptr) {
      if (!ffs->session->dispatch_event(f.node, "reset", true, true)) return;
      if (flush_frame_session(e, *ffs)) return;
    }
  } else if (e.session != nullptr && f.node != nullptr) {
    if (!e.session->dispatch_event(f.node, "reset", true, true)) return;
  }
  for (size_t i = 0; i < e.rendered->controls.size(); ++i) {
    const html::ControlInfo& c = e.rendered->controls[i];
    if (c.form != form) continue;
    int local = static_cast<int>(i);
    FrameState* cfs = nullptr;
    html::PageState* st = control_state_for(e, static_cast<int>(i), local, &cfs);
    if (st == nullptr || local < 0 || local >= static_cast<int>(st->values.size())) continue;
    html::PageState::Value& v = st->values[static_cast<size_t>(local)];
    v.text = c.default_text;
    v.caret = v.text.size();
    v.checked = c.default_checked;
    v.selected = c.default_selected;
    if ((c.kind == html::ControlInfo::Kind::Checkbox || c.kind == html::ControlInfo::Kind::Radio) && c.node != nullptr &&
        (cfs != nullptr ? cfs->session != nullptr : e.session != nullptr)) {
      auto* node = const_cast<html::Node*>(c.node);
      if (v.checked) html::set_attr(*node, "checked", "");
      else html::remove_attr(*node, "checked");
    }
    if (st != e.state.get() && i < e.state->values.size()) e.state->values[i] = v;
  }
  e.state->focus = -1;
  for (auto& kv : e.frames) {
    if (kv.second != nullptr && kv.second->state != nullptr) kv.second->state->focus = -1;
  }
  e.rendered_dirty = true;
  notice_ = "Form reset";
}

bool Browser::refresh_control_runs(HistoryEntry& e, int ctl) {
  if (e.rendered == nullptr || e.state == nullptr) return false;
  if (ctl < 0 || ctl >= static_cast<int>(e.rendered->controls.size()) ||
      ctl >= static_cast<int>(e.state->values.size())) {
    return false;
  }
  const html::ControlInfo& c = e.rendered->controls[static_cast<size_t>(ctl)];
  const html::PageState::Value& v = e.state->values[static_cast<size_t>(ctl)];
  const auto is_text = [](html::ControlInfo::Kind k) {
    return k == html::ControlInfo::Kind::Text || k == html::ControlInfo::Kind::Password ||
           k == html::ControlInfo::Kind::Textarea;
  };
  if (!is_text(c.kind)) return true;
  auto& lines = e.rendered->lines;
  const bool focused = e.state->focus == ctl;
  const size_t caret = std::min(v.caret, v.text.size());

  // Locates the contiguous runs owned by this control on a line:
  // 0 = not present, 1 = span [a,b), -1 = malformed.
  const auto span_of = [ctl](const html::PageLine& ln, size_t& a, size_t& b) -> int {
    bool any = false;
    a = 0;
    b = 0;
    for (size_t i = 0; i < ln.runs.size(); ++i) {
      if (ln.runs[i].control == ctl) {
        if (!any) {
          a = i;
          any = true;
        }
        b = i + 1;
      }
    }
    if (!any) return 0;
    for (size_t i = a; i < b; ++i) {
      if (ln.runs[i].control != ctl) return -1;
    }
    if (b - a < 2) return -1;
    const auto& first = ln.runs[a];
    const auto& last = ln.runs[b - 1];
    if (!first.widget || first.field_text || !last.widget || last.field_text) return -1;
    for (size_t i = a + 1; i + 1 < b; ++i) {
      if (!ln.runs[i].field_text) return -1;
    }
    return 1;
  };

  auto replace_field = [&](html::PageLine& ln, size_t a, size_t b,
                           const std::vector<html::PageRun>& field_runs) {
    std::vector<html::PageRun> out;
    out.reserve(a + field_runs.size() + 2 + (ln.runs.size() - b));
    for (size_t i = 0; i < a; ++i) out.push_back(std::move(ln.runs[i]));
    append_page_run(out, ln.runs[a]);
    for (const auto& r : field_runs) append_page_run(out, r);
    append_page_run(out, ln.runs[b - 1]);
    for (size_t i = b; i < ln.runs.size(); ++i) out.push_back(std::move(ln.runs[i]));
    ln.runs = std::move(out);
  };

  auto add_field = [&](std::vector<html::PageRun>& runs, const term::Style& rs, std::string text, bool is_caret) {
    if (text.empty()) return;
    html::PageRun r;
    r.text = std::move(text);
    r.style = rs;
    r.control = ctl;
    r.widget = true;
    r.field_text = true;
    r.caret = is_caret;
    runs.push_back(std::move(r));
  };

  if (c.kind == html::ControlInfo::Kind::Text || c.kind == html::ControlInfo::Kind::Password) {
    std::string shown;
    int caret_cells = 0;
    if (c.kind == html::ControlInfo::Kind::Password) {
      shown = password_bullets_sv(v.text);
      caret_cells = utf8_cells(password_bullets_sv(std::string_view(v.text).substr(0, caret)));
    } else {
      if (v.text.empty() && !focused && !c.placeholder.empty()) shown = c.placeholder;
      else shown = v.text;
      caret_cells = utf8_prefix_cells(v.text, caret);
    }
    const int min_cells = std::max(1, c.field_size);
    const int want = std::max(min_cells, utf8_cells(shown));
    const std::string fitted = utf8_fit_cells(shown, want);
    std::vector<html::PageRun> field_runs;
    bool found = false;
    for (size_t li = 0; li < lines.size(); ++li) {
      size_t a = 0;
      size_t b = 0;
      const int sp = span_of(lines[li], a, b);
      if (sp < 0) return false;
      if (sp == 0) continue;
      if (found) return false;
      found = true;
      const term::Style rs = lines[li].runs[a].style;
      if (!focused) {
        add_field(field_runs, rs, fitted, false);
      } else {
        const int cc = std::clamp(caret_cells, 0, want);
        if (cc > 0) add_field(field_runs, rs, utf8_cell_slice(fitted, 0, cc), false);
        add_field(field_runs, rs, utf8_cell_slice(fitted, cc, cc + 1), true);
        if (cc + 1 < want) add_field(field_runs, rs, utf8_cell_slice(fitted, cc + 1, want), false);
      }
      replace_field(lines[li], a, b, field_runs);
    }
    if (found) ++e.rendered_generation;
    return found;
  }

  // Textarea: each visual line is a control line; padding lines complete rows.
  std::vector<size_t> ctl_lines;
  for (size_t li = 0; li < lines.size(); ++li) {
    size_t a = 0;
    size_t b = 0;
    const int sp = span_of(lines[li], a, b);
    if (sp < 0) return false;
    if (sp > 0) ctl_lines.push_back(li);
  }
  if (ctl_lines.empty()) return false;
  for (size_t i = 1; i < ctl_lines.size(); ++i) {
    if (ctl_lines[i] != ctl_lines[i - 1] + 1) return false;
  }
  const std::string shown = (v.text.empty() && !focused && !c.placeholder.empty()) ? c.placeholder : v.text;
  struct Segment {
    std::string text;
    size_t start = 0;
  };
  std::vector<Segment> segments;
  for (size_t start = 0;;) {
    const size_t nl = shown.find('\n', start);
    Segment seg;
    seg.start = start;
    seg.text = shown.substr(start, nl == std::string::npos ? std::string::npos : nl - start);
    segments.push_back(std::move(seg));
    if (nl == std::string::npos) break;
    start = nl + 1;
  }
  const int rows = std::max(1, c.field_rows);
  const int inner = std::max(1, c.field_cols);
  const size_t total = std::max(static_cast<size_t>(rows), segments.size());
  if (ctl_lines.size() != total) return false;
  for (size_t j = 0; j < total; ++j) {
    const size_t li = ctl_lines[j];
    size_t a = 0;
    size_t b = 0;
    if (span_of(lines[li], a, b) != 1) return false;
    const term::Style rs = lines[li].runs[a].style;
    const bool has_seg = j < segments.size();
    const std::string seg = has_seg ? segments[j].text : std::string();
    const size_t seg_start = has_seg ? segments[j].start : shown.size();
    std::string ftext = seg;
    while (utf8_cells(ftext) < inner) ftext.push_back(' ');
    std::vector<html::PageRun> field_runs;
    const bool caret_here = focused && has_seg && caret >= seg_start && caret <= seg_start + seg.size();
    if (caret_here) {
      const int rel = utf8_prefix_cells(seg, caret - seg_start);
      const int total_cells = utf8_cells(ftext);
      if (rel > 0) add_field(field_runs, rs, utf8_cell_slice(ftext, 0, rel), false);
      add_field(field_runs, rs, utf8_cell_slice(ftext, rel, rel + 1), true);
      if (rel + 1 < total_cells) add_field(field_runs, rs, utf8_cell_slice(ftext, rel + 1, total_cells), false);
    } else {
      add_field(field_runs, rs, ftext, false);
    }
    replace_field(lines[li], a, b, field_runs);
  }
  ++e.rendered_generation;
  return true;
}

void Browser::apply_focus_change(HistoryEntry& e, int old_focus, int new_focus) {
  if (e.rendered == nullptr || e.state == nullptr) return;
  for (auto& kv : e.frames) {
    if (kv.second != nullptr && kv.second->state != nullptr) kv.second->state->focus = -1;
  }
  if (new_focus >= 0 && new_focus < static_cast<int>(e.rendered->controls.size())) {
    int local = new_focus;
    FrameState* fs = nullptr;
    html::PageState* st = control_state_for(e, new_focus, local, &fs);
    if (fs != nullptr && st != nullptr && fs->state != nullptr) {
      fs->state->focus = local;
      if (local >= 0 && local < static_cast<int>(fs->state->values.size()) &&
          static_cast<size_t>(new_focus) < e.state->values.size()) {
        e.state->values[static_cast<size_t>(new_focus)] = fs->state->values[static_cast<size_t>(local)];
      }
    }
  }
  if (e.rendered->live_focus_styles) {
    e.rendered_dirty = true;
    e.page_cache_valid = false;
    return;
  }
  auto refresh = [&](int ctl) {
    if (ctl < 0 || ctl >= static_cast<int>(e.rendered->controls.size())) return;
    if (!refresh_control_runs(e, ctl)) e.rendered_dirty = true;
  };
  if (old_focus != new_focus) refresh(old_focus);
  refresh(new_focus);
}

void Browser::page_tab_focus(bool backward) {
  HistoryEntry& e = tabs_[cur_].entry();
  if (e.state == nullptr || e.rendered == nullptr) return;
  const int n = static_cast<int>(e.rendered->controls.size());
  if (n <= 0) return;
  const int cur = e.state->focus;
  int next = -1;
  for (int step = 0; step < n; ++step) {
    const int cand_idx = cur < 0 ? (backward ? n - 1 - step : step) : ((cur + (backward ? -1 : 1) * (step + 1)) % n + n) % n;
    const html::ControlInfo& cand = e.rendered->controls[static_cast<size_t>(cand_idx)];
    if (cand.kind != html::ControlInfo::Kind::Hidden && !cand.disabled) {
      next = cand_idx;
      break;
    }
  }
  if (next < 0) return;
  e.state->focus = next;
  e.state->focus_link = -1;
  {
    int local = next;
    FrameState* fs = nullptr;
    html::PageState* st = control_state_for(e, next, local, &fs);
    if (st != nullptr && local >= 0 && local < static_cast<int>(st->values.size())) {
      html::PageState::Value& v = st->values[static_cast<size_t>(local)];
      v.caret = std::min(v.caret, v.text.size());
      if (st != e.state.get() && next < static_cast<int>(e.state->values.size())) {
        e.state->values[static_cast<size_t>(next)] = v;
      }
    }
  }
  apply_focus_change(e, cur, next);
  // Scroll the focused control into view.
  const int vh = std::max(1, layout_.page_rows);
  for (size_t li = 0; li < e.rendered->lines.size(); ++li) {
    for (const html::PageRun& r : e.rendered->lines[li].runs) {
      if (r.control == next) {
        PageView& v = e.view;
        const int line = static_cast<int>(li) + e.rendered_line0;
        if (line < v.scroll) v.scroll = line;
        else if (line >= v.scroll + vh) v.scroll = line - vh + 1;
        return;
      }
    }
  }
}

// Keyboard input for the focused form control. Returns true when consumed;
// browser shortcuts keep working when false is returned.
bool Browser::page_control_key(const term::KeyEvent& k) {
  using term::KeyKind;
  HistoryEntry& e = tabs_[cur_].entry();
  if (e.state == nullptr || e.rendered == nullptr) return false;
  const int ctl = e.state->focus;
  if (ctl < 0 || ctl >= static_cast<int>(e.rendered->controls.size()) || ctl >= static_cast<int>(e.state->values.size())) {
    return false;
  }
  const html::ControlInfo& c = e.rendered->controls[static_cast<size_t>(ctl)];
  int local = ctl;
  FrameState* cfs = nullptr;
  html::PageState* state = control_state_for(e, ctl, local, &cfs);
  if (state == nullptr || local < 0 || local >= static_cast<int>(state->values.size())) return false;
  html::PageState::Value& v = state->values[static_cast<size_t>(local)];

  if (k.kind == KeyKind::Tab) {
    page_tab_focus(k.shift);
    return true;
  }
  if (k.ctrl || k.alt) return false;

  const bool texty = c.kind == html::ControlInfo::Kind::Text || c.kind == html::ControlInfo::Kind::Password ||
                     c.kind == html::ControlInfo::Kind::Textarea;
  if (!texty) {
    const bool space = k.kind == KeyKind::Char && k.ch == ' ';
    if (space || k.kind == KeyKind::Enter) {
      activate_control(ctl);
      return true;
    }
    return false;
  }

  v.caret = std::min(v.caret, v.text.size());
  auto mirror = [&]() {
    if (state != e.state.get() && static_cast<size_t>(ctl) < e.state->values.size()) {
      e.state->values[static_cast<size_t>(ctl)] = v;
    }
  };
  auto sync_text = [&]() -> bool {
    std::shared_ptr<dom::ScriptSession> sess = cfs != nullptr ? cfs->session : e.session;
    if (sess == nullptr || c.node == nullptr) return false;
    sess->dispatch_event(c.node, "input", true, false);
    if (cfs != nullptr) return flush_frame_session(e, *cfs);
    return flush_session(e);
  };
  auto changed = [&](bool text_changed) {
    mirror();
    if (text_changed && sync_text()) return true;
    if (e.rendered->live_text_styles || !refresh_control_runs(e, ctl)) e.rendered_dirty = true;
    return true;
  };
  switch (k.kind) {
    case KeyKind::Char: {
      if (k.ch < 0x20 || k.ch == 0x7F) return true;
      std::string tmp;
      term::append_utf8(tmp, k.ch);
      v.text.insert(v.caret, tmp);
      v.caret += tmp.size();
      return changed(true);
    }
    case KeyKind::Back: {
      if (v.caret == 0) return true;
      const size_t p = prev_boundary(v.text, v.caret);
      v.text.erase(p, v.caret - p);
      v.caret = p;
      return changed(true);
    }
    case KeyKind::Del:
      if (v.caret >= v.text.size()) return true;
      v.text.erase(v.caret, next_boundary(v.text, v.caret) - v.caret);
      return changed(true);
    case KeyKind::Left:
      v.caret = prev_boundary(v.text, v.caret);
      return changed(false);
    case KeyKind::Right:
      v.caret = next_boundary(v.text, v.caret);
      return changed(false);
    case KeyKind::Home:
      if (c.kind == html::ControlInfo::Kind::Textarea) {
        const size_t nl = v.caret == 0 ? std::string::npos : v.text.rfind('\n', v.caret - 1);
        v.caret = nl == std::string::npos ? 0 : nl + 1;
      } else {
        v.caret = 0;
      }
      return changed(false);
    case KeyKind::End:
      if (c.kind == html::ControlInfo::Kind::Textarea) {
        const size_t nl = v.text.find('\n', v.caret);
        v.caret = nl == std::string::npos ? v.text.size() : nl;
      } else {
        v.caret = v.text.size();
      }
      return changed(false);
    case KeyKind::Up:
    case KeyKind::Down: {
      if (c.kind != html::ControlInfo::Kind::Textarea) return false;
      auto line_bounds = [&](size_t pos, size_t& a, size_t& b) {
        a = pos;
        while (a > 0 && v.text[a - 1] != '\n') --a;
        b = v.text.find('\n', pos);
        if (b == std::string::npos) b = v.text.size();
      };
      size_t a = 0;
      size_t b = 0;
      line_bounds(v.caret, a, b);
      const size_t col = v.caret - a;
      if (k.kind == KeyKind::Up) {
        if (a == 0) return true;
        size_t pa = 0;
        size_t pb = 0;
        line_bounds(a - 1, pa, pb);
        v.caret = std::min(pa + col, pb);
      } else {
        if (b >= v.text.size()) return true;
        size_t na = 0;
        size_t nb = 0;
        line_bounds(b + 1, na, nb);
        v.caret = std::min(na + col, nb);
      }
      return changed(false);
    }
    case KeyKind::Enter: {
      if (c.kind == html::ControlInfo::Kind::Textarea) {
        v.text.insert(v.caret, 1, '\n');
        ++v.caret;
        return changed(true);
      }
      const int form = c.form;
      submit_form(form, -1);
      return true;
    }
    default:
      return false;
  }
}

// Status-row hint: the link target under the cursor, or what the focused
// control accepts.
std::string Browser::link_hint() const {
  const Tab& t = tabs_[cur_];
  const HistoryEntry& e = t.entry();
  if (e.rendered == nullptr || e.state == nullptr || e.state->focus >= 0) return {};
  const PageView& v = t.view();
  const html::PageRun* run = run_at(v.cur_line, v.cur_col);
  if (run != nullptr && run->link >= 0 && run->link < static_cast<int>(e.rendered->links.size())) {
    const html::LinkInfo& li = e.rendered->links[static_cast<size_t>(run->link)];
    if (!li.resolved.empty()) return " → " + li.resolved;
  }
  return {};
}

std::string Browser::focused_control_hint() const {
  const HistoryEntry& e = tabs_[cur_].entry();
  if (e.rendered == nullptr || e.state == nullptr) return {};
  const int ctl = e.state->focus;
  if (ctl < 0 || ctl >= static_cast<int>(e.rendered->controls.size())) return {};
  const html::ControlInfo& c = e.rendered->controls[static_cast<size_t>(ctl)];
  switch (c.kind) {
    case html::ControlInfo::Kind::Text:
    case html::ControlInfo::Kind::Password:
    case html::ControlInfo::Kind::Textarea:
      return " Editing " + (c.name.empty() ? std::string("field") : c.name) + " · Enter submits · Esc leaves ";
    case html::ControlInfo::Kind::Select: return " Select " + (c.name.empty() ? std::string("option") : c.name) + " · Space changes · Esc leaves ";
    case html::ControlInfo::Kind::Submit: return " Submit button · Enter submits · Esc leaves ";
    case html::ControlInfo::Kind::Reset: return " Reset button · Enter resets · Esc leaves ";
    case html::ControlInfo::Kind::Button: return " Button · Enter presses · Esc leaves ";
    default: return " Space toggles · Esc leaves ";
  }
}

void Browser::page_click(int mx, int my, int button, bool shift, bool ctrl, bool alt) {
  if (layout_.page_rows <= 0 || layout_.page_tw <= 0 || my < layout_.page_y0 ||
      my >= layout_.page_y0 + layout_.page_rows || mx < layout_.page_x0 ||
      mx >= layout_.page_x0 + layout_.page_tw) {
    return;
  }
  Tab& tab = tabs_[cur_];
  PageView& v = tab.view();
  const PagePos pt = page_hit(mx, my);
  HistoryEntry& e = tab.entry();
  if (button == 0 && e.rendered != nullptr && e.state != nullptr) {
    const int docrow = pt.line - e.rendered_line0;
    const int doccol = pt.col;
    for (const html::BoxInfo& b : e.rendered->boxes) {
      if (!b.scroll_container || b.scrollbar_none || b.width <= 0 || b.height <= 0 ||
          (!b.scrollbar_thin && !b.scrollbar_custom_color)) {
        continue;
      }
      const int box_top = b.y + e.rendered_scroll;
      if (b.scroll_height > b.height && doccol == b.x + b.width - 1 && docrow >= box_top &&
          docrow < box_top + b.height) {
        const int delta = docrow < box_top + b.height / 2 ? -std::max(1, b.height) : std::max(1, b.height);
        if (scroll_nested_at(my - layout_.page_y0, mx - layout_.page_x0 + v.scroll_x, delta)) return;
      }
      if (b.scroll_width > b.width && docrow == box_top + b.height - 1 && doccol >= b.x &&
          doccol < b.x + b.width) {
        const int delta = doccol < b.x + b.width / 2 ? -std::max(1, b.width) : std::max(1, b.width);
        if (scroll_nested_xy_at(my - layout_.page_y0, mx - layout_.page_x0 + v.scroll_x, delta, 0)) return;
      }
    }
  }
  int link = -1;
  int ctl = -1;
  const html::Node* target = nullptr;
  const bool has_target = page_target_at(pt.line, pt.col, link, ctl, target);
  const bool interactive = link >= 0 || ctl >= 0;
  if (has_target) {
    dragging_ = false;
    page_press_.active = true;
    page_press_.target = target;
    page_press_.link = link;
    page_press_.ctl = ctl;
    page_press_.button = button;
    page_press_.shift = shift;
    page_press_.ctrl = ctrl;
    page_press_.alt = alt;
    const int cx = std::max(0, mx - layout_.page_x0) * cell_w_px_;
    const int cy = std::max(0, my - layout_.page_y0) * cell_h_px_;
    FrameState* fstate = frame_for_node(e, target);
    std::shared_ptr<dom::ScriptSession> target_session = e.session;
    int evx = cx, evy = cy;
    if (fstate != nullptr) {
      page_press_.frame_owner = fstate->owner;
      if (const html::FrameInfo* fi = frame_info_for(e, fstate->owner)) {
        const int docrow = pt.line - e.rendered_line0;
        const int frame_top = frame_base_top(e, *fi);
        evx = std::max(0, pt.col - fi->x) * cell_w_px_;
        evy = std::max(0, docrow - frame_top) * cell_h_px_;
        page_press_.frame_x = evx;
        page_press_.frame_y = evy;
      }
      target_session = fstate->session;
    }
    if (target_session != nullptr && target != nullptr) {
      target_session->dispatch_mouse_event(target, "pointerdown", evx, evy, button, 1, shift, ctrl, alt);
      target_session->dispatch_mouse_event(target, "mousedown", evx, evy, button, 1, shift, ctrl, alt);
      const bool navigated = fstate != nullptr ? flush_frame_session(e, *fstate) : flush_session(e);
      if (navigated) {
        page_press_ = {};
        dragging_ = false;
        return;
      }
    }
    if (interactive) return;
  }
  if (e.state != nullptr && e.state->focus >= 0) {
    const int old_focus = e.state->focus;
    e.state->focus = -1;
    apply_focus_change(e, old_focus, -1);
  }
  v.cur_line = pt.line;
  v.cur_col = pt.col;
  v.sel = true;  // anchor for a drag; a click without dragging leaves it empty
  v.anchor_line = pt.line;
  v.anchor_col = pt.col;
  dragging_ = true;
}

void Browser::page_release(int mx, int my) {
  if (!page_press_.active) return;
  const PagePressState press = page_press_;
  page_press_ = {};
  HistoryEntry& e = tabs_[cur_].entry();
  const int cx = std::max(0, mx - layout_.page_x0) * cell_w_px_;
  const int cy = std::max(0, my - layout_.page_y0) * cell_h_px_;
  FrameState* pfs = nullptr;
  if (press.frame_owner != nullptr) {
    auto it = e.frames.find(press.frame_owner);
    if (it != e.frames.end()) pfs = it->second.get();
  }
  int px = cx, py = cy;
  if (pfs != nullptr) {
    px = press.frame_x;
    py = press.frame_y;
    frame_event_coords(e, pfs->owner, mx, my, px, py);
  }
  std::shared_ptr<dom::ScriptSession> press_session = pfs != nullptr ? pfs->session : e.session;
  if (press_session != nullptr && press.target != nullptr) {
    press_session->dispatch_mouse_event(press.target, "pointerup", px, py, press.button, 0, press.shift,
                                        press.ctrl, press.alt);
    press_session->dispatch_mouse_event(press.target, "mouseup", px, py, press.button, 0, press.shift,
                                        press.ctrl, press.alt);
    const bool navigated = pfs != nullptr ? flush_frame_session(e, *pfs) : flush_session(e);
    if (navigated) return;
  }
  bool same = false;
  if (layout_.page_rows > 0 && layout_.page_tw > 0 && my >= layout_.page_y0 &&
      my < layout_.page_y0 + layout_.page_rows && mx >= layout_.page_x0 &&
      mx < layout_.page_x0 + layout_.page_tw) {
    const PagePos pt = page_hit(mx, my);
    int link = -1;
    int ctl = -1;
    const html::Node* target = nullptr;
    if (page_target_at(pt.line, pt.col, link, ctl, target)) {
      same = target == press.target && link == press.link && ctl == press.ctl;
    }
  }
  if (press.link >= 0 || press.ctl >= 0) {
    if (!same) return;
    if (press.link >= 0) {
      follow_link(press.link, px, py, press.button, press.shift, press.ctrl, press.alt);
    } else {
      activate_control(press.ctl, px, py, press.button, press.shift, press.ctrl, press.alt);
    }
    return;
  }
  std::shared_ptr<dom::ScriptSession> click_session = pfs != nullptr ? pfs->session : e.session;
  if (same && click_session != nullptr && press.target != nullptr) {
    click_session->dispatch_mouse_event(press.target, "click", px, py, press.button, 0, press.shift,
                                        press.ctrl, press.alt, true, true);
    const bool navigated = pfs != nullptr ? flush_frame_session(e, *pfs) : flush_session(e);
    if (navigated) {
      dragging_ = false;
      return;
    }
  }
  if (dragging_) page_finish_drag();
}

void Browser::page_mouse_move(int mx, int my) {
  if (layout_.page_rows <= 0 || layout_.page_tw <= 0 || my < layout_.page_y0 ||
      mx < layout_.page_x0 || mx >= layout_.page_x0 + layout_.page_tw) {
    return;
  }
  const int clamped_y = std::min(my, layout_.page_y0 + layout_.page_rows - 1);
  Tab& tab = tabs_[cur_];
  if (page_press_.active) {
    HistoryEntry& e = tab.entry();
    FrameState* pfs = nullptr;
    if (page_press_.frame_owner != nullptr) {
      auto it = e.frames.find(page_press_.frame_owner);
      if (it != e.frames.end()) pfs = it->second.get();
    }
    std::shared_ptr<dom::ScriptSession> move_session = pfs != nullptr ? pfs->session : e.session;
    if (move_session != nullptr && page_press_.target != nullptr) {
      int cx = std::max(0, mx - layout_.page_x0) * cell_w_px_;
      int cy = std::max(0, clamped_y - layout_.page_y0) * cell_h_px_;
      if (pfs != nullptr) {
        cx = page_press_.frame_x;
        cy = page_press_.frame_y;
        frame_event_coords(e, pfs->owner, mx, clamped_y, cx, cy);
      }
      move_session->dispatch_mouse_event(page_press_.target, "pointermove", cx, cy, page_press_.button, 1,
                                         page_press_.shift, page_press_.ctrl, page_press_.alt);
      move_session->dispatch_mouse_event(page_press_.target, "mousemove", cx, cy, page_press_.button, 1,
                                         page_press_.shift, page_press_.ctrl, page_press_.alt);
    }
    if (dragging_) page_drag_to(mx, clamped_y);
    if (move_session != nullptr && page_press_.target != nullptr) {
      if (pfs != nullptr) flush_frame_session(e, *pfs);
      else flush_session(e);
    }
    return;
  }
  if (dragging_) page_drag_to(mx, clamped_y);
}

void Browser::page_drag_to(int mx, int my) {
  PageView& v = tabs_[cur_].view();
  if (!v.sel) {
    v.sel = true;
    v.anchor_line = v.cur_line;
    v.anchor_col = v.cur_col;
  }
  const PagePos pt = page_hit(mx, my);
  v.cur_line = pt.line;
  v.cur_col = pt.col;
}

void Browser::page_finish_drag() {
  dragging_ = false;
  Tab& t = tabs_[cur_];
  PageView& v = t.view();
  if (!v.sel || v.cursor() == v.anchor()) {
    v.sel = false;
    return;
  }
  const std::string text = page_selection_text(t);
  if (text.empty()) {
    v.sel = false;
    return;
  }
  constexpr size_t kMaxCopy = 1u << 17;
  if (text.size() > kMaxCopy) {
    notice_ = "Selection too large to copy";
    return;
  }
  copy_to_clipboard(text);
  const int n = count_cps(text);
  notice_ = "Copied " + std::to_string(n) + (n == 1 ? " character" : " characters");
}

std::string Browser::page_selection_text(const Tab& tab) const {
  const PageView& v = tab.view();
  if (!v.sel) return {};
  PagePos a = v.anchor();
  PagePos b = v.cursor();
  if (a == b) return {};
  if (b.line < a.line || (b.line == a.line && b.col < a.col)) std::swap(a, b);

  const Palette& p = palette();
  const std::vector<PageLine>& lines = build_page(p, tab, layout_.w, layout_.page_rows);
  const int tw = std::max(0, layout_.page_tw);
  const int skip_x = std::max(0, v.scroll_x);
  std::string out;
  for (int li = a.line; li <= b.line && li < static_cast<int>(lines.size()); ++li) {
    const std::string fitted = term::fit_text(lines[static_cast<size_t>(li)].text, skip_x + tw);
    const int c0 = (li == a.line) ? a.col : skip_x;
    const int c1 = (li == b.line) ? b.col : skip_x + tw;
    std::string part = slice_cols(fitted, std::min(c0, c1), c1);
    while (!part.empty() && part.back() == ' ') part.pop_back();
    if (li > a.line) out.push_back('\n');
    out += part;
  }
  return out;
}

void Browser::release_page_lock() {
  Tab& t = tabs_[cur_];
  if (!t.lock_keys && !t.lock_mouse) return;
  std::string what;
  if (t.lock_keys && t.lock_mouse) what = "keys and mouse";
  else if (t.lock_keys) what = "keys";
  else what = "mouse";
  t.lock_keys = false;
  t.lock_mouse = false;
  dragging_ = false;
  page_press_ = {};
  notice_ = "Released page lock on " + what;
}

// -------------------------------------------------------------------- events

bool Browser::handle(const term::Event& ev, bool& quit) {
  switch (ev.type) {
    case term::EventType::Resize:
      // Force a fresh layout with the new viewport dimensions next render.
      mark_all_rendered_dirty();
      return true;
    case term::EventType::Eof:
      quit = true;
      return true;
    case term::EventType::Mouse:
      // Release/motion must not swallow the notice a drag or locked click set.
      if (ev.mouse.kind == term::MouseEvent::Kind::Press || ev.mouse.kind == term::MouseEvent::Kind::WheelUp ||
          ev.mouse.kind == term::MouseEvent::Kind::WheelDown || ev.mouse.kind == term::MouseEvent::Kind::WheelLeft ||
          ev.mouse.kind == term::MouseEvent::Kind::WheelRight) {
        notice_.clear();
      }
      on_mouse(ev.mouse);
      break;
    case term::EventType::Key:
      notice_.clear();
      on_key(ev.key, quit);
      break;
  }
  if (pending_quit_) {
    pending_quit_ = false;
    quit = true;
  }
  return true;
}

void Browser::on_key(const term::KeyEvent& k, bool& quit) {
  if (about_open_) {
    const bool close = k.kind == term::KeyKind::Esc || k.kind == term::KeyKind::Enter ||
                       (k.kind == term::KeyKind::Char && !k.ctrl && !k.alt && k.ch == ' ');
    if (close) about_open_ = false;
    return;
  }
  if (menu_open_) {
    on_menu_key(k);
    return;
  }
  if (editing_) {
    on_edit_key(k);
    return;
  }
  on_page_key(k, quit);
}

void Browser::on_page_key(const term::KeyEvent& k, bool& quit) {
  using term::KeyKind;
  const size_t n = tabs_.size();

  // Shift+Esc takes input back from a page that locked keys or mouse.
  if (k.kind == KeyKind::Esc) {
    if (k.shift) {
      release_page_lock();
    } else if (page_locked(tabs_[cur_])) {
      notice_ = "Page holds keys/mouse — Shift+Esc releases";
    } else {
      HistoryEntry& e = tabs_[cur_].entry();
      if (e.state != nullptr && e.state->focus >= 0) {
        e.state->focus = -1;
        e.rendered_dirty = true;
      } else if (tabs_[cur_].view().sel) {
        tabs_[cur_].view().sel = false;
      }
    }
    return;
  }

  // Typing and control keys go to the focused form control first.
  if (!page_locked(tabs_[cur_]) && page_control_key(k)) return;

  if (k.kind == KeyKind::Char) {
    const char32_t ch = k.ch;
    if (k.ctrl) {
      switch (ch) {
        case 'l': focus_address(); break;
        case 'q':
        case 'c': quit = true; break;
        case 't': new_tab(); break;
        case 'w':
          if (n <= 1) quit = true;
          else close_tab(cur_);
          break;
        case 'r': reload(); break;
        default: break;
      }
      return;
    }
    if (k.alt) {
      if (ch >= '1' && ch <= '9') {
        const size_t idx = static_cast<size_t>(ch - '1');
        if (idx < n) switch_tab(idx);
      }
      return;
    }
    if (ch == ' ') {
      // Space scrolls the page down by a screen; a page holding the keys keeps it.
      if (tabs_[cur_].lock_keys) {
        notice_ = "Keys locked by page — Shift+Esc releases";
        return;
      }
      const int page = std::max(1, layout_.page_rows);
      {
        const PageView& pv = tabs_[cur_].view();
        if (scroll_nested_at(pv.cur_line - pv.scroll, pv.cur_col, page)) return;
      }
      page_scroll_by(page);
      return;
    }
    switch (ch) {
      case 'q': quit = true; break;
      case 't': new_tab(); break;
      case 'x':
        if (n <= 1) quit = true;
        else close_tab(cur_);
        break;
      case 'T': reopen_tab(); break;
      case 'r': reload(); break;
      case 'g':
      case ':': focus_address(); break;
      case 'H': go_history(-1); break;
      case 'L': go_history(+1); break;
      case '?': toggle_menu(); break;
      default:
        if (ch >= '1' && ch <= '9') {
          const size_t idx = static_cast<size_t>(ch - '1');
          if (idx < n) switch_tab(idx);
        }
        break;
    }
    return;
  }

  // Ctrl+Left/Right scroll the page horizontally (Shift+wheel also works).
  if (k.ctrl && (k.kind == KeyKind::Left || k.kind == KeyKind::Right)) {
    if (tabs_[cur_].lock_keys) {
      notice_ = "Keys locked by page — Shift+Esc releases";
      return;
    }
    const int page = std::max(1, layout_.page_tw / 2);
    page_scroll_x_by(k.kind == KeyKind::Left ? -page : page);
    return;
  }
  // Arrow and page keys move the page cursor, unless the page holds the keys.
  const bool nav = k.kind == KeyKind::Left || k.kind == KeyKind::Right || k.kind == KeyKind::Up ||
                   k.kind == KeyKind::Down || k.kind == KeyKind::Home || k.kind == KeyKind::End ||
                   k.kind == KeyKind::PgUp || k.kind == KeyKind::PgDn;
  if (nav && !k.ctrl && !k.alt) {
    if (tabs_[cur_].lock_keys) {
      notice_ = "Keys locked by page — Shift+Esc releases";
      return;
    }
    const int page = std::max(1, layout_.page_rows);
    switch (k.kind) {
      case KeyKind::Left: page_move_cursor(0, -1, k.shift); break;
      case KeyKind::Right: page_move_cursor(0, +1, k.shift); break;
      case KeyKind::Up: page_move_cursor(-1, 0, k.shift); break;
      case KeyKind::Down: page_move_cursor(+1, 0, k.shift); break;
      case KeyKind::Home: page_move_line_edge(false, k.shift); break;
      case KeyKind::End: page_move_line_edge(true, k.shift); break;
      case KeyKind::PgUp: {
        const PageView& pv = tabs_[cur_].view();
        if (!scroll_nested_at(pv.cur_line - pv.scroll, pv.cur_col, -page)) {
          page_move_cursor(-page, 0, k.shift);
        }
        break;
      }
      case KeyKind::PgDn: {
        const PageView& pv = tabs_[cur_].view();
        if (!scroll_nested_at(pv.cur_line - pv.scroll, pv.cur_col, page)) {
          page_move_cursor(+page, 0, k.shift);
        }
        break;
      }
      default: break;
    }
    return;
  }

  switch (k.kind) {
    case KeyKind::Tab:
      page_tab_focus(k.shift);
      break;
    case KeyKind::Left:
      if (k.alt) go_history(-1);
      break;
    case KeyKind::Right:
      if (k.alt) go_history(+1);
      break;
    case KeyKind::PgUp:
      if (k.ctrl) step_tab(-1);
      break;
    case KeyKind::PgDn:
      if (k.ctrl) step_tab(+1);
      break;
    case KeyKind::F1:
      toggle_menu();
      break;
    default:
      break;
  }
}

void Browser::on_edit_key(const term::KeyEvent& k) {
  using term::KeyKind;

  auto clear_selection = [&]() {
    if (!addr_select_all_) return false;
    addr_buf_.clear();
    addr_cursor_ = 0;
    addr_select_all_ = false;
    return true;
  };

  switch (k.kind) {
    case KeyKind::Enter:
      navigate_input(addr_buf_);
      editing_ = false;
      addr_select_all_ = false;
      return;
    case KeyKind::Esc:
      editing_ = false;
      addr_select_all_ = false;
      return;
    case KeyKind::Back:
      if (clear_selection()) return;
      if (addr_cursor_ > 0) {
        const size_t p = prev_boundary(addr_buf_, addr_cursor_);
        addr_buf_.erase(p, addr_cursor_ - p);
        addr_cursor_ = p;
      }
      return;
    case KeyKind::Del:
      if (clear_selection()) return;
      if (addr_cursor_ < addr_buf_.size()) {
        const size_t nx = next_boundary(addr_buf_, addr_cursor_);
        addr_buf_.erase(addr_cursor_, nx - addr_cursor_);
      }
      return;
    case KeyKind::Left:
      addr_select_all_ = false;
      addr_cursor_ = prev_boundary(addr_buf_, addr_cursor_);
      return;
    case KeyKind::Right:
      addr_select_all_ = false;
      addr_cursor_ = next_boundary(addr_buf_, addr_cursor_);
      return;
    case KeyKind::Home:
      addr_select_all_ = false;
      addr_cursor_ = 0;
      return;
    case KeyKind::End:
      addr_select_all_ = false;
      addr_cursor_ = addr_buf_.size();
      return;
    case KeyKind::Char:
      break;
    default:
      return;
  }

  if (k.ctrl) {
    switch (k.ch) {
      case 'a':
        addr_select_all_ = true;
        return;
      case 'e':
        addr_select_all_ = false;
        addr_cursor_ = addr_buf_.size();
        return;
      case 'u':
        if (addr_select_all_) {
          addr_buf_.clear();
          addr_cursor_ = 0;
          addr_select_all_ = false;
        } else {
          addr_buf_.erase(0, addr_cursor_);
          addr_cursor_ = 0;
        }
        return;
      case 'k':
        if (addr_select_all_) {
          addr_buf_.clear();
          addr_cursor_ = 0;
          addr_select_all_ = false;
        } else {
          addr_buf_.erase(addr_cursor_);
        }
        return;
      case 'w': {
        if (clear_selection()) return;
        size_t p = addr_cursor_;
        while (p > 0 && addr_buf_[p - 1] == ' ') p = prev_boundary(addr_buf_, p);
        while (p > 0 && addr_buf_[p - 1] != ' ') p = prev_boundary(addr_buf_, p);
        addr_buf_.erase(p, addr_cursor_ - p);
        addr_cursor_ = p;
        return;
      }
      case 'l':
        addr_select_all_ = true;
        return;
      case 'q':
        pending_quit_ = true;
        return;
      case 'c':
        editing_ = false;
        addr_select_all_ = false;
        return;
      default:
        return;
    }
  }
  if (k.alt) return;
  if (k.ch < 0x20) return;
  if (addr_select_all_) {
    addr_buf_.clear();
    addr_cursor_ = 0;
    addr_select_all_ = false;
  }
  insert_cp(addr_buf_, addr_cursor_, k.ch);
}

void Browser::menu_cycle(int item, int delta) {
  if (item == 0) {
    const int n = static_cast<int>(search_engines_.size());
    search_idx_ = static_cast<size_t>(((static_cast<int>(search_idx_) + delta) % n + n) % n);
  } else if (item == 1) {
    theme_ = static_cast<ThemeKind>(((static_cast<int>(theme_) + delta) % 3 + 3) % 3);
  } else if (item == 2 || item == 3) {
    // Character calibration: screen pixels per terminal cell (1..64 px).
    int& v = item == 2 ? cell_w_px_ : cell_h_px_;
    const int nv = std::clamp(v + delta, 1, 64);
    if (nv != v) {
      v = nv;
      mark_all_rendered_dirty();
    }
  }
}

void Browser::menu_activate(int item) {
  switch (item) {
    case 0:
    case 1:
    case 2:
    case 3: menu_cycle(item, +1); break;
    case 4: set_home_to_current(); break;
    case 5: open_about(); break;
    case 6: menu_open_ = false; break;
    default: break;
  }
}

void Browser::on_menu_key(const term::KeyEvent& k) {
  using term::KeyKind;
  constexpr int kN = 7;
  if (k.kind == KeyKind::Esc) {
    menu_open_ = false;
    return;
  }
  if (k.kind == KeyKind::Enter) {
    menu_activate(menu_sel_);
    return;
  }
  if (k.kind == KeyKind::Up) {
    menu_sel_ = (menu_sel_ + kN - 1) % kN;
    return;
  }
  if (k.kind == KeyKind::Down) {
    menu_sel_ = (menu_sel_ + 1) % kN;
    return;
  }
  if (k.kind == KeyKind::Left && menu_sel_ < 4) {
    menu_cycle(menu_sel_, -1);
    return;
  }
  if (k.kind == KeyKind::Right && menu_sel_ < 4) {
    menu_cycle(menu_sel_, +1);
    return;
  }
  if (k.kind == KeyKind::Char && !k.ctrl && !k.alt) {
    switch (k.ch) {
      case 'k': menu_sel_ = (menu_sel_ + kN - 1) % kN; break;
      case 'j': menu_sel_ = (menu_sel_ + 1) % kN; break;
      case 'h':
        if (menu_sel_ < 4) menu_cycle(menu_sel_, -1);
        break;
      case 'l':
        if (menu_sel_ < 4) menu_cycle(menu_sel_, +1);
        break;
      case 'q':
      case '?': menu_open_ = false; break;
      default: break;
    }
  }
}

void Browser::on_mouse(const term::MouseEvent& m) {
  using Kind = term::MouseEvent::Kind;
  const int mx = m.x;
  const int my = m.y;

  if (about_open_) {
    if (m.kind == Kind::Press) {
      about_open_ = false;
      page_press_ = {};
    }
    return;
  }

  // Dragging or pressing on an interactive page target: motion updates it,
  // release finishes the drag or dispatches mouseup/click.
  if (page_press_.active || dragging_) {
    if (m.kind == Kind::Move) {
      if (tabs_[cur_].lock_mouse) return;
      page_mouse_move(mx, my);
      return;
    }
    if (m.kind == Kind::Release) {
      if (page_press_.active) page_release(mx, my);
      else page_finish_drag();
      return;
    }
  }

  if (m.kind == Kind::WheelUp || m.kind == Kind::WheelDown ||
      m.kind == Kind::WheelLeft || m.kind == Kind::WheelRight) {
    page_press_ = {};
    if (menu_open_ || my < layout_.page_y0 || my >= layout_.page_y0 + layout_.page_rows) return;
    if (m.kind == Kind::WheelLeft) page_wheel_xy(-3, 0, mx, my, false);
    else if (m.kind == Kind::WheelRight) page_wheel_xy(+3, 0, mx, my, false);
    else page_wheel_xy(0, m.kind == Kind::WheelUp ? -3 : +3, mx, my, m.shift);
    return;
  }
  if (m.kind != Kind::Press) return;
  page_press_ = {};

  if (my == 0) {
    for (size_t slot = 0; slot < layout_.tab_index.size(); ++slot) {
      if (mx >= layout_.tab_x0[slot] && mx < layout_.tab_x1[slot]) {
        const size_t idx = static_cast<size_t>(layout_.tab_index[slot]);
        if (mx >= layout_.tab_close_x0[slot] && mx < layout_.tab_close_x1[slot]) close_tab(idx);
        else switch_tab(idx);
        return;
      }
    }
    if (layout_.plus_x0 >= 0 && mx >= layout_.plus_x0 && mx < layout_.plus_x1) new_tab();
    return;
  }
  if (my == 1) {
    if (layout_.back_x0 >= 0 && mx >= layout_.back_x0 && mx < layout_.back_x1) {
      go_history(-1);
    } else if (layout_.fwd_x0 >= 0 && mx >= layout_.fwd_x0 && mx < layout_.fwd_x1) {
      go_history(+1);
    } else if (layout_.reload_x0 >= 0 && mx >= layout_.reload_x0 && mx < layout_.reload_x1) {
      reload();
    } else if (layout_.gear_x0 >= 0 && mx >= layout_.gear_x0 && mx < layout_.gear_x1) {
      toggle_menu();
    } else if (layout_.addr_x0 >= 0 && mx >= layout_.addr_x0 && mx < layout_.addr_x1) {
      focus_address();
    }
    return;
  }
  if (menu_open_) {
    if (mx >= layout_.menu_x && mx < layout_.menu_x + layout_.menu_w && my >= layout_.menu_y &&
        my < layout_.menu_y + layout_.menu_h) {
      const int row = my - (layout_.menu_y + 2);
      if (row >= 0 && row < 7) {
        menu_sel_ = row;
        if (row >= 0 && row <= 3) menu_cycle(row, +1);
        else menu_activate(row);
      }
      return;
    }
    menu_open_ = false;
    return;
  }

  // A press in the page area leaves address editing and goes to the page.
  editing_ = false;
  addr_select_all_ = false;
  if (tabs_[cur_].lock_mouse) {
    notice_ = "Mouse locked by page — Shift+Esc releases";
    return;
  }
  if (m.button != 0) return;
  page_click(mx, my, m.button, m.shift, m.ctrl, m.alt);
}

// ----------------------------------------------------------------- rendering

void Browser::render(term::Screen& s) {
  const Palette& p = palette();
  layout_ = Layout{};
  layout_.w = s.width();
  layout_.h = s.height();

  s.clear_all();
  render_tabbar(s, p);
  render_toolbar(s, p);
  render_page(s, p);
  if (menu_open_) {
    compute_menu_rect(layout_);
    render_menu(s, p);
  }
  if (about_open_) render_about(s, p);
}

void Browser::render_tabbar(term::Screen& s, const Palette& p) {
  const int w = layout_.w;
  s.fill(0, 0, w, 1, U' ', p.tabbar);
  if (w < 8 || tabs_.empty()) return;

  const size_t n = tabs_.size();
  const int avail = w - 3;
  const int title_cap = std::min(18, std::max(4, avail - 8));

  std::vector<int> widths(n);
  for (size_t i = 0; i < n; ++i) {
    const std::string fitted = term::fit_text(tab_title(i), title_cap);
    widths[i] = disp_width(fitted) + 5;
  }

  auto span = [&](int a, int b) {
    int sum = 0;
    for (int i = a; i <= b; ++i) sum += widths[static_cast<size_t>(i)];
    return sum;
  };
  const int cur = static_cast<int>(cur_);
  if (tab_scroll_ > cur) tab_scroll_ = cur;
  if (tab_scroll_ < 0) tab_scroll_ = 0;
  while (tab_scroll_ < cur && span(tab_scroll_, cur) > avail) ++tab_scroll_;
  while (tab_scroll_ > 0 && span(tab_scroll_ - 1, cur) <= avail) --tab_scroll_;
  if (tab_scroll_ >= static_cast<int>(n)) tab_scroll_ = static_cast<int>(n) - 1;

  int x = 0;
  for (int i = tab_scroll_; i < static_cast<int>(n); ++i) {
    const int tw = widths[static_cast<size_t>(i)];
    int draw_w = tw;
    if (x + draw_w > avail) {
      if (i != cur) break;
      draw_w = avail - x;
      if (draw_w < 6) break;
    }
    const bool active = (i == cur);
    const Style& st = active ? p.tab_active : p.tab;
    s.fill(x, 0, draw_w, 1, U' ', st);
    const int tw_cells = draw_w - 5;
    const std::string ft = term::fit_text(tab_title(static_cast<size_t>(i)), tw_cells);
    s.put(x + 1, 0, ft, st, tw_cells);
    const int close_x = x + 2 + tw_cells;
    s.set(close_x, 0, U'×', st);
    layout_.tab_close_x0.push_back(close_x - 1);
    layout_.tab_close_x1.push_back(close_x + 2);
    layout_.tab_index.push_back(i);
    layout_.tab_x0.push_back(x);
    layout_.tab_x1.push_back(x + draw_w);
    x += draw_w;
  }

  if (x + 3 <= w) {
    s.fill(x, 0, 3, 1, U' ', p.plus);
    s.put(x, 0, " + ", p.plus, 3);
    layout_.plus_x0 = x;
    layout_.plus_x1 = x + 3;
    x += 3;
  }
  if (x < w) s.fill(x, 0, w - x, 1, U' ', p.tabbar);
}

void Browser::render_toolbar(term::Screen& s, const Palette& p) {
  const int w = layout_.w;
  s.fill(0, 1, w, 1, U' ', p.toolbar);

  const bool wide = w >= 26;
  if (wide) {
    layout_.back_x0 = 0;
    layout_.back_x1 = 3;
    layout_.fwd_x0 = 3;
    layout_.fwd_x1 = 6;
    layout_.reload_x0 = 6;
    layout_.reload_x1 = 9;
    layout_.gear_x0 = w - 4;
    layout_.gear_x1 = w - 1;
    layout_.addr_x0 = 10;
    layout_.addr_x1 = std::max(10, w - 5);
  } else {
    layout_.gear_x0 = std::max(0, w - 4);
    layout_.gear_x1 = std::min(w, std::max(0, w - 1));
    layout_.addr_x0 = 0;
    layout_.addr_x1 = std::max(0, layout_.gear_x0 - 1);
  }

  const Tab& t = tabs_[cur_];

  if (wide) {
    auto button = [&](int x, int x1, const char* label, bool enabled, bool active_style) {
      const int bw = x1 - x;
      if (bw <= 0) return;
      const Style& st = !enabled ? p.btn_disabled : (active_style ? p.btn_active : p.btn);
      s.fill(x, 1, bw, 1, U' ', st);
      const int lw = disp_width(label);
      const int lx = x + std::max(0, (bw - lw) / 2);
      s.put(lx, 1, label, st, bw - (lx - x));
    };
    button(layout_.back_x0, layout_.back_x1, "←", t.can_back(), false);
    button(layout_.fwd_x0, layout_.fwd_x1, "→", t.can_forward(), false);
    button(layout_.reload_x0, layout_.reload_x1, "⟳", true, false);
    button(layout_.gear_x0, layout_.gear_x1, "⚙", true, menu_open_);
  } else if (layout_.gear_x0 < layout_.gear_x1) {
    const int gw = layout_.gear_x1 - layout_.gear_x0;
    const Style& gs = menu_open_ ? p.btn_active : p.btn;
    s.fill(layout_.gear_x0, 1, gw, 1, U' ', gs);
    s.put(layout_.gear_x0, 1, "⚙", gs, gw);
  }

  const int ax0 = layout_.addr_x0;
  const int ax1 = layout_.addr_x1;
  if (ax1 - ax0 < 3) return;

  const Style& fst = editing_ ? p.address_focus : p.address;
  s.fill(ax0, 1, ax1 - ax0, 1, U' ', fst);
  const int inner_x = ax0 + 1;
  const int inner_w = ax1 - ax0 - 2;
  if (inner_w <= 0) return;

  if (!editing_) {
    const std::string text = display_url(t.url());
    if (text.empty()) {
      s.put(inner_x, 1, "Search or enter address", p.address_placeholder, inner_w);
    } else {
      s.put(inner_x, 1, term::fit_text(text, inner_w), fst, inner_w);
    }
    return;
  }

  const int cursor_col = col_of_byte(addr_buf_, addr_cursor_);
  int scroll = 0;
  if (!addr_select_all_ && cursor_col > inner_w - 1) scroll = cursor_col - (inner_w - 1);
  const auto range = byte_range_cols(addr_buf_, scroll, addr_select_all_ ? inner_w : inner_w);
  const std::string_view visible = std::string_view(addr_buf_).substr(range.first, range.second - range.first);
  if (addr_select_all_ && !addr_buf_.empty()) {
    Style sel = fst;
    sel.reverse = true;
    s.put(inner_x, 1, visible, sel, inner_w);
  } else {
    s.put(inner_x, 1, visible, fst, inner_w);
    const int cx = inner_x + (cursor_col - scroll);
    if (cx >= inner_x && cx < ax1 - 1) {
      Style cst = fst;
      cst.reverse = true;
      char32_t cp = U' ';
      if (addr_cursor_ < addr_buf_.size()) {
        size_t tmp = addr_cursor_;
        cp = term::next_cp(addr_buf_, tmp);
      }
      if (term::char_width(cp) == 2) cp = U' ';
      s.set(cx, 1, cp, cst);
    }
  }
}

// The page viewport is the whole page area of the terminal: page cell (0,0)
// is the top-left cell of the page (row 2, column 0) and the layout width is
// the full terminal width, as on the web where the initial containing block
// is the viewport. Aligned text is centred by the layout itself, so it lands
// on the terminal's centre line.
void page_geometry(int w, int& x_left, int& tw) {
  x_left = 0;
  tw = std::max(0, w);
}

void Browser::render_page(term::Screen& s, const Palette& p) {
  const int w = layout_.w;
  const int h = layout_.h;
  const int y0 = 2;
  if (h <= y0) return;
  s.fill(0, y0, w, h - y0, U' ', p.page);

  const int vh = std::max(0, h - y0 - 1);  // the bottom row is the status row
  const std::string url = tabs_[cur_].url();
  int x_left = 0;
  int tw = 0;
  page_geometry(w, x_left, tw);
  layout_.page_x0 = x_left;
  layout_.page_y0 = y0;
  layout_.page_tw = std::max(0, tw);
  layout_.page_rows = vh;
  layout_.page_nlines = 0;
  layout_.page_line_w.clear();

  Tab& tab = tabs_[cur_];
  PageView& v = tab.view();

  if (tw >= 4 && vh > 0) {
    const std::vector<PageLine>& lines = build_page(p, tab, w, vh);
    const int n = static_cast<int>(lines.size());
    layout_.page_nlines = n;
    layout_.page_line_w.resize(static_cast<size_t>(n));
    int content_w = tw;
    for (int i = 0; i < n; ++i) {
      const std::string fitted = term::fit_text(lines[static_cast<size_t>(i)].text, tw);
      layout_.page_line_w[static_cast<size_t>(i)] = std::min(tw, disp_width(fitted));
      content_w = std::max(content_w, disp_width(lines[static_cast<size_t>(i)].text));
    }
    layout_.page_content_w = content_w;
    // Clamp scroll/cursor/selection to the current document and viewport.
    page_clamp(v);

    const bool focus = !editing_ && !menu_open_ && !about_open_;
    const bool has_sel = v.sel && v.cursor() != v.anchor();
    PagePos a = v.anchor();
    PagePos b = v.cursor();
    if (b.line < a.line || (b.line == a.line && b.col < a.col)) std::swap(a, b);

    const int skip_x = v.scroll_x;
    for (int r = 0; r < vh; ++r) {
      const int li = v.scroll + r;
      if (li >= n) break;
      const PageLine& ln = lines[static_cast<size_t>(li)];
      int hl0 = 0;
      int hl1 = 0;
      if (has_sel && li >= a.line && li <= b.line) {
        hl0 = std::clamp((li == a.line) ? a.col : 0, skip_x, skip_x + tw);
        hl1 = std::clamp((li == b.line) ? b.col : skip_x + tw, skip_x, skip_x + tw);
        if (hl1 < hl0) std::swap(hl0, hl1);
      }
      const int cur_col = (focus && li == v.cur_line) ? v.cur_col : -1;
      if (!ln.runs.empty()) {
        const html::PageState* st = entry_state(tab.entry());
        const int fctl = (focus && st != nullptr) ? st->focus : -1;
        draw_page_runs(s, p, x_left, y0 + r, tw, ln.runs, hl0, hl1, cur_col, fctl, theme_ == ThemeKind::Mono, skip_x);
      } else {
        draw_page_row(s, p, x_left, y0 + r, tw, ln.text, ln.style, hl0, hl1, cur_col, skip_x);
      }
    }
  }
  render_status(s, p, tab);
}

void Browser::render_status(term::Screen& s, const Palette& p, const Tab& tab) {
  const int w = layout_.w;
  const int h = layout_.h;
  if (h <= 0 || w <= 0) return;
  const int y = h - 1;

  // Right: the transient notice toast.
  int notice_x0 = w;
  if (!notice_.empty()) {
    const std::string msg = " " + notice_ + " ";
    const int mw = disp_width(msg);
    const int nx = std::max(0, w - mw - 1);
    s.put(nx, y, term::fit_text(msg, w - nx), p.menu_sel, w - nx);
    notice_x0 = nx;
  }

  // Left: input-capture badge while the page holds keys or mouse.
  if (page_locked(tab)) {
    std::string badge = " LOCKED ";
    if (tab.lock_keys && tab.lock_mouse) badge += "keys + mouse";
    else if (tab.lock_keys) badge += "keys";
    else badge += "mouse";
    badge += " · Shift+Esc ";
    const int max_w = std::min(w, notice_x0);
    if (max_w >= 8) s.put(0, y, term::fit_text(badge, max_w), p.status_lock, max_w);
  }

  // Left: hint for the focused control, else the link target under the cursor.
  if (!page_locked(tab)) {
    std::string hint = focused_control_hint();
    if (hint.empty()) hint = link_hint();
    if (!hint.empty()) {
      while (!hint.empty() && hint.back() == ' ') hint.pop_back();
      if (!hint.empty()) hint.push_back(' ');
    }
    const int max_w = std::min(w, notice_x0);
    if (!hint.empty() && max_w >= 8) s.put(0, y, term::fit_text(hint, max_w), p.page_dim, max_w);
  }
}

const std::vector<PageLine>& Browser::build_page(const Palette& p, const Tab& tab, int w, int rows) const {
  const std::string url = tab.url();
  if (is_network_url(url)) {
    const HistoryEntry& e = tab.entry();
    const int theme = static_cast<int>(theme_);
    if (e.page_cache_valid && !e.rendered_dirty && e.page_cache_doc == e.doc.get() &&
        e.page_cache_rendered == e.rendered.get() && e.page_cache_generation == e.rendered_generation &&
        e.page_cache_url == url && e.page_cache_w == w && e.page_cache_rows == rows &&
        e.page_cache_theme == theme && e.page_cache_cell_w == cell_w_px_ &&
        e.page_cache_cell_h == cell_h_px_ && e.page_cache_line0 == e.rendered_line0) {
      return e.page_cache;
    }
    e.page_cache.clear();
    int x_left = 0;
    int tw = 0;
    page_geometry(w, x_left, tw);
    append_loaded_page(e.page_cache, p, e, tw, rows);
    e.page_cache_valid = true;
    e.page_cache_doc = e.doc.get();
    e.page_cache_rendered = e.rendered.get();
    e.page_cache_generation = e.rendered_generation;
    e.page_cache_url = url;
    e.page_cache_w = w;
    e.page_cache_rows = rows;
    e.page_cache_theme = theme;
    e.page_cache_cell_w = cell_w_px_;
    e.page_cache_cell_h = cell_h_px_;
    e.page_cache_line0 = e.rendered_line0;
    return e.page_cache;
  }
  const int theme = static_cast<int>(theme_);
  if (internal_cache_url_ == url && internal_cache_w_ == w && internal_cache_rows_ == rows &&
      internal_cache_theme_ == theme && internal_cache_lock_keys_ == tab.lock_keys &&
      internal_cache_lock_mouse_ == tab.lock_mouse) {
    return internal_page_cache_;
  }
  internal_page_cache_.clear();
  std::vector<PageLine>& lines = internal_page_cache_;
  auto add = [&](std::string text, const Style& st) { lines.push_back(PageLine{std::move(text), st, {}}); };
  auto blank = [&]() { lines.push_back(PageLine{std::string(), p.page, {}}); };

  if (url.empty() || url == "btui://newtab") {
    if (w >= 30) {
      add("btui", p.page_heading);
      add("a terminal web browser — from scratch", p.page_dim);
      blank();
    }
    add("New Tab", p.page_strong);
    add("Address bar (Ctrl-L / g): enter a URL or search the web.", p.page);
    blank();
    add("Shortcuts", p.page_heading);
    add("t        new tab                 x        close tab", p.page);
    add("T        reopen closed tab       r        reload", p.page);
    add("Ctrl-L   focus address bar       g or :   focus address bar", p.page);
    add("Alt-←    back                    Alt-→    forward", p.page);
    add("H / L    back / forward          1–9      switch tab", p.page);
    add("Ctrl-PgUp/PgDn  switch tab       ? or F1  settings menu", p.page);
    add("q        quit", p.page);
    blank();
    add("Cursor, selection and mouse", p.page_heading);
    add("Arrows move the cursor · Shift+arrows select · Home/End · PgUp/PgDn", p.page);
    add("Mouse: click places the cursor, drag selects, wheel scrolls.", p.page);
    add("Space scrolls down a screen; PgUp/PgDn move the cursor by a screen.", p.page);
    add("A page holding keys/mouse (btui://capture): Shift+Esc takes back.", p.page_dim);
    blank();
    add("Chrome only (M1): page fetching and rendering land in M2–M4.", p.page_dim);
  } else if (url == "btui://about") {
    add("About btui", p.page_heading);
    blank();
    add(std::string(btui::kName) + " " + btui::kVersion + " — a terminal web browser written from scratch.", p.page_strong);
    add("C++20; links only OpenSSL + zlib, everything else is own code.", p.page);
    add("Plan: PLAN.md  ·  Parity checklist: docs/PARITY.md", p.page_dim);
    blank();
    add("This build: tabs, toolbar (← → ⟳), address/search bar, settings,", p.page);
    add("page cursor, mouse selection + copy, page input capture.", p.page);
    add("Next milestones: HTTP client (M2), HTML → text (M3), layout (M4).", p.page_dim);
  } else if (url == "btui://capture") {
    if (tab.lock_keys || tab.lock_mouse) {
      add("Input capture demo — locked", p.page_heading);
      add("btui://capture", p.page_dim);
      blank();
      add("This page has locked the keyboard and the mouse, the way a game", p.page);
      add("page does with the Keyboard Lock and Pointer Lock APIs.", p.page);
      blank();
      add("Arrow keys, Home/End, PgUp/PgDn and Space now go to the page:", p.page_strong);
      add("the page cursor stays put and the page does not scroll.", p.page);
      add("Clicks, drags and the wheel are captured by the page as well.", p.page);
      blank();
      add("Press Shift+Esc to take keys and mouse back.", p.page_accent);
      add("Press r to lock the page again after releasing it.", p.page_dim);
    } else {
      add("Input capture demo — released", p.page_heading);
      add("btui://capture", p.page_dim);
      blank();
      add("The page holds neither the keyboard nor the mouse any more.", p.page_strong);
      blank();
      add("Arrows / Shift+arrows  move the cursor / select text", p.page);
      add("Mouse                  click = cursor, drag copies, wheel scrolls", p.page);
      add("Space                  scroll a screen down", p.page);
      blank();
      add("Press r to lock the page again.", p.page_accent);
    }
  } else if (url.rfind("btui://", 0) == 0) {
    add("Unknown internal page", p.page_heading);
    add(url, p.page_dim);
    blank();
    add("Try btui://newtab, btui://about or btui://capture.", p.page);
  } else if (is_network_url(url)) {
    int x_left = 0;
    int tw = 0;
    page_geometry(w, x_left, tw);
    append_loaded_page(lines, p, tab.entry(), tw, rows);
  } else {
    add("This page can't be shown", p.page_heading);
    add(url, p.page_dim);
    blank();
    add("btui opens http, https and btui:// addresses.", p.page);
  }
  internal_cache_url_ = url;
  internal_cache_w_ = w;
  internal_cache_rows_ = rows;
  internal_cache_theme_ = theme;
  internal_cache_lock_keys_ = tab.lock_keys;
  internal_cache_lock_mouse_ = tab.lock_mouse;
  return internal_page_cache_;
}

void Browser::append_loaded_page(std::vector<PageLine>& lines, const Palette& p, const HistoryEntry& e, int tw,
                                  int rows) const {
  auto add = [&](std::string text, const Style& st) { lines.push_back(PageLine{std::move(text), st, {}}); };
  auto blank = [&]() { lines.push_back(PageLine{std::string(), p.page, {}}); };

  if (e.doc == nullptr) {
    // Still loading (or the load never started): show progress instead of a
    // blank page. tick() swaps in the document as soon as it arrives.
    add("Loading…", p.page_heading);
    add(e.url, p.page_dim);
    blank();
    add("Fetching " + e.url, p.page);
    add("The page fills in when the response arrives. Alt-← goes back.", p.page_dim);
    return;
  }

  const FetchResult& d = *e.doc;
  if (!d.ok) {
    add("This page couldn't be loaded", p.page_heading);
    add(e.url, p.page_dim);
    blank();
    add(d.error.message, p.page_strong);
    blank();
    add("Check the address and your connection, then press r to try again.", p.page_dim);
    add("Alt-← / Alt-→ (or H / L) move through this tab's history.", p.page_dim);
    return;
  }

  const net::Response& r = d.response;
  const std::string final_url = r.url.serialize();
  std::string head = "HTTP " + std::to_string(r.status);
  if (!r.reason.empty()) head += " " + r.reason;
  if (const std::string* ct = r.header("content-type"); ct != nullptr && !ct->empty()) head += " · " + *ct;
  head += " · " + std::to_string(r.body.size()) + (r.body.size() == 1 ? " byte" : " bytes");
  add(std::move(head), p.page_dim);
  add(final_url, p.page_dim);
  if (!e.url.empty() && final_url != e.url) add("requested: " + e.url, p.page_dim);
  blank();

  if (r.body.empty()) {
    add("The server returned an empty body.", p.page_dim);
    return;
  }
  constexpr size_t kMaxDocLines = 20000;
  bool truncated = false;
  if (d.page.is_image) {
    // Standalone PNG/GIF image: own decoder + coloured character-cell art.
    if (!d.page.image || d.page.image->empty()) {
      add("This image couldn't be decoded", p.page_heading);
      if (!d.page.image_error.empty()) add(d.page.image_error, p.page_dim);
      return;
    }
    image::ArtSpec spec;
    spec.max_cols = std::max(1, tw);
    spec.cell_w = cell_w_px_;
    spec.cell_h = cell_h_px_;
    const image::Art art = image::render_ascii(*d.page.image, spec);
    for (int y = 0; y < art.rows; ++y) {
      PageLine pl;
      pl.style = p.page;
      for (int x = 0; x < art.cols;) {
        const image::ArtCell& c0 = art.at(x, y);
        int xe = x + 1;
        while (xe < art.cols) {
          const image::ArtCell& c1 = art.at(xe, y);
          if (c1.ch != c0.ch || c1.fg.v != c0.fg.v || c1.bg.v != c0.bg.v) break;
          ++xe;
        }
        html::PageRun run;
        if (c0.fg.v >= 0) run.style.fg = c0.fg;
        if (c0.bg.v >= 0) run.style.bg = c0.bg;
        run.text.reserve(static_cast<size_t>(xe - x) * 3);
        for (int k = x; k < xe; ++k) term::append_utf8(run.text, c0.ch);
        pl.text += run.text;
        pl.runs.push_back(std::move(run));
        x = xe;
      }
      lines.push_back(std::move(pl));
    }
    return;
  }
  const bool page_content = d.page.is_html || d.page.is_svg;
  const std::string_view shown = page_content ? std::string_view(d.page.text) : std::string_view(r.body);
  if (d.page.is_html) {
    // HTML documents render through the style + layout engine: styled runs,
    // aligned blocks and tables, and interactive links and form controls.
    // The status/URL header lines above are part of the page flow, so the
    // document viewport is the visible page rows minus those header rows.
    const int header_rows = static_cast<int>(lines.size());
    ensure_rendered(e, std::max(8, tw), std::max(1, rows - header_rows));
    if (e.rendered == nullptr || e.rendered->lines.empty()) {
      add("The page has no visible text.", p.page_dim);
      return;
    }
    e.rendered_line0 = static_cast<int>(lines.size());
    for (const html::PageLine& hl : e.rendered->lines) {
      PageLine pl;
      pl.text = html::line_text(hl);
      pl.style = p.page;
      pl.runs = hl.runs;
      lines.push_back(std::move(pl));
    }
    return;
  }
  if (page_content && shown.empty()) {
    add("The page has no visible text.", p.page_dim);
    return;
  }
  const std::vector<std::string> body_lines = body_to_page_lines(shown, layout_.page_tw, kMaxDocLines, truncated);
  for (const std::string& ln : body_lines) {
    if (ln.empty()) blank();
    else add(ln, p.page);
  }
  if (truncated) {
    blank();
    add(page_content ? "… (page truncated for display)" : "… (response truncated for display)", p.page_dim);
  }
}

void Browser::compute_menu_rect(Layout& l) {
  constexpr int kItems = 7;
  int mw = std::min(48, std::max(20, l.w - 4));
  if (mw > l.w) mw = l.w;
  const int mh = kItems + 4;
  int mx = (l.gear_x1 > 0 ? l.gear_x1 : l.w) - mw;
  if (mx < 0) mx = 0;
  if (mx + mw > l.w) mx = std::max(0, l.w - mw);
  int my = 2;
  if (l.h > 2 && my + mh > l.h - 1) my = std::max(2, l.h - 1 - mh);
  l.menu_x = mx;
  l.menu_y = my;
  l.menu_w = mw;
  l.menu_h = mh;
}

void Browser::render_menu(term::Screen& s, const Palette& p) {
  const int mx = layout_.menu_x;
  const int my = layout_.menu_y;
  const int mw = layout_.menu_w;
  if (mx < 0 || mw < 8) return;

  // Shadow-free bordered box.
  const int inner = mw - 2;
  const int ix = mx + 2;
  const int iw = inner - 1;
  (void)inner;

  // Recompute height locally so rendering works even when the layout clamp is tight.
  constexpr int kItems = 7;
  const int mh = kItems + 4;
  const int total_h = std::min(mh, layout_.h - my);
  s.box(mx, my, mw, total_h, p.menu_border, p.menu_bg);

  auto row = [&](int r) { return my + 1 + r; };  // r=0 title, r=1..5 items
  if (total_h > 1) s.put(ix, row(0), term::fit_text("Settings", iw), p.menu_title, iw);

  auto item_row = [&](int item, const std::string& label, const std::string& value) {
    const int yy = row(1 + item);
    if (yy >= my + total_h - 1) return;
    const bool sel = (menu_sel_ == item);
    const Style& st = sel ? p.menu_sel : p.menu_bg;
    s.fill(mx + 1, yy, mw - 2, 1, U' ', st);
    s.put(ix, yy, term::fit_text(label, iw), st, iw);
    if (!value.empty()) {
      const int vw = disp_width(value);
      const int vx = mx + mw - 2 - vw;
      if (vx > ix + disp_width(label) + 1) {
        s.put(vx, yy, value, sel ? st : p.menu_value, mw - 2 - (vx - mx));
      }
    }
  };

  item_row(0, "Search engine", "‹ " + search_engines_[search_idx_].first + " ›");
  item_row(1, "Theme", "‹ " + std::string(theme_name()) + " ›");
  item_row(2, "Character width", "‹ " + std::to_string(cell_w_px_) + " px ›");
  item_row(3, "Character height", "‹ " + std::to_string(cell_h_px_) + " px ›");
  item_row(4, "Set home to current page", "");
  item_row(5, "About btui", "");
  item_row(6, "Close", "Esc");

  // Footer hint inside the box.
  if (total_h >= mh) {
    const int fy = my + total_h - 1;
    (void)fy;
  }
  const int hint_y = my + mh - 2;
  if (hint_y < my + total_h - 1) {
    s.put(ix, hint_y, term::fit_text("↑↓ move  ←→ change  Enter select", iw), p.menu_border, iw);
  }
}

void Browser::render_about(term::Screen& s, const Palette& p) {
  const int w = layout_.w;
  const int h = layout_.h;
  const int mw = std::min(56, std::max(20, w - 4));
  const int mh = 9;
  const int mx = (w - mw) / 2;
  const int my = std::max(2, (h - mh) / 2);
  s.box(mx, my, mw, mh, p.modal_border, p.modal_bg);
  const int ix = mx + 2;
  const int iw = mw - 4;
  if (iw < 4) return;
  int y = my + 1;
  s.put(ix, y++, term::fit_text(std::string("About ") + btui::kName + " " + btui::kVersion, iw), p.modal_title, iw);
  s.put(ix, y++, term::fit_text("A terminal web browser, written from scratch in C++20.", iw), p.modal_bg, iw);
  s.put(ix, y++, term::fit_text("Only OpenSSL and zlib are linked; everything else is own code.", iw), p.modal_bg, iw);
  s.put(ix, y++, term::fit_text("Plan: PLAN.md · Parity checklist: docs/PARITY.md", iw), p.modal_bg, iw);
  y++;
  s.put(ix, y++, term::fit_text("This build: browser chrome (M1) — tab bar, toolbar,", iw), p.modal_bg, iw);
  s.put(ix, y++, term::fit_text("address/search bar, settings menu.", iw), p.modal_bg, iw);
  y++;
  s.put(ix, y, term::fit_text("Enter / Esc / click to close", iw), p.page_dim, iw);
}

}  // namespace btui::app

