#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "app/loader.hpp"
#include "dom/scripting.hpp"
#include "html/layout.hpp"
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
  term::Style page_selection;
  term::Style status_lock;
  term::Style menu_border;
  term::Style menu_bg;
  term::Style menu_title;
  term::Style menu_sel;
  term::Style menu_value;
  term::Style modal_border;
  term::Style modal_bg;
  term::Style modal_title;
};

// A position in the page text: line index in the document, column in display cells.
struct PagePos {
  int line = 0;
  int col = 0;
  bool operator==(const PagePos&) const = default;
};

// What the user is doing inside one page: scroll offset, the page cursor and
// an optional text selection running from the anchor to the cursor.
struct PageView {
  int scroll = 0;
  int scroll_x = 0;
  int cur_line = 0;
  int cur_col = 0;
  bool sel = false;  // selection anchor active; the range is anchor..cursor
  int anchor_line = 0;
  int anchor_col = 0;

  PagePos cursor() const { return PagePos{cur_line, cur_col}; }
  PagePos anchor() const { return PagePos{anchor_line, anchor_col}; }
};

// One displayed row. Internal pages and plain text fill text/style; an
// HTML document fills runs (text mirrors the joined run text).
struct PageLine {
  std::string text;
  term::Style style;
  std::vector<html::PageRun> runs;
};

// One embedded <iframe>: its own fetch, resources, form state and script
// session, plus the frame's internal scroll offset in cells.
struct FrameState {
  const html::Node* owner = nullptr;
  std::string attr_src;  // resolved src attribute last seen on the iframe element
  std::string src;       // resolved URL currently loaded (or loading)
  std::shared_ptr<LoadJob> job;
  std::shared_ptr<const FetchResult> doc;
  bool loading = false;
  int content_w = 0;
  int content_h = 0;
  std::shared_ptr<PageResources> resources;
  uint64_t resources_rev = 0;
  bool resource_pending = false;
  std::chrono::steady_clock::time_point resource_pending_since;
  std::shared_ptr<html::PageState> state;
  std::shared_ptr<dom::ScriptSession> session;
  uint64_t session_rev = 0;
  bool scripting_checked = false;
  bool scripting_needed = false;
  int scroll_x = 0;
  int scroll_y = 0;
  int viewport_w = 38;
  int viewport_h = 9;
};

// One entry in a tab's session history: the URL, the user's cursor and
// selection in that document, and the loaded document (or in-flight fetch).
struct HistoryEntry {
  std::string url;  // what the address bar was given
  PageView view;
  std::shared_ptr<LoadJob> job;            // the fetch in flight while loading
  std::shared_ptr<const FetchResult> doc;  // finished load, kept for back/forward
  bool loading = false;
  // Set for a form submission: the request is a POST of post_body instead of
  // a GET. Kept on the entry so reload resubmits it.
  bool post = false;
  std::string post_body;
  // Live form state of the HTML document (control values, focus) and the
  // laid-out page for the current width. Filled in lazily while rendering.
  mutable std::shared_ptr<html::PageState> state;
  mutable std::shared_ptr<PageResources> resources;  // loaded CSS/images, updated incrementally
  mutable uint64_t resources_rev = 0;
  mutable bool resource_pending = false;
  mutable bool resource_pending_css = false;
  mutable bool resource_pending_images = false;
  mutable std::chrono::steady_clock::time_point resource_pending_since;
  mutable std::chrono::steady_clock::time_point resource_last_update;
  mutable std::shared_ptr<html::RenderedPage> rendered;
  // Scroll-independent base layout for fixed/sticky pages; scrolling composes
  // e.rendered from this without laying out the document again.
  mutable std::shared_ptr<html::RenderedPage> rendered_base;
  mutable std::chrono::steady_clock::time_point rendered_at;
  mutable int rendered_w = -1;
  mutable int rendered_h = -1;
  mutable int rendered_scroll = -1;
  mutable bool rendered_dirty = true;
  mutable uint64_t rendered_generation = 0;
  // Cached display rows for the current rendered document/viewport. Cursor and
  // selection changes reuse them; any document/resource/focus change clears
  // the cache so clicks and drawing stay in sync.
  mutable std::vector<PageLine> page_cache;
  mutable bool page_cache_valid = false;
  mutable const FetchResult* page_cache_doc = nullptr;
  mutable const html::RenderedPage* page_cache_rendered = nullptr;
  mutable std::string page_cache_url;
  mutable int page_cache_w = -1;
  mutable int page_cache_rows = -1;
  mutable int page_cache_theme = -1;
  mutable int page_cache_cell_w = -1;
  mutable int page_cache_cell_h = -1;
  mutable int page_cache_line0 = -1;
  mutable uint64_t page_cache_generation = 0;
  // Live scripting session for HTML documents (cloned DOM, timers, fetch).
  // Static documents (no scripts, inline handlers or javascript: URLs) skip
  // session creation so the JS bootstrap does not delay first paint.
  mutable std::shared_ptr<dom::ScriptSession> session;
  mutable std::map<const html::Node*, std::shared_ptr<FrameState>> frames;
  mutable uint64_t session_rev = 0;
  mutable bool scripting_checked = false;
  mutable bool scripting_needed = false;
  // The raw document is laid out once before the script session is created,
  // so script parsing/fetching cannot delay the first visible content.
  mutable bool initial_paint_done = false;
  // Index of the first laid-out HTML line in the browser's page lines (the
  // response header lines come before it).
  mutable int rendered_line0 = 0;
};

struct Tab {
  std::vector<HistoryEntry> entries;
  size_t hist = 0;
  // sessionStorage per origin for this tab; localStorage lives on Browser.
  mutable std::map<std::string, std::shared_ptr<dom::StorageMap>> session_storage;
  // Input grabbed by the page (Keyboard Lock / Pointer Lock). Arrow keys, page
  // keys and the mouse then belong to the page until Shift+Esc releases them.
  bool lock_keys = false;
  bool lock_mouse = false;

  bool empty() const { return entries.empty(); }
  std::string url() const { return entries.empty() ? std::string() : entries[hist].url; }
  HistoryEntry& entry() { return entries[hist]; }
  const HistoryEntry& entry() const {
    static const HistoryEntry kEmpty;
    return hist < entries.size() ? entries[hist] : kEmpty;
  }
  bool can_back() const { return !entries.empty() && hist > 0; }
  bool can_forward() const { return !entries.empty() && hist + 1 < entries.size(); }
  PageView& view() { return entries[hist].view; }
  const PageView& view() const { return entry().view; }
};

// The interactive browser: chrome rows, tabs, navigation history, address/search
// bar, the settings menu and the page view (cursor, selection, scrolling, and
// page input capture). Real page fetching/rendering is M2–M4; the internal
// pages (btui://newtab, btui://about, btui://capture) are built here.
class Browser {
 public:
  explicit Browser(std::optional<std::string> start_url);

  // Handle one event. Always returns true (the caller redraws).
  bool handle(const term::Event& ev, bool& quit);
  void render(term::Screen& s);

  // Collect finished background fetches and run scripts/layout. Call once per
  // loop iteration before render. Returns true when visible content, chrome,
  // notice or layout changed so the caller needs to redraw.
  bool tick();
  // Max time (ms) the caller should wait for input before calling tick()
  // again: 25 ms while any fetch is in flight, -1 (wait forever) otherwise.
  int poll_timeout_ms() const;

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
    // Page viewport geometry, filled by render_page and used for hit testing.
    int page_x0 = 0;        // x of the first text column
    int page_y0 = 2;        // first page row
    int page_tw = 0;        // text width in cells
    int page_rows = 0;      // visible rows (excludes the status row)
    int page_nlines = 0;    // document line count
    int page_content_w = 0; // widest page line in cells (horizontal scroll range)
    std::vector<int> page_line_w;  // visible text width per document line
  };

  // Navigation
  void navigate_input(const std::string& text);
  void navigate_to(const std::string& url, bool use_post, const std::string& post_body);
  void navigate_tab(size_t ti, const std::string& url, bool use_post, const std::string& post_body, bool replace);
  void reload_tab(size_t ti);
  void push_state_tab(size_t ti, const std::string& url, bool replace);
  void process_session_navigations(size_t ti, const std::vector<dom::Navigation>& navs);
  std::shared_ptr<dom::ScriptSession> ensure_session(const HistoryEntry& e) const;
  std::shared_ptr<dom::ScriptSession> ensure_frame_session(const HistoryEntry& e, FrameState& fs,
                                                           const std::string& url) const;
  void ensure_frames(const HistoryEntry& e) const;
  bool poll_frames(HistoryEntry& e) const;
  bool resolve_frame(const HistoryEntry& e, const html::Node* owner, const std::string& url, int width, int height,
                     html::FrameDocumentView& out) const;
  bool flush_frame_session(HistoryEntry& e, FrameState& fs) const;
  void navigate_frame(HistoryEntry& e, FrameState& fs, const std::string& url, bool post = false,
                      const std::string& post_body = std::string()) const;
  FrameState* frame_for_node(const HistoryEntry& e, const html::Node* node) const;
  const html::FrameInfo* frame_info_for(const HistoryEntry& e, const html::Node* owner) const;
  bool frame_event_coords(const HistoryEntry& e, const html::Node* owner, int mx, int my, int& out_x,
                          int& out_y) const;
  bool scroll_frame_at(HistoryEntry& e, int viewport_row, int col, int dx, int dy) const;
  void sync_session_revision(HistoryEntry& e) const;
  // Syncs DOM changes and processes any navigations queued by scripts for
  // the active tab. Returns true when a navigation was processed.
  bool flush_session(HistoryEntry& e);
  void start_entry_load(HistoryEntry& e);
  // Lays out the entry's HTML document for tw cells (cached per entry).
  void ensure_rendered(const HistoryEntry& e, int tw, int rows) const;
  int document_viewport_rows(const HistoryEntry& e) const;
  void sync_session_scroll(const HistoryEntry& e, int viewport_cols, int viewport_rows) const;
  html::PageState* entry_state(const HistoryEntry& e) const;
  // Interaction with a laid-out page.
  const html::PageRun* run_at(int line, int col) const;
  bool page_target_at(int line, int col, int& link, int& ctl, const html::Node*& node) const;
  void follow_link(int link, int client_x = -1, int client_y = -1, int button = 0, bool shift = false,
                   bool ctrl = false, bool alt = false);
  void activate_control(int ctl, int client_x = -1, int client_y = -1, int button = 0,
                        bool shift = false, bool ctrl = false, bool alt = false);
  void submit_form(int form, int submitter);
  void reset_form(int form);
  html::PageState* control_state_for(HistoryEntry& e, int ctl, int& local_ctl, FrameState** out_frame) const;
  bool page_control_key(const term::KeyEvent& k);
  void page_tab_focus(bool backward);
  // Updates a text control's rendered runs from PageState without a full
  // layout; returns false when a re-layout is required.
  bool refresh_control_runs(HistoryEntry& e, int ctl);
  void apply_focus_change(HistoryEntry& e, int old_focus, int new_focus);
  void mark_rendered_dirty();
  void mark_all_rendered_dirty();
  std::string focused_control_hint() const;
  std::string link_hint() const;
  static bool is_network_url(const std::string& url);
  std::string normalize_input(const std::string& text) const;
  std::string search_url(const std::string& query) const;
  void go_history(int delta);
  void reload();
  void new_tab();
  void close_tab(size_t idx);
  void reopen_tab();
  void switch_tab(size_t idx);
  void step_tab(int delta);
  void set_home_to_current();
  void toggle_menu();
  void open_about();

  // Page view: cursor, selection, scrolling, input capture.
  void page_clamp(PageView& v) const;
  void page_keep_cursor_visible(PageView& v) const;
  void page_ensure_cursor_visible(PageView& v) const;
  void page_move_cursor(int dline, int dcol, bool extend);
  void page_move_line_edge(bool to_end, bool extend);
  void page_scroll_by(int delta);
  void page_scroll_x_by(int delta);
  bool scroll_nested_at(int row, int col, int delta);
  bool scroll_nested_xy_at(int row, int col, int dx, int dy, int* rem_x = nullptr, int* rem_y = nullptr);
  void page_wheel_xy(int dx, int dy, int mx = -1, int my = -1, bool shift = false);
  void page_wheel(int delta, int mx = -1, int my = -1);
  int scroll_snap_offset(const html::BoxInfo& container, bool horizontal, int desired);
  void apply_page_snap(PageView& v);
  void page_click(int mx, int my, int button = 0, bool shift = false, bool ctrl = false, bool alt = false);
  void page_release(int mx, int my);
  void page_mouse_move(int mx, int my);
  void page_drag_to(int mx, int my);
  void page_finish_drag();
  void release_page_lock();
  bool page_locked(const Tab& t) const { return t.lock_keys || t.lock_mouse; }
  PagePos page_hit(int mx, int my) const;
  std::string page_selection_text(const Tab& tab) const;
  const std::vector<PageLine>& build_page(const Palette& p, const Tab& tab, int w, int rows) const;
  void append_loaded_page(std::vector<PageLine>& lines, const Palette& p, const HistoryEntry& e, int tw,
                          int rows) const;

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
  void render_status(term::Screen& s, const Palette& p, const Tab& tab);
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
  mutable std::map<std::string, std::shared_ptr<dom::StorageMap>> local_storage_;

  std::string home_ = "btui://newtab";
  ThemeKind theme_ = ThemeKind::Default;
  // Character cell calibration in screen pixels (Settings menu); images are
  // drawn at their real pixel size, so this turns image pixels into cells.
  int cell_w_px_ = 8;
  int cell_h_px_ = 18;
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
  bool dragging_ = false;  // left button held with the cursor in the page
  struct PagePressState {
    bool active = false;
    const html::Node* target = nullptr;
    const html::Node* frame_owner = nullptr;
    int frame_x = 0;
    int frame_y = 0;
    int link = -1;
    int ctl = -1;
    int button = 0;
    bool shift = false;
    bool ctrl = false;
    bool alt = false;
  };
  PagePressState page_press_;
  std::string notice_;

  Layout layout_;
  mutable std::vector<PageLine> internal_page_cache_;
  mutable std::string internal_cache_url_;
  mutable int internal_cache_w_ = -1;
  mutable int internal_cache_rows_ = -1;
  mutable int internal_cache_theme_ = -1;
  mutable bool internal_cache_lock_keys_ = false;
  mutable bool internal_cache_lock_mouse_ = false;
};

}  // namespace btui::app
