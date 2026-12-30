#include "dom/scripting.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "dom/bootstrap_js.hpp"
#include "js/ast.hpp"
#include "html/font_face.hpp"
#include "html/layout.hpp"
#include "html/parser.hpp"
#include "html/style_internal.hpp"
#include "js/js.hpp"
#include "net/cors.hpp"
#include "net/fetch.hpp"
#include "net/http1.hpp"
#include "net/text.hpp"
#include "net/url.hpp"

#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define BTUI_SCRIPT_TIME_SCALE 30
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define BTUI_SCRIPT_TIME_SCALE 30
#else
#define BTUI_SCRIPT_TIME_SCALE 1
#endif
#else
#define BTUI_SCRIPT_TIME_SCALE 1
#endif

namespace btui::dom {
namespace {

using net::lower_ascii;
using net::split_ws;
using net::trim_ws;
using net::upper_ascii;

bool contains_ascii_token(std::string_view list, std::string_view token) {
  size_t i = 0;
  while (i < list.size()) {
    while (i < list.size() && net::is_ascii_space(list[i])) ++i;
    const size_t start = i;
    while (i < list.size() && !net::is_ascii_space(list[i])) ++i;
    if (i - start == token.size() && list.substr(start, token.size()) == token) return true;
  }
  return false;
}

std::string escape_text(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (char c : s) {
    if (c == '&') out += "&amp;";
    else if (c == '<') out += "&lt;";
    else if (c == '>') out += "&gt;";
    else out.push_back(c);
  }
  return out;
}

std::string escape_attr(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (char c : s) {
    if (c == '&') out += "&amp;";
    else if (c == '"') out += "&quot;";
    else if (c == '<') out += "&lt;";
    else if (c == '>') out += "&gt;";
    else out.push_back(c);
  }
  return out;
}

bool is_void_element(const std::string& name) {
  static const char* const kVoid[] = {"area", "base", "br", "col", "embed", "hr", "img", "input",
                                      "link", "meta", "param", "source", "track", "wbr"};
  for (const char* v : kVoid) {
    if (name == v) return true;
  }
  return false;
}

bool is_raw_text_element(const std::string& name) {
  return name == "script" || name == "style" || name == "xmp" || name == "iframe" ||
         name == "noembed" || name == "noframes" || name == "plaintext" || name == "noscript";
}

void serialize_node(const html::Node& n, std::string& out) {
  switch (n.type) {
    case html::NodeType::Text:
      out += escape_text(n.text);
      return;
    case html::NodeType::Comment:
      out += "<!--";
      out += n.text;
      out += "-->";
      return;
    case html::NodeType::Doctype:
      out += "<!DOCTYPE ";
      out += n.name;
      out += ">";
      return;
    case html::NodeType::Fragment:
    case html::NodeType::Document:
      for (const auto& c : n.children) {
        if (c) serialize_node(*c, out);
      }
      return;
    case html::NodeType::Element: {
      out += '<';
      out += n.name;
      for (const auto& a : n.attrs) {
        out += ' ';
        out += a.name;
        out += "=\"";
        out += escape_attr(a.value);
        out += '"';
      }
      out += '>';
      if (is_void_element(n.name)) return;
      if (is_raw_text_element(n.name)) {
        for (const auto& c : n.children) {
          if (c && c->type == html::NodeType::Text) out += c->text;
        }
        out += "</";
        out += n.name;
        out += '>';
        return;
      }
      for (const auto& c : n.children) {
        if (c) serialize_node(*c, out);
      }
      out += "</";
      out += n.name;
      out += '>';
      return;
    }
  }
}

std::string serialize_children(const html::Node& n) {
  std::string out;
  for (const auto& c : n.children) {
    if (c) serialize_node(*c, out);
  }
  return out;
}

std::string serialize_outer(const html::Node& n) {
  std::string out;
  serialize_node(n, out);
  return out;
}

bool parse_port(std::string_view s, uint16_t& out) {
  if (s.empty() || s.size() > 5) return false;
  unsigned long v = 0;
  for (char c : s) {
    if (c < '0' || c > '9') return false;
    v = v * 10 + static_cast<unsigned long>(c - '0');
  }
  if (v > 65535) return false;
  out = static_cast<uint16_t>(v);
  return true;
}

html::MediaContext media_from_environment(int viewport_cells_w, int viewport_cells_h) {
  html::MediaContext m;
  m.viewport_w_px = viewport_cells_w * 8;
  m.viewport_h_px = viewport_cells_h * 16;
  const char* scheme = std::getenv("BTUI_COLOR_SCHEME");
  if (scheme != nullptr && *scheme != '\0') {
    const std::string v = lower_ascii(trim_ws(scheme));
    if (v == "dark") m.prefers_dark = true;
    else if (v == "light") m.prefers_dark = false;
  } else if (const char* fgbg = std::getenv("COLORFGBG"); fgbg != nullptr && *fgbg != '\0') {
    const std::string v(fgbg);
    const size_t semi = v.rfind(';');
    if (semi != std::string::npos) {
      try {
        const int bg = std::stoi(v.substr(semi + 1));
        if (bg >= 0 && bg < 7) m.prefers_dark = true;
      } catch (...) {
      }
    }
  } else if (const char* gtk = std::getenv("GTK_THEME"); gtk != nullptr) {
    const std::string v = lower_ascii(gtk);
    if (v.find("dark") != std::string::npos) m.prefers_dark = true;
  }
  const char* reduced = std::getenv("BTUI_REDUCED_MOTION");
  if (reduced == nullptr || *reduced == '\0') reduced = std::getenv("PREFERS_REDUCED_MOTION");
  if (reduced != nullptr) {
    const std::string v = lower_ascii(std::string(reduced));
    if (!v.empty() && v != "0" && v != "false" && v != "no") m.prefers_reduced_motion = true;
  }
  const char* contrast = std::getenv("BTUI_CONTRAST");
  if (contrast != nullptr) {
    const std::string v = lower_ascii(std::string(contrast));
    if (v == "more") m.prefers_contrast_more = true;
  }
  const char* pointer = std::getenv("BTUI_POINTER");
  if (pointer != nullptr) {
    const std::string v = lower_ascii(std::string(pointer));
    if (v == "coarse") { m.pointer_fine = false; m.pointer_coarse = true; m.pointer_none = false; }
    else if (v == "none") { m.pointer_fine = false; m.pointer_coarse = false; m.pointer_none = true; }
    else if (v == "fine") { m.pointer_fine = true; m.pointer_coarse = false; m.pointer_none = false; }
    m.any_pointer_fine = m.pointer_fine;
    m.any_pointer_coarse = m.pointer_coarse;
    m.any_pointer_none = m.pointer_none;
  }
  const char* hover = std::getenv("BTUI_HOVER");
  if (hover != nullptr) {
    const std::string v = lower_ascii(std::string(hover));
    m.hover_hover = v != "none";
    m.hover_none = !m.hover_hover;
    m.any_hover_hover = m.hover_hover;
    m.any_hover_none = m.hover_none;
  }
  if (const char* gamut = std::getenv("BTUI_COLOR_GAMUT"); gamut != nullptr) {
    const std::string v = lower_ascii(std::string(gamut));
    if (v == "srgb" || v == "p3" || v == "rec2020") { m.color_gamut = v; m.video_color_gamut = v; }
  }
  if (const char* ct = std::getenv("COLORTERM"); ct != nullptr) {
    const std::string v = lower_ascii(std::string(ct));
    if (v == "truecolor" || v == "24bit") {
      if (std::getenv("BTUI_COLOR_GAMUT") == nullptr) m.color_gamut = "srgb";
    }
  }
  return m;
}

html::Namespace ns_from_url(std::string_view ns) {
  if (ns == "http://www.w3.org/2000/svg") return html::Namespace::Svg;
  if (ns == "http://www.w3.org/1998/Math/MathML") return html::Namespace::MathMl;
  return html::Namespace::Html;
}

}  // namespace

namespace {

struct BootstrapProgramCache {
  std::mutex mu;
  std::condition_variable cv;
  std::thread worker;
  bool started = false;
  bool done = false;
  std::shared_ptr<js::ast::Program> program;
  std::string error;
  ~BootstrapProgramCache() {
    if (worker.joinable()) worker.join();
  }
};

BootstrapProgramCache& bootstrap_program_cache() {
  static BootstrapProgramCache cache;
  return cache;
}

void parse_bootstrap_program(std::shared_ptr<js::ast::Program>& program, std::string& error) {
  const std::u16string src = js::utf8_to_u16(bootstrap_js());
  const std::u16string filename = js::utf8_to_u16("<btui-bootstrap>");
  if (!js::ast::parse_program(src, filename, program, error)) program.reset();
}

std::shared_ptr<js::ast::Program> cached_bootstrap_program(std::string& err) {
  BootstrapProgramCache& cache = bootstrap_program_cache();
  std::unique_lock<std::mutex> lock(cache.mu);
  if (!cache.started) {
    cache.started = true;
    lock.unlock();
    std::shared_ptr<js::ast::Program> program;
    std::string parse_error;
    parse_bootstrap_program(program, parse_error);
    lock.lock();
    cache.program = std::move(program);
    cache.error = std::move(parse_error);
    cache.done = true;
    cache.cv.notify_all();
  }
  cache.cv.wait(lock, [&cache] { return cache.done; });
  if (!cache.program) err = cache.error;
  return cache.program;
}

}  // namespace

void prewarm_script_runtime() {
  BootstrapProgramCache& cache = bootstrap_program_cache();
  std::lock_guard<std::mutex> guard(cache.mu);
  if (cache.started) return;
  cache.started = true;
  cache.worker = std::thread([&cache] {
    std::shared_ptr<js::ast::Program> program;
    std::string parse_error;
    parse_bootstrap_program(program, parse_error);
    std::lock_guard<std::mutex> worker_lock(cache.mu);
    cache.program = std::move(program);
    cache.error = std::move(parse_error);
    cache.done = true;
    cache.cv.notify_all();
  });
}

struct ScriptSession::Impl {
  using Clock = std::chrono::steady_clock;
  struct AsyncJob {
    std::mutex mu;
    bool done = false;
    net::FetchResponse response;
    bool script_ok = false;
    std::string script_body;
    std::string script_error;
  };
  struct PendingRequest {
    int id = 0;
    std::shared_ptr<AsyncJob> job;
  };
  struct Timer {
    int id = 0;
    std::chrono::steady_clock::time_point due;
    int interval_ms = 0;
    bool repeating = false;
    bool cancelled = false;
    bool has_func = false;
    js::Value func;
    std::string code;
    std::vector<js::Value> args;
  };
  struct InlineHandler {
    std::string source;
    js::Value fn;
  };

  html::WebFontRegistry font_registry_;
  std::unique_ptr<html::Document> doc_;
  std::string url_;
  net::Url base_;
  bool base_ok_ = false;

  js::Runtime rt_;

  std::unordered_map<const html::Node*, int> node_ids_;
  std::vector<html::Node*> id_nodes_;
  std::unordered_map<html::Node*, std::unique_ptr<html::Node>> detached_;
  std::unordered_set<const html::Node*> executed_scripts_;
  html::Node* current_script_ = nullptr;
  std::map<const html::Node*, std::shared_ptr<AsyncJob>> script_jobs_;
  std::unordered_map<const html::Node*, std::unordered_map<std::string, InlineHandler>> inline_cache_;
  std::vector<PendingRequest> requests_;
  int next_request_id_ = 1;
  std::map<int, std::shared_ptr<Timer>> timers_;
  int next_timer_id_ = 1;
  std::vector<Navigation> navs_;
  std::vector<std::string> errors_;
  uint64_t revision_ = 1;
  int viewport_width_ = 80;
  int viewport_height_ = 24;
  int scroll_x_px_ = 0;
  int scroll_y_px_ = 0;
  int scroll_viewport_w_px_ = 0;
  int scroll_viewport_h_px_ = 0;
  int scroll_content_h_px_ = 0;
  int scroll_content_w_px_ = 0;
  int pending_scroll_x_px_ = -1;
  int pending_scroll_y_px_ = -1;
  std::map<int, std::pair<int, int>> scroll_offsets_px_;
  int scroll_epoch_ = 0;
  std::map<std::string, bool> pending_link_events_;
  std::set<std::string> js_link_event_urls_;
  std::map<std::string, std::string> external_css_;
  std::map<const html::Node*, std::string> link_css_overrides_;
  std::map<std::string, html::PropertyRegistration> registered_props_;
  std::string ready_state_ = "loading";
  bool started_ = false;
  bool events_fired_ = false;
  int event_phase_ = 0;
  bool scripts_dirty_ = true;
  std::chrono::steady_clock::time_point start_time_;
  uint64_t last_css_sync_rev_ = 0;
  int last_css_sync_scroll_ = 0;
  int last_css_sync_vw_ = -1;
  int last_css_sync_vh_ = -1;
  std::chrono::steady_clock::time_point last_css_scroll_tick_{};
  bool scroll_sync_work_ = false;
  std::shared_ptr<StorageMap> local_storage_;
  std::shared_ptr<StorageMap> session_storage_;

  Impl(const html::Document& source, std::string document_url,
       std::shared_ptr<StorageMap> local_storage = nullptr,
       std::shared_ptr<StorageMap> session_storage = nullptr)
      : doc_(html::clone_document(source)), url_(std::move(document_url)),
        local_storage_(local_storage ? std::move(local_storage) : std::make_shared<StorageMap>()),
        session_storage_(session_storage ? std::move(session_storage) : std::make_shared<StorageMap>()) {
    start_time_ = std::chrono::steady_clock::now();
    if (!doc_) doc_ = std::make_unique<html::Document>();
    if (!doc_->root) doc_->root = std::make_unique<html::Node>(html::NodeType::Document);
    if (auto pu = net::parse_url(url_)) {
      base_ = *pu;
      base_ok_ = true;
    }
    id_nodes_.push_back(nullptr);
    id_of(doc_->root.get());

    rt_.define_global_function("__btui_host", 1,
                               [this](const std::vector<js::Value>& args, js::Value& result,
                                      std::string& err) { return host_call(args, result, err); },
                               nullptr);
    js::Config runtime_config = rt_.config();
    if (runtime_config.time_limit_ms != 0) {
      runtime_config.time_limit_ms *= static_cast<uint64_t>(BTUI_SCRIPT_TIME_SCALE);
    }
    rt_.set_config(runtime_config);
    js::Value ignored;
    std::string berr;
    std::shared_ptr<js::ast::Program> bootstrap_program = cached_bootstrap_program(berr);
    if (!bootstrap_program || !rt_.eval_parsed(bootstrap_program, ignored, berr)) {
      errors_.push_back(berr);
    }
  }

  // ------------------------------------------------------------ node ids
  int id_of(const html::Node* n) {
    if (n == nullptr) return 0;
    auto it = node_ids_.find(n);
    if (it != node_ids_.end()) return it->second;
    const int id = static_cast<int>(id_nodes_.size());
    id_nodes_.push_back(const_cast<html::Node*>(n));
    node_ids_[n] = id;
    return id;
  }

  html::Node* node_of(int id) {
    if (id <= 0 || static_cast<size_t>(id) >= id_nodes_.size()) return nullptr;
    return id_nodes_[static_cast<size_t>(id)];
  }

  // ------------------------------------------------------ layout geometry
  // Standalone estimate of element boxes for script geometry queries
  // (getBoundingClientRect, observers). The browser's layout engine exposes
  // the same information through RenderedPage::boxes when integrated.
  struct EstBox {
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
    int scroll_w = 0;
    int scroll_h = 0;
    bool present = false;
    bool scroll_container = false;
    bool fixed = false;
  };

  int estimate_text_width(const html::Node* n) const {
    if (n == nullptr) return 0;
    if (n->type == html::NodeType::Text) {
      int cells = 0;
      for (size_t i = 0; i < n->text.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(n->text[i]);
        if ((c & 0xc0) != 0x80) ++cells;
      }
      return cells;
    }
    int cells = 0;
    for (const auto& c : n->children) cells += estimate_text_width(c.get());
    return cells;
  }

  void collect_element_styles(html::Node* n, const html::ComputedStyle& parent_st,
                              const html::StyleSheet& sheet, html::MatchState& state,
                              std::map<const html::Node*, html::ComputedStyle>& styles) {
    if (n == nullptr) return;
    for (const auto& c : n->children) {
      if (!c || c->type != html::NodeType::Element) continue;
      html::ComputedStyle st = html::ua_style(*c, parent_st);
      html::apply_presentational_hints(*c, st, viewport_width_, viewport_height_);
      html::CascadeContext ctx;
      ctx.parent = &parent_st;
      ctx.state = &state;
      ctx.percent_base_cols = ctx.viewport_cols = viewport_width_;
      ctx.percent_base_rows = ctx.viewport_rows = viewport_height_;
      std::vector<std::pair<uint32_t, uint32_t>> matched;
      sheet.matching_rules(*c, state, html::PseudoElement::None, matched);
      const std::string* inl = c->attr("style");
      sheet.apply_cascade(*c, st, ctx, inl ? *inl : std::string_view{}, &matched);
      styles[c.get()] = st;
      collect_element_styles(c.get(), styles[c.get()], sheet, state, styles);
    }
  }

  int layout_subtree_estimate(const html::Node* container, int parent_x, int y, int avail_w,
                              const std::map<const html::Node*, html::ComputedStyle>& styles,
                              std::map<const html::Node*, EstBox>& boxes) const {
    int cursor_y = y;
    int inline_x = parent_x;
    if (container == nullptr) return cursor_y;
    for (const auto& cp : container->children) {
      const html::Node* child = cp.get();
      if (child == nullptr || child->type != html::NodeType::Element) continue;
      const auto it = styles.find(child);
      if (it == styles.end()) continue;
      const html::ComputedStyle& st = it->second;
      EstBox b;
      if (st.display == html::Display::None) {
        boxes[child] = b;
        continue;
      }
      if (st.display == html::Display::Contents) {
        cursor_y = layout_subtree_estimate(child, parent_x, cursor_y, avail_w, styles, boxes);
        continue;
      }
      const bool inline_box = st.display == html::Display::Inline ||
                              st.display == html::Display::InlineBlock ||
                              st.display == html::Display::InlineFlex ||
                              st.display == html::Display::InlineGrid ||
                              st.display == html::Display::TableCell;
      if (inline_box) {
        const int text_w = estimate_text_width(child);
        int w = st.width >= 0 ? st.width : std::max(1, text_w + st.padding_left + st.padding_right);
        if (avail_w > 0 && w > avail_w) w = avail_w;
        if (w < 1) w = 1;
        const int h = std::max(1, st.height >= 0 ? st.height : 1);
        const int bx = inline_x + st.margin_left;
        b.x = bx;
        b.y = cursor_y;
        b.w = w;
        b.h = h;
        b.present = true;
        b.scroll_w = w;
        b.scroll_h = h;
        boxes[child] = b;
        inline_x = bx + w + st.margin_right;
       } else {
        int w = st.width >= 0 ? st.width : std::max(1, avail_w - st.margin_left - st.margin_right);
        if (avail_w > 0 && w > avail_w) w = avail_w;
        if (w < 1) w = 1;
        int bx = parent_x + st.margin_left;
        int by = cursor_y + st.margin_before;
        if (st.position == html::Position::Fixed) {
          if (st.has_left) bx = std::max(0, st.left);
          if (st.has_top) by = std::max(0, st.top);
        }
        const int inner_x = bx + st.padding_left;
        const int inner_y = by + st.padding_top;
        const int inner_w = std::max(1, w - st.padding_left - st.padding_right);
        const int children_bottom = layout_subtree_estimate(child, inner_x, inner_y, inner_w, styles, boxes);
        const int content_h = std::max(1, children_bottom - inner_y);
        const int h = st.height >= 0 ? st.height : std::max(1, content_h + st.padding_top + st.padding_bottom);
        b.x = bx;
        b.y = by;
        b.w = w;
        b.h = std::max(1, h);
        b.present = true;
        b.fixed = st.position == html::Position::Fixed;
        b.scroll_container = st.overflow_x != html::Overflow::Visible || st.overflow_y != html::Overflow::Visible;
        b.scroll_w = std::max(b.w, estimate_text_width(child) + st.padding_left + st.padding_right);
        b.scroll_h = std::max(b.h, content_h + st.padding_top + st.padding_bottom);
        boxes[child] = b;
        cursor_y = by + b.h + st.margin_after;
      }
    }
    return cursor_y;
  }

  std::map<const html::Node*, EstBox> compute_layout_boxes() {
    html::StyleSheet sheet;
    const html::MediaContext media = media_from_environment(viewport_width_, viewport_height_);
    const std::string base = html::document_base_url(*doc_, url_);
    html::collect_style_sheets(*doc_, sheet, media, base, &external_css_, &link_css_overrides_);
    for (const auto& kv : registered_props_) sheet.register_property(kv.second);
    html::MatchState state;
    state.document_url = url_;
    std::map<const html::Node*, html::ComputedStyle> styles;
    const html::ComputedStyle root = html::root_style();
    collect_element_styles(doc_->root.get(), root, sheet, state, styles);
    std::map<const html::Node*, EstBox> boxes;
    layout_subtree_estimate(doc_->root.get(), 0, 0, std::max(1, viewport_width_), styles, boxes);
    return boxes;
  }

  // Real layout boxes from the shared layout engine, cached per revision,
  // viewport and scroll state. Falls back to the DOM estimate for elements
  // that do not create a block box (for example inline spans).
  bool metrics_valid_ = false;
  uint64_t metrics_rev_ = 0;
  int metrics_vw_ = -1;
  int metrics_vh_ = -1;
  int metrics_epoch_ = -1;
  std::map<const html::Node*, html::BoxInfo> metric_boxes_;

  void ensure_layout_boxes() {
    if (metrics_valid_ && metrics_rev_ == revision_ && metrics_vw_ == viewport_width_ &&
        metrics_vh_ == viewport_height_ && metrics_epoch_ == scroll_epoch_) {
      return;
    }
    html::PageState ps;
    ps.runtime_motion_paths = true;
    for (const auto& kv : scroll_offsets_px_) {
      html::Node* n = node_of(kv.first);
      if (n == nullptr) continue;
      ps.scroll_offsets[n] = {std::max(0, kv.second.first) / 8, std::max(0, kv.second.second) / 18};
    }
    const std::map<const html::Node*, std::string>* node_sheets =
        link_css_overrides_.empty() ? nullptr : &link_css_overrides_;
    html::RenderedPage page = html::layout_document(
        *doc_, ps, url_, std::max(1, viewport_width_), nullptr, {}, &external_css_,
        std::max(1, viewport_height_), node_sheets, std::max(0, scroll_y_px_) / 18);
    metric_boxes_.clear();
    for (const html::BoxInfo& b : page.boxes) {
      if (b.node != nullptr) metric_boxes_[b.node] = b;
    }
    metrics_valid_ = true;
    metrics_rev_ = revision_;
    metrics_vw_ = viewport_width_;
    metrics_vh_ = viewport_height_;
    metrics_epoch_ = scroll_epoch_;
  }

  void invoke_link_loaded(const std::string& href, bool ok) {
    js::Value fn;
    if (!rt_.get_property(rt_.global_object(), "__btui_link_loaded", fn) ||
        !rt_.is_callable_value(fn)) {
      return;
    }
    js::Value out;
    std::string derr;
    if (!rt_.invoke(fn, rt_.global_object(),
                    {js::Value::string_utf8(href), js::Value::boolean(ok)}, out, derr) &&
        !derr.empty()) {
      errors_.push_back(derr);
    }
    js::Value ignored;
    std::string merr;
    if (!rt_.drain_microtasks(merr) && !merr.empty()) errors_.push_back(merr);
    (void)ignored;
  }

  // ---------------------------------------------------------- ownership
  std::unique_ptr<html::Node> take_node(html::Node* n) {
    if (n == nullptr) return nullptr;
    scripts_dirty_ = true;
    if (n->parent != nullptr) {
      html::Node* p = n->parent;
      for (auto it = p->children.begin(); it != p->children.end(); ++it) {
        if (it->get() == n) {
          std::unique_ptr<html::Node> up = std::move(*it);
          p->children.erase(it);
          n->parent = nullptr;
          return up;
        }
      }
      return nullptr;
    }
    auto it = detached_.find(n);
    if (it != detached_.end()) {
      std::unique_ptr<html::Node> up = std::move(it->second);
      detached_.erase(it);
      n->parent = nullptr;
      return up;
    }
    return nullptr;
  }

  void keep_detached(std::unique_ptr<html::Node> up) {
    if (!up) return;
    html::Node* raw = up.get();
    up->parent = nullptr;
    detached_[raw] = std::move(up);
  }

  void keep_subtree_scripts_handled(html::Node* root) {
    if (root == nullptr) return;
    std::vector<html::Node*> stack;
    stack.push_back(root);
    while (!stack.empty()) {
      html::Node* cur = stack.back();
      stack.pop_back();
      if (cur->is_html("script")) executed_scripts_.insert(cur);
      for (auto& c : cur->children) {
        if (c) stack.push_back(c.get());
      }
    }
  }

  bool contains_node(const html::Node* ancestor, const html::Node* n) const {
    for (const html::Node* cur = n; cur != nullptr; cur = cur->parent) {
      if (cur == ancestor) return true;
    }
    return false;
  }

  bool is_connected(const html::Node* n) const {
    return doc_ && doc_->root && contains_node(doc_->root.get(), n);
  }

  size_t index_in_parent(html::Node* parent, html::Node* child) const {
    for (size_t i = 0; i < parent->children.size(); ++i) {
      if (parent->children[i].get() == child) return i;
    }
    return parent->children.size();
  }

  // Inserts an owned node at index; DocumentFragments insert their children.
  void insert_owned_at(html::Node* parent, std::unique_ptr<html::Node> up, size_t index) {
    if (!up || !parent) return;
    scripts_dirty_ = true;
    if (index > parent->children.size()) index = parent->children.size();
    if (up->type == html::NodeType::Fragment) {
      html::Node* frag_raw = up.get();
      std::vector<std::unique_ptr<html::Node>> kids = std::move(up->children);
      up->children.clear();
      detached_[frag_raw] = std::move(up);
      for (auto& k : kids) {
        if (!k) continue;
        k->parent = parent;
        parent->children.insert(parent->children.begin() + static_cast<std::ptrdiff_t>(index), std::move(k));
        ++index;
      }
      return;
    }
    up->parent = parent;
    parent->children.insert(parent->children.begin() + static_cast<std::ptrdiff_t>(index), std::move(up));
  }

  bool move_into(html::Node* parent, html::Node* child, html::Node* ref, std::string& err) {
    if (parent == nullptr || child == nullptr) {
      err = "HierarchyRequestError: invalid node";
      return false;
    }
    if (ref != nullptr && ref != child && ref->parent != parent) {
      err = "NotFoundError: reference node is not a child";
      return false;
    }
    if (child == parent || contains_node(child, parent)) {
      err = "HierarchyRequestError: the new child is an ancestor of the parent";
      return false;
    }
    if (child == ref) return true;
    if (child->type == html::NodeType::Fragment && child->parent != nullptr &&
        child->parent->is_html("template") && child->parent->content() == child) {
      size_t idx = parent->children.size();
      if (ref != nullptr) idx = index_in_parent(parent, ref);
      std::vector<std::unique_ptr<html::Node>> kids = std::move(child->children);
      child->children.clear();
      for (auto& k : kids) {
        if (!k) continue;
        k->parent = parent;
        parent->children.insert(parent->children.begin() + static_cast<std::ptrdiff_t>(idx), std::move(k));
        ++idx;
      }
      scripts_dirty_ = true;
      ++revision_;
      return true;
    }
    std::unique_ptr<html::Node> up = take_node(child);
    if (!up) {
      err = "HierarchyRequestError: node is not owned by the document";
      return false;
    }
    size_t idx = parent->children.size();
    if (ref != nullptr) idx = index_in_parent(parent, ref);
    insert_owned_at(parent, std::move(up), idx);
    ++revision_;
    return true;
  }

  void detach_children_into_pool(html::Node* parent) {
    if (parent == nullptr) return;
    scripts_dirty_ = true;
    std::vector<std::unique_ptr<html::Node>> kids = std::move(parent->children);
    parent->children.clear();
    for (auto& k : kids) {
      if (k) keep_detached(std::move(k));
    }
  }

  html::Node* template_content_target(html::Node* n) {
    if (n && n->is_html("template")) {
      if (html::Node* c = n->content()) return c;
    }
    return n;
  }

  // ---------------------------------------------------------- parsing html
  std::vector<std::unique_ptr<html::Node>> parse_fragment_nodes(std::string_view html,
                                                                std::string_view context_tag,
                                                                html::Namespace context_ns) {
    html::ParseOptions opts;
    opts.scripting = true;
    html::ParseResult res = html::parse_fragment(std::string(html), context_tag, context_ns, opts);
    std::vector<std::unique_ptr<html::Node>> out;
    if (!res.doc.root) return out;
    html::Node* container = nullptr;
    for (auto& c : res.doc.root->children) {
      if (c && c->is_element()) {
        container = c.get();
        break;
      }
    }
    if (!container) return out;
    out = std::move(container->children);
    container->children.clear();
    for (auto& k : out) {
      if (k) k->parent = nullptr;
    }
    return out;
  }

  void replace_children_with(html::Node* target, std::vector<std::unique_ptr<html::Node>> nodes) {
    scripts_dirty_ = true;
    detach_children_into_pool(target);
    for (auto& up : nodes) {
      if (!up) continue;
      html::Node* raw = up.get();
      if (raw->type == html::NodeType::Fragment) {
        insert_owned_at(target, std::move(up), target->children.size());
      } else {
        raw->parent = target;
        target->children.push_back(std::move(up));
      }
    }
  }

  // -------------------------------------------------------------- strings
  bool value_to_string(const js::Value& v, std::string& out, std::string& err) {
    out.clear();
    if (v.is_string()) {
      out = v.to_utf8();
      return true;
    }
    if (v.is_number()) {
      return rt_.to_string(v, out, err);
    }
    if (v.is_boolean()) {
      out = v.boolean() ? "true" : "false";
      return true;
    }
    if (v.is_null()) {
      out = "null";
      return true;
    }
    if (v.is_undefined()) {
      out = "undefined";
      return true;
    }
    return rt_.to_string(v, out, err);
  }

  bool arg_string(const std::vector<js::Value>& a, size_t i, std::string& out, std::string& err) {
    if (i >= a.size() || a[i].is_undefined() || a[i].is_null()) {
      out.clear();
      return true;
    }
    return value_to_string(a[i], out, err);
  }

  bool arg_number(const std::vector<js::Value>& a, size_t i, double& out, std::string& err) {
    out = 0.0;
    if (i >= a.size() || a[i].is_undefined() || a[i].is_null()) return true;
    if (a[i].is_number()) {
      out = a[i].number();
      return true;
    }
    if (a[i].is_boolean()) {
      out = a[i].boolean() ? 1.0 : 0.0;
      return true;
    }
    if (a[i].is_string()) {
      return rt_.to_number(a[i], out, err);
    }
    return rt_.to_number(a[i], out, err);
  }

  bool arg_bool(const std::vector<js::Value>& a, size_t i, bool def) {
    if (i >= a.size()) return def;
    bool out = false;
    if (!rt_.to_boolean(a[i], out)) return def;
    return out;
  }

  html::Node* need_node(const std::vector<js::Value>& a, size_t i, std::string& err) {
    double num = 0.0;
    if (!arg_number(a, i, num, err)) return nullptr;
    html::Node* n = node_of(static_cast<int>(num));
    if (!n) err = "NotFoundError: no such node";
    return n;
  }

  js::Value ids_value(const std::vector<int>& ids) {
    std::vector<js::Value> vals;
    vals.reserve(ids.size());
    for (int id : ids) vals.push_back(js::Value::number(static_cast<double>(id)));
    return rt_.make_array(std::move(vals));
  }

  js::Value strings_value(const std::vector<std::string>& strs) {
    std::vector<js::Value> vals;
    vals.reserve(strs.size());
    for (const std::string& s : strs) vals.push_back(js::Value::string_utf8(s));
    return rt_.make_array(std::move(vals));
  }

  // ------------------------------------------------------------ url helpers
  std::string resolve_url_str(std::string_view input, const std::string& base_override = {}) {
    net::Url base;
    bool have_base = false;
    if (!base_override.empty()) {
      if (auto parsed_base = net::parse_url(base_override)) {
        base = *parsed_base;
        have_base = true;
      }
    } else if (doc_ && doc_->root) {
      if (auto parsed_base = net::parse_url(html::document_base_url(*doc_, url_))) {
        base = *parsed_base;
        have_base = true;
      }
    }
    if (!have_base && base_ok_) {
      base = base_;
      have_base = true;
    }
    auto pu = net::parse_url(input, have_base ? &base : nullptr);
    if (!pu) return {};
    return pu->serialize();
  }

  std::string element_url(const html::Node* n) {
    if (n == nullptr) return {};
    const std::string* href = n->attr("href");
    if (href == nullptr || trim_ws(*href).empty()) return {};
    // Resolve against the document base URL (honours <base href>).
    const std::string base_str = html::document_base_url(*doc_, url_);
    if (auto base = net::parse_url(base_str)) {
      if (auto pu = net::parse_url(*href, &*base)) return pu->serialize();
    }
    return resolve_url_str(*href);
  }

  // --------------------------------------------------------------- scripts
  void execute_script(std::string_view source, const std::string& filename) {
    if (source.empty()) return;
    js::Value result;
    std::string err;
    if (!rt_.eval(source, filename, result, err)) {
      errors_.push_back("[" + filename + "] " + err);
    }
  }

  std::shared_ptr<AsyncJob> start_script_job(const std::string& resolved, bool cors_mode) {
    auto job = std::make_shared<AsyncJob>();
    net::Url base_copy = base_;
    const bool base_ok = base_ok_;
    std::thread([job, resolved, cors_mode, base_copy, base_ok]() {
      if (cors_mode) {
        net::FetchRequest req;
        auto pu = net::parse_url(resolved);
        if (pu) {
          req.url = *pu;
          req.method = "GET";
          req.mode = net::CorsMode::Cors;
          req.credentials = net::CredentialsMode::SameOrigin;
          net::Url doc_url = base_ok ? base_copy : *pu;
          net::FetchResponse resp = net::perform_fetch(req, doc_url);
          std::lock_guard<std::mutex> lk(job->mu);
          if (resp.ok) {
            job->script_ok = true;
            job->script_body = std::move(resp.body);
          } else {
            job->script_ok = false;
            job->script_error = resp.error.empty() ? std::string("Failed to fetch script") : resp.error;
          }
          job->done = true;
          return;
        }
      }
      net::RequestOptions ro;
      ro.method = "GET";
      ro.follow_redirects = true;
      ro.max_body_bytes = 16u * 1024u * 1024u;
      net::HttpClient client;
      auto sorted_url = net::parse_url(resolved);
      if (!sorted_url) {
        std::lock_guard<std::mutex> lk(job->mu);
        job->script_ok = false;
        job->script_error = "Invalid script URL";
        job->done = true;
        return;
      }
      auto res = client.fetch(*sorted_url, ro);
      std::lock_guard<std::mutex> lk(job->mu);
      if (res) {
        job->script_ok = true;
        job->script_body = res->body;
      } else {
        job->script_ok = false;
        job->script_error = res.error().message.empty() ? std::string("Failed to load script")
                                                        : res.error().message;
      }
      job->done = true;
    }).detach();
    return job;
  }

  std::vector<html::Node*> collect_scripts() {
    std::vector<html::Node*> out;
    if (!doc_ || !doc_->root) return out;
    std::vector<html::Node*> stack;
    stack.push_back(doc_->root.get());
    while (!stack.empty()) {
      html::Node* cur = stack.back();
      stack.pop_back();
      if (cur->is_html("script")) out.push_back(cur);
      for (auto it = cur->children.rbegin(); it != cur->children.rend(); ++it) {
        if (*it) stack.push_back(it->get());
      }
    }
    return out;
  }

  static bool is_js_type(const std::string& type) {
    std::string t = lower_ascii(trim_ws(type));
    const size_t semi = t.find(';');
    if (semi != std::string::npos) t = trim_ws(t.substr(0, semi));
    if (t.empty()) return true;
    static const char* const kTypes[] = {"text/javascript", "application/javascript", "application/ecmascript",
                                         "text/ecmascript", "text/jscript", "text/livescript"};
    for (const char* k : kTypes) {
      if (t == k) return true;
    }
    return false;
  }

  // Returns false when an external script fetch is still pending. External
  // scripts are fetched in parallel (up to a small cap) and executed in
  // document order once their bytes have arrived.
  bool advance_scripts(Clock::time_point deadline, bool& did_work) {
    if (!scripts_dirty_ && script_jobs_.empty()) return true;
    scripts_dirty_ = false;
    std::vector<html::Node*> scripts = collect_scripts();
    constexpr size_t kMaxScriptFetches = 16;
    for (html::Node* s : scripts) {
      if (executed_scripts_.count(s)) continue;
      if (!is_connected(s)) {
        if (script_jobs_.erase(s)) executed_scripts_.insert(s);
        continue;
      }
      std::string type;
      if (const std::string* t = s->attr("type")) type = lower_ascii(trim_ws(*t));
      if (!is_js_type(type)) continue;
      const std::string* src_attr = s->attr("src");
      if (src_attr == nullptr || trim_ws(*src_attr).empty()) continue;
      if (script_jobs_.count(s)) continue;
      if (script_jobs_.size() >= kMaxScriptFetches) break;
      const std::string resolved = resolve_url_str(*src_attr);
      if (resolved.empty()) continue;
      const bool cors = s->has_attr("crossorigin");
      script_jobs_[s] = start_script_job(resolved, cors);
    }
    for (html::Node* s : scripts) {
      if (executed_scripts_.count(s)) continue;
      if (!is_connected(s)) {
        executed_scripts_.insert(s);
        continue;
      }
      std::string type;
      if (const std::string* t = s->attr("type")) type = lower_ascii(trim_ws(*t));
      if (!is_js_type(type)) {
        executed_scripts_.insert(s);
        continue;
      }
      const std::string* src_attr = s->attr("src");
      if (src_attr != nullptr && !trim_ws(*src_attr).empty()) {
        if (did_work && Clock::now() >= deadline) {
          scripts_dirty_ = true;
          return false;
        }
        const std::string resolved = resolve_url_str(*src_attr);
        if (resolved.empty()) {
          executed_scripts_.insert(s);
          errors_.push_back("Failed to load script: invalid URL " + *src_attr);
          continue;
        }
        auto jt = script_jobs_.find(s);
        if (jt == script_jobs_.end()) {
          // More external scripts than the prefetch cap: fetch the next batch
          // on the following tick instead of skipping this script.
          scripts_dirty_ = true;
          return false;
        }
        auto job = jt->second;
        std::string body;
        bool ok = false;
        std::string serr;
        {
          std::lock_guard<std::mutex> lk(job->mu);
          if (!job->done) return false;
          ok = job->script_ok;
          body = std::move(job->script_body);
          serr = job->script_error;
        }
        script_jobs_.erase(jt);
        executed_scripts_.insert(s);
        if (!ok) {
          errors_.push_back("Failed to load script " + resolved + ": " + serr);
          continue;
        }
        html::Node* previous_script = current_script_;
        current_script_ = s;
        did_work = true;
        execute_script(body, resolved);
        current_script_ = previous_script;
        continue;
      }
      if (did_work && Clock::now() >= deadline) {
        scripts_dirty_ = true;
        return false;
      }
      executed_scripts_.insert(s);
      const std::string code = text_content(s);
      html::Node* previous_script = current_script_;
      current_script_ = s;
      did_work = true;
      execute_script(code, url_);
      current_script_ = previous_script;
    }
    return script_jobs_.empty();
  }

  // ------------------------------------------------------------ text/html
  std::string text_content(const html::Node* n) const {
    if (n == nullptr) return {};
    if (n->type == html::NodeType::Text || n->type == html::NodeType::Comment) return n->text;
    if (n->type == html::NodeType::Doctype) return {};
    std::string out;
    std::vector<const html::Node*> stack;
    for (auto it = n->children.rbegin(); it != n->children.rend(); ++it) {
      if (*it) stack.push_back(it->get());
    }
    while (!stack.empty()) {
      const html::Node* cur = stack.back();
      stack.pop_back();
      if (cur->type == html::NodeType::Text) {
        out += cur->text;
      } else {
        for (auto it = cur->children.rbegin(); it != cur->children.rend(); ++it) {
          if (*it) stack.push_back(it->get());
        }
      }
    }
    return out;
  }

  void set_text_content(html::Node* n, const std::string& text) {
    if (n == nullptr) return;
    if (n->type == html::NodeType::Text || n->type == html::NodeType::Comment) {
      n->text = text;
      scripts_dirty_ = true;
      ++revision_;
      return;
    }
    if (n->type == html::NodeType::Element || n->type == html::NodeType::Fragment) {
      html::Node* target = template_content_target(n);
      detach_children_into_pool(target);
      if (!text.empty()) {
        auto t = html::make_text(text);
        t->parent = target;
        target->children.push_back(std::move(t));
      }
      scripts_dirty_ = true;
      ++revision_;
    }
  }

  void set_inner_html(html::Node* n, const std::string& html) {
    if (n == nullptr) return;
    if (n->type != html::NodeType::Element && n->type != html::NodeType::Fragment) return;
    html::Node* target = template_content_target(n);
    std::string_view ctx_tag = "body";
    html::Namespace ctx_ns = html::Namespace::Html;
    if (n->type == html::NodeType::Element) {
      ctx_tag = n->name;
      ctx_ns = n->ns;
    }
    auto nodes = parse_fragment_nodes(html, ctx_tag, ctx_ns);
    replace_children_with(target, std::move(nodes));
    for (auto& k : target->children) {
      if (k) keep_subtree_scripts_handled(k.get());
    }
    ++revision_;
  }

  void set_outer_html(html::Node* n, const std::string& html) {
    if (n == nullptr || n->type != html::NodeType::Element) return;
    html::Node* parent = n->parent;
    if (parent == nullptr) return;
    std::string_view ctx_tag = "body";
    html::Namespace ctx_ns = html::Namespace::Html;
    if (parent->type == html::NodeType::Element) {
      ctx_tag = parent->name;
      ctx_ns = parent->ns;
    }
    auto nodes = parse_fragment_nodes(html, ctx_tag, ctx_ns);
    const size_t idx = index_in_parent(parent, n);
    std::unique_ptr<html::Node> old = take_node(n);
    keep_detached(std::move(old));
    size_t at = idx;
    for (auto& up : nodes) {
      if (!up) continue;
      const size_t before = parent->children.size();
      insert_owned_at(parent, std::move(up), at);
      at += parent->children.size() - before;
    }
    for (auto& k : parent->children) {
      if (k) keep_subtree_scripts_handled(k.get());
    }
    ++revision_;
  }

  void insert_adjacent_html(html::Node* n, const std::string& position, const std::string& html) {
    if (n == nullptr || n->type != html::NodeType::Element) return;
    html::Node* parent = n->parent;
    if (position == "beforebegin" || position == "afterend") {
      if (parent == nullptr) return;
      std::string_view ctx_tag = "body";
      html::Namespace ctx_ns = html::Namespace::Html;
      if (parent->type == html::NodeType::Element) {
        ctx_tag = parent->name;
        ctx_ns = parent->ns;
      }
      auto nodes = parse_fragment_nodes(html, ctx_tag, ctx_ns);
      size_t at = position == "beforebegin" ? index_in_parent(parent, n) : index_in_parent(parent, n) + 1;
      for (auto& up : nodes) {
        if (!up) continue;
        const size_t before = parent->children.size();
        insert_owned_at(parent, std::move(up), at);
        at += parent->children.size() - before;
      }
      for (auto& k : parent->children) {
        if (k) keep_subtree_scripts_handled(k.get());
      }
      ++revision_;
      return;
    }
    if (position == "afterbegin" || position == "beforeend") {
      auto nodes = parse_fragment_nodes(html, n->name, n->ns);
      size_t at = position == "afterbegin" ? 0 : n->children.size();
      for (auto& up : nodes) {
        if (!up) continue;
        const size_t before = n->children.size();
        insert_owned_at(n, std::move(up), at);
        at += n->children.size() - before;
      }
      for (auto& k : n->children) {
        if (k) keep_subtree_scripts_handled(k.get());
      }
      ++revision_;
    }
  }

  // ------------------------------------------------------------- selectors
  bool parse_selector(std::string_view sel, html::SelectorList& list, std::string& err) {
    if (!html::detail::parse_selector_list(sel, false, false, list)) {
      err = "SyntaxError: '" + std::string(sel) + "' is not a valid selector";
      return false;
    }
    return true;
  }

  template <typename Fn>
  void walk_descendants(html::Node* root, Fn&& fn) {
    if (root == nullptr) return;
    std::vector<html::Node*> stack;
    for (auto it = root->children.rbegin(); it != root->children.rend(); ++it) {
      if (*it) stack.push_back(it->get());
    }
    while (!stack.empty()) {
      html::Node* cur = stack.back();
      stack.pop_back();
      if (cur->is_element()) {
        if (fn(cur)) return;
      }
      for (auto it = cur->children.rbegin(); it != cur->children.rend(); ++it) {
        if (*it) stack.push_back(it->get());
      }
    }
  }

  // ------------------------------------------------------------ async fetch
  struct RequestParts {
    net::FetchRequest req;
    bool ok = true;
    std::string error;
  };

  RequestParts parse_fetch_args(const std::vector<js::Value>& a, size_t start) {
    RequestParts parts;
    std::string err;
    std::string url_s, method, body_s, mode, creds, redirect;
    if (!arg_string(a, start, url_s, err) || !arg_string(a, start + 1, method, err) ||
        !arg_string(a, start + 3, body_s, err) || !arg_string(a, start + 4, mode, err) ||
        !arg_string(a, start + 5, creds, err) || !arg_string(a, start + 6, redirect, err)) {
      parts.ok = false;
      parts.error = err.empty() ? std::string("Failed to fetch") : err;
      return parts;
    }
    if (method.empty()) method = "GET";
    auto pu = net::parse_url(url_s);
    if (!pu || !pu->is_http()) {
      parts.ok = false;
      parts.error = "Failed to parse URL from " + url_s;
      return parts;
    }
    parts.req.url = *pu;
    parts.req.method = method;
    if (mode == "no-cors") parts.req.mode = net::CorsMode::NoCors;
    else if (mode == "same-origin") parts.req.mode = net::CorsMode::SameOrigin;
    else parts.req.mode = net::CorsMode::Cors;
    if (creds == "include") parts.req.credentials = net::CredentialsMode::Include;
    else if (creds == "omit") parts.req.credentials = net::CredentialsMode::Omit;
    else parts.req.credentials = net::CredentialsMode::SameOrigin;
    if (redirect == "manual") parts.req.redirect = net::RedirectMode::Manual;
    else if (redirect == "error") parts.req.redirect = net::RedirectMode::Error;
    else parts.req.redirect = net::RedirectMode::Follow;

    // Headers array of [name, value] pairs.
    if (start + 2 < a.size() && a[start + 2].is_object()) {
      const js::Value& harr = a[start + 2];
      js::Value lenv;
      double len = 0.0;
      if (rt_.get_property(harr, "length", lenv) && rt_.to_number(lenv, len, err)) {
        const int n = static_cast<int>(len);
        for (int i = 0; i < n; ++i) {
          js::Value pair;
          if (!rt_.get_element(harr, static_cast<uint32_t>(i), pair)) continue;
          js::Value nv, vv;
          if (!rt_.get_element(pair, 0, nv) || !rt_.get_element(pair, 1, vv)) continue;
          std::string ns, vs;
          if (!value_to_string(nv, ns, err) || !value_to_string(vv, vs, err)) continue;
          parts.req.headers.push_back(net::FetchHeader{ns, vs});
        }
      }
    }
    if (start + 3 < a.size() && !a[start + 3].is_null() && !a[start + 3].is_undefined()) {
      parts.req.has_body = true;
      parts.req.body = body_s;
    }
    return parts;
  }

  int start_fetch_job(const net::FetchRequest& req) {
    auto job = std::make_shared<AsyncJob>();
    net::Url base_copy = base_;
    const bool base_ok = base_ok_;
    std::thread([job, req, base_copy, base_ok]() {
      net::Url doc_url = base_ok ? base_copy : req.url;
      net::FetchResponse resp = net::perform_fetch(req, doc_url);
      std::lock_guard<std::mutex> lk(job->mu);
      job->response = std::move(resp);
      job->done = true;
    }).detach();
    PendingRequest pr;
    pr.id = next_request_id_++;
    pr.job = job;
    requests_.push_back(pr);
    return pr.id;
  }

  js::Value build_result(const net::FetchResponse& r) {
    js::Value obj = rt_.make_object();
    if (!r.ok) {
      rt_.define_property(obj, "error", js::Value::string_utf8(r.error.empty() ? "Failed to fetch" : r.error));
      return obj;
    }
    rt_.define_property(obj, "error", js::Value::null());
    rt_.define_property(obj, "opaque", js::Value::boolean(r.opaque));
    rt_.define_property(obj, "opaqueRedirect", js::Value::boolean(r.opaque_redirect));
    rt_.define_property(obj, "redirected", js::Value::boolean(r.redirected));
    rt_.define_property(obj, "status", js::Value::number(static_cast<double>(r.status)));
    rt_.define_property(obj, "statusText", js::Value::string_utf8(r.status_text));
    rt_.define_property(obj, "url", js::Value::string_utf8(r.url.serialize()));
    std::vector<js::Value> pairs;
    pairs.reserve(r.headers.size());
    if (!r.opaque) {
      for (const auto& h : r.headers) {
        pairs.push_back(rt_.make_array({js::Value::string_utf8(h.name), js::Value::string_utf8(h.value)}));
      }
    }
    rt_.define_property(obj, "headers", rt_.make_array(std::move(pairs)));
    rt_.define_property(obj, "body", r.opaque ? js::Value::string_utf8("") : js::Value::string_utf8(r.body));
    return obj;
  }

  void deliver_requests() {
    struct Ready {
      int id = 0;
      net::FetchResponse resp;
    };
    std::vector<Ready> ready;
    std::vector<PendingRequest> remaining;
    remaining.reserve(requests_.size());
    for (PendingRequest& pr : requests_) {
      if (!pr.job) continue;
      net::FetchResponse resp;
      bool done = false;
      {
        std::lock_guard<std::mutex> lk(pr.job->mu);
        done = pr.job->done;
        if (done) resp = std::move(pr.job->response);
      }
      if (!done) {
        remaining.push_back(std::move(pr));
      } else {
        ready.push_back(Ready{pr.id, std::move(resp)});
      }
    }
    requests_.swap(remaining);
    if (ready.empty()) return;
    js::Value fn;
    if (!rt_.get_property(rt_.global_object(), "__btui_request_done", fn) ||
        !rt_.is_callable_value(fn)) {
      return;
    }
    // Callbacks may call fetch()/XHR and mutate requests_; the completed
    // entries are removed above so iteration cannot be invalidated.
    for (Ready& r : ready) {
      js::Value result = build_result(r.resp);
      js::Value out;
      std::string derr;
      if (!rt_.invoke(fn, rt_.global_object(),
                      {js::Value::number(static_cast<double>(r.id)), result}, out, derr)) {
        errors_.push_back(derr);
      }
    }
  }

  // --------------------------------------------------------------- events
  bool fire_event_id(int id, const std::string& type, bool bubbles, bool cancelable) {
    js::Value fn;
    if (!rt_.get_property(rt_.global_object(), "__btui_fire_event", fn) ||
        !rt_.is_callable_value(fn)) {
      return true;
    }
    js::Value out;
    std::string err;
    if (!rt_.invoke(fn, rt_.global_object(),
                    {js::Value::number(static_cast<double>(id)), js::Value::string_utf8(type),
                     js::Value::boolean(bubbles), js::Value::boolean(cancelable)},
                    out, err)) {
      errors_.push_back(err);
      return true;
    }
    bool not_canceled = true;
    if (out.is_boolean()) not_canceled = out.boolean();
    else rt_.to_boolean(out, not_canceled);
    return not_canceled;
  }

  js::Value inline_handler(html::Node* n, const std::string& type) {
    const std::string attr_name = "on" + type;
    const std::string* src = n->attr(attr_name);
    if (src == nullptr || trim_ws(*src).empty()) return js::Value::null();
    auto& by_type = inline_cache_[n];
    auto it = by_type.find(type);
    if (it != by_type.end() && it->second.source == *src) return it->second.fn;
    const std::string code = "(function(event){\n" + *src + "\n})";
    js::Value fn;
    std::string err;
    if (!rt_.eval(code, "<inline " + attr_name + ">", fn, err) || !rt_.is_callable_value(fn)) {
      errors_.push_back(err.empty() ? "Failed to compile inline handler" : err);
      fn = js::Value::null();
    }
    InlineHandler ih;
    ih.source = *src;
    ih.fn = fn;
    by_type[type] = std::move(ih);
    return fn;
  }

  // --------------------------------------------------------------- timers
  void tick_timers(Clock::time_point deadline, bool& did_work) {
    const auto now = std::chrono::steady_clock::now();
    std::vector<int> due;
    for (auto& kv : timers_) {
      if (kv.second && kv.second->due <= now && !kv.second->cancelled) due.push_back(kv.first);
    }
    std::sort(due.begin(), due.end(), [this](int a, int b) {
      const auto& ta = timers_[a];
      const auto& tb = timers_[b];
      if (!ta || !tb) return a < b;
      if (ta->due != tb->due) return ta->due < tb->due;
      return a < b;
    });
    for (int id : due) {
      if (did_work && Clock::now() >= deadline) break;
      auto it = timers_.find(id);
      if (it == timers_.end()) continue;
      std::shared_ptr<Timer> t = it->second;
      if (t->cancelled) continue;
      if (t->repeating) {
        t->due = now + std::chrono::milliseconds(std::max(1, t->interval_ms));
      } else {
        timers_.erase(it);
      }
      did_work = true;
      js::Value out;
      std::string err;
      if (t->has_func) {
        if (!rt_.invoke(t->func, rt_.global_object(), t->args, out, err)) {
          errors_.push_back(err.empty() ? "Uncaught error in timer" : err);
        }
      } else if (!t->code.empty()) {
        if (!rt_.eval(t->code, "<timer>", out, err)) {
          errors_.push_back(err.empty() ? "Uncaught error in timer" : err);
        }
      }
      if (t->repeating && t->cancelled) timers_.erase(t->id);
    }
  }

  void invoke_css_sync(bool scroll_only = false) {
    const char* name = scroll_only ? "__btui_sync_scroll_animations" : "__btui_sync_css_animations";
    js::Value fn;
    if (rt_.get_property(rt_.global_object(), name, fn) && rt_.is_callable_value(fn)) {
      js::Value out;
      std::string err;
      if (!rt_.invoke(fn, rt_.global_object(), {}, out, err) && !err.empty()) errors_.push_back(err);
      scroll_sync_work_ = out.is_boolean() && out.boolean();
    }
    last_css_sync_scroll_ = scroll_epoch_;
    if (!scroll_only) {
      last_css_sync_rev_ = revision_;
      last_css_sync_vw_ = viewport_width_;
      last_css_sync_vh_ = viewport_height_;
    }
    last_css_scroll_tick_ = std::chrono::steady_clock::now();
  }
  bool css_sync_due() const {
    return revision_ != last_css_sync_rev_ || scroll_epoch_ != last_css_sync_scroll_ ||
           viewport_width_ != last_css_sync_vw_ || viewport_height_ != last_css_sync_vh_;
  }

  // Loads one @font-face descriptor into the layout font registry. Used by
  // the JS FontFace host operation and by the browser's lightweight CSS scan.
  js::Value load_font_descriptor(html::WebFontDescriptor desc, const std::string& base_override,
                                 bool bump_revision) {
    html::web_font_detail::normalize_descriptor(desc);
    const auto sources = html::web_font_detail::parse_sources(desc.src);
    std::string last_error = "NetworkError: No usable font source";
    for (const html::WebFontSource& src : sources) {
      if (src.local) {
        const std::string loc = net::lower_ascii(src.value);
        static const std::set<std::string> known = {"monospace", "serif", "sans-serif", "system-ui",
          "ui-monospace", "ui-serif", "ui-sans-serif", "courier", "courier new", "arial", "times", "georgia"};
        if (loc.empty() || known.count(loc) == 0) {
          last_error = "NetworkError: Local font is not available";
          continue;
        }
        const html::FontMetrics base = html::font_metrics_for_style({src.value}, 400, false);
        font_registry_.add_loaded(desc, base, "local(" + src.value + ")");
        if (bump_revision) ++revision_;
        return rt_.make_array({js::Value::number(1.0), js::Value::string_utf8("local(" + src.value + ")")});
      }
      const std::string resolved = resolve_url_str(src.value, base_override);
      if (resolved.empty()) {
        last_error = "SyntaxError: Invalid font URL";
        continue;
      }
      auto pu = net::parse_url(resolved);
      if (!pu) {
        last_error = "SyntaxError: Invalid font URL";
        continue;
      }
      const html::FontMetrics* base = font_registry_.cached_url(resolved);
      if (base == nullptr) {
        if (!pu->is_http()) {
          last_error = "NetworkError: Unsupported font URL scheme";
          continue;
        }
        net::FetchRequest req;
        req.url = *pu;
        req.mode = net::CorsMode::Cors;
        req.credentials = net::CredentialsMode::SameOrigin;
        req.connect_timeout_ms = 4000;
        req.idle_timeout_ms = 4000;
        req.total_timeout_ms = 6000;
        net::FetchResponse resp = net::perform_fetch(req, base_ok_ ? base_ : *pu);
        if (!resp.ok || resp.status < 200 || resp.status >= 300 || resp.body.empty()) {
          last_error = resp.ok ? "NetworkError: Font request failed" : (resp.error.empty() ? "NetworkError: Font request failed" : resp.error);
          continue;
        }
        html::FontMetrics parsed;
        if (!html::parse_sfnt_metrics(reinterpret_cast<const uint8_t*>(resp.body.data()), resp.body.size(), parsed)) {
          last_error = "SyntaxError: Unsupported font data";
          continue;
        }
        font_registry_.cache_url(resolved, parsed);
        base = font_registry_.cached_url(resolved);
      }
      if (base == nullptr) continue;
      font_registry_.add_loaded(desc, *base, resolved);
      if (bump_revision) ++revision_;
      return rt_.make_array({js::Value::number(1.0), js::Value::string_utf8(resolved)});
    }
    return rt_.make_array({js::Value::number(0.0), js::Value::string_utf8(last_error)});
  }

  // Parses @font-face rules directly from external CSS so scriptless pages
  // still get real font metrics without the JS CSSOM scanner walking every
  // rule of large stylesheets.
  void scan_css_font_faces(const std::string& css, const std::string& base_url) {
    auto lower_at = [](std::string_view text, size_t from) -> size_t {
      static constexpr std::string_view kNeedle = "@font-face";
      for (size_t i = from; i + kNeedle.size() <= text.size(); ++i) {
        bool ok = true;
        for (size_t k = 0; k < kNeedle.size(); ++k) {
          char c = text[i + k];
          if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
          if (c != kNeedle[k]) { ok = false; break; }
        }
        if (ok) return i;
      }
      return std::string::npos;
    };
    size_t pos = 0;
    while (true) {
      const size_t at = lower_at(css, pos);
      if (at == std::string::npos) break;
      const size_t open = css.find('{', at);
      if (open == std::string::npos) break;
      size_t close = open + 1;
      int depth = 1;
      char quote = 0;
      while (close < css.size() && depth > 0) {
        const char c = css[close];
        if (quote != 0) {
          if (c == '\\' && close + 1 < css.size()) { close += 2; continue; }
          if (c == quote) quote = 0;
        } else if (c == '"' || c == '\'') {
          quote = c;
        } else if (c == '{') {
          ++depth;
        } else if (c == '}') {
          --depth;
        }
        ++close;
      }
      if (depth != 0) break;
      const std::string_view body(css.data() + open + 1, close - open - 2);
      // Split declarations at top-level semicolons and fill the descriptor.
      std::string family, src, weight, style, stretch, unicode_range, display, size_adjust;
      std::string ascent, descent, line_gap;
      size_t start = 0;
      int paren = 0;
      quote = 0;
      for (size_t i = 0; i <= body.size(); ++i) {
        const char c = i < body.size() ? body[i] : ';';
        if (quote != 0) {
          if (c == '\\' && i + 1 < body.size()) { ++i; continue; }
          if (c == quote) quote = 0;
          continue;
        }
        if (c == '"' || c == '\'') { quote = c; continue; }
        if (c == '(') { ++paren; continue; }
        if (c == ')') { if (paren > 0) --paren; continue; }
        if (c != ';' || paren > 0) continue;
        std::string_view decl = body.substr(start, i - start);
        start = i + 1;
        const size_t colon = decl.find(':');
        if (colon == std::string_view::npos) continue;
        const std::string name = net::lower_ascii(net::trim_ws(decl.substr(0, colon)));
        std::string value = net::trim_ws(decl.substr(colon + 1));
        const size_t bang = value.rfind('!');
        if (bang != std::string::npos) {
          std::string imp = net::lower_ascii(net::trim_ws(std::string_view(value).substr(bang + 1)));
          if (imp == "important") value = net::trim_ws(std::string_view(value).substr(0, bang));
        }
        if (name == "font-family") family = html::web_font_detail::wf_arg_text(value);
        else if (name == "src") src = value;
        else if (name == "font-weight") weight = value;
        else if (name == "font-style") style = value;
        else if (name == "font-stretch") stretch = value;
        else if (name == "unicode-range") unicode_range = value;
        else if (name == "font-display") display = value;
        else if (name == "size-adjust") size_adjust = value;
        else if (name == "ascent-override") ascent = value;
        else if (name == "descent-override") descent = value;
        else if (name == "line-gap-override") line_gap = value;
      }
      pos = close;
      if (family.empty() || src.empty()) continue;
      html::WebFontDescriptor desc;
      desc.family = family;
      desc.src = src;
      desc.weight = weight.empty() ? "400" : weight;
      desc.style = style.empty() ? "normal" : style;
      desc.stretch = stretch.empty() ? "100%" : stretch;
      desc.unicode_range = unicode_range;
      desc.display = display.empty() ? "auto" : display;
      desc.size_adjust = size_adjust;
      desc.ascent_override = ascent;
      desc.descent_override = descent;
      desc.line_gap_override = line_gap;
      load_font_descriptor(std::move(desc), base_url, false);
    }
  }

  // Dispatches a link load/error event without invoking the default
  // __btui_link_loaded scanner. Used when no page script has run yet.
  void fire_link_event_direct(const std::string& href, bool ok) {
    if (!doc_ || !doc_->root) return;
    std::vector<html::Node*> stack;
    stack.push_back(doc_->root.get());
    const std::string event = ok ? "load" : "error";
    while (!stack.empty()) {
      html::Node* n = stack.back();
      stack.pop_back();
      if (n == nullptr) continue;
      if (n->type == html::NodeType::Element && n->is_html("link")) {
        const std::string* rel = n->attr("rel");
        bool stylesheet = false;
        if (rel != nullptr) {
          std::string r = net::lower_ascii(*rel);
          for (char& c : r) if (std::isspace(static_cast<unsigned char>(c))) c = ' ';
          stylesheet = (" " + r + " ").find(" stylesheet ") != std::string::npos;
        }
        const std::string* raw = n->attr("href");
        if (stylesheet && raw != nullptr) {
          const std::string raw_trim = net::trim_ws(*raw);
          const std::string resolved = resolve_url_str(raw_trim);
          if (resolved == href || raw_trim == href) {
            fire_event_id(id_of(n), event, false, false);
          }
        }
      }
      for (auto it = n->children.rbegin(); it != n->children.rend(); ++it) {
        if (*it) stack.push_back(it->get());
      }
    }
  }

  // ------------------------------------------------------------- host ops
  bool host_call(const std::vector<js::Value>& a, js::Value& result, std::string& err) {
    html::ScopedWebFontRegistry font_scope(&font_registry_);
    if (a.empty() || !a[0].is_string()) {
      err = "Bad host call";
      return false;
    }
    const std::string op = a[0].to_utf8();

    if (op == "media_query" || op == "css_supports") {
      std::string query;
      if (!arg_string(a, 1, query, err)) return false;
      html::MediaContext media = media_from_environment(viewport_width_, viewport_height_);
      const bool matches = op == "media_query" ? html::media_query_matches(query, media)
                                                 : html::detail::supports_condition_matches(query, media);
      result = js::Value::boolean(matches);
      return true;
    }

    if (op == "register_property") {
      std::string name, syntax;
      if (!arg_string(a, 1, name, err)) return false;
      if (!arg_string(a, 2, syntax, err)) return false;
      if (a.size() <= 3 || !a[3].is_boolean()) {
        err = "inherits must be a boolean";
        return false;
      }
      const bool inherits = a[3].boolean();
      bool has_initial = false;
      std::string initial;
      if (a.size() > 4 && a[4].is_string()) {
        initial = a[4].to_utf8();
        has_initial = true;
      }
      syntax = std::string(html::detail::trim_sv(syntax));
      if (has_initial) initial = std::string(html::detail::trim_sv(initial));
      bool valid_name = name.size() >= 3 && name[0] == '-' && name[1] == '-';
      if (valid_name) {
        for (size_t i = 2; i < name.size(); ++i) {
          if (!html::detail::is_ident_char(name[i])) { valid_name = false; break; }
        }
      }
      auto respond = [&](const char* text) {
        result = js::Value::string_utf8(text);
        return true;
      };
      if (!valid_name || syntax.empty()) return respond("invalid");
      if (!has_initial && syntax != "*") return respond("invalid");
      if (has_initial && !html::detail::property_value_accepts_syntax(syntax, initial)) return respond("invalid");
      html::PropertyRegistration reg;
      reg.name = html::detail::lower_str(name);
      reg.syntax = syntax;
      reg.inherits = inherits;
      if (has_initial) reg.initial_value = initial;
      const auto found = registered_props_.find(reg.name);
      if (found != registered_props_.end()) {
        return respond(found->second == reg ? "ok" : "conflict");
      }
      registered_props_[reg.name] = std::move(reg);
      return respond("ok");
    }

    if (op == "computed_style") {
      html::Node* target = need_node(a, 1, err);
      if (!target) return false;
      std::string pseudo;
      if (a.size() > 2 && !a[2].is_null() && !a[2].is_undefined()) pseudo = a[2].to_utf8();
      js::Value obj = rt_.make_object();
      if (!pseudo.empty() && pseudo != "::before" && pseudo != "::after" && pseudo != "::marker") { result = obj; return true; }
      html::MediaContext media = media_from_environment(viewport_width_, viewport_height_);
      html::StyleSheet sheet;
      const std::string base = html::document_base_url(*doc_, url_);
      html::collect_style_sheets(*doc_, sheet, media, base, &external_css_, &link_css_overrides_);
      for (const auto& kv : registered_props_) sheet.register_property(kv.second);
      std::vector<html::Node*> chain;
      for (html::Node* n = target; n; n = n->parent) if (n->type == html::NodeType::Element) chain.push_back(n);
      std::reverse(chain.begin(), chain.end());
      html::ComputedStyle parent = html::root_style();
      html::MatchState state;
      state.document_url = url_;
      for (html::Node* el : chain) {
        html::ComputedStyle st = html::ua_style(*el, parent);
        html::apply_presentational_hints(*el, st, viewport_width_, viewport_height_);
        html::CascadeContext ctx; ctx.parent = &parent; ctx.state = &state;
        ctx.percent_base_cols = ctx.viewport_cols = viewport_width_;
        ctx.percent_base_rows = ctx.viewport_rows = viewport_height_;
        std::vector<std::pair<uint32_t,uint32_t>> matched;
        sheet.matching_rules(*el, state, html::PseudoElement::None, matched);
        const std::string* inl = el->attr("style");
        sheet.apply_cascade(*el, st, ctx, inl ? *inl : std::string_view{}, &matched);
        if (el == target && !pseudo.empty()) {
          html::PseudoElement pe = pseudo == "::before" ? html::PseudoElement::Before : pseudo == "::after" ? html::PseudoElement::After : html::PseudoElement::Marker;
          std::vector<std::pair<uint32_t,uint32_t>> pm;
          sheet.matching_rules(*el, state, pe, pm);
          ctx.parent = &st;
          sheet.apply_pseudo(*el, st, pe, ctx, &pm);
        }
        parent = std::move(st);
      }
      const html::ComputedStyle& st = parent;
      auto put = [&](const char* k, std::string v) { rt_.define_property(obj, k, js::Value::string_utf8(v)); };
      auto color = [](term::Color c) -> std::string { if (c.v < 0) return "rgb(0, 0, 0)"; static const char* p[] = {"rgb(0,0,0)","rgb(128,0,0)","rgb(0,128,0)","rgb(128,128,0)","rgb(0,0,128)","rgb(128,0,128)","rgb(0,128,128)","rgb(192,192,192)"}; return p[c.v % 8]; };
      auto px = [](int v) { return std::to_string(v * 8) + "px"; };
      put("color", color(st.fg)); put("background-color", color(st.bg));
      static const char* displays[] = {"none","block","inline","inline-block","list-item","table","table-row-group","table-row","table-cell","table-caption","flex","inline-flex","grid","inline-grid","contents","flow-root"};
      put("display", displays[static_cast<int>(st.display)]);
      {
        auto track_str = [](const html::GridTrack& tr) -> std::string {
          auto num = [](double v) -> std::string {
            char buf[48];
            std::snprintf(buf, sizeof(buf), "%g", v);
            return buf;
          };
          switch (tr.kind) {
            case html::GridTrack::Kind::Auto: return "auto";
            case html::GridTrack::Kind::MinContent: return "min-content";
            case html::GridTrack::Kind::MaxContent: return "max-content";
            case html::GridTrack::Kind::FitContent: return "fit-content(" + num(tr.value) + "px)";
            case html::GridTrack::Kind::Fixed: return num(tr.value) + "px";
            case html::GridTrack::Kind::Percent: return num(tr.value) + "%";
            case html::GridTrack::Kind::Fraction: return num(tr.value) + "fr";
            case html::GridTrack::Kind::MinMax: {
              auto one = [&](html::GridTrack::Kind kind, double val) -> std::string {
                switch (kind) {
                  case html::GridTrack::Kind::Auto: return "auto";
                  case html::GridTrack::Kind::MinContent: return "min-content";
                  case html::GridTrack::Kind::MaxContent: return "max-content";
                  case html::GridTrack::Kind::Fixed: return num(val) + "px";
                  case html::GridTrack::Kind::Percent: return num(val) + "%";
                  case html::GridTrack::Kind::Fraction: return num(val) + "fr";
                  default: return "auto";
                }
              };
              return "minmax(" + one(tr.min_kind, tr.min_value) + ", " + one(tr.max_kind, tr.max_value) + ")";
            }
          }
          return "auto";
        };
        auto tpl_str = [&](const html::GridTemplate& tpl) -> std::string {
          if (tpl.subgrid) return "subgrid";
          if (tpl.none) return "none";
          std::string out;
          const size_t lines = std::max(tpl.line_names.size(), tpl.tracks.size() + 1);
          for (size_t li = 0; li < lines; ++li) {
            if (li < tpl.line_names.size() && !tpl.line_names[li].empty()) {
              if (!out.empty()) out += ' ';
              out += '[';
              for (size_t ni = 0; ni < tpl.line_names[li].size(); ++ni) {
                if (ni) out += ' ';
                out += tpl.line_names[li][ni];
              }
              out += ']';
            }
            if (li < tpl.tracks.size()) {
              if (!out.empty()) out += ' ';
              out += track_str(tpl.tracks[li]);
            }
          }
          return out.empty() ? std::string("none") : out;
        };
        auto line_str = [](const html::GridLine& gl) -> std::string {
          if (gl.kind == html::GridLine::Kind::Auto) return "auto";
          std::string out;
          if (gl.kind == html::GridLine::Kind::Span) out = "span ";
          if (!gl.name.empty()) out += gl.name;
          else out += std::to_string(gl.value);
          if (!gl.name.empty() && gl.occurrence != 1) out += ' ' + std::to_string(gl.occurrence);
          else if (gl.name.empty() && gl.kind == html::GridLine::Kind::Span && gl.value != 1) {
            // value already printed
          }
          return out;
        };
        put("grid-template-columns", tpl_str(st.grid_columns));
        put("grid-template-rows", tpl_str(st.grid_rows));
        put("grid-column-start", line_str(st.grid_column_start));
        put("grid-column-end", line_str(st.grid_column_end));
        put("grid-row-start", line_str(st.grid_row_start));
        put("grid-row-end", line_str(st.grid_row_end));
      }
      static const char* positions[] = {"static","relative","absolute","fixed","sticky"}; put("position", positions[static_cast<int>(st.position)]);
      put("top", st.has_top ? px(st.top) : "auto"); put("right", st.has_right ? px(st.right) : "auto"); put("bottom", st.has_bottom ? px(st.bottom) : "auto"); put("left", st.has_left ? px(st.left) : "auto");
      put("width", st.width < 0 ? "auto" : px(st.width)); put("height", st.height < 0 ? "auto" : px(st.height));
      put("font-size", std::to_string(st.font_size_px) + "px"); put("font-weight", st.bold ? "bold" : "normal"); put("font-style", st.font_style.empty() ? "normal" : st.font_style);
      {
        std::string line;
        if (st.underline) line += "underline";
        if (st.overline) { if (!line.empty()) line += ' '; line += "overline"; }
        if (st.strike) { if (!line.empty()) line += ' '; line += "line-through"; }
        if (line.empty()) line = "none";
        put("text-decoration-line", line);
        put("text-decoration", line);
      }
      put("text-decoration-color", st.deco_color_transparent
                                       ? std::string("rgba(0, 0, 0, 0)")
                                       : color(st.deco_color_current ? st.fg : st.deco_color));
      {
        static const char* styles[] = {"solid", "double", "dotted", "dashed", "wavy"};
        put("text-decoration-style", styles[static_cast<int>(st.deco_style)]);
      }
      {
        std::string thick;
        if (st.deco_thickness_kind == html::TextDecorationThicknessKind::Auto) thick = "auto";
        else if (st.deco_thickness_kind == html::TextDecorationThicknessKind::FromFont) thick = "from-font";
        else {
          char buf[48];
          std::snprintf(buf, sizeof(buf), "%gpx", st.deco_thickness_px);
          thick = buf;
        }
        put("text-decoration-thickness", thick);
      }
      {
        std::string off;
        if (st.underline_offset_auto) off = "auto";
        else {
          char buf[48];
          std::snprintf(buf, sizeof(buf), "%gpx", st.underline_offset_px);
          off = buf;
        }
        put("text-underline-offset", off);
      }
      {
        static const char* skip[] = {"auto", "none", "all"};
        put("text-decoration-skip-ink", skip[static_cast<int>(st.deco_skip_ink)]);
      }
      put("visibility", st.visible ? "visible" : "hidden");
      {
        char obuf[32];
        std::snprintf(obuf, sizeof(obuf), "%.6g", st.opacity);
        put("opacity", obuf);
      }
      put("filter", html::filter_functions_string(st.filters));
      put("box-shadow", html::shadow_list_string(st.box_shadows, false, st.fg));
      put("text-shadow", html::shadow_list_string(st.text_shadows, true, st.fg));
      put("transform", html::detail::transform_functions_string(st.transform_functions));
      put("translate", html::detail::translate_property_string(st));
      put("rotate", html::detail::rotate_property_string(st));
      put("scale", html::detail::scale_property_string(st));
      put("transform-origin", html::detail::transform_origin_string(st));
      put("offset-path", st.offset_path);
      put("offset-distance", st.offset_distance);
      put("offset-rotate", st.offset_rotate);
      put("offset-anchor", st.offset_anchor);
      put("view-transition-name", st.view_transition_name);
      put("scroll-timeline-name", st.scroll_timeline_name);
      put("scroll-timeline-axis", st.scroll_timeline_axis);
      put("view-timeline-name", st.view_timeline_name);
      put("view-timeline-axis", st.view_timeline_axis);
      put("view-timeline-inset", st.view_timeline_inset);
      put("border-radius", html::detail::border_radius_shorthand_string(st.border_radius));
      put("border-top-left-radius", html::detail::border_radius_corner_string(st.border_radius[0]));
      put("border-top-right-radius", html::detail::border_radius_corner_string(st.border_radius[1]));
      put("border-bottom-right-radius", html::detail::border_radius_corner_string(st.border_radius[2]));
      put("border-bottom-left-radius", html::detail::border_radius_corner_string(st.border_radius[3]));
      put("text-align", st.align == html::TextAlign::Center ? "center" : st.align == html::TextAlign::Right ? "right" : st.align == html::TextAlign::Justify ? "justify" : "left");
      put("white-space", st.nowrap ? "nowrap" : st.pre_space ? "pre" : st.pre_line ? "pre-line" : "normal");
      static const char* overflows[] = {"visible", "hidden", "clip", "scroll", "auto"};
      put("overflow-x", overflows[static_cast<int>(st.overflow_x)]);
      put("overflow-y", overflows[static_cast<int>(st.overflow_y)]);
      {
        static const char* snap_axes[] = {"none", "x", "y", "block", "inline", "both"};
        std::string sst = snap_axes[static_cast<int>(st.scroll_snap_axis)];
        if (st.scroll_snap_axis != html::ScrollSnapAxis::None)
          sst += st.scroll_snap_strictness == html::ScrollSnapStrictness::Mandatory ? " mandatory" : " proximity";
        put("scroll-snap-type", sst);
        auto align_name = [](html::ScrollSnapAlignKind k) -> const char* {
          switch (k) {
            case html::ScrollSnapAlignKind::Start: return "start";
            case html::ScrollSnapAlignKind::Center: return "center";
            case html::ScrollSnapAlignKind::End: return "end";
            default: return "none";
          }
        };
        put("scroll-snap-align", std::string(align_name(st.scroll_snap_align_y)) + " " + align_name(st.scroll_snap_align_x));
        put("scroll-snap-stop", st.scroll_snap_stop_always ? "always" : "normal");
        auto ob_name = [](html::OverscrollBehavior b) -> const char* {
          switch (b) {
            case html::OverscrollBehavior::Contain: return "contain";
            case html::OverscrollBehavior::None: return "none";
            default: return "auto";
          }
        };
        put("overscroll-behavior", std::string(ob_name(st.overscroll_x)) + " " + ob_name(st.overscroll_y));
        put("overscroll-behavior-x", ob_name(st.overscroll_x));
        put("overscroll-behavior-y", ob_name(st.overscroll_y));
        static const char* bar_widths[] = {"auto", "thin", "none"};
        put("scrollbar-width", bar_widths[static_cast<int>(st.scrollbar_width)]);
        put("scrollbar-color", st.scrollbar_color_auto ? "auto" : color(st.scrollbar_thumb) + " " + color(st.scrollbar_track));
        std::string gutter = st.scrollbar_gutter == html::ScrollbarGutter::Stable ? "stable" : "auto";
        if (st.scrollbar_gutter == html::ScrollbarGutter::Stable && st.scrollbar_gutter_both) gutter += " both-edges";
        put("scrollbar-gutter", gutter);
        put("scroll-behavior", st.scroll_behavior == html::ScrollBehavior::Smooth ? "smooth" : "auto");
        put("scroll-padding-top", px(st.scroll_pad_top));
        put("scroll-padding-right", px(st.scroll_pad_right));
        put("scroll-padding-bottom", px(st.scroll_pad_bottom));
        put("scroll-padding-left", px(st.scroll_pad_left));
        put("scroll-margin-top", px(st.scroll_margin_top));
        put("scroll-margin-right", px(st.scroll_margin_right));
        put("scroll-margin-bottom", px(st.scroll_margin_bottom));
        put("scroll-margin-left", px(st.scroll_margin_left));
      }
      static const char* object_fits[] = {"fill", "contain", "cover", "none", "scale-down"};
      put("object-fit", object_fits[static_cast<int>(st.object_fit)]);
      auto axis_text = [](const html::ObjectPositionAxis& ax, const char* lo, const char* hi) {
        if (ax.has_offset) return std::string(ax.anchor >= 0.5 ? hi : lo) + " " + ax.offset;
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%.6g%%", ax.anchor * 100.0);
        return std::string(buf);
      };
      put("object-position", axis_text(st.object_position.x, "left", "right") + " " +
                                 axis_text(st.object_position.y, "top", "bottom"));
      {
        auto timing_css = [](const html::TimingFunction& tf) -> std::string {
          using K = html::TimingFunction::Kind;
          switch (tf.kind) {
            case K::Ease: return "ease";
            case K::Linear: return "linear";
            case K::EaseIn: return "ease-in";
            case K::EaseOut: return "ease-out";
            case K::EaseInOut: return "ease-in-out";
            case K::StepStart: return "step-start";
            case K::StepEnd: return "step-end";
            case K::Steps: {
              const char* pos = "end";
              using P = html::TimingFunction::StepPosition;
              if (tf.step_position == P::JumpStart || tf.step_position == P::Start) pos = "start";
              else if (tf.step_position == P::JumpNone) pos = "jump-none";
              else if (tf.step_position == P::JumpBoth) pos = "jump-both";
              return "steps(" + std::to_string(tf.steps) + ", " + pos + ")";
            }
            case K::CubicBezier: {
              auto num = [](double v) { char b[48]; std::snprintf(b, sizeof b, "%g", v); return std::string(b); };
              return "cubic-bezier(" + num(tf.x1) + ", " + num(tf.y1) + ", " + num(tf.x2) + ", " + num(tf.y2) + ")";
            }
          }
          return "ease";
        };
        auto seconds_css = [](double s) {
          char b[48];
          std::snprintf(b, sizeof b, "%gs", s);
          return std::string(b);
        };
        auto join_list = [](const std::vector<std::string>& v, const char* fallback) {
          if (v.empty()) return std::string(fallback);
          std::string out;
          for (size_t i = 0; i < v.size(); ++i) {
            if (i) out += ", ";
            out += v[i];
          }
          return out;
        };
        std::string an, ad, atf, adl, aic, adir, afill, aps, atl;
        const size_t acount = std::max<size_t>(1, st.animation_names.size());
        for (size_t i = 0; i < acount; ++i) {
          if (i) { an += ", "; ad += ", "; atf += ", "; adl += ", "; aic += ", "; adir += ", "; afill += ", "; aps += ", "; atl += ", "; }
          an += i < st.animation_names.size() ? st.animation_names[i] : "none";
          ad += seconds_css(st.effective_animation_duration(i));
          atf += timing_css(st.effective_animation_timing(i));
          adl += seconds_css(st.effective_animation_delay(i));
          const double ic = st.effective_animation_iteration_count(i);
          if (ic < 0.0) aic += "infinite";
          else { char b[48]; std::snprintf(b, sizeof b, "%g", ic); aic += b; }
          static const char* dirs[] = {"normal", "reverse", "alternate", "alternate-reverse"};
          adir += dirs[static_cast<int>(st.effective_animation_direction(i))];
          static const char* fills[] = {"none", "forwards", "backwards", "both"};
          afill += fills[static_cast<int>(st.effective_animation_fill_mode(i))];
          static const char* states[] = {"running", "paused"};
          aps += states[static_cast<int>(st.effective_animation_play_state(i))];
          atl += i < st.animation_timelines.size() ? st.animation_timelines[i] : "auto";
        }
        put("animation-name", an);
        put("animation-duration", ad);
        put("animation-timing-function", atf);
        put("animation-delay", adl);
        put("animation-iteration-count", aic);
        put("animation-direction", adir);
        put("animation-fill-mode", afill);
        put("animation-play-state", aps);
        put("animation-timeline", atl);
        put("animation-range-start", join_list(st.animation_range_starts, "normal"));
        put("animation-range-end", join_list(st.animation_range_ends, "normal"));
        put("animation", an + " " + ad + " " + atf + " " + adl + " " + aic + " " + adir + " " + afill + " " + aps);
        std::string tp, td, ttf, tdl, tb;
        const size_t tcount = std::max<size_t>(1, st.transition_properties.size());
        for (size_t i = 0; i < tcount; ++i) {
          if (i) { tp += ", "; td += ", "; ttf += ", "; tdl += ", "; tb += ", "; }
          tp += i < st.transition_properties.size() ? st.transition_properties[i] : "all";
          td += seconds_css(st.effective_transition_duration(i));
          ttf += timing_css(st.effective_transition_timing(i));
          tdl += seconds_css(st.effective_transition_delay(i));
          tb += st.effective_transition_behavior(i) == html::TransitionBehavior::AllowDiscrete ? "allow-discrete" : "normal";
        }
        put("transition-property", tp);
        put("transition-duration", td);
        put("transition-timing-function", ttf);
        put("transition-delay", tdl);
        put("transition-behavior", tb);
        put("transition", tp + " " + td + " " + ttf + " " + tdl);
        (void)join_list;
      }
      {
        std::string lt = "disc";
        if (st.list_style_inline) {
          lt = html::serialize_symbols_counter_style(*st.list_style_inline);
        } else {
          switch (st.list_type) {
            case html::ListStyleType::Disc: lt = "disc"; break;
            case html::ListStyleType::Circle: lt = "circle"; break;
            case html::ListStyleType::Square: lt = "square"; break;
            case html::ListStyleType::Decimal: lt = "decimal"; break;
            case html::ListStyleType::DecimalLeadingZero: lt = "decimal-leading-zero"; break;
            case html::ListStyleType::LowerAlpha: lt = "lower-alpha"; break;
            case html::ListStyleType::UpperAlpha: lt = "upper-alpha"; break;
            case html::ListStyleType::LowerRoman: lt = "lower-roman"; break;
            case html::ListStyleType::UpperRoman: lt = "upper-roman"; break;
            case html::ListStyleType::LowerGreek: lt = "lower-greek"; break;
            case html::ListStyleType::Custom: lt = st.list_style_name; break;
            case html::ListStyleType::None: lt = "none"; break;
          }
        }
        put("list-style-type", lt);
        put("list-style-image", st.has_list_image ? ("url(\"" + st.list_image_url + "\")") : "none");
      }
      {
        const std::string bg_img = html::detail::serialize_image_layers(st.bg_layers);
        put("background-image", bg_img);
        const std::string mask_img = html::detail::serialize_image_layers(st.mask_layers);
        put("mask-image", mask_img);
        put("mask", mask_img);
      }
      if (st.has_content) {
        std::string c = st.content;
        if (!st.content_alt.empty()) {
          c += " / \"";
          for (char ch : st.content_alt) {
            if (ch == '"' || ch == '\\') c.push_back('\\');
            c.push_back(ch);
          }
          c += "\"";
        }
        put("content", c);
      } else {
        put("content", "none");
      }
      if (st.custom_props) for (const auto& kv : st.custom_props->flatten()) put(kv.first.c_str(), kv.second.c_str());
      result = obj; return true;
    }

    // ---- basic node queries
    if (op == "root") {
      result = js::Value::number(static_cast<double>(id_of(doc_->root.get())));
      return true;
    }
    if (op == "kind") {
      html::Node* n = need_node(a, 1, err);
      if (!n) return false;
      const char* k = "element";
      switch (n->type) {
        case html::NodeType::Document: k = "document"; break;
        case html::NodeType::Element: k = "element"; break;
        case html::NodeType::Text: k = "text"; break;
        case html::NodeType::Comment: k = "comment"; break;
        case html::NodeType::Doctype: k = "doctype"; break;
        case html::NodeType::Fragment: k = "fragment"; break;
      }
      result = js::Value::string_utf8(k);
      return true;
    }
    if (op == "type") {
      html::Node* n = need_node(a, 1, err);
      if (!n) return false;
      int t = 1;
      switch (n->type) {
        case html::NodeType::Element: t = 1; break;
        case html::NodeType::Text: t = 3; break;
        case html::NodeType::Comment: t = 8; break;
        case html::NodeType::Document: t = 9; break;
        case html::NodeType::Doctype: t = 10; break;
        case html::NodeType::Fragment: t = 11; break;
      }
      result = js::Value::number(static_cast<double>(t));
      return true;
    }
    if (op == "node_name") {
      html::Node* n = need_node(a, 1, err);
      if (!n) return false;
      std::string out;
      switch (n->type) {
        case html::NodeType::Element: out = n->ns == html::Namespace::Html ? upper_ascii(n->name) : n->name; break;
        case html::NodeType::Text: out = "#text"; break;
        case html::NodeType::Comment: out = "#comment"; break;
        case html::NodeType::Document: out = "#document"; break;
        case html::NodeType::Doctype: out = n->name; break;
        case html::NodeType::Fragment: out = "#document-fragment"; break;
      }
      result = js::Value::string_utf8(out);
      return true;
    }
    if (op == "local_name") {
      html::Node* n = need_node(a, 1, err);
      if (!n) return false;
      result = js::Value::string_utf8(n->is_element() ? n->name : std::string());
      return true;
    }
    if (op == "node_value") {
      html::Node* n = need_node(a, 1, err);
      if (!n) return false;
      if (n->type == html::NodeType::Text || n->type == html::NodeType::Comment) {
        result = js::Value::string_utf8(n->text);
      } else {
        result = js::Value::null();
      }
      return true;
    }
    if (op == "set_node_value") {
      html::Node* n = need_node(a, 1, err);
      if (!n) return false;
      std::string v;
      if (!arg_string(a, 2, v, err)) return false;
      if (n->type == html::NodeType::Text || n->type == html::NodeType::Comment) {
        n->text = v;
        scripts_dirty_ = true;
        ++revision_;
      }
      result = js::Value::undefined();
      return true;
    }
    if (op == "namespace") {
      html::Node* n = need_node(a, 1, err);
      if (!n) return false;
      const char* ns = "http://www.w3.org/1999/xhtml";
      if (n->ns == html::Namespace::Svg) ns = "http://www.w3.org/2000/svg";
      else if (n->ns == html::Namespace::MathMl) ns = "http://www.w3.org/1998/Math/MathML";
      result = js::Value::string_utf8(ns);
      return true;
    }
    if (op == "parent") {
      html::Node* n = need_node(a, 1, err);
      if (!n) return false;
      result = js::Value::number(static_cast<double>(id_of(n->parent)));
      return true;
    }
    if (op == "children") {
      html::Node* n = need_node(a, 1, err);
      if (!n) return false;
      std::vector<int> ids;
      ids.reserve(n->children.size());
      const bool template_el = n->is_html("template");
      for (auto& c : n->children) {
        if (!c) continue;
        if (template_el && c->type == html::NodeType::Fragment) continue;
        ids.push_back(id_of(c.get()));
      }
      result = ids_value(ids);
      return true;
    }

    // ---- attributes
    if (op == "attr_names") {
      html::Node* n = need_node(a, 1, err);
      if (!n) return false;
      std::vector<std::string> names;
      for (const auto& at : n->attrs) names.push_back(at.name);
      result = strings_value(names);
      return true;
    }
    if (op == "get_attr") {
      html::Node* n = need_node(a, 1, err);
      if (!n) return false;
      std::string name;
      if (!arg_string(a, 2, name, err)) return false;
      const std::string lo = lower_ascii(name);
      const std::string* v = n->attr(lo);
      if (v == nullptr) v = n->attr(name);
      result = v ? js::Value::string_utf8(*v) : js::Value::null();
      return true;
    }
    if (op == "set_attr") {
      html::Node* n = need_node(a, 1, err);
      if (!n) return false;
      if (!n->is_element()) {
        err = "InvalidCharacterError: setAttribute is only valid on elements";
        return false;
      }
      std::string name, value;
      if (!arg_string(a, 2, name, err) || !arg_string(a, 3, value, err)) return false;
      if (name.empty()) {
        err = "InvalidCharacterError: attribute name is empty";
        return false;
      }
      html::set_attr(*n, lower_ascii(name), value);
      inline_cache_.erase(n);
      if (n->is_html("script")) scripts_dirty_ = true;
      ++revision_;
      result = js::Value::undefined();
      return true;
    }
    if (op == "remove_attr") {
      html::Node* n = need_node(a, 1, err);
      if (!n) return false;
      std::string name;
      if (!arg_string(a, 2, name, err)) return false;
      html::remove_attr(*n, lower_ascii(name));
      inline_cache_.erase(n);
      if (n->is_html("script")) scripts_dirty_ = true;
      ++revision_;
      result = js::Value::undefined();
      return true;
    }

    // ---- creation
    if (op == "create_element") {
      std::string tag;
      if (!arg_string(a, 1, tag, err)) return false;
      const std::string lo = lower_ascii(trim_ws(tag));
      if (lo.empty()) {
        err = "InvalidCharacterError: tag name is empty";
        return false;
      }
      auto up = html::make_element(lo, html::Namespace::Html);
      const int id = id_of(up.get());
      keep_detached(std::move(up));
      result = js::Value::number(static_cast<double>(id));
      return true;
    }
    if (op == "create_element_ns") {
      std::string ns_url, tag;
      if (!arg_string(a, 1, ns_url, err) || !arg_string(a, 2, tag, err)) return false;
      const html::Namespace ns = ns_from_url(ns_url);
      const std::string name = ns == html::Namespace::Html ? lower_ascii(tag) : tag;
      auto up = html::make_element(name, ns);
      const int id = id_of(up.get());
      keep_detached(std::move(up));
      result = js::Value::number(static_cast<double>(id));
      return true;
    }
    if (op == "create_text" || op == "create_comment" || op == "create_fragment") {
      std::string text;
      if (op != "create_fragment" && !arg_string(a, 1, text, err)) return false;
      std::unique_ptr<html::Node> up;
      if (op == "create_text") up = html::make_text(text);
      else if (op == "create_comment") {
        up = std::make_unique<html::Node>(html::NodeType::Comment);
        up->text = text;
      } else {
        up = std::make_unique<html::Node>(html::NodeType::Fragment);
        up->name = "content";
      }
      const int id = id_of(up.get());
      keep_detached(std::move(up));
      result = js::Value::number(static_cast<double>(id));
      return true;
    }
    if (op == "clone_node") {
      html::Node* n = need_node(a, 1, err);
      if (!n) return false;
      const bool deep = arg_bool(a, 2, false);
      std::unique_ptr<html::Node> up = html::clone_node(*n, deep);
      if (up->is_element() || deep) {
        if (up->is_html("script")) executed_scripts_.insert(up.get());
        if (deep) keep_subtree_scripts_handled(up.get());
      } else if (up->is_html("script")) {
        executed_scripts_.insert(up.get());
      }
      const int id = id_of(up.get());
      keep_detached(std::move(up));
      result = js::Value::number(static_cast<double>(id));
      return true;
    }

    // ---- tree mutation
    if (op == "append_child") {
      html::Node* parent = need_node(a, 1, err);
      html::Node* child = need_node(a, 2, err);
      if (!parent || !child) return false;
      if (!move_into(parent, child, nullptr, err)) return false;
      result = js::Value::number(static_cast<double>(id_of(child)));
      return true;
    }
    if (op == "insert_before") {
      html::Node* parent = need_node(a, 1, err);
      html::Node* child = need_node(a, 2, err);
      if (!parent || !child) return false;
      double refnum = 0.0;
      if (!arg_number(a, 3, refnum, err)) return false;
      html::Node* ref = refnum == 0.0 ? nullptr : node_of(static_cast<int>(refnum));
      if (refnum != 0.0 && ref == nullptr) {
        err = "NotFoundError: reference node does not exist";
        return false;
      }
      if (!move_into(parent, child, ref, err)) return false;
      result = js::Value::number(static_cast<double>(id_of(child)));
      return true;
    }
    if (op == "remove_child") {
      html::Node* parent = need_node(a, 1, err);
      html::Node* child = need_node(a, 2, err);
      if (!parent || !child) return false;
      if (child->parent != parent) {
        err = "NotFoundError: node is not a child of this parent";
        return false;
      }
      std::unique_ptr<html::Node> up = take_node(child);
      keep_detached(std::move(up));
      ++revision_;
      result = js::Value::number(static_cast<double>(id_of(child)));
      return true;
    }
    if (op == "replace_child") {
      html::Node* parent = need_node(a, 1, err);
      html::Node* newc = need_node(a, 2, err);
      html::Node* oldc = need_node(a, 3, err);
      if (!parent || !newc || !oldc) return false;
      if (oldc->parent != parent) {
        err = "NotFoundError: old child is not a child of this parent";
        return false;
      }
      if (newc == oldc) {
        result = js::Value::number(static_cast<double>(id_of(oldc)));
        return true;
      }
      if (newc == parent || contains_node(newc, parent)) {
        err = "HierarchyRequestError: the new child is an ancestor of the parent";
        return false;
      }
      const bool new_owned = newc->parent != nullptr
                                 ? std::find_if(newc->parent->children.begin(),
                                                newc->parent->children.end(),
                                                [&](const std::unique_ptr<html::Node>& c) {
                                                  return c.get() == newc;
                                                }) != newc->parent->children.end()
                                 : detached_.find(newc) != detached_.end();
      if (!new_owned) {
        err = "HierarchyRequestError: node is not owned by the document";
        return false;
      }
      if (newc->type == html::NodeType::Fragment && newc->parent != nullptr &&
          newc->parent->is_html("template") && newc->parent->content() == newc) {
        const size_t old_idx = index_in_parent(parent, oldc);
        std::unique_ptr<html::Node> old_up = take_node(oldc);
        keep_detached(std::move(old_up));
        std::vector<std::unique_ptr<html::Node>> kids = std::move(newc->children);
        newc->children.clear();
        size_t at = std::min(old_idx, parent->children.size());
        for (auto& k : kids) {
          if (!k) continue;
          k->parent = parent;
          parent->children.insert(parent->children.begin() + static_cast<std::ptrdiff_t>(at), std::move(k));
          ++at;
        }
        scripts_dirty_ = true;
        ++revision_;
        result = js::Value::number(static_cast<double>(id_of(oldc)));
        return true;
      }
      const size_t old_idx = index_in_parent(parent, oldc);
      const bool new_in_parent = newc->parent == parent;
      const size_t new_idx = new_in_parent ? index_in_parent(parent, newc) : parent->children.size();
      std::unique_ptr<html::Node> old_up = take_node(oldc);
      keep_detached(std::move(old_up));
      std::unique_ptr<html::Node> new_up = take_node(newc);
      if (!new_up) {
        err = "HierarchyRequestError: node is not owned by the document";
        return false;
      }
      size_t at = old_idx;
      if (new_in_parent && new_idx < old_idx) at = old_idx - 1;
      if (at > parent->children.size()) at = parent->children.size();
      insert_owned_at(parent, std::move(new_up), at);
      ++revision_;
      result = js::Value::number(static_cast<double>(id_of(oldc)));
      return true;
    }
    if (op == "contains") {
      html::Node* an = need_node(a, 1, err);
      html::Node* bn = need_node(a, 2, err);
      if (!an || !bn) return false;
      result = js::Value::boolean(contains_node(an, bn));
      return true;
    }
    if (op == "is_connected") {
      html::Node* n = need_node(a, 1, err);
      if (!n) return false;
      result = js::Value::boolean(is_connected(n));
      return true;
    }

    // ---- content
    if (op == "template_content") {
      html::Node* n = need_node(a, 1, err);
      if (!n) return false;
      if (!n->is_html("template")) {
        result = js::Value::number(0.0);
        return true;
      }
      html::Node* c = n->content();
      result = js::Value::number(c != nullptr ? static_cast<double>(id_of(c)) : 0.0);
      return true;
    }
    if (op == "text_content") {
      html::Node* n = need_node(a, 1, err);
      if (!n) return false;
      if (n->type == html::NodeType::Document) {
        result = js::Value::string_utf8("");
        return true;
      }
      result = js::Value::string_utf8(text_content(n));
      return true;
    }
    if (op == "set_text_content") {
      html::Node* n = need_node(a, 1, err);
      if (!n) return false;
      std::string text;
      if (!arg_string(a, 2, text, err)) return false;
      set_text_content(n, text);
      result = js::Value::undefined();
      return true;
    }
    if (op == "inner_html") {
      html::Node* n = need_node(a, 1, err);
      if (!n) return false;
      html::Node* target = n->is_html("template") ? n->content() : nullptr;
      result = js::Value::string_utf8(serialize_children(target != nullptr ? *target : *n));
      return true;
    }
    if (op == "set_inner_html") {
      html::Node* n = need_node(a, 1, err);
      if (!n) return false;
      std::string html;
      if (!arg_string(a, 2, html, err)) return false;
      set_inner_html(n, html);
      result = js::Value::undefined();
      return true;
    }
    if (op == "outer_html") {
      html::Node* n = need_node(a, 1, err);
      if (!n) return false;
      result = js::Value::string_utf8(serialize_outer(*n));
      return true;
    }
    if (op == "set_outer_html") {
      html::Node* n = need_node(a, 1, err);
      if (!n) return false;
      std::string html;
      if (!arg_string(a, 2, html, err)) return false;
      set_outer_html(n, html);
      result = js::Value::undefined();
      return true;
    }
    if (op == "insert_adjacent_html") {
      html::Node* n = need_node(a, 1, err);
      if (!n) return false;
      std::string pos, html;
      if (!arg_string(a, 2, pos, err) || !arg_string(a, 3, html, err)) return false;
      insert_adjacent_html(n, pos, html);
      result = js::Value::undefined();
      return true;
    }
    if (op == "parse_fragment_html") {
      std::string html;
      if (!arg_string(a, 1, html, err)) return false;
      auto nodes = parse_fragment_nodes(html, "body", html::Namespace::Html);
      auto frag = std::make_unique<html::Node>(html::NodeType::Fragment);
      frag->name = "content";
      for (auto& up : nodes) {
        if (!up) continue;
        if (up->is_html("script")) executed_scripts_.insert(up.get());
        up->parent = frag.get();
        if (up->type == html::NodeType::Fragment) {
          // Flatten nested fragments.
          std::vector<std::unique_ptr<html::Node>> kids = std::move(up->children);
          up->children.clear();
          for (auto& k : kids) {
            if (!k) continue;
            k->parent = frag.get();
            frag->children.push_back(std::move(k));
          }
        } else {
          frag->children.push_back(std::move(up));
        }
      }
      const int id = id_of(frag.get());
      keep_detached(std::move(frag));
      result = js::Value::number(static_cast<double>(id));
      return true;
    }

    // ---- selectors
    if (op == "matches") {
      html::Node* n = need_node(a, 1, err);
      if (!n) return false;
      std::string sel;
      if (!arg_string(a, 2, sel, err)) return false;
      html::SelectorList list;
      if (!parse_selector(sel, list, err)) return false;
      html::MatchState state;
      state.document_url = url_;
      result = js::Value::boolean(n->is_element() && html::detail::matches_selector_list(list, *n, state));
      return true;
    }
    if (op == "query_selector" || op == "query_selector_all") {
      html::Node* root = need_node(a, 1, err);
      if (!root) return false;
      std::string sel;
      if (!arg_string(a, 2, sel, err)) return false;
      html::SelectorList list;
      if (!parse_selector(sel, list, err)) return false;
      html::MatchState state;
      state.document_url = url_;
      const bool all = op == "query_selector_all";
      std::vector<int> found;
      int first = 0;
      walk_descendants(root, [&](html::Node* el) {
        if (!html::detail::matches_selector_list(list, *el, state)) return false;
        if (!all) {
          first = id_of(el);
          return true;
        }
        found.push_back(id_of(el));
        return false;
      });
      if (all) result = ids_value(found);
      else result = js::Value::number(static_cast<double>(first));
      return true;
    }
    if (op == "get_element_by_id") {
      html::Node* root = need_node(a, 1, err);
      if (!root) return false;
      std::string id_s;
      if (!arg_string(a, 2, id_s, err)) return false;
      int found = 0;
      walk_descendants(root, [&](html::Node* el) {
        const std::string* val = el->attr("id");
        if (val != nullptr && *val == id_s) {
          found = id_of(el);
          return true;
        }
        return false;
      });
      result = js::Value::number(static_cast<double>(found));
      return true;
    }
    if (op == "get_elements_by_tag_name") {
      html::Node* root = need_node(a, 1, err);
      if (!root) return false;
      std::string tag;
      if (!arg_string(a, 2, tag, err)) return false;
      const std::string lo = lower_ascii(tag);
      const bool any = tag == "*";
      std::vector<int> found;
      walk_descendants(root, [&](html::Node* el) {
        if (any || (el->ns == html::Namespace::Html ? el->name == lo : el->name == tag)) {
          found.push_back(id_of(el));
        }
        return false;
      });
      result = ids_value(found);
      return true;
    }
    if (op == "get_elements_by_class_name") {
      html::Node* root = need_node(a, 1, err);
      if (!root) return false;
      std::string cls;
      if (!arg_string(a, 2, cls, err)) return false;
      const std::vector<std::string> want = split_ws(cls);
      if (want.empty()) {
        result = ids_value({});
        return true;
      }
      std::vector<int> found;
      walk_descendants(root, [&](html::Node* el) {
        const std::string* c = el->attr("class");
        if (c == nullptr) return false;
        bool all_found = true;
        for (const std::string& w : want) {
          if (!contains_ascii_token(*c, w)) {
            all_found = false;
            break;
          }
        }
        if (all_found) found.push_back(id_of(el));
        return false;
      });
      result = ids_value(found);
      return true;
    }
    if (op == "get_elements_by_name") {
      html::Node* root = need_node(a, 1, err);
      if (!root) return false;
      std::string name;
      if (!arg_string(a, 2, name, err)) return false;
      std::vector<int> found;
      walk_descendants(root, [&](html::Node* el) {
        const std::string* v = el->attr("name");
        if (v != nullptr && *v == name) found.push_back(id_of(el));
        return false;
      });
      result = ids_value(found);
      return true;
    }

    // ---- document
    if (op == "document_title") {
      result = js::Value::string_utf8(html::find_title(*doc_));
      return true;
    }
    if (op == "set_document_title") {
      std::string title;
      if (!arg_string(a, 2, title, err)) return false;
      html::Node* root = doc_->root.get();
      html::Node* html_el = nullptr;
      for (auto& c : root->children) {
        if (c && c->is_html("html")) {
          html_el = c.get();
          break;
        }
      }
      if (html_el == nullptr) {
        html_el = root->append(html::make_element("html"));
      }
      html::Node* head = nullptr;
      for (auto& c : html_el->children) {
        if (c && c->is_html("head")) {
          head = c.get();
          break;
        }
      }
      if (head == nullptr) {
        head = html_el->append(html::make_element("head"));
      }
      html::Node* title_el = nullptr;
      for (auto& c : head->children) {
        if (c && c->is_html("title")) {
          title_el = c.get();
          break;
        }
      }
      if (title_el == nullptr) title_el = head->append(html::make_element("title"));
      if (title_el->children.empty() && title.empty()) {
        result = js::Value::undefined();
        return true;
      }
      if (title_el->children.size() == 1 && title_el->children[0] &&
          title_el->children[0]->type == html::NodeType::Text && title_el->children[0]->text == title) {
        result = js::Value::undefined();
        return true;
      }
      set_text_content(title_el, title);
      result = js::Value::undefined();
      return true;
    }
    if (op == "doc_url") {
      result = js::Value::string_utf8(url_);
      return true;
    }
    if (op == "base_url") {
      result = js::Value::string_utf8(html::document_base_url(*doc_, url_));
      return true;
    }
    if (op == "current_script") {
      result = js::Value::number(static_cast<double>(current_script_ != nullptr ? id_of(current_script_) : 0));
      return true;
    }
    if (op == "url_parse") {
      std::string input, base_s;
      if (!arg_string(a, 1, input, err)) return false;
      if (!arg_string(a, 2, base_s, err)) return false;
      std::optional<net::Url> base;
      if (!base_s.empty()) {
        base = net::parse_url(base_s);
        if (!base) {
          result = js::Value::null();
          return true;
        }
      }
      auto pu = net::parse_url(input, base ? &*base : nullptr);
      if (!pu) {
        result = js::Value::null();
        return true;
      }
      const net::Url& u = *pu;
      const std::string port = (u.has_port && u.port != u.default_port()) ? std::to_string(u.port) : std::string();
      result = rt_.make_array({
          js::Value::string_utf8(u.serialize()),
          js::Value::string_utf8(u.scheme + ":"),
          js::Value::string_utf8(u.username),
          js::Value::string_utf8(u.password),
          js::Value::string_utf8(u.host_header()),
          js::Value::string_utf8(u.host_serialized()),
          js::Value::string_utf8(port),
          js::Value::string_utf8(u.path.empty() ? std::string("/") : u.path),
          js::Value::string_utf8(u.has_query ? "?" + u.query : std::string()),
          js::Value::string_utf8(u.has_fragment ? "#" + u.fragment : std::string()),
          js::Value::string_utf8(u.origin())});
      return true;
    }
    if (op == "resolve_url") {
      std::string rel;
      if (!arg_string(a, 1, rel, err)) return false;
      result = js::Value::string_utf8(resolve_url_str(rel));
      return true;
    }
    if (op == "ready_state") {
      result = js::Value::string_utf8(ready_state_);
      return true;
    }
    if (op == "viewport") {
      double dim = 0.0;
      if (!arg_number(a, 1, dim, err)) return false;
      result = js::Value::number(dim == 0.0 ? viewport_width_ * 8 : viewport_height_ * 16);
      return true;
    }
    if (op == "scroll_metrics") {
      const int vw = scroll_viewport_w_px_ > 0 ? scroll_viewport_w_px_ : viewport_width_ * 8;
      const int vh = scroll_viewport_h_px_ > 0 ? scroll_viewport_h_px_ : viewport_height_ * 16;
      const int ch = scroll_content_h_px_ > 0 ? scroll_content_h_px_ : vh;
      result = rt_.make_array({js::Value::number(static_cast<double>(scroll_x_px_)),
                               js::Value::number(static_cast<double>(scroll_y_px_)),
                               js::Value::number(static_cast<double>(vw)),
                               js::Value::number(static_cast<double>(vh)),
                               js::Value::number(static_cast<double>(ch))});
      return true;
    }
    if (op == "scroll_width") {
      const int vw = scroll_viewport_w_px_ > 0 ? scroll_viewport_w_px_ : viewport_width_ * 8;
      const int cw = scroll_content_w_px_ > 0 ? scroll_content_w_px_ : vw;
      result = js::Value::number(static_cast<double>(cw));
      return true;
    }
    if (op == "layout_metrics") {
      double id_num = 0.0;
      if (!arg_number(a, 1, id_num, err)) return false;
      const int id = (!std::isfinite(id_num) || id_num <= 0.0 || id_num > 2147483000.0)
                        ? -1
                        : static_cast<int>(id_num);
      html::Node* node = node_of(id);
      EstBox b;
      double lay_sl = 0.0, lay_st = 0.0;
      if (node != nullptr && node->type == html::NodeType::Element) {
        ensure_layout_boxes();
        const auto mit = metric_boxes_.find(node);
        if (mit != metric_boxes_.end()) {
          const html::BoxInfo& lb = mit->second;
          b.x = lb.x;
          b.y = lb.y;
          b.w = lb.width;
          b.h = lb.height;
          b.scroll_w = std::max(lb.scroll_width, lb.width);
          b.scroll_h = std::max(lb.scroll_height, lb.height);
          b.present = true;
          b.scroll_container = lb.scroll_container;
          b.fixed = lb.fixed;
          lay_sl = static_cast<double>(lb.scroll_left) * 8.0;
          lay_st = static_cast<double>(lb.scroll_top) * 18.0;
        } else {
          const auto boxes = compute_layout_boxes();
          const auto it = boxes.find(node);
          if (it != boxes.end()) b = it->second;
        }
        if (node->type == html::NodeType::Element && node->ns == html::Namespace::Html &&
            (node->name == "html" || node->name == "body")) {
          const double page_w = static_cast<double>(scroll_content_w_px_ > 0 ? scroll_content_w_px_ : scroll_viewport_w_px_);
          const double page_h = static_cast<double>(scroll_content_h_px_ > 0 ? scroll_content_h_px_ : scroll_viewport_h_px_);
          const double view_w = static_cast<double>(scroll_viewport_w_px_ > 0 ? scroll_viewport_w_px_ : viewport_width_ * 8);
          const double view_h = static_cast<double>(scroll_viewport_h_px_ > 0 ? scroll_viewport_h_px_ : viewport_height_ * 16);
          b.present = true;
          b.w = std::max(1, static_cast<int>(view_w / 8.0));
          b.h = std::max(1, static_cast<int>(view_h / 18.0));
          b.scroll_w = std::max(b.w, static_cast<int>(page_w / 8.0));
          b.scroll_h = std::max(b.h, static_cast<int>(page_h / 18.0));
          b.scroll_container = true;
          lay_sl = static_cast<double>(scroll_x_px_);
          lay_st = static_cast<double>(scroll_y_px_);
        }
      }
      const auto off = scroll_offsets_px_.find(id);
      if (off != scroll_offsets_px_.end()) {
        b.scroll_w = std::max(b.scroll_w, b.w);
        b.scroll_h = std::max(b.scroll_h, b.h);
      }
      const double sx = static_cast<double>(b.present ? b.x * 8 : 0);
      const double sy = static_cast<double>(b.present ? b.y * 18 : 0);
      const double sw = static_cast<double>(b.present ? b.w * 8 : 0);
      const double sh = static_cast<double>(b.present ? b.h * 18 : 0);
      const double sl = off != scroll_offsets_px_.end() ? static_cast<double>(off->second.first) : lay_sl;
      const double st = off != scroll_offsets_px_.end() ? static_cast<double>(off->second.second) : lay_st;
      const double scw = static_cast<double>(std::max(b.scroll_w, b.w) * 8);
      const double sch = static_cast<double>(std::max(b.scroll_h, b.h) * 18);
      result = rt_.make_array({js::Value::number(sx), js::Value::number(sy),
                               js::Value::number(sw), js::Value::number(sh),
                               js::Value::number(sl), js::Value::number(st),
                               js::Value::number(scw), js::Value::number(sch)});
      return true;
    }
    if (op == "set_page_scroll") {
      double xv = 0.0, yv = 0.0;
      if (!arg_number(a, 1, xv, err) || !arg_number(a, 2, yv, err)) return false;
      const int vw = scroll_viewport_w_px_ > 0 ? scroll_viewport_w_px_ : viewport_width_ * 8;
      const int vh = scroll_viewport_h_px_ > 0 ? scroll_viewport_h_px_ : viewport_height_ * 16;
      const int ch = scroll_content_h_px_ > 0 ? scroll_content_h_px_ : vh;
      const int cw = scroll_content_w_px_ > 0 ? scroll_content_w_px_ : vw;
      auto clamp_px = [](double v, int max_v) -> int {
        if (!std::isfinite(v) || v <= 0.0) return 0;
        const double max_d = static_cast<double>(std::max(0, max_v));
        if (v >= max_d) return std::max(0, max_v);
        return static_cast<int>(v);
      };
      scroll_x_px_ = scroll_content_w_px_ > 0 ? clamp_px(xv, std::max(0, cw - vw)) : clamp_px(xv, 100000000);
      scroll_y_px_ = scroll_content_h_px_ > 0 ? clamp_px(yv, std::max(0, ch - vh)) : clamp_px(yv, 100000000);
      pending_scroll_x_px_ = scroll_x_px_;
      pending_scroll_y_px_ = scroll_y_px_;
      ++scroll_epoch_;
      if (started_ && events_fired_) invoke_css_sync(true);
      result = js::Value::undefined();
      return true;
    }
    if (op == "set_scroll_offset") {
      double id_num = 0.0, xv = 0.0, yv = 0.0;
      if (!arg_number(a, 1, id_num, err) || !arg_number(a, 2, xv, err) ||
          !arg_number(a, 3, yv, err)) return false;
      const int id = (!std::isfinite(id_num) || id_num <= 0.0 || id_num > 2147483000.0)
                        ? -1
                        : static_cast<int>(id_num);
      if (id < 0) { result = js::Value::undefined(); return true; }
      auto clamp_nonneg = [](double v) -> int {
        if (!std::isfinite(v) || v <= 0.0) return 0;
        if (v >= 100000000.0) return 100000000;
        return static_cast<int>(v);
      };
      const int sx = clamp_nonneg(xv);
      const int sy = clamp_nonneg(yv);
      scroll_offsets_px_[id] = {sx, sy};
      ++scroll_epoch_;
      ++revision_;
      result = js::Value::undefined();
      return true;
    }
    if (op == "storage_get") {
      std::string kind;
      if (!arg_string(a, 1, kind, err)) return false;
      const StorageMap& map = kind == "session" ? *session_storage_ : *local_storage_;
      std::vector<std::string> flat;
      flat.reserve(map.size() * 2);
      for (const auto& kv : map) {
        flat.push_back(kv.first);
        flat.push_back(kv.second);
      }
      result = strings_value(flat);
      return true;
    }
    if (op == "storage_sync") {
      std::string kind;
      if (!arg_string(a, 1, kind, err)) return false;
      StorageMap& map = kind == "session" ? *session_storage_ : *local_storage_;
      map.clear();
      if (a.size() > 2 && a[2].is_object()) {
        js::Value lenv;
        double len = 0.0;
        if (rt_.get_property(a[2], "length", lenv) && rt_.to_number(lenv, len, err)) {
          const int n = static_cast<int>(len);
          for (int i = 0; i + 1 < n; i += 2) {
            js::Value kv, vv;
            std::string ks, vs;
            if (!rt_.get_element(a[2], static_cast<uint32_t>(i), kv) ||
                !rt_.get_element(a[2], static_cast<uint32_t>(i + 1), vv)) continue;
            if (!value_to_string(kv, ks, err) || !value_to_string(vv, vs, err)) continue;
            map[ks] = vs;
          }
        }
      }
      result = js::Value::undefined();
      return true;
    }
    if (op == "cookie_get") {
      std::string out;
      if (auto pu = net::parse_url(url_); pu && pu->is_http()) out = net::cookie_header_for_url(*pu);
      result = js::Value::string_utf8(out);
      return true;
    }
    if (op == "cookie_set") {
      std::string v;
      if (!arg_string(a, 1, v, err)) return false;
      if (auto pu = net::parse_url(url_); pu && pu->is_http()) net::store_cookie_string(v, *pu);
      result = js::Value::undefined();
      return true;
    }
    if (op == "location_part") {
      std::string part;
      if (!arg_string(a, 1, part, err)) return false;
      net::Url u = base_;
      if (auto pu = net::parse_url(url_)) u = *pu;
      std::string out;
      if (part == "protocol") out = u.scheme + ":";
      else if (part == "host") out = u.host_header();
      else if (part == "hostname") out = u.host_serialized();
      else if (part == "port") out = (u.has_port && u.port != u.default_port()) ? std::to_string(u.port) : "";
      else if (part == "pathname") out = u.path.empty() ? std::string("/") : u.path;
      else if (part == "search") out = u.has_query ? "?" + u.query : "";
      else if (part == "hash") out = u.has_fragment ? "#" + u.fragment : "";
      else if (part == "origin") out = u.origin();
      else out = url_;
      result = js::Value::string_utf8(out);
      return true;
    }
    if (op == "location_set") {
      std::string part, value;
      if (!arg_string(a, 1, part, err) || !arg_string(a, 2, value, err)) return false;
      net::Url u = base_;
      if (auto pu = net::parse_url(url_)) u = *pu;
      if (part == "protocol") {
        std::string s = lower_ascii(value);
        if (!s.empty() && s.back() == ':') s.pop_back();
        u.scheme = s;
      } else if (part == "host" || part == "hostname") {
        std::string v = value;
        if (part == "host") {
          // Accept host[:port].
          if (!v.empty() && v[0] == '[') {
            const size_t close = v.find(']');
            if (close != std::string::npos) {
              u.host = v.substr(1, close - 1);
              u.ipv6 = true;
              if (close + 1 < v.size() && v[close + 1] == ':') {
                const std::string ps = v.substr(close + 2);
                if (!ps.empty()) {
                  if (parse_port(ps, u.port)) u.has_port = true;
                  else u.has_port = false;
                } else {
                  u.has_port = false;
                }
              } else {
                u.has_port = false;
              }
            }
          } else {
            const size_t colon = v.rfind(':');
            if (colon != std::string::npos && v.find(':') == colon) {
              const std::string ps = v.substr(colon + 1);
              if (!ps.empty()) {
                if (parse_port(ps, u.port)) u.has_port = true;
                else u.has_port = false;
              } else {
                u.has_port = false;
              }
              v = v.substr(0, colon);
            } else {
              u.has_port = false;
            }
            u.host = lower_ascii(v);
            u.ipv6 = false;
          }
        } else {
          if (!v.empty() && v[0] == '[' && v.back() == ']') {
            u.host = v.substr(1, v.size() - 2);
            u.ipv6 = true;
          } else {
            u.host = lower_ascii(v);
            u.ipv6 = false;
          }
        }
      } else if (part == "port") {
        if (value.empty()) {
          u.has_port = false;
        } else {
          if (parse_port(value, u.port)) u.has_port = true;
          else u.has_port = false;
        }
      } else if (part == "pathname") {
        std::string p = value;
        if (p.empty()) p = "/";
        if (p[0] != '/') p = "/" + p;
        u.path = p;
      } else if (part == "search") {
        std::string q = value;
        if (!q.empty() && q[0] == '?') q.erase(0, 1);
        if (q.empty()) {
          u.has_query = false;
          u.query.clear();
        } else {
          u.has_query = true;
          u.query = q;
        }
      } else if (part == "hash") {
        std::string h = value;
        if (!h.empty() && h[0] == '#') h.erase(0, 1);
        if (h.empty()) {
          u.has_fragment = false;
          u.fragment.clear();
        } else {
          u.has_fragment = true;
          u.fragment = h;
        }
      }
      const std::string new_url = u.serialize();
      if (part == "hash") {
        url_ = new_url;
        base_ = u;
        base_ok_ = true;
      }
      Navigation nav;
      nav.kind = part == "hash" ? NavKind::PushState : NavKind::Navigate;
      nav.url = new_url;
      navs_.push_back(std::move(nav));
      result = js::Value::undefined();
      return true;
    }
    if (op == "navigate") {
      std::string target;
      if (!arg_string(a, 1, target, err)) return false;
      const bool replace = arg_bool(a, 2, false);
      auto pu = net::parse_url(target, base_ok_ ? &base_ : nullptr);
      if (!pu) {
        result = js::Value::undefined();
        return true;
      }
      Navigation nav;
      nav.kind = NavKind::Navigate;
      nav.url = pu->serialize();
      nav.replace = replace;
      navs_.push_back(std::move(nav));
      result = js::Value::undefined();
      return true;
    }
    if (op == "reload") {
      Navigation nav;
      nav.kind = NavKind::Reload;
      nav.url = url_;
      navs_.push_back(std::move(nav));
      result = js::Value::undefined();
      return true;
    }
    if (op == "history_go") {
      double d = 0.0;
      if (!arg_number(a, 1, d, err)) return false;
      Navigation nav;
      const int delta = static_cast<int>(d);
      if (delta == 0) {
        nav.kind = NavKind::Reload;
        nav.url = url_;
      } else {
        nav.kind = delta < 0 ? NavKind::Back : NavKind::Forward;
        nav.delta = delta;
      }
      navs_.push_back(std::move(nav));
      result = js::Value::undefined();
      return true;
    }
    if (op == "push_state") {
      std::string target;
      if (!arg_string(a, 1, target, err)) return false;
      const bool replace = arg_bool(a, 2, false);
      auto pu = net::parse_url(target, base_ok_ ? &base_ : nullptr);
      if (!pu) {
        result = js::Value::undefined();
        return true;
      }
      url_ = pu->serialize();
      base_ = *pu;
      base_ok_ = true;
      Navigation nav;
      nav.kind = replace ? NavKind::ReplaceState : NavKind::PushState;
      nav.url = url_;
      navs_.push_back(std::move(nav));
      result = js::Value::undefined();
      return true;
    }

    // ---- stylesheet text overrides (linked sheets and constructed helpers)
    if (op == "link_css") {
      html::Node* n = need_node(a, 1, err);
      if (!n) return false;
      std::string css;
      const auto ov = link_css_overrides_.find(n);
      if (ov != link_css_overrides_.end()) css = ov->second;
      else {
        const std::string url = element_url(n);
        const auto it = external_css_.find(url);
        if (it != external_css_.end()) css = it->second;
      }
      result = js::Value::string_utf8(css);
      return true;
    }
    if (op == "link_css_set") {
      html::Node* n = need_node(a, 1, err);
      if (!n) return false;
      std::string text;
      if (!arg_string(a, 2, text, err)) return false;
      const std::string url = element_url(n);
      if (url.empty()) {
        err = "InvalidStateError: stylesheet link has no resolvable URL";
        return false;
      }
      link_css_overrides_[n] = text;
      ++revision_;
      result = js::Value::undefined();
      return true;
    }
    // ---- inline styles
    if (op == "style_text") {
      html::Node* n = need_node(a, 1, err);
      if (!n) return false;
      const std::string* v = n->attr("style");
      result = js::Value::string_utf8(v ? *v : "");
      return true;
    }
    if (op == "set_style_text") {
      html::Node* n = need_node(a, 1, err);
      if (!n) return false;
      std::string text;
      if (!arg_string(a, 2, text, err)) return false;
      html::set_attr(*n, "style", trim_ws(text));
      ++revision_;
      result = js::Value::undefined();
      return true;
    }
    if (op == "style_get" || op == "style_priority") {
      html::Node* n = need_node(a, 1, err);
      if (!n) return false;
      std::string prop;
      if (!arg_string(a, 2, prop, err)) return false;
      const std::string raw = trim_ws(prop);
      const bool custom = raw.size() >= 2 && raw[0] == '-' && raw[1] == '-';
      const std::string lo = custom ? raw : lower_ascii(raw);
      std::string value;
      std::string priority;
      if (const std::string* st = n->attr("style")) {
        for (const html::Declaration& d : html::detail::parse_declaration_list(*st)) {
          const std::string dn = trim_ws(d.name);
          if (custom ? dn == lo : lower_ascii(dn) == lo) {
            value = d.value;
            priority = d.important ? "important" : "";
          }
        }
      }
      result = js::Value::string_utf8(op == "style_priority" ? priority : value);
      return true;
    }
    if (op == "style_set") {
      html::Node* n = need_node(a, 1, err);
      if (!n) return false;
      std::string prop, value, priority;
      if (!arg_string(a, 2, prop, err) || !arg_string(a, 3, value, err) ||
          !arg_string(a, 4, priority, err)) {
        return false;
      }
      const std::string raw = trim_ws(prop);
      const bool custom = raw.size() >= 2 && raw[0] == '-' && raw[1] == '-';
      const std::string lo = custom ? raw : lower_ascii(raw);
      const std::string val = trim_ws(value);
      std::vector<html::Declaration> decls;
      if (const std::string* st = n->attr("style")) decls = html::detail::parse_declaration_list(*st);
      bool found = false;
      std::vector<html::Declaration> next;
      for (html::Declaration& d : decls) {
        const std::string dn = trim_ws(d.name);
        if (custom ? dn == lo : lower_ascii(dn) == lo) {
          found = true;
          if (!val.empty()) {
            d.value = val;
            d.important = lower_ascii(priority) == "important";
            next.push_back(std::move(d));
          }
        } else {
          next.push_back(std::move(d));
        }
      }
      if (!val.empty() && !found) {
        html::Declaration d;
        d.name = lo;
        d.value = val;
        d.important = lower_ascii(priority) == "important";
        next.push_back(std::move(d));
      }
      std::string out;
      for (size_t i = 0; i < next.size(); ++i) {
        if (i) out += " ";
        out += next[i].name;
        out += ": ";
        out += next[i].value;
        if (next[i].important) out += " !important";
        out += ";";
      }
      if (out.empty()) html::remove_attr(*n, "style");
      else html::set_attr(*n, "style", out);
      ++revision_;
      result = js::Value::undefined();
      return true;
    }
    if (op == "style_names") {
      html::Node* n = need_node(a, 1, err);
      if (!n) return false;
      std::vector<std::string> names;
      if (const std::string* st = n->attr("style")) {
        for (const html::Declaration& d : html::detail::parse_declaration_list(*st)) names.push_back(d.name);
      }
      result = strings_value(names);
      return true;
    }

    // ---- events
    if (op == "inline_handler") {
      html::Node* n = need_node(a, 1, err);
      if (!n) return false;
      std::string type;
      if (!arg_string(a, 2, type, err)) return false;
      result = inline_handler(n, lower_ascii(type));
      return true;
    }
    if (op == "default_click") {
      html::Node* n = need_node(a, 1, err);
      if (!n) return false;
      if (n->is_html("a") || n->is_html("area")) {
        if (const std::string* href = n->attr("href")) {
          const std::string lo = lower_ascii(trim_ws(*href));
          if (lo.rfind("javascript:", 0) == 0) {
            const std::string code = href->substr(href->find(':') + 1);
            execute_script(code, "<javascript url>");
          } else if (const auto pu = net::parse_url(*href, base_ok_ ? &base_ : nullptr)) {
            Navigation nav;
            nav.kind = NavKind::Navigate;
            nav.url = pu->serialize();
            navs_.push_back(std::move(nav));
          }
        }
      } else if (n->is_html("input")) {
        std::string ty = "text";
        if (const std::string* t = n->attr("type")) ty = lower_ascii(trim_ws(*t));
        if (ty == "checkbox") {
          if (n->has_attr("checked")) html::remove_attr(*n, "checked");
          else html::set_attr(*n, "checked", "");
          ++revision_;
          fire_event_id(id_of(n), "input", true, false);
          fire_event_id(id_of(n), "change", true, false);
        } else if (ty == "radio") {
          const std::string* rname = n->attr("name");
          if (rname != nullptr && !rname->empty()) {
            auto form_owner = [](html::Node* node) {
              html::Node* p = node != nullptr ? node->parent : nullptr;
              while (p != nullptr && !p->is_html("form")) p = p->parent;
              return p;
            };
            html::Node* form = form_owner(n);
            walk_descendants(doc_->root.get(), [&](html::Node* el) {
              if (el == n || !el->is_html("input")) return false;
              const std::string* t = el->attr("type");
              if (t == nullptr || lower_ascii(trim_ws(*t)) != "radio") return false;
              const std::string* nm = el->attr("name");
              if (nm == nullptr || *nm != *rname || form_owner(el) != form) return false;
              html::remove_attr(*el, "checked");
              return false;
            });
          }
          if (!n->has_attr("checked")) {
            html::set_attr(*n, "checked", "");
            ++revision_;
          }
          fire_event_id(id_of(n), "input", true, false);
          fire_event_id(id_of(n), "change", true, false);
        } else if (ty == "submit" || ty == "image") {
          html::Node* form = n->parent;
          while (form && !form->is_html("form")) form = form->parent;
          if (form) fire_event_id(id_of(form), "submit", true, true);
        }
      } else if (n->is_html("button")) {
        std::string ty = "submit";
        if (const std::string* t = n->attr("type")) ty = lower_ascii(trim_ws(*t));
        if (ty == "submit") {
          html::Node* form = n->parent;
          while (form && !form->is_html("form")) form = form->parent;
          if (form) fire_event_id(id_of(form), "submit", true, true);
        }
      }
      result = js::Value::undefined();
      return true;
    }

    // ---- timers
    if (op == "set_timer") {
      auto t = std::make_shared<Timer>();
      t->id = next_timer_id_++;
      double delay = 0.0;
      if (!arg_number(a, 2, delay, err)) return false;
      if (delay < 0.0) delay = 0.0;
      if (delay > 2147483647.0) delay = 2147483647.0;
      t->interval_ms = static_cast<int>(delay);
      t->repeating = arg_bool(a, 3, false);
      t->due = std::chrono::steady_clock::now() + std::chrono::milliseconds(t->interval_ms);
      if (a.size() > 1 && rt_.is_callable_value(a[1])) {
        t->has_func = true;
        t->func = a[1];
      } else if (a.size() > 1 && a[1].is_string()) {
        t->code = a[1].to_utf8();
      } else {
        t->has_func = true;
        t->func = js::Value::undefined();
      }
      if (a.size() > 4 && a[4].is_object()) {
        js::Value lenv;
        double len = 0.0;
        if (rt_.get_property(a[4], "length", lenv) && rt_.to_number(lenv, len, err)) {
          for (int i = 0; i < static_cast<int>(len); ++i) {
            js::Value ev;
            if (rt_.get_element(a[4], static_cast<uint32_t>(i), ev)) t->args.push_back(ev);
          }
        }
      }
      timers_[t->id] = t;
      result = js::Value::number(static_cast<double>(t->id));
      return true;
    }
    if (op == "clear_timer") {
      double idn = 0.0;
      if (!arg_number(a, 1, idn, err)) return false;
      auto it = timers_.find(static_cast<int>(idn));
      if (it != timers_.end()) {
        it->second->cancelled = true;
        timers_.erase(it);
      }
      result = js::Value::undefined();
      return true;
    }
    if (op == "now_ms") {
      const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now() - start_time_)
                          .count();
      result = js::Value::number(static_cast<double>(ms));
      return true;
    }

    // ---- fetch / XHR
    if (op == "fetch_start") {
      RequestParts parts = parse_fetch_args(a, 1);
      if (!parts.ok) {
        err = parts.error;
        return false;
      }
      result = js::Value::number(static_cast<double>(start_fetch_job(parts.req)));
      return true;
    }
    if (op == "fetch_sync") {
      RequestParts parts = parse_fetch_args(a, 1);
      if (!parts.ok) {
        err = parts.error;
        return false;
      }
      net::Url doc_url = base_ok_ ? base_ : parts.req.url;
      net::FetchResponse resp = net::perform_fetch(parts.req, doc_url);
      result = build_result(resp);
      return true;
    }
    if (op == "font_load_face") {
      html::WebFontDescriptor desc;
      std::string v;
      const size_t fields[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
      std::string vals[11];
      for (size_t i = 0; i < 11; ++i) {
        if (!arg_string(a, fields[i], v, err)) return false;
        vals[i] = v;
      }
      std::string base_override;
      if (a.size() > 12) {
        if (!arg_string(a, 12, base_override, err)) return false;
      }
      desc.family = vals[0];
      desc.src = vals[1];
      desc.weight = vals[2].empty() ? "400" : vals[2];
      desc.style = vals[3].empty() ? "normal" : vals[3];
      desc.stretch = vals[4].empty() ? "100%" : vals[4];
      desc.unicode_range = vals[5];
      desc.display = vals[6].empty() ? "auto" : vals[6];
      desc.size_adjust = vals[7];
      desc.ascent_override = vals[8];
      desc.descent_override = vals[9];
      desc.line_gap_override = vals[10];
      result = load_font_descriptor(std::move(desc), base_override, true);
      return true;
    }

    err = "Unknown host operation: " + op;
    return false;
  }

  // --------------------------------------------------------------- ticking
  void tick() {
    if (!started_) return;
    html::ScopedWebFontRegistry font_scope(&font_registry_);
    // Keep each UI iteration short: script execution, lifecycle events,
    // timers and request callbacks share a small wall-clock slice. Work that
    // does not fit is resumed on the next tick (the browser polls every 1 ms
    // while the session has pending work).
    const auto deadline = Clock::now() + std::chrono::milliseconds(10);
    bool did_work = false;
    const auto expired = [&]() { return Clock::now() >= deadline; };
    const auto slice_over = [&]() { return did_work && expired(); };
    const bool scripts_done = advance_scripts(deadline, did_work);
    if (!slice_over()) deliver_requests();
    if (scripts_done && !events_fired_) {
      if (event_phase_ == 0 && !slice_over()) {
        did_work = true;
        event_phase_ = 1;
        ready_state_ = "interactive";
        fire_event_id(id_of(doc_->root.get()), "DOMContentLoaded", true, false);
      }
      if (event_phase_ == 1 && !slice_over()) {
        did_work = true;
        event_phase_ = 2;
        invoke_css_sync();
      }
      if (event_phase_ == 2 && !slice_over()) {
        did_work = true;
        event_phase_ = 3;
        ready_state_ = "complete";
        fire_event_id(0, "load", false, false);
        if (const html::Node* body = html::find_first(doc_->root.get(), "body")) {
          if (body->has_attr("onload")) fire_event_id(id_of(body), "load", false, false);
        }
        events_fired_ = true;
      }
    }
    if (events_fired_ && !slice_over()) {
      if (!pending_link_events_.empty()) {
        std::map<std::string, bool> pending;
        pending.swap(pending_link_events_);
        for (auto it = pending.begin(); it != pending.end(); ++it) {
          if (slice_over()) {
            for (; it != pending.end(); ++it) pending_link_events_[it->first] = it->second;
            break;
          }
          did_work = true;
          if (js_link_event_urls_.erase(it->first) > 0) invoke_link_loaded(it->first, it->second);
          else fire_link_event_direct(it->first, it->second);
        }
      }
      if (css_sync_due() && !slice_over()) {
        did_work = true;
        invoke_css_sync();
      } else if (scroll_sync_work_ && !slice_over()) {
        const auto now = std::chrono::steady_clock::now();
        if (std::chrono::duration_cast<std::chrono::milliseconds>(now - last_css_scroll_tick_).count() >= 50) {
          did_work = true;
          invoke_css_sync(true);
        }
      }
    }
    if (!slice_over()) tick_timers(deadline, did_work);
    if (!slice_over()) {
      js::Value ignored;
      std::string merr;
      if (!rt_.drain_microtasks(merr)) errors_.push_back(merr);
      (void)ignored;
    }
  }

  bool has_async_requests() const {
    for (const PendingRequest& p : requests_) {
      if (p.job) return true;
    }
    for (const auto& kv : script_jobs_) {
      if (kv.second) return true;
    }
    return false;
  }

};

ScriptSession::ScriptSession(const html::Document& source_doc, std::string document_url,
                             std::shared_ptr<StorageMap> local_storage,
                             std::shared_ptr<StorageMap> session_storage)
    : impl_(std::make_unique<Impl>(source_doc, std::move(document_url), std::move(local_storage),
                                  std::move(session_storage))) {}

ScriptSession::~ScriptSession() = default;

void ScriptSession::start() {
  if (impl_->started_) return;
  impl_->started_ = true;
  impl_->tick();
}

void ScriptSession::tick() { impl_->tick(); }

bool ScriptSession::has_pending_work() const {
  if (!impl_->started_) return false;
  if (!impl_->events_fired_) return true;
  if (!impl_->pending_link_events_.empty()) return true;
  if (!impl_->timers_.empty()) return true;
  return impl_->has_async_requests();
}

int ScriptSession::next_timeout_ms() const {
  if (!impl_->started_) return -1;
  if (!impl_->events_fired_) return impl_->has_async_requests() ? 10 : 0;
  if (!impl_->pending_link_events_.empty()) return 1;
  if (impl_->has_async_requests()) return 25;
  if (impl_->timers_.empty()) return -1;
  const auto now = std::chrono::steady_clock::now();
  int64_t best = -1;
  for (const auto& kv : impl_->timers_) {
    if (!kv.second || kv.second->cancelled) continue;
    int64_t ms = std::chrono::duration_cast<std::chrono::milliseconds>(kv.second->due - now).count();
    if (ms < 0) ms = 0;
    if (best < 0 || ms < best) best = ms;
  }
  if (best < 0) return -1;
  if (best > 60000) best = 60000;
  return static_cast<int>(best);
}

html::Document* ScriptSession::document() const { return impl_->doc_.get(); }
html::WebFontRegistry* ScriptSession::font_registry() const { return &impl_->font_registry_; }
const std::string& ScriptSession::url() const { return impl_->url_; }
uint64_t ScriptSession::revision() const { return impl_->revision_; }

std::string ScriptSession::title() const { return html::find_title(*impl_->doc_); }

const std::vector<std::string>& ScriptSession::errors() const { return impl_->errors_; }

std::vector<Navigation> ScriptSession::take_navigations() {
  std::vector<Navigation> out;
  out.swap(impl_->navs_);
  return out;
}

bool ScriptSession::dispatch_event(const html::Node* target, const std::string& type,
                                   bool bubbles, bool cancelable) {
  if (!impl_->started_) return true;
  const int id = target != nullptr ? impl_->id_of(target) : 0;
  const bool not_canceled = impl_->fire_event_id(id, type, bubbles, cancelable);
  js::Value ignored;
  std::string merr;
  if (!impl_->rt_.drain_microtasks(merr)) impl_->errors_.push_back(merr);
  (void)ignored;
  return not_canceled;
}

bool ScriptSession::dispatch_mouse_event(const html::Node* target, const std::string& type,
                                         int client_x, int client_y, int button, int buttons,
                                         bool shift, bool ctrl, bool alt, bool bubbles, bool cancelable) {
  if (!impl_->started_) return true;
  const int id = target != nullptr ? impl_->id_of(target) : 0;
  js::Value fn;
  if (!impl_->rt_.get_property(impl_->rt_.global_object(), "__btui_fire_mouse_event", fn) ||
      !impl_->rt_.is_callable_value(fn)) {
    return impl_->fire_event_id(id, type, bubbles, cancelable);
  }
  js::Value out;
  std::string err;
  if (!impl_->rt_.invoke(fn, impl_->rt_.global_object(),
                         {js::Value::number(static_cast<double>(id)), js::Value::string_utf8(type),
                          js::Value::number(static_cast<double>(client_x)),
                          js::Value::number(static_cast<double>(client_y)),
                          js::Value::number(static_cast<double>(button)),
                          js::Value::number(static_cast<double>(buttons)), js::Value::boolean(shift),
                          js::Value::boolean(ctrl), js::Value::boolean(alt), js::Value::boolean(bubbles),
                          js::Value::boolean(cancelable)},
                         out, err)) {
    if (!err.empty()) impl_->errors_.push_back(err);
    return true;
  }
  bool not_canceled = true;
  if (out.is_boolean()) not_canceled = out.boolean();
  else impl_->rt_.to_boolean(out, not_canceled);
  js::Value ignored;
  std::string merr;
  if (!impl_->rt_.drain_microtasks(merr)) impl_->errors_.push_back(merr);
  (void)ignored;
  return not_canceled;
}

bool ScriptSession::click_node(const html::Node* target, int client_x, int client_y, int button,
                               bool shift, bool ctrl, bool alt) {
  if (!impl_->started_ || target == nullptr) return true;
  const int id = impl_->id_of(target);
  const bool ok = client_x >= 0
                      ? dispatch_mouse_event(target, "click", client_x, client_y, button, 0, shift, ctrl,
                                             alt, true, true)
                      : impl_->fire_event_id(id, "click", true, true);
  if (!ok) return false;
  std::vector<js::Value> args;
  args.push_back(js::Value::string_utf8("default_click"));
  args.push_back(js::Value::number(static_cast<double>(id)));
  js::Value result;
  std::string err;
  if (!impl_->host_call(args, result, err)) {
    impl_->errors_.push_back(err.empty() ? "Default click action failed" : err);
  }
  js::Value ignored;
  std::string merr;
  if (!impl_->rt_.drain_microtasks(merr)) impl_->errors_.push_back(merr);
  (void)ignored;
  return true;
}

void ScriptSession::set_document_url(const std::string& url) {
  if (impl_->url_ == url) return;
  impl_->url_ = url;
  if (auto pu = net::parse_url(url)) {
    impl_->base_ = *pu;
    impl_->base_ok_ = true;
  }
  ++impl_->revision_;
}

void ScriptSession::set_viewport(int width, int height) {
  width = std::max(1, width);
  height = std::max(1, height);
  if (impl_->viewport_width_ == width && impl_->viewport_height_ == height) return;
  impl_->viewport_width_ = width;
  impl_->viewport_height_ = height;
  ++impl_->revision_;
  js::Value fn;
  if (impl_->rt_.get_property(impl_->rt_.global_object(), "__btui_viewport_changed", fn) &&
      impl_->rt_.is_callable_value(fn)) {
    js::Value out;
    std::string err;
    if (!impl_->rt_.invoke(fn, impl_->rt_.global_object(), {}, out, err) && !err.empty())
      impl_->errors_.push_back(err);
  }
  if (impl_->started_ && impl_->events_fired_) impl_->invoke_css_sync();
}

void ScriptSession::set_external_css(std::map<std::string, std::string> css, bool defer_link_events) {
  if (impl_->external_css_ == css) return;
  std::vector<std::pair<std::string, bool>> events;
  for (const auto& kv : css) {
    if (impl_->external_css_.find(kv.first) == impl_->external_css_.end()) {
      events.emplace_back(kv.first, true);
    }
  }
  for (const auto& kv : impl_->external_css_) {
    if (css.find(kv.first) == css.end()) events.emplace_back(kv.first, false);
  }
  bool has_font_face = false;
  size_t total_css = 0;
  for (const auto& kv : css) {
    total_css += kv.second.size();
    if (kv.second.find("@font-face") != std::string::npos) has_font_face = true;
  }
  // Keep the JS FontFace scan (document.fonts) for normally sized sheets with
  // @font-face; large CSS collections use the C++ scanner + direct events so
  // the interpreter does not walk megabytes of rules on the UI thread.
  const bool js_font_scan = has_font_face && total_css <= 256u * 1024u;
  if (defer_link_events) {
    for (const auto& ev : events) {
      if (!ev.second) {
        impl_->js_link_event_urls_.erase(ev.first);
        continue;
      }
      const auto it = css.find(ev.first);
      if (it != css.end()) impl_->scan_css_font_faces(it->second, ev.first);
      if (js_font_scan) impl_->js_link_event_urls_.insert(ev.first);
      else impl_->js_link_event_urls_.erase(ev.first);
    }
  }
  impl_->external_css_ = std::move(css);
  if (!defer_link_events) ++impl_->revision_;
  for (const auto& ev : events) {
    if (!defer_link_events && impl_->started_ && impl_->events_fired_) {
      impl_->invoke_link_loaded(ev.first, ev.second);
    } else {
      impl_->pending_link_events_[ev.first] = ev.second;
    }
  }
}

void ScriptSession::set_scroll_state(int scroll_x_px, int scroll_y_px, int viewport_w_px,
                                     int viewport_h_px, int content_height_px, int content_width_px) {
  const int sx = std::max(0, scroll_x_px);
  const int sy = std::max(0, scroll_y_px);
  const int vw = std::max(1, viewport_w_px);
  const int vh = std::max(1, viewport_h_px);
  const int ch = std::max(vh, content_height_px);
  const int cw = std::max(vw, content_width_px);
  if (impl_->scroll_x_px_ == sx && impl_->scroll_y_px_ == sy &&
      impl_->scroll_viewport_w_px_ == vw && impl_->scroll_viewport_h_px_ == vh &&
      impl_->scroll_content_h_px_ == ch && impl_->scroll_content_w_px_ == cw) {
    return;
  }
  impl_->scroll_x_px_ = sx;
  impl_->scroll_y_px_ = sy;
  impl_->scroll_viewport_w_px_ = vw;
  impl_->scroll_viewport_h_px_ = vh;
  impl_->scroll_content_h_px_ = ch;
  impl_->scroll_content_w_px_ = cw;
  ++impl_->scroll_epoch_;
  if (impl_->started_ && impl_->events_fired_) impl_->invoke_css_sync(true);
}

bool ScriptSession::take_page_scroll_request(int& scroll_x_px, int& scroll_y_px) {
  if (impl_->pending_scroll_x_px_ < 0 && impl_->pending_scroll_y_px_ < 0) return false;
  scroll_x_px = std::max(0, impl_->pending_scroll_x_px_);
  scroll_y_px = std::max(0, impl_->pending_scroll_y_px_);
  impl_->pending_scroll_x_px_ = -1;
  impl_->pending_scroll_y_px_ = -1;
  return true;
}

void ScriptSession::set_scroll_offset_node(const html::Node* node, int scroll_left_px, int scroll_top_px) {
  if (node == nullptr) return;
  const int id = impl_->id_of(node);
  impl_->scroll_offsets_px_[id] = {std::max(0, scroll_left_px), std::max(0, scroll_top_px)};
  ++impl_->scroll_epoch_;
  ++impl_->revision_;
  if (impl_->started_ && impl_->events_fired_) impl_->invoke_css_sync(true);
}

std::map<const html::Node*, std::pair<int, int>> ScriptSession::scroll_offsets_cells() const {
  std::map<const html::Node*, std::pair<int, int>> out;
  for (const auto& kv : impl_->scroll_offsets_px_) {
    if (kv.first <= 0 || static_cast<size_t>(kv.first) >= impl_->id_nodes_.size()) continue;
    const html::Node* n = impl_->id_nodes_[static_cast<size_t>(kv.first)];
    if (n != nullptr) out[n] = {std::max(0, kv.second.first) / 8, std::max(0, kv.second.second) / 18};
  }
  return out;
}

void ScriptSession::notify_stylesheet_loaded(const std::string& href, bool ok) {
  if (href.empty()) return;
  ++impl_->revision_;
  if (!impl_->started_ || !impl_->events_fired_) {
    impl_->pending_link_events_[href] = ok;
    return;
  }
  impl_->invoke_link_loaded(href, ok);
}

const std::map<const html::Node*, std::string>& ScriptSession::link_css_overrides() const {
  return impl_->link_css_overrides_;
}

const std::map<std::string, html::PropertyRegistration>& ScriptSession::registered_properties() const {
  return impl_->registered_props_;
}

}  // namespace btui::dom
