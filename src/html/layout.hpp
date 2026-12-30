#pragma once

#include <cstddef>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "html/dom.hpp"
#include "html/page.hpp"
#include "html/style.hpp"
#include "term/screen.hpp"

namespace btui::html {

// A text-shadow resolved to terminal cell offsets and a paint colour.
struct TextShadowPaint {
  int dx = 0;
  int dy = 0;
  int blur_x = 0;
  int blur_y = 0;
  term::Color color{-1};
  double alpha = 1.0;
  bool operator==(const TextShadowPaint&) const = default;
};

// One styled run of a laid-out page line.
struct PageRun {
  std::string text;         // UTF-8, no newlines
  term::Style style;
  int link = -1;            // index into RenderedPage::links, or -1
  int control = -1;         // index into RenderedPage::controls, or -1
  const Node* node = nullptr;  // source element under this cell (hit testing/events)
  bool widget = false;      // part of an interactive control's box
  bool field_text = false;  // the editable text part of a text control
  bool caret = false;       // the one-cell caret inside a focused text control
  bool leader = false;      // content leader pattern, expanded to the line edge
  std::vector<TextShadowPaint> text_shadows;  // shadows painted behind this run's glyphs
};

struct PageLine {
  std::vector<PageRun> runs;
};

struct LinkInfo {
  std::string href;      // as written in the document
  std::string resolved;  // absolute URL, or the raw href when it cannot be resolved
  const Node* node = nullptr;  // source element (for script events)
};

struct ControlInfo {
  enum class Kind { Text, Password, Textarea, Checkbox, Radio, Select, Submit, Button, Reset, Hidden };
  Kind kind = Kind::Text;
  std::string name;
  std::string value;                 // submit/button label, or the value attribute
  std::string placeholder;
  std::vector<std::string> options;  // select option labels
  std::vector<std::string> option_values;
  int form = -1;                     // index into RenderedPage::forms, or -1
  bool disabled = false;
  // Initial values from the markup, used for a fresh PageState and form reset.
  std::string default_text;
  bool default_checked = false;
  int default_selected = 0;
  // Visible field geometry captured during layout, used to update text
  // controls in place without re-running layout.
  int field_size = 20;  // single-line min width in cells
  int field_cols = 20;  // textarea inner width in cells
  int field_rows = 2;   // textarea visible rows
  const Node* node = nullptr;  // source element (for script events)
  // Set when this control lives inside an iframe: the iframe element that
  // owns the child document and the control index in that frame's PageState.
  const Node* frame_owner = nullptr;
  int frame_ctl = -1;
};

struct FormInfo {
  std::string action;            // as written
  std::string resolved_action;   // absolute URL (falls back to the page URL)
  std::string method;            // lowercase "get" or "post"
  bool raw_query = false;        // <isindex>: GET ?<text>, no name and no '='
  const Node* node = nullptr;    // source <form> element, if any
  // Set when this form lives inside an iframe, like ControlInfo::frame_owner.
  const Node* frame_owner = nullptr;
  int frame_form = -1;
};

// Mutable per-document form state: control values plus the keyboard focus.
struct PageState {
  struct Value {
    std::string text;       // text / password / textarea content
    bool checked = false;   // checkbox / radio
    int selected = 0;       // select option index
    size_t caret = 0;       // byte offset into text
  };
  std::vector<Value> values;
  int focus = -1;       // focused control index, or -1
  int focus_link = -1;  // keyboard-focused link index, or -1
  // Per-element scrolling offsets (cells) for overflow: auto/scroll containers.
  std::map<const Node*, std::pair<int, int>> scroll_offsets;
  // Original markup checked state for checkboxes/radios, so form reset keeps
  // the default after script or clicks mutate the checked attribute.
  std::map<const Node*, bool> checked_defaults;
  // When a script session handles CSS motion paths through inline transforms,
  // layout must not apply the same offset-path transform a second time.
  bool runtime_motion_paths = false;
};

// Viewport-relative geometry of a rendered element box, exposed for script
// (getBoundingClientRect/observers) and scroll-container hit testing.
struct BoxInfo {
  const Node* node = nullptr;
  int x = 0;
  int y = 0;
  int width = 0;
  int height = 0;
  int scroll_left = 0;
  int scroll_top = 0;
  int scroll_width = 0;
  int scroll_height = 0;
  bool scroll_container = false;
  bool fixed = false;
  // Scroll snapping / overflow behaviour copied from the computed style.
  bool snap_x = false;
  bool snap_y = false;
  bool snap_mandatory_x = false;
  bool snap_mandatory_y = false;
  bool snap_stop_always = false;
  int snap_align_x = 0;  // 0 none, 1 start, 2 center, 3 end
  int snap_align_y = 0;
  int scroll_pad_top = 0;
  int scroll_pad_right = 0;
  int scroll_pad_bottom = 0;
  int scroll_pad_left = 0;
  int scroll_margin_top = 0;
  int scroll_margin_right = 0;
  int scroll_margin_bottom = 0;
  int scroll_margin_left = 0;
  bool overscroll_contain_x = false;
  bool overscroll_contain_y = false;
  bool overscroll_none_x = false;
  bool overscroll_none_y = false;
  bool scrollbar_none = false;
  bool scrollbar_thin = false;
  bool scrollbar_custom_color = false;
  int scrollbar_thumb = -1;
  int scrollbar_track = -1;
  int scrollbar_gutter = 0;  // 0 auto, 1 stable, 2 stable both-edges
};

// Document and state supplied by the browser for one <iframe> child document.
struct FrameDocumentView {
  const Document* doc = nullptr;
  std::string url;
  const std::map<std::string, ImageResource>* images = nullptr;
  const std::map<std::string, std::string>* stylesheets = nullptr;
  const std::map<const Node*, std::string>* node_stylesheets = nullptr;
  PageState* state = nullptr;
  int scroll_x = 0;
  int scroll_y = 0;
  bool loaded = false;
};
using FrameDocumentResolver = std::function<bool(const Node* iframe, const std::string& resolved_src, int width,
                                                 int height, FrameDocumentView& out)>;

// Geometry of one embedded frame in document coordinates. Nested frames are
// flattened into the outermost page with translated coordinates.
struct FrameInfo {
  const Node* owner = nullptr;  // the <iframe> element in its parent document
  std::string src;              // resolved URL of the frame document
  int x = 0;
  int y = 0;
  int width = 0;
  int height = 0;
  int scroll_x = 0;
  int scroll_y = 0;
  int content_width = 0;
  int content_height = 0;
  bool loaded = false;
};

// A fixed or sticky box kept out of the normal flow so page scrolling only
// needs to composite these layers instead of laying out the document again.
struct ScrollLayer {
  const Node* node = nullptr;
  int x = 0;
  int y = 0;      // fixed: viewport row; sticky: natural document row
  int top = 0;    // sticky top offset in rows
  bool sticky = false;
  int z = 1;
  std::vector<PageLine> lines;
};

struct RenderedPage {
  std::vector<PageLine> lines;
  std::vector<LinkInfo> links;
  std::vector<ControlInfo> controls;
  std::vector<FormInfo> forms;
  std::vector<BoxInfo> boxes;
  std::vector<FrameInfo> frames;
  std::vector<ScrollLayer> scroll_layers;
  // Widest laid-out line in cells, including lines wider than the viewport
  // (used for horizontal page scroll metrics and ScrollTimeline ranges).
  int content_width = 0;
  // True when laid-out content depends on the page scroll offset (fixed or
  // sticky boxes), so scrolling needs a fresh layout.
  bool scroll_dependent = false;
  // True when the stylesheet depends on live focus/text control state, so
  // changing focus or text requires a full re-layout.
  bool live_focus_styles = false;
  bool live_text_styles = false;
};

// Physical size of one character cell in screen pixels. Images are laid out
// at their real pixel size (HTML width/height attributes or intrinsic size),
// so a cell of 8 x 18 px shows a 174 x 80 px image as 22 x 5 character cells.
struct ImageCellPixels {
  int w = 8;
  int h = 18;
};

// Lays out a parsed document at the given width in terminal cells: styled
// runs with bold/italic/underline/colours, word wrapping, alignment, indents,
// list markers, aligned tables, preformatted blocks, SVG art blocks, and
// interactive widgets for links and form controls. Control values from state
// are shown in the widgets; missing state entries get their defaults.
// state.focus / state.focus_link are preserved. base_url resolves relative
// hrefs, form actions and is used as the fallback action. images maps resolved
// absolute image URLs to fetched resources (decoded PNG/GIF <img> art); when
// null or missing an image draws its alt text instead. cell_pixels gives the
// physical size of a character cell, which turns image pixels into cells.
RenderedPage layout_document(const Document& doc, PageState& state, const std::string& base_url, int width,
                             const std::map<std::string, ImageResource>* images = nullptr,
                             ImageCellPixels cell_pixels = {},
                             const std::map<std::string, std::string>* stylesheets = nullptr,
                             int viewport_rows = 24,
                             const std::map<const Node*, std::string>* node_stylesheets = nullptr,
                             int scroll_y = 0,
                             const FrameDocumentResolver* frame_resolver = nullptr);

// Scroll-independent layout (at scroll_y 0) with fixed/sticky overlay layers
// kept separate. compose_scroll() produces the view for another scroll offset
// by copying this layout and compositing the layers; it skips full layout.
RenderedPage layout_document_base(const Document& doc, PageState& state, const std::string& base_url, int width,
                                  const std::map<std::string, ImageResource>* images = nullptr,
                                  ImageCellPixels cell_pixels = {},
                                  const std::map<std::string, std::string>* stylesheets = nullptr,
                                  int viewport_rows = 24,
                                  const std::map<const Node*, std::string>* node_stylesheets = nullptr,
                                  const FrameDocumentResolver* frame_resolver = nullptr,
                                  int frame_depth = 0);
RenderedPage compose_scroll(const RenderedPage& base, int scroll_y);

// Plain UTF-8 text of a line's runs (no trailing spaces stripped).
std::string line_text(const PageLine& line);

// Display width of a line in terminal cells.
int line_width(const PageLine& line);

}  // namespace btui::html
