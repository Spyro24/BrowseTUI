#include "html/text.hpp"

#include <string>
#include <string_view>
#include <vector>

#include "svg/svg.hpp"

namespace btui::html {

namespace {

constexpr int kMaxRenderDepth = 20000;
constexpr int kSvgMaxCols = 60;

bool is_space(char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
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

bool in_list(std::string_view tag, std::initializer_list<std::string_view> list) {
  for (const auto& v : list) {
    if (v == tag) return true;
  }
  return false;
}

// Elements whose subtrees never contribute visible text.
bool is_hidden(std::string_view tag) {
  return in_list(tag, {"head", "title", "script", "style", "template", "iframe", "noembed", "noframes", "canvas",
                       "audio", "video", "source", "track", "datalist", "map"});
}

// Elements rendered as their own block (blank lines around).
bool is_block(std::string_view tag) {
  return in_list(tag, {"html",       "body",      "address",   "article", "aside",     "blockquote", "center",
                       "details",    "dialog",    "dir",       "div",     "dl",        "fieldset",   "figcaption",
                       "figure",     "footer",    "form",      "h1",      "h2",        "h3",         "h4",
                       "h5",         "h6",        "header",    "hgroup",  "hr",        "main",       "menu",
                       "nav",        "ol",        "p",         "pre",     "listing",   "search",     "section",
                       "summary",    "table",     "ul",        "xmp",     "plaintext", "caption",    "legend",
                       "textarea",   "frameset",  "noframes",  "marquee"});
}

struct ListCtx {
  bool ordered = false;
  int counter = 0;
};

// Turns a node subtree into one collapsed line of text (table cells).
void collect_line(const Node* node, std::string& out, int depth) {
  if (node == nullptr || depth > kMaxRenderDepth) return;
  auto sep = [&]() {
    if (!out.empty() && out.back() != ' ') out.push_back(' ');
  };
  auto add_text = [&](std::string_view s) {
    size_t i = 0;
    while (i < s.size()) {
      if (is_space(s[i])) {
        ++i;
        continue;
      }
      size_t j = i;
      while (j < s.size() && !is_space(s[j])) ++j;
      sep();
      out.append(s.substr(i, j - i));
      i = j;
    }
  };
  switch (node->type) {
    case NodeType::Text:
      add_text(node->text);
      return;
    case NodeType::Element: {
      if (node->ns == Namespace::Html && is_hidden(node->name)) return;
      // Inline SVG contributes no text (it is rendered as its own art block).
      if (node->ns == Namespace::Svg) return;
      if (node->ns == Namespace::Html && (node->name == "br" || node->name == "hr")) {
        sep();
        return;
      }
      if (node->is_html("img")) {
        if (const std::string* alt = node->attr("alt"); alt != nullptr) add_text(*alt);
        return;
      }
      if (node->is_html("input")) {
        if (const std::string* v = node->attr("value"); v != nullptr) add_text(*v);
        return;
      }
      for (const auto& c : node->children) collect_line(c.get(), out, depth + 1);
      sep();
      return;
    }
    default:
      return;
  }
}

class Renderer {
 public:
  std::string render(const Document& doc) {
    const Node* root = doc.root.get();
    const Node* body = doc.root ? find_first(doc.root.get(), "body") : nullptr;
    if (body != nullptr) {
      render_children(body, 0);
    } else if (root != nullptr) {
      render_children(root, 0);
    }
    // Finish: drop pending spaces, close the last line, trim leading/trailing
    // blank lines, and end with exactly one newline.
    pending_space_ = false;
    ensure_newline();
    size_t b = 0;
    while (b < out_.size() && out_[b] == '\n') ++b;
    size_t e = out_.size();
    while (e > b && out_[e - 1] == '\n') --e;
    std::string res = out_.substr(b, e - b);
    if (!res.empty()) res.push_back('\n');
    return res;
  }

 private:
  bool at_line_start() const { return out_.empty() || out_.back() == '\n'; }

  void ensure_newline() {
    pending_space_ = false;
    if (!out_.empty() && out_.back() != '\n') out_.push_back('\n');
  }

  void ensure_blank() {
    pending_space_ = false;
    if (out_.empty()) return;
    if (out_.back() != '\n') out_.push_back('\n');
    if (out_.size() < 2 || out_[out_.size() - 2] != '\n') out_.push_back('\n');
  }

  void append_collapsed(std::string_view s) {
    for (char c : s) {
      if (is_space(c)) {
        if (!at_line_start()) pending_space_ = true;
        continue;
      }
      if (pending_space_) {
        if (!at_line_start() && out_.back() != ' ') out_.push_back(' ');
        pending_space_ = false;
      }
      if (at_line_start()) block_started_ = true;
      out_.push_back(c);
      block_started_ = true;
    }
  }

  void begin_block() {
    ensure_blank();
    pending_space_ = false;
    block_started_ = false;
  }

  void end_block() {
    pending_space_ = false;
    ensure_newline();
  }

  // Appends pre-rendered multi-line art (already containing its own newlines)
  // as a block.
  void append_block_raw(std::string_view s) {
    pending_space_ = false;
    out_.append(s.data(), s.size());
    block_started_ = true;
    if (out_.empty() || out_.back() != '\n') out_.push_back('\n');
  }

  // Work item for the iterative tree walk. Rendering deeply nested documents
  // must not depend on the C++ stack size (ASan builds use much larger frames).
  struct Task {
    enum class Kind {
      Node,              // render node at depth
      ListItem,          // render one child of ul/ol at depth
      EndBlock,          // end_block()
      FinishListItem,    // restore in_list_item_ and close the item line
      FinishDefinition,  // close a dt/dd line
      FinishPre,         // restore preserve_, close the pre line and block
      PopList,           // pop lists_
    };
    Kind kind = Kind::Node;
    const Node* node = nullptr;
    int depth = 0;
    bool flag = false;
  };

  void push_node(const Node* n, int depth) {
    if (n == nullptr) return;
    work_.push_back(Task{Task::Kind::Node, n, depth, false});
  }

  // Schedules the children of n (in document order) on top of the work stack.
  void push_children(const Node* n, int depth) {
    if (n == nullptr) return;
    for (auto it = n->children.rbegin(); it != n->children.rend(); ++it) {
      push_node(it->get(), depth + 1);
    }
  }

  void push_task(Task::Kind kind, bool flag = false) {
    work_.push_back(Task{kind, nullptr, 0, flag});
  }

  void render_children(const Node* n, int depth) {
    if (n == nullptr) return;
    push_children(n, depth);
    drain();
  }

  void drain() {
    while (!work_.empty()) {
      const Task t = work_.back();
      work_.pop_back();
      switch (t.kind) {
        case Task::Kind::Node:
          render_node(t.node, t.depth);
          break;
        case Task::Kind::ListItem:
          render_list_item(t.node, t.depth);
          break;
        case Task::Kind::EndBlock:
          end_block();
          break;
        case Task::Kind::FinishListItem:
          in_list_item_ = t.flag;
          pending_space_ = false;
          ensure_newline();
          break;
        case Task::Kind::FinishDefinition:
          pending_space_ = false;
          ensure_newline();
          break;
        case Task::Kind::FinishPre:
          preserve_ = t.flag;
          pending_space_ = false;
          if (!at_line_start()) out_.push_back('\n');
          end_block();
          break;
        case Task::Kind::PopList:
          if (!lists_.empty()) lists_.pop_back();
          break;
      }
    }
  }

  void render_node(const Node* n, int depth) {
    if (n == nullptr || depth > kMaxRenderDepth) return;
    if (n->type == NodeType::Text) {
      if (preserve_) append_raw(n->text);
      else append_collapsed(n->text);
      return;
    }
    if (n->type != NodeType::Element) return;
    if (n->ns == Namespace::Html && is_hidden(n->name)) return;

    const std::string& tag = n->name;
    const bool html = n->ns == Namespace::Html;

    if (n->ns == Namespace::Svg) {
      // Inline <svg> becomes its own block of braille / full-block characters
      // (with <text> overlaid literally). Only the outermost SVG element is
      // rendered; its subtree is consumed by the SVG renderer.
      if (tag != "svg") return;
      const std::string art = svg::render_html(*n, kSvgMaxCols);
      if (art.empty()) return;
      begin_block();
      append_block_raw(art);
      end_block();
      return;
    }

    if (html && tag == "br") {
      line_break();
      return;
    }
    if (html && tag == "img") {
      if (const std::string* alt = n->attr("alt"); alt != nullptr && !alt->empty()) {
        append_collapsed(*alt);
      }
      return;
    }
    if (html && (tag == "input" || tag == "select" || tag == "option" || tag == "optgroup" || tag == "button")) {
      render_form_control(n, tag, depth);
      return;
    }
    if (html && tag == "hr") {
      begin_block();
      append_collapsed("---");
      end_block();
      return;
    }
    if (html && tag == "table") {
      render_table(n, depth);
      return;
    }
    if (html && (tag == "ul" || tag == "ol")) {
      // A nested list follows its item's text directly; a list anywhere else
      // is its own block.
      if (in_list_item_) {
        ensure_newline();
      } else {
        begin_block();
      }
      lists_.push_back(ListCtx{tag == "ol", 0});
      push_task(Task::Kind::EndBlock);
      push_task(Task::Kind::PopList);
      for (auto it = n->children.rbegin(); it != n->children.rend(); ++it) {
        work_.push_back(Task{Task::Kind::ListItem, it->get(), depth + 1, false});
      }
      return;
    }
    if (html && tag == "li") {
      // A list item outside an explicit list still gets a bullet.
      begin_block();
      push_task(Task::Kind::EndBlock);
      render_list_item(n, depth);
      return;
    }
    if (html && (tag == "dt" || tag == "dd")) {
      render_definition_item(n, tag == "dd", depth);
      return;
    }
    if (html && (tag == "pre" || tag == "listing" || tag == "xmp" || tag == "plaintext" || tag == "textarea")) {
      begin_block();
      const bool outer_preserve = preserve_;
      preserve_ = true;
      push_task(Task::Kind::FinishPre, outer_preserve);
      push_children(n, depth);
      return;
    }
    if (html && is_block(tag)) {
      begin_block();
      push_task(Task::Kind::EndBlock);
      push_children(n, depth);
      return;
    }
    // Inline element (span, a, b, em, img, svg, math, custom elements, ...).
    push_children(n, depth);
  }

  void render_form_control(const Node* n, const std::string& tag, int depth) {
    if (tag == "select") {
      // Options are rendered separated by spaces; the first option is shown
      // (a <select> shows one value, not all of them).
      const Node* chosen = nullptr;
      for (const auto& c : n->children) {
        if (c->is_html("option")) {
          if (chosen == nullptr) chosen = c.get();
          if (c->has_attr("selected")) {
            chosen = c.get();
            break;
          }
        }
      }
      if (chosen != nullptr) {
        const std::string* label = chosen->attr("label");
        std::string t;
        if (label != nullptr && !label->empty()) t = *label;
        else collect_line(chosen, t, depth);
        append_collapsed(t);
      }
      return;
    }
    if (tag == "option" || tag == "optgroup") {
      // Stray option outside a select: show its label text.
      std::string t;
      collect_line(n, t, depth);
      append_collapsed(t);
      return;
    }
    if (tag == "input") {
      const std::string* type = n->attr("type");
      const bool hidden = type != nullptr && iequals(*type, "hidden");
      if (hidden) return;
      if (const std::string* v = n->attr("value"); v != nullptr && !v->empty()) append_collapsed(*v);
      return;
    }
    // button: render its content inline.
    push_children(n, depth);
  }

  void render_list_item(const Node* li, int depth) {
    if (li == nullptr) return;
    if (li->type != NodeType::Element || !li->is_html("li")) {
      // Non-li content directly inside ul/ol (common with sloppy markup).
      push_node(li, depth);
      return;
    }
    pending_space_ = false;
    ensure_newline();
    const size_t level = lists_.empty() ? 0 : lists_.size() - 1;
    std::string marker;
    if (!lists_.empty() && lists_.back().ordered) {
      marker = std::to_string(++lists_.back().counter) + ". ";
    } else {
      marker = "\xE2\x80\xA2 ";  // U+2022 bullet
    }
    out_.append(level * 2, ' ');
    out_ += marker;
    block_started_ = true;
    pending_space_ = false;
    const bool outer_in_item = in_list_item_;
    in_list_item_ = true;
    work_.push_back(Task{Task::Kind::FinishListItem, nullptr, 0, outer_in_item});
    push_children(li, depth);
  }

  void append_raw(std::string_view s) {
    for (char c : s) {
      if (c != '\n') block_started_ = true;
      out_.push_back(c);
    }
    pending_space_ = false;
  }

  void render_definition_item(const Node* n, bool dd, int depth) {
    pending_space_ = false;
    ensure_newline();
    if (dd) out_ += "  ";
    block_started_ = true;
    push_task(Task::Kind::FinishDefinition);
    push_children(n, depth);
  }

  void render_table(const Node* table, int depth) {
    // Collect rows (tr) from direct children / thead / tbody / tfoot.
    std::vector<const Node*> rows;
    std::string caption;
    for (const auto& c : table->children) {
      const Node* k = c.get();
      if (k->type != NodeType::Element || k->ns != Namespace::Html) continue;
      if (k->name == "tr") {
        rows.push_back(k);
      } else if (k->name == "thead" || k->name == "tbody" || k->name == "tfoot") {
        for (const auto& r : k->children) {
          if (r->is_html("tr")) rows.push_back(r.get());
        }
      } else if (k->name == "caption") {
        collect_line(k, caption, depth);
      }
    }
    if (rows.empty()) {
      // Layout table or malformed table content: render children normally.
      begin_block();
      push_task(Task::Kind::EndBlock);
      push_children(table, depth);
      return;
    }
    begin_block();
    if (!caption.empty()) {
      append_collapsed(caption);
      ensure_newline();
    }
    for (const Node* row : rows) {
      std::string line;
      for (const auto& c : row->children) {
        const Node* cell = c.get();
        if (!cell->is_html("td") && !cell->is_html("th")) continue;
        std::string t;
        collect_line(cell, t, depth);
        while (!t.empty() && t.back() == ' ') t.pop_back();
        while (!t.empty() && t.front() == ' ') t.erase(t.begin());
        if (t.empty()) continue;
        if (!line.empty()) line += " | ";
        line += t;
      }
      if (line.empty()) continue;
      if (out_.size() > 0 && out_.back() != '\n') out_.push_back('\n');
      out_ += line;
      out_.push_back('\n');
      block_started_ = true;
    }
    pending_space_ = false;
    end_block();
  }

  void line_break() {
    pending_space_ = false;
    if (!block_started_) {
      block_started_ = true;
      return;
    }
    if (out_.empty()) return;
    out_.push_back('\n');
  }

  std::string out_;
  bool pending_space_ = false;
  bool block_started_ = false;
  bool preserve_ = false;
  bool in_list_item_ = false;
  std::vector<ListCtx> lists_;
  std::vector<Task> work_;
};

}  // namespace

std::string extract_text(const Document& doc) {
  Renderer r;
  return r.render(doc);
}

std::string text_content(const Node* node) {
  std::string out;
  collect_line(node, out, 0);
  while (!out.empty() && out.back() == ' ') out.pop_back();
  return out;
}

}  // namespace btui::html
