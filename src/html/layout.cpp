#include "html/layout.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "html/text.hpp"
#include "image/art.hpp"
#include "image/decode.hpp"
#include "net/url.hpp"
#include "svg/svg.hpp"
#include "term/screen.hpp"

namespace btui::html {

namespace {

constexpr int kMaxDepth = 128;
constexpr size_t kMaxLines = 40000;
constexpr size_t kMaxControls = 4000;
constexpr size_t kMaxLinks = 8000;
constexpr int kLinkColor = 75;       // bright blue, readable on dark and light terminals
constexpr int kFieldDefaultCells = 20;  // default text field width in cells (HTML "size" default)
constexpr int kMinTabCols = 4;

bool is_space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }

std::string to_lower(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (char c : s) out.push_back((c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c);
  return out;
}

bool iequals(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    const char x = (a[i] >= 'A' && a[i] <= 'Z') ? static_cast<char>(a[i] - 'A' + 'a') : a[i];
    const char y = (b[i] >= 'A' && b[i] <= 'Z') ? static_cast<char>(b[i] - 'A' + 'a') : b[i];
    if (x != y) return false;
  }
  return true;
}

std::string_view trim_view(std::string_view s) {
  size_t a = 0;
  size_t b = s.size();
  while (a < b && is_space(s[a])) ++a;
  while (b > a && is_space(s[b - 1])) --b;
  return s.substr(a, b - a);
}

// HTML dimension attributes (input size, textarea cols/rows): leading
// whitespace, an optional '+', then decimal digits. Anything else -> def.
int dim_attr(const Node* el, const char* name, int def, int lo, int hi) {
  const std::string* sv = el->attr(name);
  if (sv == nullptr) return def;
  size_t i = 0;
  while (i < sv->size() && is_space((*sv)[i])) ++i;
  if (i < sv->size() && (*sv)[i] == '+') ++i;
  long long v = 0;
  bool digits = false;
  while (i < sv->size() && (*sv)[i] >= '0' && (*sv)[i] <= '9') {
    digits = true;
    if (v <= 1000000) v = v * 10 + ((*sv)[i] - '0');
    ++i;
  }
  if (!digits) return def;
  if (v < lo) return lo;
  if (v > hi) return hi;
  return static_cast<int>(v);
}

// Marker for an unordered list at nesting level 0 (disc), 1 (circle), 2+ (square).
const char* bullet_marker(int level) {
  if (level == 0) return "\xE2\x80\xA2 ";  // U+2022 bullet
  if (level == 1) return "\xE2\x97\xA6 ";  // U+25E6 white bullet
  return "\xE2\x96\xAA ";                   // U+25AA black small square
}

// Collapses runs of ASCII whitespace into single spaces and trims both ends.
std::string collapse_ws(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  bool pending = false;
  for (char c : s) {
    if (is_space(c)) {
      pending = !out.empty();
      continue;
    }
    if (pending && !out.empty()) out.push_back(' ');
    pending = false;
    out.push_back(c);
  }
  return out;
}

int cells_of(std::string_view utf8) {
  int w = 0;
  size_t i = 0;
  while (i < utf8.size()) {
    const char32_t cp = term::next_cp(utf8, i);
    const int cw = term::char_width(cp);
    if (cw > 0) w += cw;
  }
  return w;
}

// Truncates or pads s to exactly want display cells.
std::string fit_cells(std::string_view s, int want) {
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

struct InlineItem {
  enum class Kind { Text, Atom, Break };
  Kind kind = Kind::Text;
  std::string text;
  term::Style st;
  int link = -1;
  int control = -1;
  bool widget = false;
  bool field = false;
  bool caret = false;
};

struct PendingSpace {
  bool active = false;
  term::Style st;
  int link = -1;
  int control = -1;
  bool widget = false;
  bool field = false;
};

// The inline formatting context of the block currently being laid out. base is
// the column (within the current line sink) where content starts and avail is
// the width available from that column.
struct Flow {
  int base = 0;
  int avail = 80;
  TextAlign align = TextAlign::Left;
  int first_indent = 0;
};

struct Row {
  std::vector<const Node*> cells;
  std::vector<ComputedStyle> styles;
};

class Engine {
 public:
  Engine(const Document& doc, PageState& state, const std::string& base_url, int width,
         const std::map<std::string, ImageResource>* images, ImageCellPixels cell_pixels)
      : doc_(doc), state_(state), base_url_(base_url), width_(std::max(8, width)), images_(images),
        cell_px_(cell_pixels) {
    if (const auto u = net::parse_url(base_url_)) {
      base_obj_ = *u;
      base_ok_ = true;
    }
  }

  RenderedPage run() {
    collect_style_sheets(doc_, sheet_);
    apply_base_element(doc_.root.get(), 0);
    out_ = &top_;
    const Flow root{0, width_, TextAlign::Left, 0};
    cur_flow_ = root;
    if (doc_.root != nullptr) walk_node(doc_.root.get(), root_style(), 0);
    flush();
    // Reconcile state with the controls actually present.
    page_.lines = std::move(top_);
    if (state_.values.size() > page_.controls.size()) state_.values.resize(page_.controls.size());
    while (state_.values.size() < page_.controls.size()) state_.values.emplace_back();
    if (state_.focus < -1 || state_.focus >= static_cast<int>(page_.controls.size())) state_.focus = -1;
    if (state_.focus_link < -1 || state_.focus_link >= static_cast<int>(page_.links.size())) state_.focus_link = -1;
    if (page_.lines.size() > kMaxLines) page_.lines.resize(kMaxLines);
    return std::move(page_);
  }

 private:
  // The first <base href> in tree order sets the document base URL used to
  // resolve relative links and form actions (HTML: document base URL).
  void apply_base_element(const Node* n, int depth) {
    if (n == nullptr || depth > kMaxDepth || !base_pending_) return;
    if (n->type == NodeType::Element && n->ns == Namespace::Html && n->name == "base" && n->has_attr("href")) {
      base_pending_ = false;
      const std::string href = *n->attr("href");
      if (!href.empty()) {
        if (const auto u = net::parse_url(href, base_ok_ ? &base_obj_ : nullptr); u) {
          base_obj_ = *u;
          base_ok_ = true;
        }
      }
      return;
    }
    for (const auto& c : n->children) apply_base_element(c.get(), depth + 1);
  }

  // ---------------------------------------------------------------- styles
  ComputedStyle compute_style(const Node& el, const ComputedStyle& parent) const {
    ComputedStyle st = ua_style(el, parent);
    if (st.display == Display::None) return st;
    sheet_.apply(el, st);
    if (const std::string* style_attr = el.attr("style"); style_attr != nullptr && !style_attr->empty()) {
      StylePatch patch;
      parse_declarations(*style_attr, patch);
      patch.apply_to(st);
    }
    return st;
  }

  term::Style run_style(const ComputedStyle& st) const {
    term::Style s;
    s.bold = st.bold;
    s.underline = st.underline;
    s.fg = st.fg;
    if (st.link && s.fg.v < 0) s.fg = term::Color{kLinkColor};
    s.bg = st.bg;
    return s;
  }

  // ------------------------------------------------------------- resources
  int add_link(const Node& el) {
    const std::string* href = el.attr("href");
    if (href == nullptr || href->empty()) return -1;
    if (page_.links.size() >= kMaxLinks) return -1;
    LinkInfo li;
    li.href = *href;
    const std::string lo = to_lower(trim_view(*href));
    if (lo.empty() || lo.rfind("javascript:", 0) == 0) {
      li.resolved.clear();
    } else if (const auto parsed = net::parse_url(*href, base_ok_ ? &base_obj_ : nullptr); parsed) {
      li.resolved = parsed->serialize();
    } else {
      li.resolved = *href;
    }
    const int idx = static_cast<int>(page_.links.size());
    page_.links.push_back(std::move(li));
    return idx;
  }

  int add_form(const Node& el) {
    FormInfo fi;
    const std::string* action = el.attr("action");
    fi.action = action != nullptr ? *action : std::string();
    const std::string target = fi.action.empty() ? base_url_ : fi.action;
    std::string resolved;
    if (const auto u = net::parse_url(target, base_ok_ ? &base_obj_ : nullptr)) resolved = u->serialize();
    else resolved = target;
    fi.resolved_action = resolved;
    const std::string* method = el.attr("method");
    fi.method = (method != nullptr && iequals(trim_view(*method), "post")) ? "post" : "get";
    const int idx = static_cast<int>(page_.forms.size());
    page_.forms.push_back(std::move(fi));
    return idx;
  }

  // Adds a control; def is the initial value used when state has no entry yet.
  int add_control(ControlInfo info, PageState::Value def) {
    if (page_.controls.size() >= kMaxControls) return -1;
    const int idx = static_cast<int>(page_.controls.size());
    page_.controls.push_back(std::move(info));
    while (state_.values.size() <= static_cast<size_t>(idx)) state_.values.push_back(std::move(def));
    return idx;
  }

  // ---------------------------------------------------- inline item helpers
  void push_text(std::string text, const term::Style& st, int link, int control, bool widget, bool field) {
    if (text.empty()) return;
    InlineItem it;
    it.kind = InlineItem::Kind::Text;
    it.text = std::move(text);
    it.st = st;
    it.link = link;
    it.control = control;
    it.widget = widget;
    it.field = field;
    pend_.push_back(std::move(it));
  }

  void push_atom(std::string text, const term::Style& st, int link, int control, bool widget, bool field, bool caret = false) {
    if (text.empty()) return;
    InlineItem it;
    it.kind = InlineItem::Kind::Atom;
    it.text = std::move(text);
    it.st = st;
    it.link = link;
    it.control = control;
    it.widget = widget;
    it.field = field;
    it.caret = caret;
    pend_.push_back(std::move(it));
  }

  void push_break() {
    InlineItem it;
    it.kind = InlineItem::Kind::Break;
    pend_.push_back(std::move(it));
  }

  // ------------------------------------------------------------ text nodes
  void add_text(const std::string& raw, const ComputedStyle& st) {
    if (!st.visible || raw.empty()) return;
    const term::Style rs = run_style(st);
    if (st.pre_space) {
      // Preserved whitespace: split on newlines; expand tabs to 8-column stops.
      std::string seg;
      int col = 0;
      auto flush_seg = [&]() {
        if (!seg.empty()) push_atom(seg, rs, -1, -1, false, false);
        seg.clear();
      };
      for (size_t i = 0; i < raw.size(); ++i) {
        const char c = raw[i];
        if (c == '\n') {
          flush_seg();
          push_break();
          col = 0;
        } else if (c == '\r') {
          continue;
        } else if (c == '\t') {
          const int spaces = 8 - (col % 8);
          seg.append(static_cast<size_t>(spaces), ' ');
          col += spaces;
        } else if (static_cast<unsigned char>(c) < 0x20 || static_cast<unsigned char>(c) == 0x7F) {
          continue;
        } else {
          if ((static_cast<unsigned char>(c) & 0xC0) != 0x80) col += 1;
          seg.push_back(c);
        }
      }
      flush_seg();
      return;
    }
    // Normal / pre-line: collapse ASCII whitespace to single spaces; pre-line
    // keeps newlines as line breaks.
    std::string out;
    for (size_t i = 0; i < raw.size(); ++i) {
      const char c = raw[i];
      if (c == '\n' && st.pre_line) {
        if (!out.empty()) {
          push_text(out, rs, -1, -1, false, false);
          out.clear();
        }
        push_break();
      } else if (is_space(c)) {
        if (out.empty() || out.back() != ' ') out.push_back(' ');
      } else if (static_cast<unsigned char>(c) >= 0x20 && static_cast<unsigned char>(c) != 0x7F) {
        out.push_back(c);
      }
    }
    if (!out.empty()) push_text(out, rs, -1, -1, false, false);
  }

  // --------------------------------------------------------------- wrapping
  struct LineBuild {
    std::vector<PageRun> runs;
    int width = 0;
  };

  static void append_run(LineBuild& lb, const PageRun& run) {
    if (run.text.empty()) return;
    if (!lb.runs.empty() && lb.runs.back().style == run.style && lb.runs.back().link == run.link &&
        lb.runs.back().control == run.control && lb.runs.back().widget == run.widget &&
        lb.runs.back().field_text == run.field_text && lb.runs.back().caret == run.caret) {
      lb.runs.back().text += run.text;
      lb.runs.back().field_text = lb.runs.back().field_text || run.field_text;
    } else {
      lb.runs.push_back(run);
    }
    lb.width += cells_of(run.text);
  }

  // Finishes one line: pads to flow.base (+ left_extra) and aligns within
  // line_avail. Empty lines are stored without padding.
  void emit_line(LineBuild& lb, const Flow& flow, int left_extra, int line_avail, bool blank_ok) {
    PageLine line;
    if (!lb.runs.empty() || blank_ok) {
      int offset = 0;
      if (lb.width > 0) {
        const int room = std::max(0, line_avail - lb.width);
        if (flow.align == TextAlign::Center) offset = room / 2;
        else if (flow.align == TextAlign::Right) offset = room;
      }
      const int pad = lb.runs.empty() ? 0 : flow.base + left_extra + offset;
      if (pad > 0) {
        PageRun pr;
        pr.text.assign(static_cast<size_t>(pad), ' ');
        line.runs.push_back(std::move(pr));
      }
      for (auto& r : lb.runs) line.runs.push_back(std::move(r));
    }
    lb.runs.clear();
    lb.width = 0;
    out_->push_back(std::move(line));
  }

  // Wraps the pending inline items into lines and appends them to out_.
  void flush() {
    if (pend_.empty()) return;
    const Flow flow = cur_flow_;
    LineBuild lb;
    PendingSpace space;
    bool first_line = true;
    int left_extra = flow.first_indent != 0 ? flow.first_indent : 0;
    int line_avail = std::max(1, flow.avail - left_extra);

    auto new_line = [&]() {
      emit_line(lb, flow, left_extra, line_avail, true);
      first_line = false;
      left_extra = 0;
      line_avail = std::max(1, flow.avail);
    };
    (void)first_line;

    auto place_chunked = [&](std::string_view text, const InlineItem& it) {
      // Unbreakable text wider than a whole line: split at cell boundaries.
      size_t i = 0;
      std::string chunk;
      int cw = 0;
      while (i < text.size()) {
        const size_t start = i;
        const char32_t cp = term::next_cp(text, i);
        const int cwid = std::max(1, term::char_width(cp));
        if (cw > 0 && cw + cwid > line_avail) {
          PageRun r;
          r.text = chunk;
          r.style = it.st;
          r.link = it.link;
          r.control = it.control;
          r.widget = it.widget;
          r.field_text = it.field;
          r.caret = it.caret;
          append_run(lb, r);
          chunk.clear();
          cw = 0;
          new_line();
        }
        chunk.append(text.substr(start, i - start));
        cw += cwid;
      }
      if (!chunk.empty()) {
        PageRun r;
        r.text = chunk;
        r.style = it.st;
        r.link = it.link;
        r.control = it.control;
        r.widget = it.widget;
        r.field_text = it.field;
        r.caret = it.caret;
        append_run(lb, r);
      }
    };

    auto place_word = [&](std::string_view word, const InlineItem& it) {
      const int w = cells_of(word);
      if (w == 0) return;
      const int sp = space.active ? 1 : 0;
      if (lb.width > 0 && lb.width + sp + w > line_avail) {
        space.active = false;
        new_line();
      }
      if (space.active && lb.width > 0) {
        PageRun sr;
        sr.text = " ";
        sr.style = space.st;
        sr.link = space.link;
        sr.control = space.control;
        sr.widget = space.widget;
        sr.field_text = space.field;
        append_run(lb, sr);
      }
      space.active = false;
      if (w > line_avail && lb.width == 0) {
        place_chunked(word, it);
        return;
      }
      PageRun r;
      r.text = std::string(word);
      r.style = it.st;
      r.link = it.link;
      r.control = it.control;
      r.widget = it.widget;
      r.field_text = it.field;
      r.caret = it.caret;
      append_run(lb, r);
    };

    for (const InlineItem& it : pend_) {
      if (it.kind == InlineItem::Kind::Break) {
        space.active = false;
        new_line();
        continue;
      }
      if (it.kind == InlineItem::Kind::Text) {
        size_t i = 0;
        const std::string& t = it.text;
        while (i < t.size()) {
          if (t[i] == ' ') {
            if (lb.width > 0 || !lb.runs.empty()) {
              space.active = true;
              space.st = it.st;
              space.link = it.link;
              space.control = it.control;
              space.widget = it.widget;
              space.field = it.field;
            }
            ++i;
            continue;
          }
          size_t j = i;
          while (j < t.size() && t[j] != ' ') ++j;
          place_word(std::string_view(t).substr(i, j - i), it);
          i = j;
        }
        continue;
      }
      // Atom: unbreakable, but a pending collapsed space before it is kept
      // when it fits on the current line.
      const int w = cells_of(it.text);
      if (w == 0) {
        space.active = false;
        continue;
      }
      if (space.active && lb.width > 0) {
        if (lb.width + 1 + w > line_avail) {
          new_line();
        } else {
          PageRun sr;
          sr.text = " ";
          sr.style = space.st;
          sr.link = -1;
          sr.control = -1;
          append_run(lb, sr);
        }
      }
      space.active = false;
      if (lb.width > 0 && lb.width + w > line_avail) new_line();
      if (w > line_avail && lb.width == 0) place_chunked(it.text, it);
      else {
        PageRun r;
        r.text = it.text;
        r.style = it.st;
        r.link = it.link;
        r.control = it.control;
        r.widget = it.widget;
        r.field_text = it.field;
        r.caret = it.caret;
        append_run(lb, r);
      }
    }
    if (!lb.runs.empty()) emit_line(lb, flow, left_extra, line_avail, false);
    pend_.clear();
  }

  // ---------------------------------------------------------- block helpers
  void push_blank_line() { out_->push_back(PageLine{}); }

  void space_before(int lines) {
    if (lines <= 0 || out_->empty()) return;
    if (!out_->back().runs.empty()) push_blank_line();
  }

  void space_after(int lines) {
    if (lines <= 0 || out_->empty()) return;
    if (!out_->back().runs.empty()) push_blank_line();
  }

  Flow child_flow(const Flow& parent, const ComputedStyle& st) const {
    Flow f;
    f.base = parent.base + st.indent;
    f.avail = std::max(1, parent.avail - st.indent);
    f.align = st.align;
    f.first_indent = st.text_indent;
    return f;
  }

  // Lays out the children of container into a separate line sink using flow.
  // Assumes pend_ is empty (the caller flushed its inline content first).
  std::vector<PageLine> layout_subtree(const Node* container, const ComputedStyle& st, const Flow& flow, int depth) {
    std::vector<PageLine> sink;
    std::vector<PageLine>* saved_out = out_;
    const Flow saved_flow = cur_flow_;
    out_ = &sink;
    cur_flow_ = flow;
    pend_.clear();
    walk_children(container, st, depth + 1);
    flush();
    out_ = saved_out;
    cur_flow_ = saved_flow;
    return sink;
  }

  // ----------------------------------------------------------- svg & media
  void render_svg(const Node* el, const Flow& flow) {
    flush();
    const int cols = std::clamp(std::min(60, flow.avail), 8, 60);
    const std::string art = svg::render_html(*el, cols);
    if (art.empty()) return;
    size_t i = 0;
    while (i < art.size()) {
      size_t e = i;
      while (e < art.size() && art[e] != '\n') ++e;
      PageLine line;
      if (e > i) {
        PageRun r;
        r.text = art.substr(i, e - i);
        line.runs.push_back(std::move(r));
      }
      out_->push_back(std::move(line));
      if (e >= art.size()) break;
      i = e + 1;
    }
  }

  // Draws character art for an image as a block at the current flow position,
  // honouring the flow's text alignment (e.g. inside <center>).
  void render_image_art(const image::Image& img, const ComputedStyle& st, int disp_w = 0, int disp_h = 0) {
    const Flow f = cur_flow_;
    image::ArtSpec spec;
    spec.max_cols = std::max(1, f.avail);
    spec.cell_w = cell_px_.w;
    spec.cell_h = cell_px_.h;
    spec.disp_w = disp_w;
    spec.disp_h = disp_h;
    const image::Art art = image::render_ascii(img, spec);
    if (art.empty()) return;
    flush();
    const term::Style base = run_style(st);
    int offset = 0;
    if (f.align == TextAlign::Center) offset = std::max(0, (f.avail - art.cols) / 2);
    else if (f.align == TextAlign::Right) offset = std::max(0, f.avail - art.cols);
    const int pad_cols = f.base + offset;
    for (int y = 0; y < art.rows; ++y) {
      PageLine line;
      if (pad_cols > 0) {
        PageRun pad;
        pad.text.assign(static_cast<size_t>(pad_cols), ' ');
        line.runs.push_back(std::move(pad));
      }
      for (int x = 0; x < art.cols;) {
        const image::ArtCell& c0 = art.at(x, y);
        int xe = x + 1;
        while (xe < art.cols) {
          const image::ArtCell& c1 = art.at(xe, y);
          if (c1.ch != c0.ch || c1.fg.v != c0.fg.v || c1.bg.v != c0.bg.v) break;
          ++xe;
        }
        PageRun run;
        run.style = base;
        run.style.fg = c0.fg;
        run.style.bg = c0.bg;
        run.text.reserve(static_cast<size_t>(xe - x) * 3);
        for (int k = x; k < xe; ++k) term::append_utf8(run.text, c0.ch);
        line.runs.push_back(std::move(run));
        x = xe;
      }
      out_->push_back(std::move(line));
    }
    space_after(st.margin_after);
  }

  // HTML "rules for parsing non-negative integers" for an <img> width/height
  // attribute, in CSS pixels: leading whitespace, digits, trailing junk ignored.
  // Missing, negative or non-numeric values give 0; values are capped.
  static int px_dim_attr(const Node* el, const char* name) {
    const std::string* v = el->attr(name);
    if (v == nullptr) return 0;
    size_t i = 0;
    while (i < v->size() && is_space((*v)[i])) ++i;
    int n = 0;
    bool any = false;
    while (i < v->size() && (*v)[i] >= '0' && (*v)[i] <= '9') {
      any = true;
      if (n < 100000) n = n * 10 + ((*v)[i] - '0');
      ++i;
    }
    return any ? std::min(n, 100000) : 0;
  }

  void render_image(const Node* el, const ComputedStyle& st) {
    // HTML: the width/height attributes give the display size in CSS pixels;
    // with only one of them the other follows the image's aspect ratio.
    const auto display_size = [&](const image::Image& img, int& dw, int& dh) {
      dw = px_dim_attr(el, "width");
      dh = px_dim_attr(el, "height");
      if (img.width <= 0 || img.height <= 0) return;
      if (dw > 0 && dh == 0) {
        dh = std::max(1, static_cast<int>(std::lround(static_cast<double>(dw) * img.height / img.width)));
      } else if (dh > 0 && dw == 0) {
        dw = std::max(1, static_cast<int>(std::lround(static_cast<double>(dh) * img.width / img.height)));
      }
    };
    if (st.visible) {
      if (const std::string* src = el->attr("src"); src != nullptr && !src->empty()) {
        const std::string_view sv = trim_view(*src);
        if (sv.size() >= 5 && iequals(sv.substr(0, 5), "data:")) {
          // A data:image/png or data:image/gif URI is decoded and drawn inline.
          if (sv.size() <= 8u * 1024u * 1024u) {
            image::Image img;
            std::string err;
            if (image::decode_image_data_uri(sv, img, err)) {
              int dw = 0, dh = 0;
              display_size(img, dw, dh);
              render_image_art(img, st, dw, dh);
              return;
            }
          }
        } else if (images_ != nullptr) {
          // A remote image fetched for the document, keyed by absolute URL and
          // resolved against the document base URL (including <base href>).
          std::string resolved;
          if (const auto u = net::parse_url(sv, base_ok_ ? &base_obj_ : nullptr)) resolved = u->serialize();
          if (!resolved.empty()) {
            const auto it = images_->find(resolved);
            if (it != images_->end() && it->second.image != nullptr && !it->second.image->empty()) {
              int dw = 0, dh = 0;
              display_size(*it->second.image, dw, dh);
              render_image_art(*it->second.image, st, dw, dh);
              return;
            }
          }
        }
      }
    }
    const std::string* alt = el->attr("alt");
    if (alt == nullptr || alt->empty() || !st.visible) return;
    push_atom("[" + collapse_ws(*alt) + "]", run_style(st), -1, -1, false, false);
  }

  void render_hr(const ComputedStyle& st, const Flow& flow) {
    const int n = std::max(4, std::min(flow.avail, 200));
    PageRun r;
    r.style = run_style(st);
    for (int i = 0; i < n; ++i) r.text += "\xE2\x94\x80";  // U+2500
    PageLine line;
    if (flow.base > 0) {
      PageRun pad;
      pad.text.assign(static_cast<size_t>(flow.base), ' ');
      line.runs.push_back(std::move(pad));
    }
    line.runs.push_back(std::move(r));
    out_->push_back(std::move(line));
  }

  // --------------------------------------------------------- form controls
  // Splits fitted (exact cell width) at cell offsets [from, to).
  static std::string cell_slice(std::string_view fitted, int from, int to) {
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
    while (cells_of(out) < to - from) out.push_back(' ');
    return out;
  }

  // Number of display cells in the first n bytes of utf8.
  static int prefix_cells(std::string_view utf8, size_t n) {
    n = std::min(n, utf8.size());
    int w = 0;
    size_t i = 0;
    while (i < n) {
      const char32_t cp = term::next_cp(utf8, i);
      const int cw = term::char_width(cp);
      if (cw > 0) w += cw;
    }
    return w;
  }

  // Emits the editable part of a text control as atoms, splitting at the
  // caret when focused so the caret cell becomes its own reversed run.
  void emit_field_run(int control, std::string_view shown, size_t caret_cells, bool focused, const term::Style& rs,
                      int min_cells) {
    const int want = std::max(min_cells, cells_of(shown));
    const std::string fitted = fit_cells(shown, want);
    if (!focused) {
      push_atom(fitted, rs, -1, control, true, true);
      return;
    }
    const int cc = std::clamp(static_cast<int>(caret_cells), 0, want);
    const std::string pre = cc > 0 ? cell_slice(fitted, 0, cc) : std::string();
    const std::string mid = cell_slice(fitted, cc, cc + 1);
    const std::string post = cc + 1 < want ? cell_slice(fitted, cc + 1, want) : std::string();
    if (!pre.empty()) push_atom(pre, rs, -1, control, true, true);
    push_atom(mid, rs, -1, control, true, true, true);
    if (!post.empty()) push_atom(post, rs, -1, control, true, true);
  }

  // What a password field shows: one bullet per code point.
  static std::string password_bullets(std::string_view text) {
    std::string bullets;
    size_t i = 0;
    while (i < text.size()) {
      (void)term::next_cp(text, i);
      bullets += "\xE2\x80\xA2";  // U+2022 bullet
    }
    return bullets;
  }

  void render_select(const Node* el, const ComputedStyle& st) {
    ControlInfo c;
    c.kind = ControlInfo::Kind::Select;
    if (const std::string* n = el->attr("name")) c.name = *n;
    c.disabled = el->has_attr("disabled");
    c.form = cur_form_;
    int selected = 0;
    int opt_index = 0;
    auto add_option = [&](const Node* opt) {
      if (!opt->is_html("option")) return;
      std::string label;
      if (const std::string* l = opt->attr("label"); l != nullptr && !l->empty()) label = collapse_ws(*l);
      else label = collapse_ws(text_content(opt));
      std::string value = label;
      if (const std::string* v = opt->attr("value")) value = *v;
      c.options.push_back(std::move(label));
      c.option_values.push_back(std::move(value));
      if (opt->has_attr("selected")) selected = opt_index;
      ++opt_index;
    };
    for (const auto& child : el->children) {
      if (!child->is_element() || child->ns != Namespace::Html) continue;
      if (child->name == "option") add_option(child.get());
      else if (child->name == "optgroup") {
        for (const auto& oc : child->children) {
          if (oc->is_element() && oc->ns == Namespace::Html) add_option(oc.get());
        }
      }
    }
    c.default_selected = selected;
    PageState::Value def;
    def.selected = selected;
    const int idx = add_control(std::move(c), def);
    if (idx < 0 || !st.visible) return;
    const ControlInfo& cc = page_.controls[static_cast<size_t>(idx)];
    const PageState::Value& v = state_.values[static_cast<size_t>(idx)];
    std::string label = cc.options.empty()
                            ? std::string(8, ' ')
                            : cc.options[static_cast<size_t>(std::clamp(v.selected, 0, static_cast<int>(cc.options.size()) - 1))];
    push_atom("[ " + label + " \xE2\x96\xBE ]", run_style(st), -1, idx, true, false);
  }

  void render_button(const Node* el, const ComputedStyle& st) {
    ControlInfo c;
    const std::string* type = el->attr("type");
    const std::string ty = type != nullptr ? to_lower(trim_view(*type)) : std::string("submit");
    if (ty == "reset") c.kind = ControlInfo::Kind::Reset;
    else if (ty == "button") c.kind = ControlInfo::Kind::Button;
    else c.kind = ControlInfo::Kind::Submit;
    if (const std::string* n = el->attr("name")) c.name = *n;
    std::string label = collapse_ws(text_content(el));
    if (label.empty()) {
      if (const std::string* v = el->attr("value")) label = collapse_ws(*v);
    }
    if (label.empty()) label = c.kind == ControlInfo::Kind::Reset ? "Reset" : "Submit";
    c.value = label;
    c.form = cur_form_;
    c.disabled = el->has_attr("disabled");
    const int idx = add_control(std::move(c), PageState::Value{});
    if (idx < 0 || !st.visible) return;
    push_atom("[ " + label + " ]", run_style(st), -1, idx, true, false);
  }

  void render_textarea(const Node* el, const ComputedStyle& st, const Flow& parent_flow) {
    ControlInfo c;
    c.kind = ControlInfo::Kind::Textarea;
    if (const std::string* n = el->attr("name")) c.name = *n;
    if (const std::string* p = el->attr("placeholder")) c.placeholder = collapse_ws(*p);
    c.form = cur_form_;
    c.disabled = el->has_attr("disabled");
    std::string text;
    for (const auto& child : el->children) {
      if (child->type == NodeType::Text) text += child->text;
    }
    // HTML ignores a single leading newline in a textarea's content.
    if (!text.empty() && text[0] == '\n') text.erase(0, 1);
    c.default_text = text;
    PageState::Value def;
    def.text = text;
    def.caret = text.size();
    const int idx = add_control(std::move(c), def);
    if (idx < 0) return;
    flush();
    space_before(st.margin_before);
    const Flow cf = child_flow(parent_flow, st);
    if (st.visible) {
      const ControlInfo& cc = page_.controls[static_cast<size_t>(idx)];
      const PageState::Value& v = state_.values[static_cast<size_t>(idx)];
      const term::Style rs = run_style(st);
      const bool focused = state_.focus == idx;
      const std::string shown = v.text.empty() && !focused && !cc.placeholder.empty() ? cc.placeholder : v.text;
      const size_t caret = std::min(v.caret, v.text.size());
      // HTML: cols/rows set the visible character box (defaults 20 x 2).
      const int cols = dim_attr(el, "cols", kFieldDefaultCells, 1, 200);
      const int rows = dim_attr(el, "rows", 2, 1, 200);
      const int inner = std::max(1, std::min(cols, cf.avail - 4));
      int emitted = 0;
      size_t start = 0;
      for (;;) {
        const size_t nl = shown.find('\n', start);
        const std::string seg = shown.substr(start, nl == std::string::npos ? std::string::npos : nl - start);
        PageLine line;
        if (cf.base > 0) {
          PageRun pad;
          pad.text.assign(static_cast<size_t>(cf.base), ' ');
          line.runs.push_back(std::move(pad));
        }
        PageRun a;
        a.text = "[ ";
        a.style = rs;
        a.control = idx;
        a.widget = true;
        line.runs.push_back(a);
        std::string ftext = seg;
        while (cells_of(ftext) < inner) ftext.push_back(' ');
        const bool caret_here = focused && caret >= start && caret <= start + seg.size();
        if (caret_here) {
          const int rel_cells = prefix_cells(seg, caret - start);
          const int total = cells_of(ftext);
          if (rel_cells > 0) {
            PageRun f;
            f.text = cell_slice(ftext, 0, rel_cells);
            f.style = rs;
            f.control = idx;
            f.widget = true;
            f.field_text = true;
            line.runs.push_back(f);
          }
          PageRun cur_run;
          cur_run.text = cell_slice(ftext, rel_cells, rel_cells + 1);
          cur_run.style = rs;
          cur_run.control = idx;
          cur_run.widget = true;
          cur_run.field_text = true;
          cur_run.caret = true;
          line.runs.push_back(cur_run);
          if (rel_cells + 1 < total) {
            PageRun f;
            f.text = cell_slice(ftext, rel_cells + 1, total);
            f.style = rs;
            f.control = idx;
            f.widget = true;
            f.field_text = true;
            line.runs.push_back(f);
          }
        } else {
          PageRun f;
          f.text = ftext.empty() ? std::string(static_cast<size_t>(inner), ' ') : ftext;
          f.style = rs;
          f.control = idx;
          f.widget = true;
          f.field_text = true;
          line.runs.push_back(f);
        }
        PageRun b;
        b.text = " ]";
        b.style = rs;
        b.control = idx;
        b.widget = true;
        line.runs.push_back(b);
        out_->push_back(std::move(line));
        ++emitted;
        if (nl == std::string::npos) break;
        start = nl + 1;
      }
      // Pad up to the rows attribute so the box has its declared height.
      for (; emitted < rows; ++emitted) {
        PageLine line;
        if (cf.base > 0) {
          PageRun pad;
          pad.text.assign(static_cast<size_t>(cf.base), ' ');
          line.runs.push_back(std::move(pad));
        }
        PageRun a;
        a.text = "[ ";
        a.style = rs;
        a.control = idx;
        a.widget = true;
        line.runs.push_back(a);
        PageRun f;
        f.text = std::string(static_cast<size_t>(inner), ' ');
        f.style = rs;
        f.control = idx;
        f.widget = true;
        f.field_text = true;
        line.runs.push_back(f);
        PageRun b;
        b.text = " ]";
        b.style = rs;
        b.control = idx;
        b.widget = true;
        line.runs.push_back(b);
        out_->push_back(std::move(line));
      }
    }
    space_after(st.margin_after);
  }

  // HTML 1.0/2.0 <isindex>: a prompt and a single-line search field whose text
  // is submitted as the query string of the document's own URL.
  void render_isindex(const Node* el, const ComputedStyle& st, const Flow& parent_flow) {
    flush();
    space_before(st.margin_before);
    FormInfo fi;
    fi.resolved_action = base_url_;
    fi.method = "get";
    fi.raw_query = true;
    const int fidx = static_cast<int>(page_.forms.size());
    page_.forms.push_back(std::move(fi));
    ControlInfo c;
    c.kind = ControlInfo::Kind::Text;
    c.form = fidx;
    PageState::Value def;
    const int idx = add_control(std::move(c), def);
    const Flow cf = child_flow(parent_flow, st);
    const Flow saved = cur_flow_;
    cur_flow_ = cf;
    if (idx >= 0 && st.visible) {
      const term::Style rs = run_style(st);
      const PageState::Value& v = state_.values[static_cast<size_t>(idx)];
      const bool focused = state_.focus == idx;
      if (const std::string* p = el->attr("prompt"); p != nullptr) {
        const std::string prompt = collapse_ws(*p);
        if (!prompt.empty()) push_text(prompt + " ", rs, -1, -1, false, false);
      }
      const size_t caret = std::min(v.caret, v.text.size());
      push_atom("[", rs, -1, idx, true, false);
      emit_field_run(idx, v.text, static_cast<size_t>(prefix_cells(v.text, caret)), focused, rs, kFieldDefaultCells);
      push_atom("]", rs, -1, idx, true, false);
    }
    flush();
    cur_flow_ = saved;
    space_after(st.margin_after);
  }

  void render_input(const Node* el, const ComputedStyle& st) {
    const std::string* type_attr = el->attr("type");
    const std::string type = type_attr != nullptr ? to_lower(trim_view(*type_attr)) : std::string("text");
    if (type == "hidden") {
      // Not drawn, but registered so form submission sends its name/value.
      ControlInfo c;
      c.kind = ControlInfo::Kind::Hidden;
      if (const std::string* n = el->attr("name")) c.name = *n;
      if (const std::string* v = el->attr("value")) {
        c.value = *v;
        c.default_text = *v;
      }
      c.form = cur_form_;
      c.disabled = el->has_attr("disabled");
      PageState::Value def;
      def.text = c.default_text;
      (void)add_control(std::move(c), def);
      return;
    }
    if (type == "checkbox" || type == "radio") {
      ControlInfo c;
      c.kind = type == "checkbox" ? ControlInfo::Kind::Checkbox : ControlInfo::Kind::Radio;
      if (const std::string* n = el->attr("name")) c.name = *n;
      if (const std::string* v = el->attr("value")) c.value = *v;
      c.form = cur_form_;
      c.disabled = el->has_attr("disabled");
      c.default_checked = el->has_attr("checked");
      PageState::Value def;
      def.checked = c.default_checked;
      const int idx = add_control(std::move(c), def);
      if (idx < 0 || !st.visible) return;
      const bool checked = state_.values[static_cast<size_t>(idx)].checked;
      const std::string box = type == "checkbox" ? (checked ? "[x]" : "[ ]") : (checked ? "(\xE2\x80\xA2)" : "( )");
      push_atom(box, run_style(st), -1, idx, true, false);
      return;
    }
    if (type == "submit" || type == "reset" || type == "button" || type == "image") {
      ControlInfo c;
      c.kind = type == "reset" ? ControlInfo::Kind::Reset
               : type == "button" ? ControlInfo::Kind::Button
                                  : ControlInfo::Kind::Submit;
      if (const std::string* n = el->attr("name")) c.name = *n;
      const std::string* v = el->attr("value");
      std::string label;
      if (v != nullptr && !v->empty()) label = collapse_ws(*v);
      else label = c.kind == ControlInfo::Kind::Reset ? "Reset" : "Submit";
      c.value = label;
      c.form = cur_form_;
      c.disabled = el->has_attr("disabled");
      const int idx = add_control(std::move(c), PageState::Value{});
      if (idx < 0 || !st.visible) return;
      push_atom("[ " + label + " ]", run_style(st), -1, idx, true, false);
      return;
    }
    // Everything else is a text-entry field.
    ControlInfo c;
    c.kind = type == "password" ? ControlInfo::Kind::Password : ControlInfo::Kind::Text;
    if (const std::string* n = el->attr("name")) c.name = *n;
    if (const std::string* v = el->attr("value")) c.value = *v;
    if (const std::string* p = el->attr("placeholder")) c.placeholder = *p;
    c.form = cur_form_;
    c.disabled = el->has_attr("disabled");
    c.default_text = c.value;
    PageState::Value def;
    def.text = c.value;
    def.caret = def.text.size();
    const int idx = add_control(std::move(c), def);
    if (idx < 0 || !st.visible) return;
    const ControlInfo& cc = page_.controls[static_cast<size_t>(idx)];
    const PageState::Value& v = state_.values[static_cast<size_t>(idx)];
    const bool focused = state_.focus == idx;
    const term::Style rs = run_style(st);
    const size_t caret = std::min(v.caret, v.text.size());
    std::string shown;
    size_t caret_cells = 0;
    if (cc.kind == ControlInfo::Kind::Password) {
      shown = password_bullets(v.text);
      caret_cells = static_cast<size_t>(cells_of(password_bullets(std::string_view(v.text).substr(0, caret))));
    } else {
      if (v.text.empty() && !focused && !cc.placeholder.empty()) shown = cc.placeholder;
      else shown = v.text;
      caret_cells = static_cast<size_t>(prefix_cells(v.text, caret));
    }
    // The field is as wide as its size attribute says (default 20 cells),
    // and grows if its value does not fit.
    const int min_cells = dim_attr(el, "size", kFieldDefaultCells, 1, 200);
    push_atom("[", rs, -1, idx, true, false);
    emit_field_run(idx, shown, caret_cells, focused, rs, min_cells);
    push_atom("]", rs, -1, idx, true, false);
  }

  // ------------------------------------------------------------ list items
  static bool line_blank(const PageLine& l) {
    for (const PageRun& r : l.runs) {
      for (char c : r.text) {
        if (c != ' ') return false;
      }
    }
    return true;
  }

  static void trim_blank_edges(std::vector<PageLine>& lines) {
    while (!lines.empty() && line_blank(lines.back())) lines.pop_back();
    size_t a = 0;
    while (a < lines.size() && line_blank(lines[a])) ++a;
    if (a > 0) lines.erase(lines.begin(), lines.begin() + static_cast<std::ptrdiff_t>(a));
  }

  // Renders one list item as a hanging-indented block: the marker sits at
  // marker_col and continuation lines align past the marker.
  void render_list_item_block(const Node* li, const ComputedStyle& st, const Flow& parent_flow, int marker_col,
                              const std::string& marker, int depth) {
    flush();
    const int mw = cells_of(marker);
    Flow cf;
    cf.base = 0;
    cf.avail = std::max(1, parent_flow.avail - (marker_col - parent_flow.base) - mw);
    cf.align = st.align;
    cf.first_indent = st.text_indent;
    std::vector<PageLine> sub = layout_subtree(li, st, cf, depth);
    trim_blank_edges(sub);
    const term::Style ms = run_style(st);
    if (sub.empty()) {
      PageLine line;
      if (marker_col > 0) {
        PageRun pad;
        pad.text.assign(static_cast<size_t>(marker_col), ' ');
        line.runs.push_back(std::move(pad));
      }
      if (!marker.empty()) {
        PageRun mr;
        mr.text = marker;
        mr.style = ms;
        line.runs.push_back(std::move(mr));
      }
      out_->push_back(std::move(line));
      return;
    }
    for (size_t i = 0; i < sub.size(); ++i) {
      if (line_blank(sub[i])) {
        out_->push_back(std::move(sub[i]));
        continue;
      }
      PageLine line;
      const int left = (i == 0) ? marker_col : marker_col + mw;
      if (left > 0) {
        PageRun pad;
        pad.text.assign(static_cast<size_t>(left), ' ');
        line.runs.push_back(std::move(pad));
      }
      if (i == 0 && !marker.empty()) {
        PageRun mr;
        mr.text = marker;
        mr.style = ms;
        line.runs.push_back(std::move(mr));
      }
      for (auto& r : sub[i].runs) line.runs.push_back(std::move(r));
      out_->push_back(std::move(line));
    }
  }

  void render_list(const Node* el, const ComputedStyle& st, const Flow& parent_flow, int depth, bool ordered) {
    flush();
    space_before(st.margin_before);
    int index = 1;
    if (ordered) {
      if (const std::string* start = el->attr("start")) {
        bool ok = !start->empty();
        int v = 0;
        for (char c : *start) {
          if (c < '0' || c > '9') {
            ok = false;
            break;
          }
          v = v * 10 + (c - '0');
        }
        if (ok) index = v;
      }
    }
    const int rel_indent = st.indent + 1;  // lists sit slightly in from their container
    const int marker_col = parent_flow.base + rel_indent;
    const int item_avail = std::max(1, parent_flow.avail - rel_indent);
    const std::string bullet = bullet_marker(list_depth_);
    struct DepthGuard {
      int& d;
      ~DepthGuard() { --d; }
    } depth_guard{list_depth_};
    ++list_depth_;
    for (const auto& c : el->children) {
      const Node* child = c.get();
      if (child->type == NodeType::Text) {
        const std::string trimmed = collapse_ws(child->text);
        if (trimmed.empty()) continue;
        ComputedStyle li_st = st;
        li_st.display = Display::ListItem;
        Flow pf = parent_flow;
        pf.base += rel_indent;
        pf.avail = item_avail;
        const std::string marker = ordered ? std::to_string(index++) + ". " : bullet;
        const int mw = cells_of(marker);
        flush();
        const Flow saved = cur_flow_;
        cur_flow_ = Flow{marker_col + mw, std::max(1, item_avail - mw), st.align, 0};
        push_text(trimmed, run_style(li_st), -1, -1, false, false);
        flush();
        cur_flow_ = saved;
        if (!out_->empty() && !out_->back().runs.empty()) {
          // Replace the base padding with marker padding + marker.
          PageLine& line = out_->back();
          if (!line.runs.empty() && line.runs.front().link == -1 && line.runs.front().control == -1 &&
              !line.runs.front().widget && !line.runs.front().field_text) {
            std::string& t = line.runs.front().text;
            const int remove = std::min<int>(cells_of(t), marker_col);
            // Simplest correct approach: strip all leading spaces of the pad.
            size_t keep = 0;
            int w = 0;
            while (keep < t.size()) {
              const size_t s0 = keep;
              const char32_t cp = term::next_cp(t, keep);
              const int cw = std::max(1, term::char_width(cp));
              if (w + cw > marker_col - remove) break;
              w += cw;
              if (s0 == keep) break;
            }
            t = std::string(static_cast<size_t>(marker_col), ' ');
            line.runs.front().text = t;
            PageRun mr;
            mr.text = marker;
            mr.style = run_style(li_st);
            line.runs.insert(line.runs.begin() + 1, std::move(mr));
          }
        }
        continue;
      }
      if (child->type != NodeType::Element) continue;
      ComputedStyle cs = compute_style(*child, st);
      if (cs.display == Display::None) continue;
      if (child->ns == Namespace::Html && (cs.display == Display::ListItem || child->name == "li")) {
        const bool no_marker = cs.list_none;
        std::string marker = no_marker ? std::string() : (ordered ? std::to_string(index) + ". " : bullet);
        if (ordered && !no_marker) ++index;
        Flow pf = parent_flow;
        pf.base = parent_flow.base;  // render_list_item_block computes columns from marker_col
        pf.avail = parent_flow.avail;
        render_list_item_block(child, cs, pf, marker_col, marker, depth);
        continue;
      }
      // Non-li content directly inside a list: a block at the list's indent.
      flush();
      const Flow saved = cur_flow_;
      Flow pf = parent_flow;
      pf.base = marker_col;
      pf.avail = item_avail;
      cur_flow_ = pf;
      walk_node(child, st, depth + 1);
      flush();
      cur_flow_ = saved;
    }
    flush();
    space_after(st.margin_after);
  }

  // ---------------------------------------------------------------- tables
  // Rough natural width of a node's content in cells (no side effects).
  int estimate_width(const Node* n, const ComputedStyle& pst, int depth) const {
    if (n == nullptr || depth > kMaxDepth) return 0;
    if (n->type == NodeType::Text) {
      if (!pst.visible) return 0;
      int w = 0;
      bool pending_word = false;
      for (char c : n->text) {
        if (is_space(c)) {
          pending_word = true;
        } else {
          if (pending_word && w > 0) ++w;
          pending_word = false;
          ++w;
        }
      }
      return w;
    }
    if (n->type != NodeType::Element) return 0;
    ComputedStyle st = compute_style(*n, pst);
    if (st.display == Display::None || n->ns != Namespace::Html) return 0;
    if (n->name == "br") return 0;
    if (n->name == "img") {
      const std::string* alt = n->attr("alt");
      return alt != nullptr ? cells_of(*alt) + 2 : 0;
    }
    if (n->name == "input") {
      const std::string* t = n->attr("type");
      const std::string ty = t != nullptr ? to_lower(*t) : std::string("text");
      if (ty == "hidden") return 0;
      const std::string* v = n->attr("value");
      const int vw = v != nullptr ? cells_of(*v) : 0;
      return std::max(dim_attr(n, "size", kFieldDefaultCells, 1, 200), vw) + 2;
    }
    if (n->name == "select") {
      int w = 4;
      for (const auto& c : n->children) {
        if (c->is_html("option")) w = std::max(w, cells_of(text_content(c.get())));
      }
      return w + 6;
    }
    if (n->name == "button") return cells_of(text_content(n)) + 4;
    if (n->name == "textarea") return dim_attr(n, "cols", kFieldDefaultCells, 1, 200) + 4;
    const bool blocky = st.display == Display::Block || st.display == Display::ListItem ||
                        st.display == Display::Table || st.display == Display::TableRowGroup ||
                        st.display == Display::TableRow || st.display == Display::TableCell ||
                        st.display == Display::TableCaption;
    if (blocky) {
      int w = 0;
      for (const auto& c : n->children) w = std::max(w, estimate_width(c.get(), st, depth + 1));
      return w + st.indent;
    }
    int w = 0;
    bool prev_space = false;
    for (const auto& c : n->children) {
      if (c->type == NodeType::Text) {
        if (!st.visible) continue;
        bool pending = false;
        for (char ch : c->text) {
          if (is_space(ch)) {
            pending = true;
          } else {
            if ((pending || prev_space) && w > 0) ++w;
            pending = false;
            prev_space = false;
            ++w;
          }
        }
        prev_space = pending;
      } else {
        const int cw = estimate_width(c.get(), st, depth + 1);
        if (cw > 0 && prev_space && w > 0) ++w;
        if (cw > 0) prev_space = false;
        w += cw;
      }
    }
    return w;
  }

  // Lays out one table cell at col_width; content is padded one cell from the
  // cell's left edge.
  std::vector<PageLine> layout_cell(const Node* cell, const ComputedStyle& cst, int col_width, int depth) {
    Flow cf;
    cf.base = 1 + cst.indent;
    cf.avail = std::max(1, col_width - 1 - cst.indent);
    cf.align = cst.align;
    cf.first_indent = cst.text_indent;
    return layout_subtree(cell, cst, cf, depth);
  }

  void render_table(const Node* table, const ComputedStyle& st, const Flow& parent_flow, int depth) {
    flush();
    space_before(st.margin_before);

    std::vector<Row> rows;
    std::vector<const Node*> captions;
    auto collect_row = [&](const Node* tr) {
      ComputedStyle rst = compute_style(*tr, st);
      if (rst.display == Display::None) return;
      Row row;
      for (const auto& c : tr->children) {
        const Node* cell = c.get();
        if (cell->type != NodeType::Element || cell->ns != Namespace::Html) continue;
        ComputedStyle cst = compute_style(*cell, rst);
        if (cst.display == Display::None) continue;
        if (!(cst.display == Display::TableCell || cell->name == "td" || cell->name == "th")) continue;
        row.cells.push_back(cell);
        row.styles.push_back(cst);
      }
      if (!row.cells.empty()) rows.push_back(std::move(row));
    };
    for (const auto& c : table->children) {
      const Node* k = c.get();
      if (k->type != NodeType::Element || k->ns != Namespace::Html) continue;
      ComputedStyle kst = compute_style(*k, st);
      if (kst.display == Display::None) continue;
      if (k->name == "tr") {
        collect_row(k);
      } else if (k->name == "thead" || k->name == "tbody" || k->name == "tfoot") {
        for (const auto& r : k->children) {
          if (r->is_html("tr")) collect_row(r.get());
        }
      } else if (k->name == "caption") {
        captions.push_back(k);
      }
    }

    const Flow saved_flow = cur_flow_;
    const int tbase = parent_flow.base + st.indent;
    const int tavail = std::max(4, parent_flow.avail - st.indent);

    if (rows.empty()) {
      // Not a real table (or only unsupported structure): lay out its content
      // as ordinary block content.
      cur_flow_ = child_flow(parent_flow, st);
      walk_children(table, st, depth + 1);
      flush();
      cur_flow_ = saved_flow;
      space_after(st.margin_after);
      return;
    }

    // Captions are centred above the grid.
    for (const Node* cap : captions) {
      ComputedStyle cst = compute_style(*cap, st);
      Flow cf;
      cf.base = tbase;
      cf.avail = tavail;
      cf.align = cst.align == TextAlign::Left ? TextAlign::Center : cst.align;
      cur_flow_ = cf;
      walk_children(cap, cst, depth + 1);
      flush();
    }
    cur_flow_ = saved_flow;

    size_t ncols = 0;
    for (const Row& r : rows) ncols = std::max(ncols, r.cells.size());
    if (ncols == 0) {
      space_after(st.margin_after);
      return;
    }
    std::vector<int> natural(ncols, 0);
    for (const Row& r : rows) {
      for (size_t c = 0; c < r.cells.size(); ++c) {
        const int w = estimate_width(r.cells[c], r.styles[c], 0) + 2;  // cell padding + a little air
        if (w > natural[c]) natural[c] = w;
      }
    }
    const int gap = 2;
    const int gaps = gap * static_cast<int>(ncols - 1);
    std::vector<int> widths(ncols, kMinTabCols);
    int sum = 0;
    for (size_t c = 0; c < ncols; ++c) {
      widths[c] = std::clamp(natural[c], kMinTabCols, 200);
      sum += widths[c];
    }
    if (sum + gaps > tavail) {
      const int budget = std::max(static_cast<int>(ncols) * kMinTabCols, tavail - gaps);
      const double scale = static_cast<double>(budget) / static_cast<double>(std::max(1, sum));
      sum = 0;
      for (size_t c = 0; c < ncols; ++c) {
        widths[c] = std::max(kMinTabCols, static_cast<int>(std::floor(static_cast<double>(widths[c]) * scale)));
        sum += widths[c];
      }
      while (sum > budget) {
        size_t widest = 0;
        for (size_t c = 1; c < ncols; ++c) {
          if (widths[c] > widths[widest]) widest = c;
        }
        if (widths[widest] <= 1) break;
        --widths[widest];
        --sum;
      }
    }

    for (const Row& r : rows) {
      std::vector<std::vector<PageLine>> cell_lines;
      cell_lines.reserve(r.cells.size());
      size_t height = 0;
      for (size_t c = 0; c < r.cells.size(); ++c) {
        cell_lines.push_back(layout_cell(r.cells[c], r.styles[c], widths[c], depth));
        height = std::max(height, cell_lines.back().size());
      }
      size_t last_nonempty = 0;
      for (size_t c = 0; c < r.cells.size(); ++c) {
        if (!cell_lines[c].empty()) last_nonempty = c + 1;
      }
      for (size_t li = 0; li < height; ++li) {
        PageLine out;
        if (tbase > 0) {
          PageRun pad;
          pad.text.assign(static_cast<size_t>(tbase), ' ');
          out.runs.push_back(std::move(pad));
        }
        int cursor = tbase;
        for (size_t c = 0; c < last_nonempty; ++c) {
          const int target = tbase;
          int col_off = 0;
          for (size_t k = 0; k < c; ++k) col_off += widths[k] + gap;
          const int start_col = target + col_off;
          if (start_col > cursor) {
            PageRun pad;
            pad.text.assign(static_cast<size_t>(start_col - cursor), ' ');
            if (!out.runs.empty() && out.runs.back().style == pad.style && out.runs.back().link == -1 &&
                out.runs.back().control == -1 && !out.runs.back().widget && !out.runs.back().field_text) {
              out.runs.back().text += pad.text;
            } else {
              out.runs.push_back(std::move(pad));
            }
            cursor = start_col;
          }
          if (li < cell_lines[c].size()) {
            for (const PageRun& run : cell_lines[c][li].runs) {
              if (!out.runs.empty() && out.runs.back().style == run.style && out.runs.back().link == run.link &&
                  out.runs.back().control == run.control && out.runs.back().widget == run.widget &&
                  out.runs.back().field_text == run.field_text) {
                out.runs.back().text += run.text;
              } else {
                out.runs.push_back(run);
              }
              cursor += cells_of(run.text);
            }
          }
        }
        // Trim trailing spaces.
        while (!out.runs.empty()) {
          PageRun& last = out.runs.back();
          while (!last.text.empty() && last.text.back() == ' ') last.text.pop_back();
          if (last.text.empty()) out.runs.pop_back();
          else break;
        }
        out_->push_back(std::move(out));
      }
    }
    space_after(st.margin_after);
  }

  // --------------------------------------------------------------- walking
  void walk_children(const Node* n, const ComputedStyle& st, int depth) {
    for (const auto& c : n->children) walk_node(c.get(), st, depth);
  }

  void walk_node(const Node* n, const ComputedStyle& pst, int depth) {
    if (n == nullptr || depth > kMaxDepth || out_->size() > kMaxLines) return;
    if (n->type == NodeType::Text) {
      add_text(n->text, pst);
      return;
    }
    if (n->type == NodeType::Document || n->type == NodeType::Fragment) {
      walk_children(n, pst, depth);
      return;
    }
    if (n->type != NodeType::Element) return;

    // SVG: a nested <svg> renders as an art block; other SVG-namespace nodes at
    // this level have no text.
    if (n->ns == Namespace::Svg) {
      if (n->name == "svg") {
        const ComputedStyle st = compute_style(*n, pst);
        if (st.display != Display::None) render_svg(n, cur_flow_);
      }
      return;
    }
    if (n->ns != Namespace::Html) {
      const ComputedStyle st = compute_style(*n, pst);
      if (st.display != Display::None) walk_children(n, st, depth + 1);
      return;
    }

    ComputedStyle st = compute_style(*n, pst);
    if (st.display == Display::None) return;

    const std::string& tag = n->name;

    // Forms: descendants carry this form's index for submission.
    const int saved_form = cur_form_;
    const bool is_form = tag == "form";
    if (is_form) cur_form_ = add_form(*n);
    struct FormRestore {
      Engine* e;
      int saved;
      bool active;
      ~FormRestore() {
        if (active) e->cur_form_ = saved;
      }
    } restore{this, saved_form, is_form};

    if (tag == "br") {
      push_break();
      return;
    }
    if (tag == "img") {
      render_image(n, st);
      return;
    }
    if (tag == "input") {
      render_input(n, st);
      return;
    }
    if (tag == "select") {
      render_select(n, st);
      return;
    }
    if (tag == "button") {
      render_button(n, st);
      return;
    }
    if (tag == "textarea") {
      render_textarea(n, st, cur_flow_);
      return;
    }
    if (tag == "isindex") {
      // <isindex> is an ordinary container in the tree; render the search
      // field and then its contents (which follow it for unclosed markup).
      render_isindex(n, st, cur_flow_);
      walk_children(n, st, depth + 1);
      return;
    }
    if (tag == "a") {
      const int link = add_link(*n);
      if (link >= 0) {
        if (!st.visible) return;
        const size_t mark = pend_.size();
        walk_children(n, st, depth + 1);
        for (size_t i = mark; i < pend_.size(); ++i) {
          if (pend_[i].link < 0 && pend_[i].control < 0) pend_[i].link = link;
        }
        return;
      }
      // <a> without href: ordinary inline element.
    }

    const bool blocklike = st.display != Display::Inline && st.display != Display::InlineBlock;
    if (!blocklike) {
      walk_children(n, st, depth + 1);
      return;
    }

    // ---- Block-level elements ----
    if (!st.visible) return;
    if (tag == "hr") {
      flush();
      space_before(st.margin_before);
      render_hr(st, cur_flow_);
      space_after(st.margin_after);
      return;
    }
    if (tag == "ul" || tag == "ol" || tag == "menu" || tag == "dir") {
      // HTML 1.0/2.0: MENU and DIR are compact unordered lists like UL.
      render_list(n, st, cur_flow_, depth, tag == "ol");
      return;
    }
    if (tag == "table") {
      render_table(n, st, cur_flow_, depth);
      return;
    }
    flush();
    space_before(st.margin_before);
    const Flow saved = cur_flow_;
    cur_flow_ = child_flow(saved, st);
    if (st.display == Display::Table || st.display == Display::TableRowGroup || st.display == Display::TableRow ||
        st.display == Display::TableCell || st.display == Display::TableCaption) {
      // Misplaced table part: lay out its content as an ordinary block.
      walk_children(n, st, depth + 1);
    } else {
      walk_children(n, st, depth + 1);
    }
    flush();
    cur_flow_ = saved;
    space_after(st.margin_after);
  }

  // ---------------------------------------------------------------- state
  const Document& doc_;
  PageState& state_;
  std::string base_url_;
  int width_ = 80;
  StyleSheet sheet_;
  RenderedPage page_;
  std::vector<PageLine> top_;
  std::vector<PageLine>* out_ = nullptr;
  std::vector<InlineItem> pend_;
  Flow cur_flow_;
  int cur_form_ = -1;
  bool base_ok_ = false;
  bool base_pending_ = true;
  int list_depth_ = 0;
  net::Url base_obj_;
  const std::map<std::string, ImageResource>* images_ = nullptr;
  ImageCellPixels cell_px_{};
};

}  // namespace

RenderedPage layout_document(const Document& doc, PageState& state, const std::string& base_url, int width,
                             const std::map<std::string, ImageResource>* images, ImageCellPixels cell_pixels) {
  Engine e(doc, state, base_url, width, images, cell_pixels);
  return e.run();
}

std::string line_text(const PageLine& line) {
  std::string out;
  for (const PageRun& r : line.runs) out += r.text;
  return out;
}

int line_width(const PageLine& line) {
  int w = 0;
  for (const PageRun& r : line.runs) w += cells_of(r.text);
  return w;
}

}  // namespace btui::html
