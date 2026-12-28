#include "term/screen.hpp"

#include <cerrno>
#include <clocale>
#include <cwchar>
#include <string>
#include <unistd.h>

namespace btui::term {

int char_width(char32_t cp) {
  if (cp == 0) return 0;
  if (cp < 0x20 || (cp >= 0x7f && cp < 0xa0)) return 0;
  const int w = ::wcwidth(static_cast<wchar_t>(cp));
  if (w < 0) return 1;
  return w;
}

char32_t next_cp(std::string_view s, size_t& i) {
  if (i >= s.size()) return 0;
  const auto b0 = static_cast<unsigned char>(s[i]);
  if (b0 < 0x80) {
    ++i;
    return static_cast<char32_t>(b0);
  }
  int need = 0;
  char32_t cp = 0;
  if ((b0 & 0xe0) == 0xc0) {
    need = 1;
    cp = static_cast<char32_t>(b0 & 0x1f);
  } else if ((b0 & 0xf0) == 0xe0) {
    need = 2;
    cp = static_cast<char32_t>(b0 & 0x0f);
  } else if ((b0 & 0xf8) == 0xf0) {
    need = 3;
    cp = static_cast<char32_t>(b0 & 0x07);
  } else {
    ++i;
    return 0xfffd;
  }
  if (i + static_cast<size_t>(need) >= s.size()) {
    ++i;
    return 0xfffd;
  }
  for (int k = 1; k <= need; ++k) {
    const auto b = static_cast<unsigned char>(s[i + static_cast<size_t>(k)]);
    if ((b & 0xc0) != 0x80) {
      ++i;
      return 0xfffd;
    }
    cp = (cp << 6) | static_cast<char32_t>(b & 0x3f);
  }
  i += static_cast<size_t>(need) + 1;
  return cp;
}

void append_utf8(std::string& out, char32_t cp) {
  if (cp <= 0x7f) {
    out.push_back(static_cast<char>(cp));
  } else if (cp <= 0x7ff) {
    out.push_back(static_cast<char>(0xc0 | (cp >> 6)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
  } else if (cp <= 0xffff) {
    out.push_back(static_cast<char>(0xe0 | (cp >> 12)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
  } else {
    out.push_back(static_cast<char>(0xf0 | (cp >> 18)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3f)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
  }
}

namespace {

int text_width(std::string_view s) {
  int w = 0;
  size_t i = 0;
  while (i < s.size()) {
    const char32_t cp = next_cp(s, i);
    w += char_width(cp);
  }
  return w;
}

}  // namespace

std::string fit_text(std::string_view s, int max_w) {
  if (max_w <= 0) return {};
  if (text_width(s) <= max_w) return std::string(s);

  std::string out;
  int w = 0;
  const int budget = max_w - 1;
  size_t i = 0;
  while (i < s.size()) {
    const size_t before = i;
    const char32_t cp = next_cp(s, i);
    if (text_width(std::string_view(s).substr(before, i - before)) > 1) continue;
    const int cw = char_width(cp);
    if (cw == 0) continue;
    if (w + cw > budget) break;
    append_utf8(out, cp);
    w += cw;
  }
  append_utf8(out, U'…');
  return out;
}

Screen::Screen(int w, int h) {
  w_ = w < 1 ? 1 : w;
  h_ = h < 1 ? 1 : h;
  front_.assign(static_cast<size_t>(w_) * static_cast<size_t>(h_), Cell{});
  back_.assign(front_.size(), Cell{});
  full_ = true;
}

void Screen::resize(int w, int h) {
  w = w < 1 ? 1 : w;
  h = h < 1 ? 1 : h;
  if (w == w_ && h == h_) return;
  w_ = w;
  h_ = h;
  front_.assign(static_cast<size_t>(w_) * static_cast<size_t>(h_), Cell{});
  back_.assign(front_.size(), Cell{});
  full_ = true;
}

void Screen::clear_all() {
  const Style st{};
  for (Cell& c : back_) c = Cell{U' ', st};
}

const Cell& Screen::at(int x, int y) const { return front(x, y); }

void Screen::set(int x, int y, char32_t ch, const Style& st) {
  if (x < 0 || y < 0 || x >= w_ || y >= h_) return;
  Cell& c = back(x, y);
  c.ch = ch;
  c.st = st;
}

void Screen::fill(int x, int y, int w, int h, char32_t ch, const Style& st) {
  for (int yy = y; yy < y + h; ++yy) {
    for (int xx = x; xx < x + w; ++xx) {
      if (xx < 0 || yy < 0 || xx >= w_ || yy >= h_) continue;
      Cell& c = back(xx, yy);
      c.ch = ch;
      c.st = st;
    }
  }
}

int Screen::put(int x, int y, std::string_view utf8, const Style& st, int max_w) {
  if (y < 0 || y >= h_) return x;
  int cx = x;
  const int limit = x + max_w;
  size_t i = 0;
  while (i < utf8.size()) {
    const char32_t cp = next_cp(utf8, i);
    if (cp == U'\n' || cp == U'\r' || cp == U'\t') continue;
    if (cp < 0x20 || (cp >= 0x7f && cp < 0xa0)) continue;
    const int cw = char_width(cp);
    if (cw == 0) continue;
    if (cx + cw > limit) break;
    if (cx >= 0 && cx < w_) {
      Cell& c = back(cx, y);
      c.ch = cp;
      c.st = st;
      if (cw == 2 && cx + 1 < w_) {
        Cell& c2 = back(cx + 1, y);
        c2.ch = 0;
        c2.st = st;
      }
    }
    cx += cw;
  }
  return cx;
}

void Screen::box(int x, int y, int w, int h, const Style& border, const Style& inner) {
  if (w < 2 || h < 2) return;
  fill(x + 1, y + 1, w - 2, h - 2, U' ', inner);
  for (int xx = x + 1; xx < x + w - 1; ++xx) {
    set(xx, y, U'─', border);
    set(xx, y + h - 1, U'─', border);
  }
  for (int yy = y + 1; yy < y + h - 1; ++yy) {
    set(x, yy, U'│', border);
    set(x + w - 1, yy, U'│', border);
  }
  set(x, y, U'┌', border);
  set(x + w - 1, y, U'┐', border);
  set(x, y + h - 1, U'└', border);
  set(x + w - 1, y + h - 1, U'┘', border);
}

namespace {

void append_style(std::string& out, const Style& st) {
  out += "\x1b[0";
  if (st.bold) out += ";1";
  if (st.dim) out += ";2";
  if (st.underline) {
    switch (st.decoration_style) {
      case DecorationStyle::Solid: out += ";4"; break;
      case DecorationStyle::Double: out += ";4:2"; break;
      case DecorationStyle::Dotted: out += ";4:4"; break;
      case DecorationStyle::Dashed: out += ";4:5"; break;
      case DecorationStyle::Wavy: out += ";4:3"; break;
    }
  }
  if (st.reverse) out += ";7";
  if (st.strike) out += ";9";
  if (st.overline) out += ";53";
  if ((st.underline || st.strike || st.overline) && st.decoration_color.v >= 0) {
    out += ";58;5;";
    out += std::to_string(st.decoration_color.v);
  }
  if (st.fg.v >= 0) {
    out += ";38;5;";
    out += std::to_string(st.fg.v);
  }
  if (st.bg.v >= 0) {
    out += ";48;5;";
    out += std::to_string(st.bg.v);
  }
  out += 'm';
}

void write_all(int fd, const std::string& s) {
  size_t off = 0;
  while (off < s.size()) {
    const ssize_t n = ::write(fd, s.data() + off, s.size() - off);
    if (n < 0) {
      if (errno == EINTR) continue;
      break;
    }
    off += static_cast<size_t>(n);
  }
}

}  // namespace

void Screen::flush(int out_fd) {
  std::string out;
  out.reserve(static_cast<size_t>(w_) * static_cast<size_t>(h_) * 2);
  out += "\x1b[?2026h";
  bool have_cursor = false;
  bool changed = false;
  int cx = -1;
  int cy = -1;
  Style cur{};
  for (int y = 0; y < h_; ++y) {
    for (int x = 0; x < w_; ++x) {
      const Cell& b = back(x, y);
      if (b.ch == 0) continue;
      if (!full_ && b == front(x, y)) continue;
      const int w = char_width(b.ch);
      if (w == 0) continue;
      if (!have_cursor || cx != x || cy != y) {
        out += "\x1b[";
        out += std::to_string(y + 1);
        out += ';';
        out += std::to_string(x + 1);
        out += 'H';
        have_cursor = true;
      }
      if (!(b.st == cur)) {
        append_style(out, b.st);
        cur = b.st;
      }
      append_utf8(out, b.ch);
      changed = true;
      cx = x + w;
      cy = y;
    }
  }
  if (!changed) {
    front_ = back_;
    full_ = false;
    return;
  }
  out += "\x1b[0m\x1b[?2026l";
  write_all(out_fd, out);
  front_ = back_;
  full_ = false;
}

}  // namespace btui::term
