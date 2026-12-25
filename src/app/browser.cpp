#include "app/browser.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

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

void Browser::navigate_input(const std::string& text) {
  const std::string url = normalize_input(text);
  Tab& t = tabs_[cur_];
  if (t.history.empty()) {
    t.history.push_back(url);
    t.hist = 0;
    return;
  }
  if (t.url() == url) return;
  if (t.hist + 1 < t.history.size()) t.history.resize(t.hist + 1);
  t.history.push_back(url);
  t.hist = t.history.size() - 1;
}

std::string Browser::page_title_from_url(const std::string& url) {
  if (url.empty() || url == "btui://newtab") return "New Tab";
  if (url == "btui://about") return "About btui";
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
  return page_title_from_url(tabs_[idx].url());
}

Browser::Browser(std::optional<std::string> start_url) {
  search_engines_ = {
      {"DuckDuckGo", "https://duckduckgo.com/?q="},
      {"Google", "https://www.google.com/search?q="},
      {"Bing", "https://www.bing.com/search?q="},
      {"Startpage", "https://www.startpage.com/sp/search?query="},
  };
  if (std::getenv("NO_COLOR") != nullptr) theme_ = ThemeKind::Mono;

  Tab t;
  t.history.push_back(home_);
  t.hist = 0;
  tabs_.push_back(std::move(t));

  if (start_url.has_value() && !start_url->empty()) navigate_input(*start_url);
}

// ---------------------------------------------------------------- navigation

void Browser::go_history(int delta) {
  Tab& t = tabs_[cur_];
  const int n = static_cast<int>(t.hist) + delta;
  if (n < 0 || n >= static_cast<int>(t.history.size())) return;
  t.hist = static_cast<size_t>(n);
}

void Browser::new_tab() {
  Tab t;
  t.history.push_back(home_);
  t.hist = 0;
  const size_t pos = cur_ + 1;
  tabs_.insert(tabs_.begin() + static_cast<std::ptrdiff_t>(pos), std::move(t));
  cur_ = pos;
  editing_ = false;
  menu_open_ = false;
}

void Browser::close_tab(size_t idx) {
  if (idx >= tabs_.size()) return;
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
  if (t.history.empty()) {
    t.history.push_back(home_);
    t.hist = 0;
  }
  const size_t pos = std::min(cur_ + 1, tabs_.size());
  tabs_.insert(tabs_.begin() + static_cast<std::ptrdiff_t>(pos), std::move(t));
  cur_ = pos;
  editing_ = false;
}

void Browser::switch_tab(size_t idx) {
  if (idx >= tabs_.size()) return;
  cur_ = idx;
  editing_ = false;
  addr_select_all_ = false;
}

void Browser::step_tab(int delta) {
  const int n = static_cast<int>(tabs_.size());
  if (n <= 0) return;
  const int c = static_cast<int>(cur_);
  cur_ = static_cast<size_t>((c + delta % n + n) % n);
  editing_ = false;
  addr_select_all_ = false;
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

// -------------------------------------------------------------------- events

bool Browser::handle(const term::Event& ev, bool& quit) {
  notice_.clear();
  switch (ev.type) {
    case term::EventType::Resize:
      return true;
    case term::EventType::Eof:
      quit = true;
      return true;
    case term::EventType::Mouse:
      on_mouse(ev.mouse);
      break;
    case term::EventType::Key:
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

  switch (k.kind) {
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
  }
}

void Browser::menu_activate(int item) {
  switch (item) {
    case 0:
    case 1: menu_cycle(item, +1); break;
    case 2: set_home_to_current(); break;
    case 3: open_about(); break;
    case 4: menu_open_ = false; break;
    default: break;
  }
}

void Browser::on_menu_key(const term::KeyEvent& k) {
  using term::KeyKind;
  constexpr int kN = 5;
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
  if (k.kind == KeyKind::Left && menu_sel_ < 2) {
    menu_cycle(menu_sel_, -1);
    return;
  }
  if (k.kind == KeyKind::Right && menu_sel_ < 2) {
    menu_cycle(menu_sel_, +1);
    return;
  }
  if (k.kind == KeyKind::Char && !k.ctrl && !k.alt) {
    switch (k.ch) {
      case 'k': menu_sel_ = (menu_sel_ + kN - 1) % kN; break;
      case 'j': menu_sel_ = (menu_sel_ + 1) % kN; break;
      case 'h':
        if (menu_sel_ < 2) menu_cycle(menu_sel_, -1);
        break;
      case 'l':
        if (menu_sel_ < 2) menu_cycle(menu_sel_, +1);
        break;
      case 'q':
      case '?': menu_open_ = false; break;
      default: break;
    }
  }
}

void Browser::on_mouse(const term::MouseEvent& m) {
  if (m.kind != term::MouseEvent::Kind::Press) return;
  if (about_open_) {
    about_open_ = false;
    return;
  }
  const int mx = m.x;
  const int my = m.y;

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
      if (row >= 0 && row < 5) {
        menu_sel_ = row;
        if (row == 0 || row == 1) menu_cycle(row, +1);
        else menu_activate(row);
      }
      return;
    }
    menu_open_ = false;
    return;
  }
  // Click in the page area leaves address editing.
  editing_ = false;
  addr_select_all_ = false;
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

void Browser::render_page(term::Screen& s, const Palette& p) {
  const int w = layout_.w;
  const int h = layout_.h;
  const int y0 = 2;
  if (h <= y0) return;
  s.fill(0, y0, w, h - y0, U' ', p.page);

  const int max_y = h - 1;
  const std::string url = tabs_[cur_].url();
  const int x_left = w >= 64 ? (w - 58) / 2 : 2;
  const int tw = w - x_left - 2;
  if (tw < 4) return;

  int y = y0 + 1;
  auto line = [&](const std::string& text, const Style& st, int indent = 0) {
    if (y > max_y) return;
    s.put(x_left + indent, y, term::fit_text(text, tw - indent), st, tw - indent);
    ++y;
  };
  auto blank = [&]() { ++y; };

  if (url.empty() || url == "btui://newtab") {
    if (w >= 30) {
      line("btui", p.page_heading);
      line("a terminal web browser — from scratch", p.page_dim);
      blank();
    }
    line("New Tab", p.page_strong);
    line("Address bar (Ctrl-L / g): enter a URL or search the web.", p.page);
    blank();
    if (y <= max_y) {
      s.put(x_left, y, "Shortcuts", p.page_heading, tw);
      ++y;
    }
    line("t        new tab                 x        close tab", p.page);
    line("T        reopen closed tab       r        reload", p.page);
    line("Ctrl-L   focus address bar       g or :   focus address bar", p.page);
    line("Alt-←    back                    Alt-→    forward", p.page);
    line("H / L    back / forward          1–9      switch tab", p.page);
    line("Ctrl-PgUp/PgDn  switch tab       ? or F1  settings menu", p.page);
    line("q        quit", p.page);
    blank();
    line("Also clickable: tabs, the + button, ← → ⟳, the address field and ⚙.", p.page_dim);
    line("Chrome only (M1): page fetching and rendering land in M2–M4.", p.page_dim);
  } else if (url == "btui://about") {
    line("About btui", p.page_heading);
    blank();
    line(std::string(btui::kName) + " " + btui::kVersion + " — a terminal web browser written from scratch.", p.page_strong);
    line("C++20; links only OpenSSL + zlib, everything else is own code.", p.page);
    line("Plan: PLAN.md  ·  Parity checklist: docs/PARITY.md", p.page_dim);
    blank();
    line("This build: tab bar, toolbar (← → ⟳), address/search bar, settings menu.", p.page);
    line("Next milestones: HTTP client (M2), HTML → text (M3), layout + page view (M4).", p.page_dim);
  } else {
    line(page_title_from_url(url), p.page_heading);
    line(url, p.page_dim);
    blank();
    if (url.rfind("btui://", 0) == 0) {
      line("Unknown internal page.", p.page);
      line("Try btui://newtab or btui://about.", p.page_dim);
    } else {
      line("Page rendering arrives in M2–M4 (HTTP client, HTML, layout).", p.page);
      blank();
      line("Working now: tabs, history, reload, address/search bar, settings.", p.page);
      line("Use Alt-← / Alt-→ (or H / L) to move through this tab's history.", p.page_dim);
    }
  }

  if (!notice_.empty() && h >= 4) {
    const std::string msg = " " + notice_ + " ";
    const int mw = disp_width(msg);
    const int nx = std::max(0, w - mw - 1);
    s.put(nx, h - 1, msg, p.menu_sel, w - nx);
  }
}

void Browser::compute_menu_rect(Layout& l) {
  constexpr int kItems = 5;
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
  constexpr int kItems = 5;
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
  item_row(2, "Set home to current page", "");
  item_row(3, "About btui", "");
  item_row(4, "Close", "Esc");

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

