#pragma once

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "html/dom.hpp"
#include "term/screen.hpp"

namespace btui::html {

// How an element generates boxes. The layout engine understands this small
// subset of CSS display; everything else maps onto these values.
enum class Display {
  None,
  Block,
  Inline,
  InlineBlock,
  ListItem,
  Table,
  TableRowGroup,
  TableRow,
  TableCell,
  TableCaption,
};

enum class TextAlign { Left, Center, Right };

// The computed style of one element for the subset of CSS btui renders.
struct ComputedStyle {
  Display display = Display::Inline;
  bool visible = true;
  bool bold = false;
  bool italic = false;
  bool underline = false;
  term::Color fg{-1};  // -1 = terminal default
  term::Color bg{-1};
  TextAlign align = TextAlign::Left;
  bool pre_space = false;  // white-space: pre / pre-wrap (keeps spaces and newlines)
  bool pre_line = false;   // white-space: pre-line (keeps newlines, collapses spaces)
  bool nowrap = false;     // white-space: nowrap
  int indent = 0;          // left margin + padding of a block, in cells
  int text_indent = 0;     // first-line indent of a block, in cells
  int margin_before = 0;   // blank lines before the block (0 or 1)
  int margin_after = 0;    // blank lines after the block (0 or 1)
  bool link = false;       // an <a href> in its default (link-coloured) look
  bool list_none = false;  // list-style(-type): none — hide list markers
};

// One CSS declaration after parsing, as a patch on a ComputedStyle.
struct StylePatch {
  std::optional<Display> display;
  std::optional<bool> visible;
  std::optional<bool> bold;
  std::optional<bool> italic;
  std::optional<bool> underline;
  std::optional<term::Color> fg;
  std::optional<term::Color> bg;
  std::optional<TextAlign> align;
  // white-space: 0 normal, 1 pre, 2 pre-wrap, 3 pre-line, 4 nowrap
  std::optional<int> white_space;
  std::optional<int> margin_left;   // cells
  std::optional<int> padding_left;  // cells
  std::optional<int> text_indent;   // cells
  std::optional<int> margin_before; // blank lines (0 or 1)
  std::optional<int> margin_after;  // blank lines (0 or 1)
  std::optional<int> margin_top_cells;
  std::optional<bool> list_none;    // list-style(-type): none

  // Merges the properties set in p on top of st. left_flags tracks whether
  // this element already got a margin-left / padding-left from a stronger
  // source (inline style beats author rules, author rules beat the UA sheet).
  void apply_to(ComputedStyle& st) const;
};

// Parses a single declaration list (a style attribute or the body of a rule)
// and merges it into patch. Unknown properties and invalid values are ignored.
void parse_declarations(std::string_view text, StylePatch& patch);

// True when patch sets at least one property (used for inline style priority).
bool patch_empty(const StylePatch& patch);

// Parses a CSS colour: #rgb, #rrggbb, rgb()/rgba(), or a named colour.
// Returns false for invalid values (transparent is reported as -1).
bool parse_css_color(std::string_view text, term::Color& out);

// Nearest xterm-256 index for an RGB triple.
int rgb_to_xterm(int r, int g, int b);

// One rule of an author style sheet.
struct StyleRule {
  struct Simple {
    enum class Kind { Tag, Universal, Class, Id, Attr, AttrEquals, AttrWord };
    Kind kind = Kind::Tag;
    std::string name;
    std::string value;
  };
  struct Compound {
    std::vector<Simple> parts;
  };
  struct Complex {
    std::vector<Compound> compounds;  // left to right
    std::vector<char> combinators;    // between compounds: ' ' or '>'
  };
  std::vector<Complex> selectors;     // comma-separated list (each with own specificity)
  std::vector<uint32_t> specificity;  // (ids << 20) | (classes << 10) | tags
  StylePatch patch;
  uint32_t order = 0;
};

// An author style sheet collected from the document's <style> elements.
class StyleSheet {
 public:
  // Parses css and appends its rules (skipping at-rules such as @media).
  void add_css(std::string_view css);
  // Applies all rules matching element to st, in specificity/order order.
  void apply(const Node& element, ComputedStyle& st) const;
  bool empty() const { return rules_.empty(); }
  size_t rule_count() const { return rules_.size(); }

 private:
  std::vector<StyleRule> rules_;
  uint32_t next_order_ = 0;
};

// Collects the text of every <style> element (non-scripting, media "all" /
// screen) in document order into sheet.
void collect_style_sheets(const Document& doc, StyleSheet& sheet);

// Base style for an element: inherited properties from parent, then the
// user-agent defaults for its tag. Call before applying author rules.
ComputedStyle ua_style(const Node& element, const ComputedStyle& parent);

// Root style (the viewport / initial containing block).
ComputedStyle root_style();

}  // namespace btui::html
