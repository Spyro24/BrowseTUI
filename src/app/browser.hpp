#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "term/screen.hpp"
#include "term/term.hpp"

namespace btui::app {

enum class ThemeKind { Default, HighContrast, Mono };

struct Palette {
  term::Style tabbar;
  term::Style tab;
  term::Style tab_active;
  term::Style plus;
  term::Style toolbar;
  term::Style btn;
  term::Style btn_disabled;
  term::Style btn_active;
  term::Style address;
  term::Style address_focus;
  term::Style address_placeholder;
  term::Style page;
  term::Style page_heading;
  term::Style page_strong;
  term::Style page_dim;
  term::Style page_accent;
  term::Style menu_border;
  term::Style menu_bg;
  term::Style menu_title;
  term::Style menu_sel;
  term::Style menu_value;
  term::Style modal_border;
  term::Style modal_bg;
  term::Style modal_title;
};

struct Tab {
  std::vector<std::string> history;
  size_t hist = 0;

  bool empty() const { return history.empty(); }
  std::string url() const { return history.empty() ? std::string() : history[hist]; }
  bool can_back() const { return !history.empty() && hist > 0; }
  bool can_forward() const { return !history.empty() && hist + 1 < history.size(); }
};

// The interactive browser: chrome rows, tabs, navigation history, address/search
// bar and the settings menu. Page content rendering is a later milestone; the
// internal pages (btui://newtab, btui://about) are rendered here.
class Browser {
 public:
  explicit Browser(std::optional<std::string> start_url);

  // Handle one event. Always returns true (the caller redraws).
  bool handle(const term::Event& ev, bool& quit);
  void render(term::Screen& s);

  ThemeKind theme_kind() const { return theme_; }
  const char* theme_name() const;

 private:
  struct Layout {
    int w = 80;
    int h = 24;
    // Per rendered tab; parallel arrays aligned with tabs_ index via tab_slot_.
    std::vector<int> tab_index;
    std::vector<int> tab_x0;
    std::vector<int> tab_x1;
    std::vector<int> tab_close_x0;
    std::vector<int> tab_close_x1;
    int plus_x0 = -1;
    int plus_x1 = -1;
    int back_x0 = -1;
    int back_x1 = -1;
    int fwd_x0 = -1;
    int fwd_x1 = -1;
    int reload_x0 = -1;
    int reload_x1 = -1;
    int gear_x0 = -1;
    int gear_x1 = -1;
    int addr_x0 = -1;
    int addr_x1 = -1;  // exclusive
    int menu_x = -1;
    int menu_y = -1;
    int menu_w = 0;
    int menu_h = 0;
  };

  // Navigation
  void navigate_input(const std::string& text);
  std::string normalize_input(const std::string& text) const;
  std::string search_url(const std::string& query) const;
  void go_history(int delta);
  void reload() {}
  void new_tab();
  void close_tab(size_t idx);
  void reopen_tab();
  void switch_tab(size_t idx);
  void step_tab(int delta);
  void set_home_to_current();
  void toggle_menu();
  void open_about();

  // Events
  void on_key(const term::KeyEvent& k, bool& quit);
  void on_page_key(const term::KeyEvent& k, bool& quit);
  void on_edit_key(const term::KeyEvent& k);
  void on_menu_key(const term::KeyEvent& k);
  void on_mouse(const term::MouseEvent& m);
  void menu_cycle(int item, int delta);
  void menu_activate(int item);
  void focus_address();

  // Rendering
  const Palette& palette() const;
  void render_tabbar(term::Screen& s, const Palette& p);
  void render_toolbar(term::Screen& s, const Palette& p);
  void render_page(term::Screen& s, const Palette& p);
  void render_menu(term::Screen& s, const Palette& p);
  void render_about(term::Screen& s, const Palette& p);
  void compute_menu_rect(Layout& l);

  std::string tab_title(size_t idx) const;
  static std::string page_title_from_url(const std::string& url);

  // State
  std::vector<Tab> tabs_;
  size_t cur_ = 0;
  std::vector<Tab> closed_;
  int tab_scroll_ = 0;

  std::string home_ = "btui://newtab";
  ThemeKind theme_ = ThemeKind::Default;
  std::vector<std::pair<std::string, std::string>> search_engines_;
  size_t search_idx_ = 0;

  bool editing_ = false;
  std::string addr_buf_;
  size_t addr_cursor_ = 0;
  bool addr_select_all_ = false;

  bool menu_open_ = false;
  int menu_sel_ = 0;
  bool about_open_ = false;
  bool pending_quit_ = false;
  std::string notice_;

  Layout layout_;
};

}  // namespace btui::app
