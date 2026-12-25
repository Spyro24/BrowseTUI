#include "html/parser.hpp"

#include <algorithm>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

#include "html/charset.hpp"
#include "html/tokenizer.hpp"

namespace btui::html {

namespace {

constexpr size_t kMaxDepth = 512;  // hard cap on the stack of open elements

bool is_html_space(char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\f' || c == '\r';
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

bool is_special(std::string_view tag) {
  static constexpr std::string_view kSpecial[] = {
      "address", "applet", "area", "article", "aside", "base", "basefont", "bgsound", "blockquote", "body", "br",
      "button", "caption", "center", "col", "colgroup", "dd", "details", "dir", "div", "dl", "dt", "embed", "fieldset",
      "figcaption", "figure", "footer", "form", "frame", "frameset", "h1", "h2", "h3", "h4", "h5", "h6", "head",
      "header", "hgroup", "hr", "html", "iframe", "img", "input", "keygen", "li", "link", "listing", "main", "marquee",
      "menu", "meta", "nav", "noembed", "noframes", "noscript", "object", "ol", "p", "param", "plaintext", "pre",
      "script", "search", "section", "select", "source", "style", "summary", "table", "tbody", "td", "template",
      "textarea", "tfoot", "th", "thead", "title", "tr", "track", "ul", "wbr", "xmp"};
  for (const auto& s : kSpecial) {
    if (s == tag) return true;
  }
  return false;
}

bool is_formatting(std::string_view tag) {
  return tag == "a" || tag == "b" || tag == "big" || tag == "code" || tag == "em" || tag == "font" || tag == "i" ||
         tag == "nobr" || tag == "s" || tag == "small" || tag == "strike" || tag == "strong" || tag == "tt" || tag == "u";
}

bool is_heading(std::string_view tag) {
  return tag.size() == 2 && tag[0] == 'h' && tag[1] >= '1' && tag[1] <= '6';
}

bool is_void(std::string_view tag) {
  return in_list(tag, {"area", "base", "basefont", "bgsound", "br", "col", "embed", "frame", "hr", "img", "input",
                       "keygen", "link", "meta", "param", "source", "track", "wbr"});
}

size_t run_of_spaces(const std::string& data, size_t pos) {
  size_t e = pos;
  while (e < data.size() && is_html_space(data[e])) ++e;
  return e;
}

}  // namespace

class TreeBuilder {
 public:
  TreeBuilder(std::string input, const ParseOptions& opts) : tok_(std::move(input)), opts_(opts) {}

  ParseResult run();

 private:
  enum class Mode {
    Initial,
    BeforeHtml,
    BeforeHead,
    InHead,
    InHeadNoscript,
    AfterHead,
    InBody,
    Text,
    InTable,
    InCaption,
    InColumnGroup,
    InTableBody,
    InRow,
    InCell,
    InSelect,
    InSelectInTable,
    AfterBody,
  };

  enum class Scope { Default, ListItem, Button, Table };

  // ---- token processing
  void process(Token t);
  bool start_tag_in_body(const Token& t);
  void end_tag_in_body(const Token& t);
  void in_head_start(const Token& t, bool& handled);
  bool raw_text_start(const Token& t);

  // ---- tree helpers
  Node* current() { return open_.empty() ? nullptr : open_.back(); }
  Node* current_or_root();
  Node* insert_element(const Token& t, Namespace ns = Namespace::Html);
  Node* insert_element_named(const std::string& name);
  Node* insert_void(const Token& t);
  Node* foster_parent_element(const Token& t);
  void foster_parent_text(std::string_view s);
  void insert_text(std::string_view s);
  void insert_comment(const Token& t);
  void set_attrs(Node* n, const Token& t);
  void merge_attrs(Node* n, const Token& t);

  void pop() {
    if (open_.size() > 1) open_.pop_back();
  }
  void pop_until(std::string_view tag);
  void generate_implied_end_tags(std::string_view except = {});
  void close_p_element();
  void close_p_in_button_scope();
  Node* find_open(std::string_view tag) const;
  bool in_scope(std::string_view tag, Scope scope) const;
  bool has_in_scope(std::string_view tag) const { return in_scope(tag, Scope::Default); }
  bool has_in_scope_any(std::initializer_list<std::string_view> tags) const;
  bool has_in_button_scope(std::string_view tag) const { return in_scope(tag, Scope::Button); }
  bool has_in_list_item_scope(std::string_view tag) const { return in_scope(tag, Scope::ListItem); }
  bool has_in_table_scope(std::string_view tag) const { return in_scope(tag, Scope::Table); }
  bool has_in_select_scope(std::string_view tag) const;

  void clear_stack_back_to_table_context();
  void clear_stack_back_to_table_body_context();
  void clear_stack_back_to_table_row_context();
  void reset_insertion_mode();
  void close_cell();

  bool table_context_for_foster() const;
  Node* last_table() const;
  bool in_foreign() const;
  bool at_html_integration_point() const;

  void start_text_mode(TextMode tm, const std::string& end_tag);

  Tokenizer tok_;
  ParseOptions opts_;
  Document doc_;
  std::string meta_charset_;
  std::vector<Node*> open_;
  std::vector<Mode> template_modes_;
  Mode mode_ = Mode::Initial;
  Mode original_mode_ = Mode::InBody;
  Node* html_ = nullptr;
  Node* head_ = nullptr;
  Node* body_ = nullptr;
  Node* form_ = nullptr;
  bool skip_leading_newline_ = false;
  bool foster_ = false;
};

// ------------------------------------------------------------------ helpers

Node* TreeBuilder::current_or_root() {
  return open_.empty() ? doc_.root.get() : open_.back();
}

void TreeBuilder::set_attrs(Node* n, const Token& t) {
  for (const auto& a : t.attrs) {
    bool exists = false;
    for (const auto& e : n->attrs) {
      if (e.first == a.first) {
        exists = true;
        break;
      }
    }
    if (!exists) n->attrs.push_back(a);
  }
}

void TreeBuilder::merge_attrs(Node* n, const Token& t) {
  if (n == nullptr) return;
  set_attrs(n, t);
}

Node* TreeBuilder::insert_element(const Token& t, Namespace ns) {
  if (foster_ && ns == Namespace::Html && table_context_for_foster()) return foster_parent_element(t);
  auto n = make_element(t.name, ns);
  set_attrs(n.get(), t);
  Node* raw = current_or_root()->append(std::move(n));
  if (raw != nullptr && open_.size() < kMaxDepth) open_.push_back(raw);
  return raw;
}

Node* TreeBuilder::insert_element_named(const std::string& name) {
  Token t;
  t.type = TokenType::StartTag;
  t.name = name;
  return insert_element(t);
}

Node* TreeBuilder::insert_void(const Token& t) {
  auto n = make_element(t.name);
  set_attrs(n.get(), t);
  return current_or_root()->append(std::move(n));
}

bool TreeBuilder::table_context_for_foster() const {
  if (open_.empty()) return false;
  const Node* n = open_.back();
  return n->ns == Namespace::Html &&
         (n->name == "table" || n->name == "tbody" || n->name == "tfoot" || n->name == "thead" || n->name == "tr");
}

Node* TreeBuilder::last_table() const {
  for (auto it = open_.rbegin(); it != open_.rend(); ++it) {
    if ((*it)->is_html("table")) return *it;
  }
  return nullptr;
}

bool TreeBuilder::in_foreign() const {
  return !open_.empty() && open_.back()->ns != Namespace::Html;
}

bool TreeBuilder::at_html_integration_point() const {
  if (open_.empty()) return false;
  const Node* n = open_.back();
  if (n->ns == Namespace::Svg) {
    return n->name == "foreignobject" || n->name == "desc" || n->name == "title";
  }
  if (n->ns == Namespace::MathMl) {
    return n->name == "mi" || n->name == "mo" || n->name == "mn" || n->name == "ms" || n->name == "mtext";
  }
  return false;
}

void TreeBuilder::foster_parent_text(std::string_view s) {
  if (s.empty()) return;
  Node* table = last_table();
  if (table == nullptr || table->parent == nullptr) {
    Node* cur = current_or_root();
    if (cur->type != NodeType::Document) cur->append_text(s);
    return;
  }
  Node* parent = table->parent;
  auto& sib = parent->children;
  auto it = std::find_if(sib.begin(), sib.end(), [&](const std::unique_ptr<Node>& c) { return c.get() == table; });
  if (it == sib.end()) {
    parent->append_text(s);
    return;
  }
  if (it != sib.begin() && (it - 1)->get()->type == NodeType::Text) {
    (it - 1)->get()->text.append(s);
    return;
  }
  auto txt = make_text(std::string(s));
  txt->parent = parent;
  sib.insert(it, std::move(txt));
}

Node* TreeBuilder::foster_parent_element(const Token& t) {
  auto n = make_element(t.name);
  set_attrs(n.get(), t);
  Node* raw = n.get();
  Node* table = last_table();
  if (table == nullptr || table->parent == nullptr) {
    raw = current_or_root()->append(std::move(n));
  } else {
    Node* parent = table->parent;
    auto& sib = parent->children;
    auto it = std::find_if(sib.begin(), sib.end(), [&](const std::unique_ptr<Node>& c) { return c.get() == table; });
    n->parent = parent;
    sib.insert(it, std::move(n));
  }
  if (raw != nullptr && open_.size() < kMaxDepth) open_.push_back(raw);
  return raw;
}

void TreeBuilder::insert_text(std::string_view s) {
  if (s.empty()) return;
  if (foster_ && table_context_for_foster()) {
    foster_parent_text(s);
    return;
  }
  Node* cur = current_or_root();
  if (cur->type == NodeType::Document) return;
  cur->append_text(s);
}

void TreeBuilder::insert_comment(const Token& t) {
  auto c = std::make_unique<Node>(NodeType::Comment);
  c->text = t.data;
  current_or_root()->append(std::move(c));
}

void TreeBuilder::pop_until(std::string_view tag) {
  while (!open_.empty()) {
    Node* n = open_.back();
    open_.pop_back();
    if (n->is_html(tag)) break;
  }
  if (open_.empty() && html_ != nullptr) open_.push_back(html_);
}

void TreeBuilder::generate_implied_end_tags(std::string_view except) {
  while (!open_.empty()) {
    const std::string& n = open_.back()->name;
    if (n == except) break;
    if (n == "dd" || n == "dt" || n == "li" || n == "optgroup" || n == "option" || n == "p" || n == "rb" || n == "rp" ||
        n == "rt" || n == "rtc") {
      open_.pop_back();
    } else {
      break;
    }
  }
}

void TreeBuilder::close_p_element() {
  if (!has_in_button_scope("p")) return;
  generate_implied_end_tags("p");
  while (!open_.empty() && !open_.back()->is_html("p")) open_.pop_back();
  if (!open_.empty() && open_.back()->is_html("p")) open_.pop_back();
  if (open_.empty() && html_ != nullptr) open_.push_back(html_);
}

void TreeBuilder::close_p_in_button_scope() {
  if (has_in_button_scope("p")) close_p_element();
}

Node* TreeBuilder::find_open(std::string_view tag) const {
  for (auto it = open_.rbegin(); it != open_.rend(); ++it) {
    if ((*it)->is_html(tag)) return *it;
  }
  return nullptr;
}

bool TreeBuilder::in_scope(std::string_view tag, Scope scope) const {
  for (auto it = open_.rbegin(); it != open_.rend(); ++it) {
    const Node* n = *it;
    if (n->is_html(tag)) return true;
    if (n->ns != Namespace::Html) {
      // Foreign content: SVG/MathML integration points act as boundaries.
      if (n->name == "foreignobject" || n->name == "desc" || n->name == "title" || n->name == "mi" ||
          n->name == "mo" || n->name == "mn" || n->name == "ms" || n->name == "mtext") {
        return false;
      }
      continue;
    }
    const std::string& name = n->name;
    if (name == "html") return false;
    if (name == "template") return false;
    if (name == "applet" || name == "caption" || name == "table" || name == "td" || name == "th" || name == "marquee" ||
        name == "object") {
      if (scope != Scope::Table) return false;
    }
    if (scope == Scope::ListItem && (name == "ol" || name == "ul")) return false;
    if (scope == Scope::Button && name == "button") return false;
  }
  return false;
}

bool TreeBuilder::has_in_scope_any(std::initializer_list<std::string_view> tags) const {
  for (const auto& t : tags) {
    if (in_scope(t, Scope::Default)) return true;
  }
  return false;
}

bool TreeBuilder::has_in_select_scope(std::string_view tag) const {
  for (auto it = open_.rbegin(); it != open_.rend(); ++it) {
    const Node* n = *it;
    if (n->is_html(tag)) return true;
    if (!n->is_html("optgroup") && !n->is_html("option")) return false;
  }
  return false;
}

void TreeBuilder::clear_stack_back_to_table_context() {
  while (!open_.empty()) {
    Node* n = open_.back();
    if (n->is_html("table") || n->is_html("template") || n->is_html("html")) break;
    open_.pop_back();
  }
  if (open_.empty() && html_ != nullptr) open_.push_back(html_);
}

void TreeBuilder::clear_stack_back_to_table_body_context() {
  while (!open_.empty()) {
    Node* n = open_.back();
    if (n->is_html("tbody") || n->is_html("tfoot") || n->is_html("thead") || n->is_html("template") ||
        n->is_html("html")) {
      break;
    }
    open_.pop_back();
  }
  if (open_.empty() && html_ != nullptr) open_.push_back(html_);
}

void TreeBuilder::clear_stack_back_to_table_row_context() {
  while (!open_.empty()) {
    Node* n = open_.back();
    if (n->is_html("tr") || n->is_html("template") || n->is_html("html")) break;
    open_.pop_back();
  }
  if (open_.empty() && html_ != nullptr) open_.push_back(html_);
}

void TreeBuilder::reset_insertion_mode() {
  for (auto it = open_.rbegin(); it != open_.rend(); ++it) {
    Node* n = *it;
    if (n->ns != Namespace::Html) continue;
    const std::string& name = n->name;
    if (name == "select") {
      mode_ = Mode::InSelect;
      return;
    }
    if (name == "td" || name == "th") {
      mode_ = Mode::InCell;
      return;
    }
    if (name == "tr") {
      mode_ = Mode::InRow;
      return;
    }
    if (name == "tbody" || name == "thead" || name == "tfoot") {
      mode_ = Mode::InTableBody;
      return;
    }
    if (name == "caption") {
      mode_ = Mode::InCaption;
      return;
    }
    if (name == "colgroup") {
      mode_ = Mode::InColumnGroup;
      return;
    }
    if (name == "table") {
      mode_ = Mode::InTable;
      return;
    }
    if (name == "head") {
      mode_ = Mode::InHead;
      return;
    }
    if (name == "body") {
      mode_ = Mode::InBody;
      return;
    }
    if (name == "html") {
      mode_ = head_ == nullptr ? Mode::BeforeHead : Mode::AfterHead;
      return;
    }
  }
  mode_ = Mode::InBody;
}

void TreeBuilder::close_cell() {
  generate_implied_end_tags();
  while (!open_.empty()) {
    Node* n = open_.back();
    open_.pop_back();
    if (n->is_html("td") || n->is_html("th")) break;
  }
  if (open_.empty() && html_ != nullptr) open_.push_back(html_);
  clear_stack_back_to_table_row_context();
  mode_ = Mode::InRow;
}

void TreeBuilder::start_text_mode(TextMode tm, const std::string& end_tag) {
  tok_.set_text_mode(tm, end_tag);
  original_mode_ = mode_;
  mode_ = Mode::Text;
}

// ------------------------------------------------------------------ in head

void TreeBuilder::in_head_start(const Token& t, bool& handled) {
  handled = true;
  const std::string& n = t.name;

  if (n == "base" || n == "basefont" || n == "bgsound" || n == "link") {
    insert_void(t);
    return;
  }
  if (n == "meta") {
    insert_void(t);
    if (meta_charset_.empty()) {
      std::string label;
      std::string http_equiv;
      std::string content;
      for (const auto& a : t.attrs) {
        if (a.first == "charset" && label.empty()) label = a.second;
        if (a.first == "http-equiv") http_equiv = a.second;
        if (a.first == "content") content = a.second;
      }
      if (label.empty() && iequals(http_equiv, "content-type")) {
        // Parse "text/html; charset=LABEL" out of the content attribute.
        size_t at = 0;
        while ((at = content.find("charset", at)) != std::string::npos) {
          size_t p = at + 7;
          while (p < content.size() && is_html_space(content[p])) ++p;
          if (p >= content.size() || content[p] != '=') {
            at += 7;
            continue;
          }
          ++p;
          while (p < content.size() && is_html_space(content[p])) ++p;
          if (p < content.size() && (content[p] == '"' || content[p] == '\'')) {
            const char q = content[p++];
            const size_t s0 = p;
            while (p < content.size() && content[p] != q) ++p;
            label = content.substr(s0, p - s0);
          } else {
            const size_t s0 = p;
            while (p < content.size() && !is_html_space(content[p]) && content[p] != ';' && content[p] != '"' &&
                   content[p] != '\'' && content[p] != '>') {
              ++p;
            }
            label = content.substr(s0, p - s0);
          }
          break;
        }
      }
      if (!label.empty() && encoding_from_label(label).has_value()) meta_charset_ = label;
    }
    return;
  }
  if (n == "title") {
    insert_element(t);
    start_text_mode(TextMode::Rcdata, "title");
    return;
  }
  if (n == "noscript") {
    insert_element(t);
    if (opts_.scripting) {
      start_text_mode(TextMode::Rawtext, "noscript");
    } else {
      original_mode_ = mode_;
      mode_ = Mode::InHeadNoscript;
    }
    return;
  }
  if (n == "noframes" || n == "style") {
    insert_element(t);
    start_text_mode(TextMode::Rawtext, n);
    return;
  }
  if (n == "script") {
    insert_element(t);
    start_text_mode(TextMode::ScriptData, "script");
    return;
  }
  handled = false;
}

bool TreeBuilder::raw_text_start(const Token& t) {
  const std::string& n = t.name;
  if (n == "title") {
    insert_element(t);
    start_text_mode(TextMode::Rcdata, "title");
    return true;
  }
  if (n == "textarea") {
    insert_element(t);
    skip_leading_newline_ = true;
    start_text_mode(TextMode::Rcdata, "textarea");
    return true;
  }
  if (n == "style" || n == "xmp" || n == "iframe" || n == "noembed" || n == "noframes") {
    if (n == "xmp") close_p_in_button_scope();
    insert_element(t);
    start_text_mode(TextMode::Rawtext, n);
    return true;
  }
  if (n == "script") {
    insert_element(t);
    start_text_mode(TextMode::ScriptData, "script");
    return true;
  }
  if (n == "noscript" && opts_.scripting) {
    insert_element(t);
    start_text_mode(TextMode::Rawtext, "noscript");
    return true;
  }
  return false;
}

// ------------------------------------------------------------------ in body

bool TreeBuilder::start_tag_in_body(const Token& t) {
  const std::string& n = t.name;

  if (n == "html") {
    merge_attrs(html_, t);
    return true;
  }
  if (n == "head") return true;
  if (n == "body") {
    merge_attrs(body_, t);
    return true;
  }
  if (n == "meta" || n == "link" || n == "base" || n == "basefont" || n == "bgsound") {
    bool handled = false;
    in_head_start(t, handled);
    return true;
  }
  if (raw_text_start(t)) return true;
  if (n == "noscript") {
    insert_element(t);  // scripting is off: parsed as an ordinary element
    return true;
  }

  if (in_list(n, {"address", "article", "aside", "blockquote", "center", "details", "dialog", "dir", "div", "dl",
                  "fieldset", "figcaption", "figure", "footer", "header", "hgroup", "main", "menu", "nav", "ol", "p",
                  "search", "section", "summary", "ul"})) {
    close_p_in_button_scope();
    insert_element(t);
    return true;
  }
  if (is_heading(n)) {
    close_p_in_button_scope();
    if (!open_.empty() && is_heading(open_.back()->name)) open_.pop_back();
    insert_element(t);
    return true;
  }
  if (n == "pre" || n == "listing") {
    close_p_in_button_scope();
    insert_element(t);
    skip_leading_newline_ = true;
    return true;
  }
  if (n == "form") {
    if (form_ != nullptr) return true;
    close_p_in_button_scope();
    form_ = insert_element(t);
    return true;
  }
  if (n == "li") {
    if (has_in_list_item_scope("li")) {
      generate_implied_end_tags("li");
      pop_until("li");
    }
    close_p_in_button_scope();
    insert_element(t);
    return true;
  }
  if (n == "dd" || n == "dt") {
    if (has_in_scope("dd")) {
      generate_implied_end_tags("dd");
      pop_until("dd");
    }
    if (has_in_scope("dt")) {
      generate_implied_end_tags("dt");
      pop_until("dt");
    }
    close_p_in_button_scope();
    insert_element(t);
    return true;
  }
  if (n == "plaintext") {
    close_p_in_button_scope();
    insert_element(t);
    tok_.set_text_mode(TextMode::Plaintext);
    return true;
  }
  if (n == "button") {
    if (has_in_scope("button")) {
      generate_implied_end_tags();
      pop_until("button");
    }
    insert_element(t);
    return true;
  }
  if (n == "a") {
    if (find_open("a") != nullptr && has_in_scope("a")) {
      generate_implied_end_tags();
      pop_until("a");
    }
    insert_element(t);
    return true;
  }
  if (is_formatting(n)) {
    insert_element(t);
    return true;
  }
  if (n == "table") {
    close_p_in_button_scope();
    insert_element(t);
    mode_ = Mode::InTable;
    return true;
  }
  if (is_void(n)) {
    if (n == "hr") close_p_in_button_scope();
    insert_void(t);
    return true;
  }
  if (n == "image") {
    Token img = t;
    img.name = "img";
    insert_void(img);
    return true;
  }
  if (n == "select") {
    insert_element(t);
    if (mode_ == Mode::InTable || mode_ == Mode::InCaption || mode_ == Mode::InTableBody || mode_ == Mode::InRow ||
        mode_ == Mode::InCell) {
      mode_ = Mode::InSelectInTable;
    } else {
      mode_ = Mode::InSelect;
    }
    return true;
  }
  if (n == "optgroup" || n == "option") {
    if (!open_.empty() && open_.back()->is_html("option")) pop();
    insert_element(t);
    return true;
  }
  if (n == "rb" || n == "rtc" || n == "rp" || n == "rt") {
    if (has_in_scope("ruby")) generate_implied_end_tags((n == "rp" || n == "rt") ? "rtc" : "ruby");
    insert_element(t);
    return true;
  }
  if (n == "math" || n == "svg") {
    insert_element(t, n == "svg" ? Namespace::Svg : Namespace::MathMl);
    if (t.self_closing) pop();
    return true;
  }
  if (n == "template") {
    insert_element(t);
    template_modes_.push_back(Mode::InBody);
    return true;
  }
  if (n == "caption" || n == "col" || n == "colgroup" || n == "frame" || n == "tbody" || n == "td" || n == "tfoot" ||
      n == "th" || n == "thead" || n == "tr") {
    return true;
  }
  insert_element(t);
  return true;
}

void TreeBuilder::end_tag_in_body(const Token& t) {
  const std::string& n = t.name;

  if (n == "template") {
    if (find_open("template") == nullptr) return;
    generate_implied_end_tags();
    pop_until("template");
    if (!template_modes_.empty()) {
      mode_ = template_modes_.back();
      template_modes_.pop_back();
    } else {
      reset_insertion_mode();
    }
    return;
  }
  if (n == "body" || n == "html") {
    if (!has_in_scope("body")) return;
    mode_ = Mode::AfterBody;
    return;
  }
  // Block-level end tags: close the matching element when it is in scope,
  // otherwise the tag is ignored.
  if (in_list(n, {"address", "article", "aside", "blockquote", "button", "center", "details", "dialog", "dir",
                  "div", "dl", "fieldset", "figcaption", "figure", "footer", "header", "hgroup", "listing",
                  "main", "menu", "nav", "ol", "pre", "search", "section", "summary", "ul"})) {
    if (has_in_scope(n)) {
      generate_implied_end_tags();
      pop_until(n);
    }
    return;
  }
  if (n == "p") {
    if (!has_in_button_scope("p")) insert_element_named("p");
    close_p_element();
    return;
  }
  if (n == "li") {
    if (has_in_list_item_scope("li")) {
      generate_implied_end_tags("li");
      pop_until("li");
    }
    return;
  }
  if (n == "dd" || n == "dt") {
    if (has_in_scope(n)) {
      generate_implied_end_tags(n);
      pop_until(n);
    }
    return;
  }
  if (is_heading(n)) {
    if (has_in_scope_any({"h1", "h2", "h3", "h4", "h5", "h6"})) {
      generate_implied_end_tags();
      while (!open_.empty()) {
        Node* x = open_.back();
        open_.pop_back();
        if (x->ns == Namespace::Html && is_heading(x->name)) break;
      }
      if (open_.empty() && html_ != nullptr) open_.push_back(html_);
    }
    return;
  }
  if (is_formatting(n)) {
    // Simplified adoption agency: close the matching formatting element when
    // it is in scope. (Full active-formatting-element reconstruction is v0.5.)
    if (has_in_scope(n)) {
      generate_implied_end_tags();
      pop_until(n);
    }
    return;
  }
  if (n == "form") {
    if (form_ != nullptr) {
      Node* f = form_;
      form_ = nullptr;
      if (find_open("form") == f) {
        Node* parent = f->parent;
        // Per spec the form element is removed from the stack without closing
        // elements above it; this simplified builder pops to the form.
        (void)parent;
        generate_implied_end_tags();
        while (!open_.empty() && open_.back() != f) open_.pop_back();
        if (!open_.empty()) open_.pop_back();
        if (open_.empty() && html_ != nullptr) open_.push_back(html_);
      }
    }
    return;
  }
  if (n == "table") {
    if (has_in_table_scope("table")) {
      pop_until("table");
      reset_insertion_mode();
    }
    return;
  }
  if (n == "br") {
    Token br;
    br.type = TokenType::StartTag;
    br.name = "br";
    insert_void(br);
    return;
  }
  if (n == "select") {
    if (has_in_select_scope("select")) {
      pop_until("select");
      reset_insertion_mode();
    }
    return;
  }
  if (n == "option") {
    if (!open_.empty() && open_.back()->is_html("option")) pop();
    return;
  }
  if (n == "optgroup") {
    if (!open_.empty() && open_.back()->is_html("option")) pop();
    if (!open_.empty() && open_.back()->is_html("optgroup")) pop();
    return;
  }
  // Any other end tag: walk down the stack; close the matching element unless
  // a special element is in the way.
  for (auto it = open_.rbegin(); it != open_.rend(); ++it) {
    Node* node = *it;
    if (node->is_html(n)) {
      generate_implied_end_tags(n);
      while (!open_.empty() && open_.back() != node) open_.pop_back();
      if (!open_.empty()) open_.pop_back();
      if (open_.empty() && html_ != nullptr) open_.push_back(html_);
      return;
    }
    if (node->ns == Namespace::Html && (node->is_html("html") || is_special(node->name))) return;
  }
}

// ------------------------------------------------------------------ main dispatch

void TreeBuilder::process(Token t) {
  size_t pos = 0;
  for (;;) {
    if (t.type == TokenType::Character && pos >= t.data.size()) return;

    switch (mode_) {
      case Mode::Initial: {
        if (t.type == TokenType::Character) {
          while (pos < t.data.size() && is_html_space(t.data[pos])) ++pos;
          if (pos >= t.data.size()) return;
          doc_.quirks = true;
          mode_ = Mode::BeforeHtml;
          continue;
        }
        if (t.type == TokenType::Comment) {
          auto c = std::make_unique<Node>(NodeType::Comment);
          c->text = t.data;
          doc_.root->append(std::move(c));
          return;
        }
        if (t.type == TokenType::Doctype) {
          auto d = std::make_unique<Node>(NodeType::Doctype);
          d->name = t.name;
          d->public_id = t.public_id;
          d->system_id = t.system_id;
          doc_.root->append(std::move(d));
          doc_.quirks = t.force_quirks || t.name != "html";
          mode_ = Mode::BeforeHtml;
          return;
        }
        doc_.quirks = true;
        mode_ = Mode::BeforeHtml;
        continue;
      }

      case Mode::BeforeHtml: {
        if (t.type == TokenType::Doctype) return;
        if (t.type == TokenType::Comment) {
          auto c = std::make_unique<Node>(NodeType::Comment);
          c->text = t.data;
          doc_.root->append(std::move(c));
          return;
        }
        if (t.type == TokenType::Character) {
          while (pos < t.data.size() && is_html_space(t.data[pos])) ++pos;
          if (pos >= t.data.size()) return;
        }
        if (t.type == TokenType::StartTag && t.name == "html") {
          auto h = make_element("html");
          set_attrs(h.get(), t);
          html_ = doc_.root->append(std::move(h));
          open_.push_back(html_);
          mode_ = Mode::BeforeHead;
          return;
        }
        if (t.type == TokenType::EndTag && !in_list(t.name, {"head", "body", "html", "br"})) return;
        auto h = make_element("html");
        html_ = doc_.root->append(std::move(h));
        open_.push_back(html_);
        mode_ = Mode::BeforeHead;
        continue;
      }

      case Mode::BeforeHead: {
        if (t.type == TokenType::Doctype) return;
        if (t.type == TokenType::Comment) {
          insert_comment(t);
          return;
        }
        if (t.type == TokenType::Character) {
          while (pos < t.data.size() && is_html_space(t.data[pos])) ++pos;
          if (pos >= t.data.size()) return;
        }
        if (t.type == TokenType::StartTag && t.name == "html") {
          start_tag_in_body(t);
          return;
        }
        if (t.type == TokenType::StartTag && t.name == "head") {
          head_ = insert_element(t);
          mode_ = Mode::InHead;
          return;
        }
        if (t.type == TokenType::EndTag && !in_list(t.name, {"head", "body", "html", "br"})) return;
        head_ = insert_element_named("head");
        mode_ = Mode::InHead;
        continue;
      }

      case Mode::InHead: {
        if (t.type == TokenType::Character && is_html_space(t.data[pos])) {
          const size_t e = run_of_spaces(t.data, pos);
          insert_text(std::string_view(t.data).substr(pos, e - pos));
          pos = e;
          continue;
        }
        if (t.type == TokenType::Comment) {
          insert_comment(t);
          return;
        }
        if (t.type == TokenType::Doctype) return;
        if (t.type == TokenType::StartTag) {
          bool handled = false;
          in_head_start(t, handled);
          if (handled) return;
          if (t.name == "html") {
            start_tag_in_body(t);
            return;
          }
          if (t.name == "head") return;
          if (t.name == "template") {
            insert_element(t);
            template_modes_.push_back(Mode::InHead);
            mode_ = Mode::InBody;
            return;
          }
        }
        if (t.type == TokenType::EndTag) {
          if (t.name == "head") {
            pop();
            mode_ = Mode::AfterHead;
            return;
          }
          if (t.name == "template") {
            if (find_open("template") == nullptr) return;
            generate_implied_end_tags();
            pop_until("template");
            if (!template_modes_.empty()) {
              mode_ = template_modes_.back();
              template_modes_.pop_back();
            }
            return;
          }
          if (!in_list(t.name, {"body", "html", "br"})) return;
        }
        pop();
        mode_ = Mode::AfterHead;
        continue;
      }

      case Mode::InHeadNoscript: {
        if (t.type == TokenType::Doctype) return;
        if (t.type == TokenType::Character && is_html_space(t.data[pos])) {
          const size_t e = run_of_spaces(t.data, pos);
          insert_text(std::string_view(t.data).substr(pos, e - pos));
          pos = e;
          continue;
        }
        if (t.type == TokenType::Comment) {
          insert_comment(t);
          return;
        }
        if (t.type == TokenType::StartTag) {
          if (t.name == "html") {
            start_tag_in_body(t);
            return;
          }
          if (t.name == "head") return;
          bool handled = false;
          in_head_start(t, handled);
          if (handled) return;
        }
        if (t.type == TokenType::EndTag && t.name == "noscript") {
          pop();
          mode_ = Mode::InHead;
          return;
        }
        pop();
        mode_ = Mode::InHead;
        continue;
      }

      case Mode::AfterHead: {
        if (t.type == TokenType::Character && is_html_space(t.data[pos])) {
          const size_t e = run_of_spaces(t.data, pos);
          insert_text(std::string_view(t.data).substr(pos, e - pos));
          pos = e;
          continue;
        }
        if (t.type == TokenType::Comment) {
          insert_comment(t);
          return;
        }
        if (t.type == TokenType::Doctype) return;
        if (t.type == TokenType::StartTag) {
          if (t.name == "html") {
            start_tag_in_body(t);
            return;
          }
          if (t.name == "body") {
            body_ = insert_element(t);
            skip_leading_newline_ = false;
            mode_ = Mode::InBody;
            return;
          }
          if (t.name == "head") return;
          bool handled = false;
          in_head_start(t, handled);
          if (handled) return;
          if (t.name == "template") {
            insert_element(t);
            template_modes_.push_back(Mode::AfterHead);
            mode_ = Mode::InBody;
            return;
          }
        }
        if (t.type == TokenType::EndTag) {
          if (t.name == "template") {
            if (find_open("template") == nullptr) return;
            generate_implied_end_tags();
            pop_until("template");
            if (!template_modes_.empty()) {
              mode_ = template_modes_.back();
              template_modes_.pop_back();
            }
            return;
          }
          if (!in_list(t.name, {"body", "html", "br"})) return;
        }
        body_ = insert_element_named("body");
        mode_ = Mode::InBody;
        continue;
      }

      case Mode::Text: {
        if (t.type == TokenType::Character) {
          std::string chunk = t.data.substr(pos);
          if (skip_leading_newline_) {
            skip_leading_newline_ = false;
            if (!chunk.empty() && chunk[0] == '\n') chunk.erase(0, 1);
          }
          insert_text(chunk);
          return;
        }
        if (t.type == TokenType::EndTag) {
          pop();
          tok_.set_text_mode(TextMode::Data);
          mode_ = original_mode_;
          return;
        }
        return;
      }

      case Mode::InBody: {
        if (t.type == TokenType::Character) {
          std::string chunk = t.data.substr(pos);
          if (skip_leading_newline_) {
            skip_leading_newline_ = false;
            if (!chunk.empty() && chunk[0] == '\n') chunk.erase(0, 1);
          }
          insert_text(chunk);
          return;
        }
        if (t.type == TokenType::Comment) {
          insert_comment(t);
          return;
        }
        if (t.type == TokenType::Doctype) return;
        if (t.type == TokenType::StartTag) {
          if (in_foreign() && !at_html_integration_point()) {
            if (t.name == "svg" || t.name == "math") {
              insert_element(t, t.name == "svg" ? Namespace::Svg : Namespace::MathMl);
            } else {
              insert_element(t, open_.back()->ns);
            }
            if (t.self_closing) pop();
            return;
          }
          start_tag_in_body(t);
          return;
        }
        if (t.type == TokenType::EndTag) {
          // HTML integration points only affect start tags and character
          // data; end tags in foreign content always use the foreign rule.
          if (in_foreign()) {
            const std::string& n = t.name;
            bool matched = false;
            for (auto it = open_.rbegin(); it != open_.rend(); ++it) {
              Node* node = *it;
              if (node->ns == Namespace::Html) break;
              if (node->name == n) {
                matched = true;
                while (!open_.empty() && open_.back() != node) open_.pop_back();
                if (!open_.empty()) open_.pop_back();
                break;
              }
            }
            if (matched) return;
            if (n == "br" || n == "p") {
              end_tag_in_body(t);
            }
            return;
          }
          end_tag_in_body(t);
          return;
        }
        return;
      }

      case Mode::InTable: {
        if (t.type == TokenType::Comment) {
          insert_comment(t);
          return;
        }
        if (t.type == TokenType::Doctype) return;
        if (t.type == TokenType::StartTag) {
          const std::string& n = t.name;
          if (n == "caption") {
            clear_stack_back_to_table_context();
            insert_element(t);
            mode_ = Mode::InCaption;
            return;
          }
          if (n == "colgroup") {
            clear_stack_back_to_table_context();
            insert_element(t);
            mode_ = Mode::InColumnGroup;
            return;
          }
          if (n == "col") {
            clear_stack_back_to_table_context();
            insert_element_named("colgroup");
            mode_ = Mode::InColumnGroup;
            continue;
          }
          if (n == "tbody" || n == "tfoot" || n == "thead") {
            clear_stack_back_to_table_context();
            insert_element(t);
            mode_ = Mode::InTableBody;
            return;
          }
          if (n == "td" || n == "th" || n == "tr") {
            clear_stack_back_to_table_context();
            insert_element_named("tbody");
            mode_ = Mode::InTableBody;
            continue;
          }
          if (n == "table") {
            if (has_in_table_scope("table")) {
              pop_until("table");
              reset_insertion_mode();
              continue;
            }
            return;
          }
          if (n == "style" || n == "script" || n == "template") {
            if (n == "template") {
              insert_element(t);
              template_modes_.push_back(Mode::InTable);
              mode_ = Mode::InBody;
              return;
            }
            bool handled = false;
            in_head_start(t, handled);
            if (handled) return;
          }
          if (n == "input") {
            bool hidden = false;
            for (const auto& a : t.attrs) {
              if (a.first == "type" && iequals(a.second, "hidden")) hidden = true;
            }
            if (hidden) {
              insert_void(t);
              return;
            }
          }
          if (n == "form") {
            if (form_ == nullptr) form_ = insert_void(t);
            return;
          }
        }
        if (t.type == TokenType::EndTag) {
          if (t.name == "table") {
            if (has_in_table_scope("table")) {
              pop_until("table");
              reset_insertion_mode();
            }
            return;
          }
          if (t.name == "template") {
            if (find_open("template") == nullptr) return;
            generate_implied_end_tags();
            pop_until("template");
            if (!template_modes_.empty()) {
              mode_ = template_modes_.back();
              template_modes_.pop_back();
            } else {
              reset_insertion_mode();
            }
            return;
          }
          if (in_list(t.name, {"body", "caption", "col", "colgroup", "html", "tbody", "td", "tfoot", "th", "thead",
                               "tr"})) {
            return;
          }
        }
        // Anything else: process using the in-body rules with foster parenting.
        foster_ = true;
        mode_ = Mode::InBody;
        process(t);
        foster_ = false;
        if (mode_ == Mode::InBody) mode_ = Mode::InTable;
        return;
      }

      case Mode::InCaption: {
        if (t.type == TokenType::EndTag && t.name == "caption") {
          if (has_in_table_scope("caption")) {
            generate_implied_end_tags();
            pop_until("caption");
            mode_ = Mode::InTable;
          }
          return;
        }
        if ((t.type == TokenType::StartTag &&
             in_list(t.name, {"caption", "col", "colgroup", "tbody", "td", "tfoot", "th", "thead", "tr"})) ||
            (t.type == TokenType::EndTag && t.name == "table")) {
          if (!has_in_table_scope("caption")) return;
          generate_implied_end_tags();
          pop_until("caption");
          mode_ = Mode::InTable;
          continue;
        }
        if (t.type == TokenType::EndTag &&
            in_list(t.name, {"body", "col", "colgroup", "html", "tbody", "td", "tfoot", "th", "thead", "tr"})) {
          return;
        }
        mode_ = Mode::InBody;
        process(t);
        if (mode_ == Mode::InBody) mode_ = Mode::InCaption;
        return;
      }

      case Mode::InColumnGroup: {
        if (t.type == TokenType::Character && is_html_space(t.data[pos])) {
          const size_t e = run_of_spaces(t.data, pos);
          insert_text(std::string_view(t.data).substr(pos, e - pos));
          pos = e;
          continue;
        }
        if (t.type == TokenType::Comment) {
          insert_comment(t);
          return;
        }
        if (t.type == TokenType::Doctype) return;
        if (t.type == TokenType::StartTag) {
          if (t.name == "html") {
            start_tag_in_body(t);
            return;
          }
          if (t.name == "col") {
            insert_void(t);
            return;
          }
          if (t.name == "template") {
            insert_element(t);
            template_modes_.push_back(Mode::InColumnGroup);
            mode_ = Mode::InBody;
            return;
          }
        }
        if (t.type == TokenType::EndTag) {
          if (t.name == "colgroup") {
            if (!open_.empty() && open_.back()->is_html("colgroup")) {
              pop();
              mode_ = Mode::InTable;
            }
            return;
          }
          if (t.name == "col") return;
          if (t.name == "template") {
            if (find_open("template") == nullptr) return;
            generate_implied_end_tags();
            pop_until("template");
            if (!template_modes_.empty()) {
              mode_ = template_modes_.back();
              template_modes_.pop_back();
            }
            return;
          }
        }
        if (!open_.empty() && open_.back()->is_html("colgroup")) {
          pop();
          mode_ = Mode::InTable;
          continue;
        }
        return;
      }

      case Mode::InTableBody: {
        if (t.type == TokenType::StartTag) {
          if (t.name == "tr") {
            clear_stack_back_to_table_body_context();
            insert_element(t);
            mode_ = Mode::InRow;
            return;
          }
          if (t.name == "th" || t.name == "td") {
            clear_stack_back_to_table_body_context();
            insert_element_named("tr");
            mode_ = Mode::InRow;
            continue;
          }
          if (in_list(t.name, {"caption", "col", "colgroup", "tbody", "tfoot", "thead"})) {
            if (!has_in_table_scope("tbody") && !has_in_table_scope("thead") && !has_in_table_scope("tfoot")) return;
            clear_stack_back_to_table_body_context();
            pop();
            mode_ = Mode::InTable;
            continue;
          }
        }
        if (t.type == TokenType::EndTag) {
          if (in_list(t.name, {"tbody", "tfoot", "thead"})) {
            if (!has_in_table_scope(t.name)) return;
            clear_stack_back_to_table_body_context();
            pop();
            mode_ = Mode::InTable;
            return;
          }
          if (t.name == "table") {
            if (!has_in_table_scope("tbody") && !has_in_table_scope("thead") && !has_in_table_scope("tfoot")) return;
            clear_stack_back_to_table_body_context();
            pop();
            mode_ = Mode::InTable;
            continue;
          }
          if (in_list(t.name, {"body", "caption", "col", "colgroup", "html", "td", "th", "tr"})) return;
        }
        mode_ = Mode::InTable;
        process(t);
        if (mode_ == Mode::InTable) mode_ = Mode::InTableBody;
        return;
      }

      case Mode::InRow: {
        if (t.type == TokenType::StartTag) {
          if (t.name == "th" || t.name == "td") {
            clear_stack_back_to_table_row_context();
            insert_element(t);
            mode_ = Mode::InCell;
            return;
          }
          if (in_list(t.name, {"caption", "col", "colgroup", "tbody", "tfoot", "thead", "tr"})) {
            if (!has_in_table_scope("tr")) return;
            clear_stack_back_to_table_row_context();
            pop();
            mode_ = Mode::InTableBody;
            continue;
          }
        }
        if (t.type == TokenType::EndTag) {
          if (t.name == "tr") {
            if (!has_in_table_scope("tr")) return;
            clear_stack_back_to_table_row_context();
            pop();
            mode_ = Mode::InTableBody;
            return;
          }
          if (t.name == "table") {
            if (!has_in_table_scope("tr")) return;
            clear_stack_back_to_table_row_context();
            pop();
            mode_ = Mode::InTableBody;
            continue;
          }
          if (in_list(t.name, {"tbody", "tfoot", "thead"})) {
            if (!has_in_table_scope(t.name) || !has_in_table_scope("tr")) return;
            clear_stack_back_to_table_row_context();
            pop();
            mode_ = Mode::InTableBody;
            continue;
          }
          if (in_list(t.name, {"body", "caption", "col", "colgroup", "html", "td", "th"})) return;
        }
        mode_ = Mode::InTable;
        process(t);
        if (mode_ == Mode::InTable) mode_ = Mode::InRow;
        return;
      }

      case Mode::InCell: {
        if (t.type == TokenType::EndTag) {
          if (t.name == "td" || t.name == "th") {
            if (!has_in_table_scope(t.name)) return;
            generate_implied_end_tags();
            pop_until(t.name);
            clear_stack_back_to_table_row_context();
            mode_ = Mode::InRow;
            return;
          }
          if (in_list(t.name, {"table", "tbody", "tfoot", "thead", "tr"})) {
            if (!has_in_table_scope(t.name)) return;
            close_cell();
            continue;
          }
          if (in_list(t.name, {"body", "caption", "col", "colgroup", "html"})) return;
        }
        if (t.type == TokenType::StartTag &&
            in_list(t.name, {"caption", "col", "colgroup", "tbody", "td", "tfoot", "th", "thead", "tr"})) {
          if (!has_in_table_scope("td") && !has_in_table_scope("th")) return;
          close_cell();
          continue;
        }
        mode_ = Mode::InBody;
        process(t);
        if (mode_ == Mode::InBody) mode_ = Mode::InCell;
        return;
      }

      case Mode::InSelect: {
        if (t.type == TokenType::Character) {
          insert_text(t.data.substr(pos));
          return;
        }
        if (t.type == TokenType::Comment) {
          insert_comment(t);
          return;
        }
        if (t.type == TokenType::Doctype) return;
        if (t.type == TokenType::StartTag) {
          const std::string& n = t.name;
          if (n == "html") {
            start_tag_in_body(t);
            return;
          }
          if (n == "option") {
            if (!open_.empty() && open_.back()->is_html("option")) pop();
            insert_element(t);
            return;
          }
          if (n == "optgroup") {
            if (!open_.empty() && open_.back()->is_html("option")) pop();
            if (!open_.empty() && open_.back()->is_html("optgroup")) pop();
            insert_element(t);
            return;
          }
          if (n == "hr") {
            if (!open_.empty() && open_.back()->is_html("option")) pop();
            if (!open_.empty() && open_.back()->is_html("optgroup")) pop();
            insert_void(t);
            return;
          }
          if (n == "select") {
            if (has_in_select_scope("select")) {
              pop_until("select");
              reset_insertion_mode();
            }
            return;
          }
          if (n == "input" || n == "keygen" || n == "textarea") {
            if (!has_in_select_scope("select")) return;
            pop_until("select");
            reset_insertion_mode();
            continue;
          }
          if (n == "script" || n == "template") {
            bool handled = false;
            in_head_start(t, handled);
            return;
          }
          return;
        }
        if (t.type == TokenType::EndTag) {
          const std::string& n = t.name;
          if (n == "optgroup") {
            if (open_.size() >= 2 && open_.back()->is_html("option") && open_[open_.size() - 2]->is_html("optgroup")) {
              pop();
            }
            if (!open_.empty() && open_.back()->is_html("optgroup")) pop();
            return;
          }
          if (n == "option") {
            if (!open_.empty() && open_.back()->is_html("option")) pop();
            return;
          }
          if (n == "select") {
            if (has_in_select_scope("select")) {
              pop_until("select");
              reset_insertion_mode();
            }
            return;
          }
          return;
        }
        return;
      }

      case Mode::InSelectInTable: {
        if ((t.type == TokenType::StartTag || t.type == TokenType::EndTag) &&
            in_list(t.name, {"caption", "table", "tbody", "tfoot", "thead", "tr", "td", "th"})) {
          if (t.type == TokenType::EndTag && !has_in_table_scope(t.name)) return;
          if (has_in_select_scope("select")) {
            pop_until("select");
            reset_insertion_mode();
          }
          continue;
        }
        mode_ = Mode::InSelect;
        process(t);
        if (mode_ == Mode::InSelect) mode_ = Mode::InSelectInTable;
        return;
      }

      case Mode::AfterBody: {
        if (t.type == TokenType::Character) {
          while (pos < t.data.size() && is_html_space(t.data[pos])) ++pos;
          if (pos >= t.data.size()) return;
          mode_ = Mode::InBody;
          continue;
        }
        if (t.type == TokenType::Comment) {
          auto c = std::make_unique<Node>(NodeType::Comment);
          c->text = t.data;
          if (html_ != nullptr) {
            html_->append(std::move(c));
          } else {
            doc_.root->append(std::move(c));
          }
          return;
        }
        if (t.type == TokenType::Doctype) return;
        if (t.type == TokenType::StartTag && t.name == "html") {
          start_tag_in_body(t);
          return;
        }
        if (t.type == TokenType::EndTag && t.name == "html") return;
        mode_ = Mode::InBody;
        continue;
      }
    }
  }
}

ParseResult TreeBuilder::run() {
  doc_.root = std::make_unique<Node>(NodeType::Document);
  Token t = tok_.next();
  while (t.type != TokenType::Eof) {
    process(std::move(t));
    tok_.set_allow_cdata(in_foreign());
    t = tok_.next();
  }

  // Make sure the basic document structure always exists.
  if (html_ == nullptr) {
    auto h = make_element("html");
    html_ = doc_.root->append(std::move(h));
  }
  if (head_ == nullptr) {
    if (const Node* hd = find_first(doc_.root.get(), "head"); hd != nullptr) {
      head_ = const_cast<Node*>(hd);
    } else {
      auto new_head = make_element("head");
      head_ = html_->append(std::move(new_head));
    }
  }
  if (body_ == nullptr) {
    if (const Node* b = find_first(doc_.root.get(), "body"); b != nullptr) {
      body_ = const_cast<Node*>(b);
    } else {
      auto new_body = make_element("body");
      body_ = html_->append(std::move(new_body));
    }
  }
  ParseResult res;
  res.doc = std::move(doc_);
  res.meta_charset = meta_charset_;
  return res;
}

ParseResult parse_html(std::string utf8, const ParseOptions& opts) {
  TreeBuilder tb(std::move(utf8), opts);
  return tb.run();
}

}  // namespace btui::html
