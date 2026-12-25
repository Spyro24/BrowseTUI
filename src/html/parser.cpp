#include "html/parser.hpp"

#include <algorithm>
#include <initializer_list>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "html/charset.hpp"
#include "html/tokenizer.hpp"

namespace btui::html {

namespace {

bool is_ws_char(char c) {
  return c == '\t' || c == '\n' || c == '\f' || c == '\r' || c == ' ';
}

bool is_ws_str(std::string_view s) {
  for (char c : s) {
    if (!is_ws_char(c)) return false;
  }
  return true;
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

std::string ascii_lower(std::string_view s) {
  std::string out(s);
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return out;
}

bool tag_in(std::string_view tag, std::initializer_list<std::string_view> list) {
  for (const auto v : list) {
    if (v == tag) return true;
  }
  return false;
}

// SVG tag names that the parser restores to their camel-case spelling.
std::string adjust_svg_tag_name(std::string_view n) {
  static constexpr std::string_view kNames[] = {
      "altGlyph", "altGlyphDef", "altGlyphItem", "animateColor", "animateMotion", "animateTransform", "clipPath",
      "feBlend", "feColorMatrix", "feComponentTransfer", "feComposite", "feConvolveMatrix", "feDiffuseLighting",
      "feDisplacementMap", "feDistantLight", "feDropShadow", "feFlood", "feFuncA", "feFuncB", "feFuncG", "feFuncR",
      "feGaussianBlur", "feImage", "feMerge", "feMergeNode", "feMorphology", "feOffset", "fePointLight",
      "feSpecularLighting", "feSpotLight", "feTile", "feTurbulence", "foreignObject", "glyphRef", "linearGradient",
      "radialGradient", "textPath"};
  for (const auto name : kNames) {
    if (iequals(n, name)) return std::string(name);
  }
  return std::string(n);
}

// SVG attribute names that the parser restores to their camel-case spelling.
std::string adjust_svg_attr_name(std::string_view n) {
  static constexpr std::string_view kNames[] = {
      "attributeName", "attributeType", "baseFrequency", "baseProfile", "calcMode", "clipPathUnits",
      "diffuseConstant", "edgeMode", "filterUnits", "glyphRef", "gradientTransform", "gradientUnits",
      "kernelMatrix", "kernelUnitLength", "keyPoints", "keySplines", "keyTimes", "lengthAdjust",
      "limitingConeAngle", "markerHeight", "markerUnits", "markerWidth", "maskContentUnits", "maskUnits",
      "numOctaves", "pathLength", "patternContentUnits", "patternTransform", "patternUnits", "pointsAtX",
      "pointsAtY", "pointsAtZ", "preserveAlpha", "preserveAspectRatio", "primitiveUnits", "refX", "refY",
      "repeatCount", "repeatDur", "requiredExtensions", "requiredFeatures", "specularConstant",
      "specularExponent", "spreadMethod", "startOffset", "stdDeviation", "stitchTiles", "surfaceScale",
      "systemLanguage", "tableValues", "targetX", "targetY", "textLength", "viewBox", "viewTarget",
      "xChannelSelector", "yChannelSelector", "zoomAndPan"};
  for (const auto name : kNames) {
    if (n == name) continue;
    if (iequals(n, name)) return std::string(name);
  }
  return std::string(n);
}

bool is_known_xlink_attr(std::string_view local) {
  return tag_in(local, {"actuate", "arcrole", "href", "role", "show", "title", "type"});
}

bool is_mathml_text_ip(const Node* n) {
  return n != nullptr && n->ns == Namespace::MathMl &&
         tag_in(n->name, {"mi", "mo", "mn", "ms", "mtext"});
}

bool is_html_integration_point(const Node* n) {
  if (n == nullptr) return false;
  if (n->ns == Namespace::MathMl && n->name == "annotation-xml") {
    const std::string* enc = n->attr("encoding");
    return enc != nullptr && (iequals(*enc, "text/html") || iequals(*enc, "application/xhtml+xml"));
  }
  return n->ns == Namespace::Svg && tag_in(n->name, {"foreignObject", "desc", "title"});
}

bool is_special(const Node* n) {
  if (n == nullptr || n->type != NodeType::Element) return false;
  if (n->ns == Namespace::Html) {
    return tag_in(n->name, {"address", "applet", "area", "article", "aside", "base", "basefont", "bgsound",
                            "blockquote", "body", "br", "button", "caption", "center", "col", "colgroup", "dd",
                            "details", "dialog", "dir", "div", "dl", "dt", "embed", "fieldset", "figcaption",
                            "figure", "footer", "form", "frame", "frameset", "h1", "h2", "h3", "h4", "h5", "h6",
                            "head", "header", "hgroup", "hr", "html", "iframe", "img", "input", "keygen", "li",
                            "link", "listing", "main", "marquee", "menu", "meta", "nav", "noembed", "noframes",
                            "noscript", "object", "ol", "p", "param", "plaintext", "pre", "script", "search",
                            "section", "select", "source", "style", "summary", "table", "tbody", "td", "template",
                            "textarea", "tfoot", "th", "thead", "title", "tr", "track", "ul", "wbr", "xmp"});
  }
  if (n->ns == Namespace::MathMl) {
    return tag_in(n->name, {"mi", "mo", "mn", "ms", "mtext", "annotation-xml"});
  }
  return tag_in(n->name, {"foreignObject", "desc", "title"});
}

std::string public_id_quirks(std::string_view pub) {
  static constexpr std::string_view kExact[] = {"-//W3O//DTD W3 HTML Strict 3.0//EN//",
                                               "-/W3C/DTD HTML 4.0 Transitional/EN", "HTML"};
  for (const auto p : kExact) {
    if (iequals(pub, p)) return "quirks";
  }
  static constexpr std::string_view kPrefix[] = {
      "+//Silmaril//dtd html Pro v0r11 19970101//",
      "-//AS//DTD HTML 3.0 asWedit + extensions//",
      "-//AdvaSoft Ltd//DTD HTML 3.0 asWedit + extensions//",
      "-//IETF//DTD HTML 2.0 Level 1//",
      "-//IETF//DTD HTML 2.0 Level 2//",
      "-//IETF//DTD HTML 2.0 Strict Level 1//",
      "-//IETF//DTD HTML 2.0 Strict Level 2//",
      "-//IETF//DTD HTML 2.0 Strict//",
      "-//IETF//DTD HTML 2.0//",
      "-//IETF//DTD HTML 2.1E//",
      "-//IETF//DTD HTML 3.0//",
      "-//IETF//DTD HTML 3.2 Final//",
      "-//IETF//DTD HTML 3.2//",
      "-//IETF//DTD HTML 3//",
      "-//IETF//DTD HTML Level 0//",
      "-//IETF//DTD HTML Level 1//",
      "-//IETF//DTD HTML Level 2//",
      "-//IETF//DTD HTML Level 3//",
      "-//IETF//DTD HTML Strict Level 0//",
      "-//IETF//DTD HTML Strict Level 1//",
      "-//IETF//DTD HTML Strict Level 2//",
      "-//IETF//DTD HTML Strict Level 3//",
      "-//IETF//DTD HTML Strict//",
      "-//IETF//DTD HTML//",
      "-//Metrius//DTD Metrius Presentational//",
      "-//Microsoft//DTD Internet Explorer 2.0 HTML Strict//",
      "-//Microsoft//DTD Internet Explorer 2.0 HTML//",
      "-//Microsoft//DTD Internet Explorer 2.0 Tables//",
      "-//Microsoft//DTD Internet Explorer 3.0 HTML Strict//",
      "-//Microsoft//DTD Internet Explorer 3.0 HTML//",
      "-//Microsoft//DTD Internet Explorer 3.0 Tables//",
      "-//Netscape Comm. Corp.//DTD HTML//",
      "-//Netscape Comm. Corp.//DTD Strict HTML//",
      "-//O'Reilly and Associates//DTD HTML 2.0//",
      "-//O'Reilly and Associates//DTD HTML Extended 1.0//",
      "-//O'Reilly and Associates//DTD HTML Extended Relaxed 1.0//",
      "-//SQ//DTD HTML 2.0 HoTMetaL + extensions//",
      "-//SoftQuad Software//DTD HoTMetaL PRO 6.0::19990601::extensions to HTML 4.0//",
      "-//SoftQuad//DTD HoTMetaL PRO 4.0::19971010::extensions to HTML 4.0//",
      "-//Spyglass//DTD HTML 2.0 Extended//",
      "-//Sun Microsystems Corp.//DTD HotJava HTML//",
      "-//Sun Microsystems Corp.//DTD HotJava Strict HTML//",
      "-//W3C//DTD HTML 3 1995-03-24//",
      "-//W3C//DTD HTML 3.2 Draft//",
      "-//W3C//DTD HTML 3.2 Final//",
      "-//W3C//DTD HTML 3.2//",
      "-//W3C//DTD HTML 3.2S Draft//",
      "-//W3C//DTD HTML 4.0 Frameset//",
      "-//W3C//DTD HTML 4.0 Transitional//",
      "-//W3C//DTD HTML Experimental 19960712//",
      "-//W3C//DTD HTML Experimental 970421//",
      "-//W3C//DTD W3 HTML//",
      "-//W3O//DTD W3 HTML 3.0//",
      "-//WebTechs//DTD Mozilla HTML 2.0//",
      "-//WebTechs//DTD Mozilla HTML//"};
  for (const auto p : kPrefix) {
    if (p.size() <= pub.size() && iequals(std::string_view(pub).substr(0, p.size()), p)) return "quirks";
  }
  return {};
}

QuirksMode doctype_quirks(const Token& t) {
  if (t.force_quirks || t.name != "html") return QuirksMode::Quirks;
  const std::string pub = t.has_public_id ? t.public_id : std::string();
  const std::string sys = t.has_system_id ? t.system_id : std::string();
  if (t.has_public_id && !public_id_quirks(pub).empty()) return QuirksMode::Quirks;
  if (t.has_system_id && iequals(sys, "http://www.ibm.com/data/dtd/v11/ibmxhtml1-transitional.dtd")) {
    return QuirksMode::Quirks;
  }
  if (!t.has_system_id && t.has_public_id) {
    const std::string low = ascii_lower(pub);
    if (low.rfind("-//w3c//dtd html 4.01 frameset//", 0) == 0 ||
        low.rfind("-//w3c//dtd html 4.01 transitional//", 0) == 0) {
      return QuirksMode::Quirks;
    }
  }
  if (t.has_public_id) {
    const std::string low = ascii_lower(pub);
    if (low.rfind("-//w3c//dtd xhtml 1.0 frameset//", 0) == 0 ||
        low.rfind("-//w3c//dtd xhtml 1.0 transitional//", 0) == 0) {
      return QuirksMode::LimitedQuirks;
    }
    if (t.has_system_id && !sys.empty()) {
      if (low.rfind("-//w3c//dtd html 4.01 frameset//", 0) == 0 ||
          low.rfind("-//w3c//dtd html 4.01 transitional//", 0) == 0) {
        return QuirksMode::LimitedQuirks;
      }
    }
  }
  return QuirksMode::NoQuirks;
}

}  // namespace

class TreeBuilder {
 public:
  TreeBuilder(std::string input, ParseOptions opts) : tok_(std::move(input)), opts_(opts) {}

  ParseResult run_document();
  ParseResult run_fragment(std::string_view context_tag, Namespace context_ns);

 private:
  enum class Mode {
    Initial, BeforeHtml, BeforeHead, InHead, InHeadNoscript, AfterHead, InBody, Text, InTable, InTableText,
    InCaption, InColumnGroup, InTableBody, InRow, InCell, InTemplate, AfterBody, InFrameset, AfterFrameset,
    AfterAfterBody, AfterAfterFrameset
  };
  enum class Scope { Default, ListItem, Button, Table, Select };
  struct AfeEntry {
    Node* el = nullptr;
    bool marker() const { return el == nullptr; }
  };
  struct Loc {
    Node* parent = nullptr;
    size_t idx = 0;
  };

  // ---- main loop and dispatch
  void loop();
  void process(Token t);
  bool dispatch(Token& t);
  bool dispatch_html(Token& t);
  void process_html_content(Token& t);
  void finalize_selectedcontent();
  static bool excluded_from_selectedcontent(const Node* n);
  std::unique_ptr<Node> clone_node_deep(const Node* n) const;
  static void collect_option_list(Node* n, bool in_optgroup, std::vector<Node*>& out);
  static void collect_selectedcontents(Node* n, std::vector<Node*>& out);
  bool foreign_content(Token& t);
  void process_in_body(Token& t);
  Node* adjusted_current() const;
  Node* current() const { return open_.empty() ? nullptr : open_.back(); }
  bool tokenize_foreign() const;
  bool parsing_template_contents() const;
  bool has_template_on_stack() const;

  // ---- insertion
  Loc appropriate_place(Node* override_target = nullptr);
  static Loc adjusted_location(Node* target, std::unique_ptr<Node>& ref);
  Node* insert_node(Loc loc, std::unique_ptr<Node> node);
  std::unique_ptr<Node> create_element(Token& t, Namespace ns);
  Node* insert_element(Token& t, Namespace ns, bool push = true);
  Node* insert_html(Token& t, bool push = true);
  std::unique_ptr<Node> clone_shallow(const Node* n) const;
  Node* push_clone(const Node* n);
  void insert_text(std::string_view s);
  void insert_comment(std::string data, Node* override_parent = nullptr);
  std::unique_ptr<Node> detach(Node* n);
  std::unique_ptr<Node> detach_last_child(Node* parent);
  Node* insert_fake(const char* name);
  void append_doctype(const Token& t);

  // ---- stack, scopes, implied end tags
  int open_index(const Node* n) const;
  bool in_open(const Node* n) const { return open_index(n) >= 0; }
  void pop_current();
  void pop_until(std::string_view tag);
  void pop_until_node(Node* n);
  void pop_until_any(std::initializer_list<std::string_view> tags);
  void remove_from_open(Node* n);
  void generate_implied_end_tags(std::string_view except = {});
  void generate_implied_end_tags_thoroughly();
  bool is_scope_boundary(const Node* n, Scope s) const;
  bool has_in_scope_any(std::initializer_list<std::string_view> tags, Scope s = Scope::Default) const;
  bool has_in_scope(std::string_view tag, Scope s = Scope::Default) const { return has_in_scope_any({tag}, s); }
  bool has_node_in_scope(const Node* target, Scope s = Scope::Default) const;
  void clear_stack_to_table();
  void clear_stack_to_table_body();
  void clear_stack_to_table_row();
  void close_p();
  void close_cell();
  void reset_insertion_mode();
  void start_text_mode(TextMode tm, std::string_view end_tag);
  void raw_text_element(Token& t, std::string_view end_tag);
  void merge_attrs(Node* dst, const Token& t);

  // ---- active formatting elements and adoption agency
  void push_afe(Node* el);
  void insert_marker() { afe_.push_back(AfeEntry{nullptr}); }
  void clear_afe_to_marker();
  int afe_index(const Node* el) const;
  bool in_afe(const Node* el) const { return afe_index(el) >= 0; }
  void afe_remove(Node* el);
  Node* afe_find_last(std::string_view subject) const;
  Node* afe_find_last_before_marker(std::string_view subject) const;
  bool same_formatting(const Node* a, const Node* b) const;
  void reconstruct_afe();
  void adoption_agency(Token& t);
  void any_other_end_tag(Token& t);

  // ---- insertion modes
  bool mode_initial(Token& t);
  bool mode_before_html(Token& t);
  bool mode_before_head(Token& t);
  bool mode_in_head(Token& t);
  bool mode_in_head_noscript(Token& t);
  bool mode_after_head(Token& t);
  bool mode_in_body(Token& t);
  bool mode_text(Token& t);
  bool mode_in_table(Token& t);
  bool mode_in_table_text(Token& t);
  bool mode_in_caption(Token& t);
  bool mode_in_column_group(Token& t);
  bool mode_in_table_body(Token& t);
  bool mode_in_row(Token& t);
  bool mode_in_cell(Token& t);
  bool mode_in_template(Token& t);
  bool mode_after_body(Token& t);
  bool mode_in_frameset(Token& t);
  bool mode_after_frameset(Token& t);
  bool mode_after_after_body(Token& t);
  bool mode_after_after_frameset(Token& t);

  Tokenizer tok_;
  ParseOptions opts_;
  Document doc_;
  std::string meta_charset_;
  std::vector<Node*> open_;
  std::vector<AfeEntry> afe_;
  std::vector<Mode> tpl_modes_;
  std::unique_ptr<Node> context_node_;
  Node* context_ = nullptr;
  Mode mode_ = Mode::Initial;
  Mode original_mode_ = Mode::InBody;
  Node* html_ = nullptr;
  Node* head_ = nullptr;
  Node* form_ = nullptr;
  bool frameset_ok_ = true;
  bool foster_ = false;
  bool skip_lf_ = false;
  bool stop_ = false;
  std::string pending_table_;
};

// ------------------------------------------------------------------ main loop

ParseResult TreeBuilder::run_document() {
  doc_.root = std::make_unique<Node>(NodeType::Document);
  loop();
  ParseResult res;
  res.doc = std::move(doc_);
  res.meta_charset = std::move(meta_charset_);
  return res;
}

ParseResult TreeBuilder::run_fragment(std::string_view context_tag, Namespace context_ns) {
  doc_.root = std::make_unique<Node>(NodeType::Document);
  auto root = make_element("html");
  html_ = doc_.root->append(std::move(root));
  open_.push_back(html_);

  context_node_ = make_element(std::string(context_tag), context_ns);
  if (context_ns == Namespace::Html && context_node_->name == "template") {
    auto f = std::make_unique<Node>(NodeType::Fragment);
    f->name = "content";
    context_node_->append(std::move(f));
  }
  context_ = context_node_.get();
  if (context_->is_html("form")) form_ = context_;
  if (context_->is_html("template")) tpl_modes_.push_back(Mode::InTemplate);
  reset_insertion_mode();

  if (context_ns == Namespace::Html) {
    const std::string& tag = context_->name;
    // In the fragment case there is no appropriate end tag token, so text
    // modes run to EOF (no end tag name is registered).
    if (tag == "title" || tag == "textarea") {
      tok_.set_text_mode(TextMode::Rcdata);
    } else if (tag_in(tag, {"style", "xmp", "iframe", "noembed", "noframes"}) ||
               (tag == "noscript" && opts_.scripting)) {
      tok_.set_text_mode(TextMode::Rawtext);
    } else if (tag == "script") {
      tok_.set_text_mode(TextMode::ScriptData);
    } else if (tag == "plaintext") {
      tok_.set_text_mode(TextMode::Plaintext);
    }
  }
  loop();
  ParseResult res;
  res.doc = std::move(doc_);
  return res;
}

void TreeBuilder::loop() {
  // Character data is dispatched in runs of the same class (ASCII whitespace,
  // U+0000, or anything else), because insertion modes treat those three
  // classes differently and the spec processes one code point at a time.
  auto char_class = [](unsigned char c) -> int {
    if (c == 0) return 0;
    if (c == ' ' || c == '\t' || c == '\n' || c == '\f' || c == '\r') return 1;
    return 2;
  };
  for (;;) {
    tok_.set_allow_cdata(tokenize_foreign());
    Token t = tok_.next();
    if (t.type == TokenType::Character && t.data.size() > 1) {
      const std::string data = t.data;
      size_t pos = 0;
      while (pos < data.size()) {
        size_t end = pos + 1;
        const int cls = char_class(static_cast<unsigned char>(data[pos]));
        while (end < data.size() && char_class(static_cast<unsigned char>(data[end])) == cls) ++end;
        Token part;
        part.type = TokenType::Character;
        part.data = data.substr(pos, end - pos);
        pos = end;
        if (skip_lf_) {
          skip_lf_ = false;
          if (!part.data.empty() && part.data[0] == '\n') part.data.erase(0, 1);
          if (part.data.empty()) continue;
        }
        process(std::move(part));
        if (stop_) return;
      }
      continue;
    }
    if (skip_lf_) {
      skip_lf_ = false;
      if (t.type == TokenType::Character) {
        if (!t.data.empty() && t.data[0] == '\n') t.data.erase(0, 1);
        if (t.data.empty()) continue;
      }
    }
    const bool eof = t.type == TokenType::Eof;
    process(std::move(t));
    if (stop_ || eof) break;
  }
  finalize_selectedcontent();
}

void TreeBuilder::process(Token t) {
  for (int guard = 0; guard < 256; ++guard) {
    if (!dispatch(t)) return;
  }
}

void TreeBuilder::process_in_body(Token& t) {
  for (int guard = 0; guard < 256 && mode_ != Mode::Text; ++guard) {
    if (!mode_in_body(t)) return;
    if (mode_ == Mode::InBody) continue;
    if (mode_ == Mode::Text) return;
    // In-body rules switched the insertion mode and asked for the token to be
    // reprocessed; honor the new mode.
    process_html_content(t);
    return;
  }
}

void TreeBuilder::process_html_content(Token& t) {
  for (int guard = 0; guard < 256; ++guard) {
    if (!dispatch_html(t)) return;
  }
}

Node* TreeBuilder::adjusted_current() const {
  if (context_ != nullptr && open_.size() == 1) return context_;
  return open_.empty() ? nullptr : open_.back();
}

bool TreeBuilder::tokenize_foreign() const {
  const Node* n = adjusted_current();
  return n != nullptr && n->ns != Namespace::Html;
}

bool TreeBuilder::parsing_template_contents() const { return has_template_on_stack(); }

bool TreeBuilder::has_template_on_stack() const {
  for (const Node* n : open_) {
    if (n->is_html("template")) return true;
  }
  return false;
}

bool TreeBuilder::dispatch(Token& t) {
  if (open_.empty()) return dispatch_html(t);
  Node* acn = adjusted_current();
  if (acn == nullptr || acn->ns == Namespace::Html) return dispatch_html(t);
  if (t.type == TokenType::Eof) return dispatch_html(t);
  if (is_mathml_text_ip(acn)) {
    if (t.type == TokenType::StartTag && t.name != "mglyph" && t.name != "malignmark") return dispatch_html(t);
    if (t.type == TokenType::Character) return dispatch_html(t);
  }
  if (acn->ns == Namespace::MathMl && acn->name == "annotation-xml" && t.type == TokenType::StartTag &&
      t.name == "svg") {
    return dispatch_html(t);
  }
  if (is_html_integration_point(acn) && (t.type == TokenType::StartTag || t.type == TokenType::Character)) {
    return dispatch_html(t);
  }
  return foreign_content(t);
}

bool TreeBuilder::dispatch_html(Token& t) {
  switch (mode_) {
    case Mode::Initial: return mode_initial(t);
    case Mode::BeforeHtml: return mode_before_html(t);
    case Mode::BeforeHead: return mode_before_head(t);
    case Mode::InHead: return mode_in_head(t);
    case Mode::InHeadNoscript: return mode_in_head_noscript(t);
    case Mode::AfterHead: return mode_after_head(t);
    case Mode::InBody: return mode_in_body(t);
    case Mode::Text: return mode_text(t);
    case Mode::InTable: return mode_in_table(t);
    case Mode::InTableText: return mode_in_table_text(t);
    case Mode::InCaption: return mode_in_caption(t);
    case Mode::InColumnGroup: return mode_in_column_group(t);
    case Mode::InTableBody: return mode_in_table_body(t);
    case Mode::InRow: return mode_in_row(t);
    case Mode::InCell: return mode_in_cell(t);
    case Mode::InTemplate: return mode_in_template(t);
    case Mode::AfterBody: return mode_after_body(t);
    case Mode::InFrameset: return mode_in_frameset(t);
    case Mode::AfterFrameset: return mode_after_frameset(t);
    case Mode::AfterAfterBody: return mode_after_after_body(t);
    case Mode::AfterAfterFrameset: return mode_after_after_frameset(t);
  }
  return false;
}

// ------------------------------------------------------------------ nodes and insertion

std::unique_ptr<Node> TreeBuilder::create_element(Token& t, Namespace ns) {
  auto n = make_element(t.name, ns);
  if (ns == Namespace::Svg) n->name = adjust_svg_tag_name(t.name);
  if (ns != Namespace::Html) {
    for (const auto& a : t.attrs) {
      Attr at{a.first, a.second, ""};
      if (a.first.rfind("xlink:", 0) == 0 && is_known_xlink_attr(std::string_view(a.first).substr(6))) {
        at.prefix = "xlink";
        at.name = a.first.substr(6);
      } else if (a.first == "xml:lang" || a.first == "xml:space") {
        at.prefix = "xml";
        at.name = a.first.substr(4);
      } else if (a.first == "xmlns") {
        at.prefix = "xmlns";
        at.name = "xmlns";
      } else if (a.first == "xmlns:xlink") {
        at.prefix = "xmlns";
        at.name = "xlink";
      }
      n->attrs.push_back(std::move(at));
    }
  } else {
    for (const auto& a : t.attrs) n->attrs.push_back(Attr{a.first, a.second, ""});
  }
  if (ns == Namespace::Html && n->name == "template") {
    auto f = std::make_unique<Node>(NodeType::Fragment);
    f->name = "content";
    n->append(std::move(f));
  }
  return n;
}

TreeBuilder::Loc TreeBuilder::appropriate_place(Node* override_target) {
  Node* target = override_target != nullptr ? override_target : current();
  bool foster = false;
  long ref = -1;
  if (foster_ && target != nullptr && target->ns == Namespace::Html &&
      tag_in(target->name, {"table", "tbody", "tfoot", "thead", "tr"})) {
    foster = true;
    Node* last_template = nullptr;
    Node* last_table = nullptr;
    for (Node* n : open_) {
      if (n->is_html("template")) last_template = n;
      if (n->is_html("table")) last_table = n;
    }
    if (last_template != nullptr && (last_table == nullptr || open_index(last_template) > open_index(last_table))) {
      target = last_template;
    } else if (last_table == nullptr) {
      target = open_.empty() ? html_ : open_.front();
    } else if (last_table->parent != nullptr) {
      target = last_table->parent;
      for (size_t i = 0; i < target->children.size(); ++i) {
        if (target->children[i].get() == last_table) {
          ref = static_cast<long>(i);
          break;
        }
      }
    } else {
      const int ti = open_index(last_table);
      target = ti > 0 ? open_[static_cast<size_t>(ti - 1)] : html_;
    }
  }
  (void)foster;
  if (target == nullptr) target = html_;
  if (target != nullptr && target->type == NodeType::Document) target = html_;
  if (target != nullptr && target->is_html("template")) {
    Node* content = target->content();
    if (content == nullptr) {
      auto f = std::make_unique<Node>(NodeType::Fragment);
      f->name = "content";
      content = target->append(std::move(f));
    }
    target = content;
  }
  if (target == nullptr) return {nullptr, 0};
  if (ref < 0 || static_cast<size_t>(ref) > target->children.size()) {
    return {target, target->children.size()};
  }
  return {target, static_cast<size_t>(ref)};
}

Node* TreeBuilder::insert_node(Loc loc, std::unique_ptr<Node> node) {
  if (node == nullptr || loc.parent == nullptr) return nullptr;
  if (loc.idx > loc.parent->children.size()) loc.idx = loc.parent->children.size();
  node->parent = loc.parent;
  Node* raw = node.get();
  loc.parent->children.insert(loc.parent->children.begin() + static_cast<long>(loc.idx), std::move(node));
  return raw;
}

Node* TreeBuilder::insert_element(Token& t, Namespace ns, bool push) {
  std::unique_ptr<Node> node = create_element(t, ns);
  Node* raw = insert_node(appropriate_place(), std::move(node));
  if (raw != nullptr && push) open_.push_back(raw);
  return raw;
}

Node* TreeBuilder::insert_html(Token& t, bool push) { return insert_element(t, Namespace::Html, push); }

std::unique_ptr<Node> TreeBuilder::clone_shallow(const Node* n) const {
  auto c = std::make_unique<Node>(NodeType::Element);
  c->name = n->name;
  c->ns = n->ns;
  c->attrs = n->attrs;
  return c;
}

Node* TreeBuilder::push_clone(const Node* n) {
  Node* raw = insert_node(appropriate_place(), clone_shallow(n));
  if (raw != nullptr) open_.push_back(raw);
  return raw;
}

void TreeBuilder::insert_text(std::string_view s) {
  if (s.empty()) return;
  Loc loc = appropriate_place();
  if (loc.parent == nullptr) return;
  if (loc.idx > loc.parent->children.size()) loc.idx = loc.parent->children.size();
  if (loc.idx > 0 && loc.parent->children[loc.idx - 1] && loc.parent->children[loc.idx - 1]->type == NodeType::Text) {
    loc.parent->children[loc.idx - 1]->text.append(s);
    return;
  }
  auto tn = make_text(std::string(s));
  insert_node(loc, std::move(tn));
}

void TreeBuilder::insert_comment(std::string data, Node* override_parent) {
  auto c = std::make_unique<Node>(NodeType::Comment);
  c->text = std::move(data);
  if (override_parent != nullptr) {
    override_parent->append(std::move(c));
    return;
  }
  insert_node(appropriate_place(), std::move(c));
}

std::unique_ptr<Node> TreeBuilder::detach(Node* n) {
  if (n == nullptr || n->parent == nullptr) return nullptr;
  Node* p = n->parent;
  for (size_t i = 0; i < p->children.size(); ++i) {
    if (p->children[i].get() == n) {
      std::unique_ptr<Node> out = std::move(p->children[i]);
      p->children.erase(p->children.begin() + static_cast<long>(i));
      out->parent = nullptr;
      return out;
    }
  }
  n->parent = nullptr;
  return nullptr;
}

std::unique_ptr<Node> TreeBuilder::detach_last_child(Node* parent) {
  if (parent == nullptr || parent->children.empty()) return nullptr;
  std::unique_ptr<Node> out = std::move(parent->children.back());
  parent->children.pop_back();
  if (out) out->parent = nullptr;
  return out;
}

Node* TreeBuilder::insert_fake(const char* name) {
  Token fake;
  fake.type = TokenType::StartTag;
  fake.name = name;
  return insert_html(fake);
}

void TreeBuilder::append_doctype(const Token& t) {
  auto d = std::make_unique<Node>(NodeType::Doctype);
  d->name = t.name;
  d->public_id = t.public_id;
  d->system_id = t.system_id;
  doc_.root->append(std::move(d));
}

// ------------------------------------------------------------------ stack and scopes

int TreeBuilder::open_index(const Node* n) const {
  for (size_t i = open_.size(); i > 0; --i) {
    if (open_[i - 1] == n) return static_cast<int>(i - 1);
  }
  return -1;
}

void TreeBuilder::pop_current() {
  if (!open_.empty()) open_.pop_back();
}

void TreeBuilder::pop_until(std::string_view tag) {
  while (!open_.empty()) {
    Node* n = open_.back();
    open_.pop_back();
    if (n->is_html(tag)) return;
  }
}

void TreeBuilder::pop_until_node(Node* target) {
  while (!open_.empty()) {
    Node* n = open_.back();
    open_.pop_back();
    if (n == target) return;
  }
}

void TreeBuilder::pop_until_any(std::initializer_list<std::string_view> tags) {
  while (!open_.empty()) {
    Node* n = open_.back();
    open_.pop_back();
    if (n->ns == Namespace::Html && tag_in(n->name, tags)) return;
  }
}

void TreeBuilder::remove_from_open(Node* n) {
  const int idx = open_index(n);
  if (idx >= 0) open_.erase(open_.begin() + idx);
}

void TreeBuilder::generate_implied_end_tags(std::string_view except) {
  while (current() != nullptr) {
    Node* n = current();
    if (n->ns == Namespace::Html && tag_in(n->name, {"dd", "dt", "li", "optgroup", "option", "p", "rb", "rp", "rt", "rtc"}) &&
        n->name != except) {
      open_.pop_back();
    } else {
      break;
    }
  }
}

void TreeBuilder::generate_implied_end_tags_thoroughly() {
  while (current() != nullptr) {
    Node* n = current();
    if (n->ns == Namespace::Html &&
        tag_in(n->name, {"caption", "colgroup", "dd", "dt", "li", "optgroup", "option", "p", "rb", "rp", "rt", "rtc",
                         "tbody", "td", "tfoot", "th", "thead", "tr"})) {
      open_.pop_back();
    } else {
      break;
    }
  }
}

bool TreeBuilder::is_scope_boundary(const Node* n, Scope s) const {
  if (s == Scope::Table) {
    return n->ns == Namespace::Html && tag_in(n->name, {"html", "table", "template"});
  }
  if (n->ns == Namespace::Html) {
    if (tag_in(n->name, {"applet", "caption", "html", "table", "td", "th", "marquee", "object", "select", "template"})) {
      return true;
    }
    if (s == Scope::ListItem && tag_in(n->name, {"ol", "ul"})) return true;
    if (s == Scope::Button && n->name == "button") return true;
    return false;
  }
  if (n->ns == Namespace::MathMl) {
    return tag_in(n->name, {"mi", "mo", "mn", "ms", "mtext", "annotation-xml"});
  }
  return tag_in(n->name, {"foreignObject", "desc", "title"});
}

bool TreeBuilder::has_in_scope_any(std::initializer_list<std::string_view> tags, Scope s) const {
  for (size_t i = open_.size(); i > 0; --i) {
    const Node* n = open_[i - 1];
    if (n->ns == Namespace::Html && tag_in(n->name, tags)) return true;
    if (s == Scope::Select) {
      if (!(n->ns == Namespace::Html && tag_in(n->name, {"optgroup", "option"}))) return false;
      continue;
    }
    if (is_scope_boundary(n, s)) return false;
  }
  return false;
}

bool TreeBuilder::has_node_in_scope(const Node* target, Scope s) const {
  for (size_t i = open_.size(); i > 0; --i) {
    const Node* n = open_[i - 1];
    if (n == target) return true;
    if (s == Scope::Select) {
      if (!(n->ns == Namespace::Html && tag_in(n->name, {"optgroup", "option"}))) return false;
      continue;
    }
    if (is_scope_boundary(n, s)) return false;
  }
  return false;
}

void TreeBuilder::clear_stack_to_table() {
  while (current() != nullptr) {
    Node* n = current();
    if (n->ns == Namespace::Html && tag_in(n->name, {"table", "template", "html"})) return;
    open_.pop_back();
  }
}

void TreeBuilder::clear_stack_to_table_body() {
  while (current() != nullptr) {
    Node* n = current();
    if (n->ns == Namespace::Html && tag_in(n->name, {"tbody", "tfoot", "thead", "template", "html"})) return;
    open_.pop_back();
  }
}

void TreeBuilder::clear_stack_to_table_row() {
  while (current() != nullptr) {
    Node* n = current();
    if (n->ns == Namespace::Html && tag_in(n->name, {"tr", "template", "html"})) return;
    open_.pop_back();
  }
}

void TreeBuilder::close_p() {
  generate_implied_end_tags("p");
  pop_until("p");
}

void TreeBuilder::close_cell() {
  generate_implied_end_tags();
  while (!open_.empty()) {
    Node* n = open_.back();
    open_.pop_back();
    if (n->is_html("td") || n->is_html("th")) break;
  }
  clear_afe_to_marker();
  mode_ = Mode::InRow;
}

void TreeBuilder::start_text_mode(TextMode tm, std::string_view end_tag) {
  tok_.set_text_mode(tm, std::string(end_tag));
  original_mode_ = mode_;
  mode_ = Mode::Text;
}

void TreeBuilder::raw_text_element(Token& t, std::string_view end_tag) {
  insert_html(t);
  start_text_mode(TextMode::Rawtext, end_tag);
}

void TreeBuilder::merge_attrs(Node* dst, const Token& t) {
  if (dst == nullptr) return;
  for (const auto& a : t.attrs) {
    if (dst->attr(a.first) == nullptr) dst->attrs.push_back(Attr{a.first, a.second, ""});
  }
}

void TreeBuilder::reset_insertion_mode() {
  bool last = false;
  int idx = static_cast<int>(open_.size()) - 1;
  if (idx < 0) {
    mode_ = Mode::InBody;
    return;
  }
  Node* node = open_[static_cast<size_t>(idx)];
  for (;;) {
    if (idx == 0) {
      last = true;
      if (context_ != nullptr) node = context_;
    }
    if (node->ns == Namespace::Html || node->ns == Namespace::Svg || node->ns == Namespace::MathMl) {
      const bool h = node->ns == Namespace::Html;
      if (h && (node->name == "td" || node->name == "th")) {
        if (!last) {
          mode_ = Mode::InCell;
          return;
        }
      } else if (h && node->name == "tr") {
        mode_ = Mode::InRow;
        return;
      } else if (h && tag_in(node->name, {"tbody", "thead", "tfoot"})) {
        mode_ = Mode::InTableBody;
        return;
      } else if (h && node->name == "caption") {
        mode_ = Mode::InCaption;
        return;
      } else if (h && node->name == "colgroup") {
        mode_ = Mode::InColumnGroup;
        return;
      } else if (h && node->name == "table") {
        mode_ = Mode::InTable;
        return;
      } else if (h && node->name == "template") {
        mode_ = tpl_modes_.empty() ? Mode::InTemplate : tpl_modes_.back();
        return;
      } else if (h && node->name == "head" && !last) {
        mode_ = Mode::InHead;
        return;
      } else if (h && node->name == "body") {
        mode_ = Mode::InBody;
        return;
      } else if (h && node->name == "frameset") {
        mode_ = Mode::InFrameset;
        return;
      } else if (h && node->name == "html") {
        mode_ = head_ == nullptr ? Mode::BeforeHead : Mode::AfterHead;
        return;
      }
    }
    if (last) {
      mode_ = Mode::InBody;
      return;
    }
    --idx;
    node = open_[static_cast<size_t>(idx)];
  }
}

// ------------------------------------------------------------------ active formatting elements

bool TreeBuilder::same_formatting(const Node* a, const Node* b) const {
  if (a == nullptr || b == nullptr) return false;
  if (a->ns != b->ns || a->name != b->name || a->attrs.size() != b->attrs.size()) return false;
  for (const Attr& x : a->attrs) {
    bool found = false;
    for (const Attr& y : b->attrs) {
      if (x.name == y.name && x.prefix == y.prefix && x.value == y.value) {
        found = true;
        break;
      }
    }
    if (!found) return false;
  }
  return true;
}

void TreeBuilder::push_afe(Node* el) {
  int last_marker = -1;
  for (size_t i = afe_.size(); i > 0; --i) {
    if (afe_[i - 1].marker()) {
      last_marker = static_cast<int>(i - 1);
      break;
    }
  }
  int count = 0;
  int first = -1;
  for (size_t i = static_cast<size_t>(last_marker + 1); i < afe_.size(); ++i) {
    if (!afe_[i].marker() && same_formatting(afe_[i].el, el)) {
      ++count;
      if (first < 0) first = static_cast<int>(i);
    }
  }
  if (count >= 3 && first >= 0) afe_.erase(afe_.begin() + first);
  afe_.push_back(AfeEntry{el});
}

void TreeBuilder::clear_afe_to_marker() {
  while (!afe_.empty()) {
    const bool marker = afe_.back().marker();
    afe_.pop_back();
    if (marker) return;
  }
}

int TreeBuilder::afe_index(const Node* el) const {
  for (size_t i = 0; i < afe_.size(); ++i) {
    if (!afe_[i].marker() && afe_[i].el == el) return static_cast<int>(i);
  }
  return -1;
}

void TreeBuilder::afe_remove(Node* el) {
  const int idx = afe_index(el);
  if (idx >= 0) afe_.erase(afe_.begin() + idx);
}

Node* TreeBuilder::afe_find_last(std::string_view subject) const {
  for (size_t i = afe_.size(); i > 0; --i) {
    const AfeEntry& e = afe_[i - 1];
    if (e.marker()) return nullptr;
    if (e.el != nullptr && e.el->name == subject) return e.el;
  }
  return nullptr;
}

Node* TreeBuilder::afe_find_last_before_marker(std::string_view subject) const {
  for (size_t i = afe_.size(); i > 0; --i) {
    const AfeEntry& e = afe_[i - 1];
    if (e.marker()) return nullptr;
    if (e.el != nullptr && e.el->name == subject) return e.el;
  }
  return nullptr;
}

void TreeBuilder::reconstruct_afe() {
  if (afe_.empty()) return;
  size_t i = afe_.size() - 1;
  if (afe_[i].marker() || in_open(afe_[i].el)) return;
  while (i > 0 && !afe_[i].marker() && !in_open(afe_[i].el)) --i;
  if (afe_[i].marker() || in_open(afe_[i].el)) ++i;
  for (; i < afe_.size(); ++i) {
    if (afe_[i].marker()) continue;
    Node* raw = push_clone(afe_[i].el);
    afe_[i].el = raw;
  }
}

void TreeBuilder::any_other_end_tag(Token& t) {
  for (size_t i = open_.size(); i > 0; --i) {
    Node* node = open_[i - 1];
    if (node->ns == Namespace::Html && node->name == t.name) {
      generate_implied_end_tags(t.name);
      pop_until_node(node);
      return;
    }
    if (is_special(node)) return;
  }
}

void TreeBuilder::adoption_agency(Token& t) {
  const std::string subject = t.name;
  Node* cur = current();
  if (cur != nullptr && cur->ns == Namespace::Html && cur->name == subject && !in_afe(cur)) {
    open_.pop_back();
    return;
  }
  for (int outer = 0; outer < 8; ++outer) {
    Node* fmt = afe_find_last(subject);
    if (fmt == nullptr) {
      any_other_end_tag(t);
      return;
    }
    const int fmt_open = open_index(fmt);
    if (fmt_open < 0) {
      afe_remove(fmt);
      return;
    }
    if (!has_node_in_scope(fmt)) return;

    int fb_idx = -1;
    for (size_t i = static_cast<size_t>(fmt_open + 1); i < open_.size(); ++i) {
      if (is_special(open_[i])) {
        fb_idx = static_cast<int>(i);
        break;
      }
    }
    if (fb_idx < 0) {
      pop_until_node(fmt);
      afe_remove(fmt);
      return;
    }
    Node* furthest = open_[static_cast<size_t>(fb_idx)];
    Node* common = open_[static_cast<size_t>(fmt_open - 1)];
    int bookmark = afe_index(fmt);
    Node* last = furthest;
    std::unique_ptr<Node> chain;  // owns the chain top when it is not attached to the tree
    bool bookmark_moved = false;
    int node_idx = fb_idx;
    int inner = 0;
    for (;;) {
      ++inner;
      --node_idx;
      if (node_idx <= fmt_open) break;  // reached formattingElement
      Node* node = open_[static_cast<size_t>(node_idx)];
      if (inner > 3 && in_afe(node)) afe_remove(node);
      if (!in_afe(node)) {
        open_.erase(open_.begin() + node_idx);
        continue;
      }
      auto repl_ptr = clone_shallow(node);
      Node* repl = repl_ptr.get();
      afe_[static_cast<size_t>(afe_index(node))].el = repl;
      open_[static_cast<size_t>(node_idx)] = repl;
      if (chain != nullptr) {
        repl->append(std::move(chain));
      } else {
        if (std::unique_ptr<Node> last_ptr = detach(last)) repl->append(std::move(last_ptr));
      }
      chain = std::move(repl_ptr);
      if (!bookmark_moved) {
        bookmark = afe_index(repl) + 1;
        bookmark_moved = true;
      }
      last = repl;
    }
    // Insert the chain built above at the appropriate place, overriding target to common ancestor.
    Loc loc = appropriate_place(common);
    if (chain != nullptr) {
      insert_node(loc, std::move(chain));
    } else if (std::unique_ptr<Node> last_ptr = detach(last)) {
      insert_node(loc, std::move(last_ptr));
    }
    // New element for the formatting element; move the furthest block's children into it.
    auto new_el = clone_shallow(fmt);
    Node* new_raw = new_el.get();
    for (auto& ch : furthest->children) {
      if (ch) {
        ch->parent = new_raw;
        new_raw->children.push_back(std::move(ch));
      }
    }
    furthest->children.clear();
    furthest->append(std::move(new_el));
    // Replace formattingElement in the active formatting list at the bookmark.
    const int fmt_idx = afe_index(fmt);
    if (fmt_idx >= 0) afe_.erase(afe_.begin() + fmt_idx);
    if (fmt_idx >= 0 && fmt_idx < bookmark) --bookmark;
    if (bookmark < 0) bookmark = 0;
    if (static_cast<size_t>(bookmark) > afe_.size()) bookmark = static_cast<int>(afe_.size());
    afe_.insert(afe_.begin() + bookmark, AfeEntry{new_raw});
    remove_from_open(fmt);
    const int fi = open_index(furthest);
    if (fi >= 0) {
      open_.insert(open_.begin() + fi + 1, new_raw);
    } else {
      open_.push_back(new_raw);
    }
  }
}

// ------------------------------------------------------------------ insertion modes

namespace {

const std::string* tok_attr(const Token& t, std::string_view name) {
  for (const auto& a : t.attrs) {
    if (a.first == name) return &a.second;
  }
  return nullptr;
}

}  // namespace

bool TreeBuilder::mode_initial(Token& t) {
  if (t.type == TokenType::Character && is_ws_str(t.data)) return false;
  if (t.type == TokenType::Comment) {
    insert_comment(t.data, doc_.root.get());
    return false;
  }
  if (t.type == TokenType::Doctype) {
    bool has_node = false;
    for (const auto& c : doc_.root->children) {
      if (c && (c->type == NodeType::Doctype || c->type == NodeType::Element)) {
        has_node = true;
        break;
      }
    }
    if (!has_node) append_doctype(t);
    doc_.quirks_mode = doctype_quirks(t);
    doc_.quirks = doc_.quirks_mode == QuirksMode::Quirks;
    mode_ = Mode::BeforeHtml;
    return false;
  }
  doc_.quirks_mode = QuirksMode::Quirks;
  doc_.quirks = true;
  mode_ = Mode::BeforeHtml;
  return true;
}

bool TreeBuilder::mode_before_html(Token& t) {
  if (t.type == TokenType::Doctype) return false;
  if (t.type == TokenType::Comment) {
    insert_comment(t.data, doc_.root.get());
    return false;
  }
  if (t.type == TokenType::Character && is_ws_str(t.data)) return false;
  if (t.type == TokenType::StartTag && t.name == "html") {
    auto node = create_element(t, Namespace::Html);
    html_ = insert_node(Loc{doc_.root.get(), doc_.root->children.size()}, std::move(node));
    open_.push_back(html_);
    mode_ = Mode::BeforeHead;
    return false;
  }
  if (t.type == TokenType::EndTag && !tag_in(t.name, {"head", "body", "html", "br"})) return false;
  Token fake;
  fake.type = TokenType::StartTag;
  fake.name = "html";
  auto node = create_element(fake, Namespace::Html);
  html_ = insert_node(Loc{doc_.root.get(), doc_.root->children.size()}, std::move(node));
  open_.push_back(html_);
  mode_ = Mode::BeforeHead;
  return true;
}

bool TreeBuilder::mode_before_head(Token& t) {
  if (t.type == TokenType::Character && is_ws_str(t.data)) return false;
  if (t.type == TokenType::Comment) {
    insert_comment(t.data);
    return false;
  }
  if (t.type == TokenType::Doctype) return false;
  if (t.type == TokenType::StartTag && t.name == "html") {
    process_in_body(t);
    return false;
  }
  if (t.type == TokenType::StartTag && t.name == "head") {
    head_ = insert_html(t);
    mode_ = Mode::InHead;
    return false;
  }
  if (t.type == TokenType::EndTag && !tag_in(t.name, {"head", "body", "html", "br"})) return false;
  head_ = insert_fake("head");
  mode_ = Mode::InHead;
  return true;
}

bool TreeBuilder::mode_in_head(Token& t) {
  if (t.type == TokenType::Character && is_ws_str(t.data)) {
    insert_text(t.data);
    return false;
  }
  if (t.type == TokenType::Comment) {
    insert_comment(t.data);
    return false;
  }
  if (t.type == TokenType::Doctype) return false;
  if (t.type == TokenType::StartTag) {
    const std::string& n = t.name;
    if (n == "html") {
      process_in_body(t);
      return false;
    }
    if (tag_in(n, {"base", "basefont", "bgsound", "link"})) {
      insert_html(t);
      pop_current();
      return false;
    }
    if (n == "meta") {
      insert_html(t);
      pop_current();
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
          size_t at = 0;
          while ((at = content.find("charset", at)) != std::string::npos) {
            size_t p = at + 7;
            while (p < content.size() && is_ws_char(content[p])) ++p;
            if (p >= content.size() || content[p] != '=') {
              at += 7;
              continue;
            }
            ++p;
            while (p < content.size() && is_ws_char(content[p])) ++p;
            if (p < content.size() && (content[p] == '"' || content[p] == '\'')) {
              const char q = content[p++];
              const size_t s0 = p;
              while (p < content.size() && content[p] != q) ++p;
              label = content.substr(s0, p - s0);
            } else {
              const size_t s0 = p;
              while (p < content.size() && !is_ws_char(content[p]) && content[p] != ';' && content[p] != '"' &&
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
      return false;
    }
    if (n == "title") {
      insert_html(t);
      start_text_mode(TextMode::Rcdata, "title");
      return false;
    }
    if (n == "noscript") {
      insert_html(t);
      if (opts_.scripting) {
        start_text_mode(TextMode::Rawtext, "noscript");
      } else {
        mode_ = Mode::InHeadNoscript;
      }
      return false;
    }
    if (n == "noframes" || n == "style") {
      raw_text_element(t, n);
      return false;
    }
    if (n == "script") {
      insert_html(t);
      start_text_mode(TextMode::ScriptData, "script");
      return false;
    }
    if (n == "template") {
      insert_html(t);
      insert_marker();
      frameset_ok_ = false;
      mode_ = Mode::InTemplate;
      tpl_modes_.push_back(Mode::InTemplate);
      return false;
    }
    if (n == "head") return false;
  }
  if (t.type == TokenType::EndTag) {
    if (t.name == "head") {
      pop_current();
      mode_ = Mode::AfterHead;
      return false;
    }
    if (tag_in(t.name, {"body", "html", "br"})) {
      // fall through to anything else
    } else if (t.name == "template") {
      if (!has_template_on_stack()) return false;
      generate_implied_end_tags_thoroughly();
      pop_until("template");
      clear_afe_to_marker();
      if (!tpl_modes_.empty()) tpl_modes_.pop_back();
      reset_insertion_mode();
      return false;
    } else {
      return false;
    }
  }
  pop_current();
  mode_ = Mode::AfterHead;
  return true;
}

bool TreeBuilder::mode_in_head_noscript(Token& t) {
  if (t.type == TokenType::Doctype) return false;
  if (t.type == TokenType::StartTag && t.name == "html") {
    process_in_body(t);
    return false;
  }
  if (t.type == TokenType::EndTag && t.name == "noscript") {
    pop_current();
    mode_ = Mode::InHead;
    return false;
  }
  if ((t.type == TokenType::Character && is_ws_str(t.data)) || t.type == TokenType::Comment) {
    return mode_in_head(t);
  }
  if (t.type == TokenType::StartTag &&
      tag_in(t.name, {"basefont", "bgsound", "link", "meta", "noframes", "style"})) {
    return mode_in_head(t);
  }
  if (t.type == TokenType::StartTag && tag_in(t.name, {"head", "noscript"})) return false;
  if (t.type == TokenType::EndTag && t.name != "br") return false;
  pop_current();
  mode_ = Mode::InHead;
  return true;
}

bool TreeBuilder::mode_after_head(Token& t) {
  if (t.type == TokenType::Character && is_ws_str(t.data)) {
    insert_text(t.data);
    return false;
  }
  if (t.type == TokenType::Comment) {
    insert_comment(t.data);
    return false;
  }
  if (t.type == TokenType::Doctype) return false;
  if (t.type == TokenType::StartTag) {
    const std::string& n = t.name;
    if (n == "html") {
      process_in_body(t);
      return false;
    }
    if (n == "body") {
      insert_html(t);
      frameset_ok_ = false;
      mode_ = Mode::InBody;
      return false;
    }
    if (n == "frameset") {
      insert_html(t);
      mode_ = Mode::InFrameset;
      return false;
    }
    if (tag_in(n, {"base", "basefont", "bgsound", "link", "meta", "noframes", "script", "style", "template", "title"})) {
      if (head_ != nullptr) open_.push_back(head_);
      const bool r = mode_in_head(t);
      if (head_ != nullptr) remove_from_open(head_);
      return r;
    }
    if (n == "head") return false;
  }
  if (t.type == TokenType::EndTag) {
    if (t.name == "template") return mode_in_head(t);
    if (!tag_in(t.name, {"body", "html", "br"})) return false;
  }
  Node* body = insert_fake("body");
  (void)body;
  frameset_ok_ = true;
  mode_ = Mode::InBody;
  return true;
}

bool TreeBuilder::mode_in_body(Token& t) {
  if (t.type == TokenType::Character) {
    bool all_nul = !t.data.empty();
    for (char c : t.data) {
      if (c != '\0') {
        all_nul = false;
        break;
      }
    }
    if (all_nul) return false;
    reconstruct_afe();
    insert_text(t.data);
    if (!is_ws_str(t.data)) frameset_ok_ = false;
    return false;
  }
  if (t.type == TokenType::Comment) {
    insert_comment(t.data);
    return false;
  }
  if (t.type == TokenType::Doctype) return false;
  if (t.type == TokenType::Eof) {
    if (!tpl_modes_.empty()) return mode_in_template(t);
    stop_ = true;
    return false;
  }

  if (t.type == TokenType::StartTag) {
    const std::string& n = t.name;
    if (n == "html") {
      if (has_template_on_stack()) return false;
      if (!open_.empty()) merge_attrs(open_.front(), t);
      return false;
    }
    if (tag_in(n, {"base", "basefont", "bgsound", "link", "meta", "noframes", "script", "style", "template", "title"})) {
      return mode_in_head(t);
    }
    if (n == "body") {
      if (open_.size() < 2 || !open_[1]->is_html("body") || has_template_on_stack()) return false;
      merge_attrs(open_[1], t);
      frameset_ok_ = false;
      return false;
    }
    if (n == "frameset") {
      if (open_.size() < 2 || !open_[1]->is_html("body")) return false;
      if (!frameset_ok_) return false;
      (void)detach(open_[1]);
      while (open_.size() > 1) open_.pop_back();
      insert_html(t);
      mode_ = Mode::InFrameset;
      return false;
    }
    if (n == "address" || n == "article" || n == "aside" || n == "blockquote" || n == "center" ||
        n == "details" || n == "dialog" || n == "dir" || n == "div" || n == "dl" || n == "fieldset" ||
        n == "figcaption" || n == "figure" || n == "footer" || n == "header" || n == "hgroup" ||
        n == "main" || n == "menu" || n == "nav" || n == "ol" || n == "p" || n == "search" ||
        n == "section" || n == "summary" || n == "ul") {
      if (has_in_scope("p", Scope::Button)) close_p();
      insert_html(t);
      return false;
    }
    if (tag_in(n, {"h1", "h2", "h3", "h4", "h5", "h6"})) {
      if (has_in_scope("p", Scope::Button)) close_p();
      Node* c = current();
      if (c != nullptr && c->ns == Namespace::Html && tag_in(c->name, {"h1", "h2", "h3", "h4", "h5", "h6"})) {
        open_.pop_back();
      }
      insert_html(t);
      return false;
    }
    if (n == "pre" || n == "listing") {
      if (has_in_scope("p", Scope::Button)) close_p();
      insert_html(t);
      skip_lf_ = true;
      frameset_ok_ = false;
      return false;
    }
    if (n == "form") {
      const bool in_tpl = parsing_template_contents();
      if (form_ != nullptr && !in_tpl) return false;
      if (has_in_scope("p", Scope::Button)) close_p();
      insert_html(t);
      if (!in_tpl) form_ = current();
      return false;
    }
    if (n == "li" || n == "dd" || n == "dt") {
      frameset_ok_ = false;
      bool matched = false;
      for (size_t i = open_.size(); i > 0; --i) {
        Node* node = open_[i - 1];
        bool is_li = node->is_html("li");
        bool is_dd = node->is_html("dd");
        bool is_dt = node->is_html("dt");
        if ((n == "li" && is_li) || ((n == "dd" || n == "dt") && (is_dd || is_dt))) {
          const std::string close = is_li ? "li" : (is_dd ? "dd" : "dt");
          generate_implied_end_tags(close);
          pop_until(close);
          matched = true;
          break;
        }
        if (is_special(node) && !(node->is_html("address") || node->is_html("div") || node->is_html("p"))) break;
      }
      (void)matched;
      if (has_in_scope("p", Scope::Button)) close_p();
      insert_html(t);
      return false;
    }
    if (n == "plaintext") {
      if (has_in_scope("p", Scope::Button)) close_p();
      insert_html(t);
      tok_.set_text_mode(TextMode::Plaintext);
      return false;
    }
    if (n == "button") {
      if (has_in_scope("button")) {
        generate_implied_end_tags();
        pop_until("button");
      }
      reconstruct_afe();
      insert_html(t);
      frameset_ok_ = false;
      return false;
    }
    if (n == "a") {
      Node* existing = afe_find_last("a");
      if (existing != nullptr) {
        adoption_agency(t);
        afe_remove(existing);
        remove_from_open(existing);
      }
      reconstruct_afe();
      insert_html(t);
      push_afe(current());
      return false;
    }
    if (tag_in(n, {"b", "big", "code", "em", "font", "i", "s", "small", "strike", "strong", "tt", "u"})) {
      reconstruct_afe();
      insert_html(t);
      push_afe(current());
      return false;
    }
    if (n == "nobr") {
      reconstruct_afe();
      if (has_in_scope("nobr")) {
        adoption_agency(t);
        reconstruct_afe();
      }
      insert_html(t);
      push_afe(current());
      return false;
    }
    if (n == "applet" || n == "marquee" || n == "object") {
      reconstruct_afe();
      insert_html(t);
      insert_marker();
      frameset_ok_ = false;
      return false;
    }
    if (n == "table") {
      if (doc_.quirks_mode != QuirksMode::Quirks && has_in_scope("p", Scope::Button)) close_p();
      insert_html(t);
      frameset_ok_ = false;
      mode_ = Mode::InTable;
      return false;
    }
    if (tag_in(n, {"area", "br", "embed", "img", "keygen", "wbr"})) {
      reconstruct_afe();
      insert_html(t);
      pop_current();
      frameset_ok_ = false;
      return false;
    }
    if (n == "input") {
      if (context_ != nullptr && context_->is_html("select")) return false;
      if (has_in_scope("select")) pop_until("select");
      reconstruct_afe();
      insert_html(t);
      pop_current();
      const std::string* type = tok_attr(t, "type");
      if (type == nullptr || !iequals(*type, "hidden")) frameset_ok_ = false;
      return false;
    }
    if (tag_in(n, {"param", "source", "track"})) {
      insert_html(t);
      pop_current();
      return false;
    }
    if (n == "hr") {
      if (has_in_scope("p", Scope::Button)) close_p();
      if (has_in_scope("select")) generate_implied_end_tags();
      insert_html(t);
      pop_current();
      frameset_ok_ = false;
      return false;
    }
    if (n == "image") {
      t.name = "img";
      return true;
    }
    if (n == "textarea") {
      insert_html(t);
      skip_lf_ = true;
      tok_.set_text_mode(TextMode::Rcdata, "textarea");
      original_mode_ = mode_;
      frameset_ok_ = false;
      mode_ = Mode::Text;
      return false;
    }
    if (n == "xmp") {
      if (has_in_scope("p", Scope::Button)) close_p();
      reconstruct_afe();
      frameset_ok_ = false;
      raw_text_element(t, "xmp");
      return false;
    }
    if (n == "iframe") {
      frameset_ok_ = false;
      raw_text_element(t, "iframe");
      return false;
    }
    if (n == "noembed" || (n == "noscript" && opts_.scripting)) {
      raw_text_element(t, n);
      return false;
    }
    if (n == "select") {
      if (context_ != nullptr && context_->is_html("select")) return false;
      if (has_in_scope("select")) {
        pop_until("select");
      } else {
        reconstruct_afe();
        insert_html(t);
        frameset_ok_ = false;
      }
      return false;
    }
    if (n == "option") {
      if (has_in_scope("select")) {
        generate_implied_end_tags("optgroup");
      } else {
        Node* c = current();
        if (c != nullptr && c->is_html("option")) open_.pop_back();
      }
      reconstruct_afe();
      insert_html(t);
      return false;
    }
    if (n == "optgroup") {
      if (has_in_scope("select")) {
        generate_implied_end_tags();
      } else {
        Node* c = current();
        if (c != nullptr && c->is_html("option")) open_.pop_back();
      }
      reconstruct_afe();
      insert_html(t);
      return false;
    }
    if (n == "rb" || n == "rtc") {
      if (has_in_scope("ruby")) generate_implied_end_tags();
      insert_html(t);
      return false;
    }
    if (n == "rp" || n == "rt") {
      if (has_in_scope("ruby")) generate_implied_end_tags("rtc");
      insert_html(t);
      return false;
    }
    if (n == "math" || n == "svg") {
      reconstruct_afe();
      if (n == "math") {
        for (auto& a : t.attrs) {
          if (a.first == "definitionurl") a.first = "definitionURL";
        }
      } else {
        for (auto& a : t.attrs) a.first = adjust_svg_attr_name(a.first);
      }
      insert_element(t, n == "math" ? Namespace::MathMl : Namespace::Svg);
      if (t.self_closing) pop_current();
      return false;
    }
    if (tag_in(n, {"caption", "col", "colgroup", "frame", "head", "tbody", "td", "tfoot", "th", "thead", "tr"})) {
      return false;
    }
    reconstruct_afe();
    insert_html(t);
    return false;
  }

  if (t.type == TokenType::EndTag) {
    const std::string& n = t.name;
    if (n == "template") return mode_in_head(t);
    if (n == "body") {
      if (!has_in_scope("body")) return false;
      mode_ = Mode::AfterBody;
      return false;
    }
    if (n == "html") {
      if (!has_in_scope("body")) return false;
      mode_ = Mode::AfterBody;
      return true;
    }
    if (tag_in(n, {"address", "article", "aside", "blockquote", "button", "center", "details", "dialog",
                   "dir", "div", "dl", "fieldset", "figcaption", "figure", "footer", "header", "hgroup",
                   "listing", "main", "menu", "nav", "ol", "pre", "search", "section", "select", "summary",
                   "ul"})) {
      if (!has_in_scope(n)) return false;
      generate_implied_end_tags();
      pop_until(n);
      return false;
    }
    if (n == "form") {
      if (!parsing_template_contents()) {
        Node* node = form_;
        form_ = nullptr;
        if (node == nullptr || !has_node_in_scope(node)) return false;
        generate_implied_end_tags();
        remove_from_open(node);
      } else {
        if (!has_in_scope("form")) return false;
        generate_implied_end_tags();
        pop_until("form");
      }
      return false;
    }
    if (n == "p") {
      if (!has_in_scope("p", Scope::Button)) {
        Token fake;
        fake.type = TokenType::StartTag;
        fake.name = "p";
        insert_html(fake);
      }
      close_p();
      return false;
    }
    if (n == "li") {
      if (!has_in_scope("li", Scope::ListItem)) return false;
      generate_implied_end_tags("li");
      pop_until("li");
      return false;
    }
    if (n == "dd" || n == "dt") {
      if (!has_in_scope(n)) return false;
      generate_implied_end_tags(n);
      pop_until(n);
      return false;
    }
    if (tag_in(n, {"h1", "h2", "h3", "h4", "h5", "h6"})) {
      if (!has_in_scope_any({"h1", "h2", "h3", "h4", "h5", "h6"})) return false;
      generate_implied_end_tags();
      pop_until_any({"h1", "h2", "h3", "h4", "h5", "h6"});
      return false;
    }
    if (n == "a" || n == "b" || n == "big" || n == "code" || n == "em" || n == "font" || n == "i" ||
        n == "nobr" || n == "s" || n == "small" || n == "strike" || n == "strong" || n == "tt" || n == "u") {
      adoption_agency(t);
      return false;
    }
    if (n == "applet" || n == "marquee" || n == "object") {
      if (!has_in_scope(n)) return false;
      generate_implied_end_tags();
      pop_until(n);
      clear_afe_to_marker();
      return false;
    }
    if (n == "br") {
      t.type = TokenType::StartTag;
      t.name = "br";
      t.attrs.clear();
      t.self_closing = false;
      return true;
    }
    any_other_end_tag(t);
    return false;
  }
  return false;
}

bool TreeBuilder::mode_text(Token& t) {
  if (t.type == TokenType::Character) {
    insert_text(t.data);
    return false;
  }
  if (t.type == TokenType::Eof) {
    pop_current();
    mode_ = original_mode_;
    return true;
  }
  if (t.type == TokenType::EndTag) {
    pop_current();
    mode_ = original_mode_;
    return false;
  }
  return false;
}

bool TreeBuilder::mode_in_table(Token& t) {
  if (t.type == TokenType::Character && current() != nullptr && current()->ns == Namespace::Html &&
      tag_in(current()->name, {"table", "tbody", "template", "tfoot", "thead", "tr"})) {
    pending_table_.clear();
    original_mode_ = mode_;
    mode_ = Mode::InTableText;
    return true;
  }
  if (t.type == TokenType::Comment) {
    insert_comment(t.data);
    return false;
  }
  if (t.type == TokenType::Doctype) return false;
  if (t.type == TokenType::StartTag) {
    const std::string& n = t.name;
    if (n == "caption") {
      clear_stack_to_table();
      insert_marker();
      insert_html(t);
      mode_ = Mode::InCaption;
      return false;
    }
    if (n == "colgroup") {
      clear_stack_to_table();
      insert_html(t);
      mode_ = Mode::InColumnGroup;
      return false;
    }
    if (n == "col") {
      clear_stack_to_table();
      insert_fake("colgroup");
      mode_ = Mode::InColumnGroup;
      return true;
    }
    if (tag_in(n, {"tbody", "tfoot", "thead"})) {
      clear_stack_to_table();
      insert_html(t);
      mode_ = Mode::InTableBody;
      return false;
    }
    if (tag_in(n, {"td", "th", "tr"})) {
      clear_stack_to_table();
      insert_fake("tbody");
      mode_ = Mode::InTableBody;
      return true;
    }
    if (n == "table") {
      if (!has_in_scope("table", Scope::Table)) return false;
      pop_until("table");
      reset_insertion_mode();
      return true;
    }
    if (tag_in(n, {"style", "script", "template"})) return mode_in_head(t);
    if (n == "input") {
      const std::string* type = tok_attr(t, "type");
      if (type != nullptr && iequals(*type, "hidden")) {
        insert_html(t);
        pop_current();
        return false;
      }
    }
    if (n == "form") {
      if (form_ != nullptr && !parsing_template_contents()) return false;
      insert_html(t);
      if (!parsing_template_contents()) form_ = current();
      pop_current();
      return false;
    }
  }
  if (t.type == TokenType::EndTag) {
    if (t.name == "table") {
      if (!has_in_scope("table", Scope::Table)) return false;
      pop_until("table");
      reset_insertion_mode();
      return false;
    }
    if (tag_in(t.name, {"body", "caption", "col", "colgroup", "html", "tbody", "td", "tfoot", "th", "thead", "tr"})) {
      return false;
    }
    if (t.name == "template") return mode_in_head(t);
  }
  if (t.type == TokenType::Eof) {
    process_in_body(t);
    return false;
  }
  const bool saved = foster_;
  foster_ = true;
  process_in_body(t);
  foster_ = saved;
  return false;
}

bool TreeBuilder::mode_in_table_text(Token& t) {
  if (t.type == TokenType::Character) {
    for (char c : t.data) {
      if (c != '\0') pending_table_.push_back(c);
    }
    return false;
  }
  bool any_non_ws = false;
  for (char c : pending_table_) {
    if (!is_ws_char(c)) {
      any_non_ws = true;
      break;
    }
  }
  if (any_non_ws) {
    Token ct;
    ct.type = TokenType::Character;
    ct.data = std::move(pending_table_);
    pending_table_.clear();
    const bool saved = foster_;
    foster_ = true;
    process_in_body(ct);
    foster_ = saved;
  } else {
    insert_text(pending_table_);
    pending_table_.clear();
  }
  mode_ = original_mode_;
  return true;
}

bool TreeBuilder::mode_in_caption(Token& t) {
  auto close_caption = [&]() {
    generate_implied_end_tags();
    pop_until("caption");
    clear_afe_to_marker();
    mode_ = Mode::InTable;
  };
  if (t.type == TokenType::EndTag) {
    if (t.name == "caption") {
      if (!has_in_scope("caption", Scope::Table)) return false;
      close_caption();
      return false;
    }
    if (t.name == "table") {
      if (!has_in_scope("caption", Scope::Table)) return false;
      close_caption();
      return true;
    }
    if (tag_in(t.name, {"body", "col", "colgroup", "html", "tbody", "td", "tfoot", "th", "thead", "tr"})) return false;
  }
  if (t.type == TokenType::StartTag &&
      tag_in(t.name, {"caption", "col", "colgroup", "tbody", "td", "tfoot", "th", "thead", "tr"})) {
    if (!has_in_scope("caption", Scope::Table)) return false;
    close_caption();
    return true;
  }
  process_in_body(t);
  return false;
}

bool TreeBuilder::mode_in_column_group(Token& t) {
  if (t.type == TokenType::Character && is_ws_str(t.data)) {
    insert_text(t.data);
    return false;
  }
  if (t.type == TokenType::Comment) {
    insert_comment(t.data);
    return false;
  }
  if (t.type == TokenType::Doctype) return false;
  if (t.type == TokenType::StartTag) {
    if (t.name == "html") {
      process_in_body(t);
      return false;
    }
    if (t.name == "col") {
      insert_html(t);
      pop_current();
      return false;
    }
    if (t.name == "template") return mode_in_head(t);
  }
  if (t.type == TokenType::EndTag) {
    if (t.name == "colgroup") {
      if (current() == nullptr || !current()->is_html("colgroup")) return false;
      pop_current();
      mode_ = Mode::InTable;
      return false;
    }
    if (t.name == "col") return false;
    if (t.name == "template") return mode_in_head(t);
  }
  if (t.type == TokenType::Eof) {
    process_in_body(t);
    return false;
  }
  if (current() == nullptr || !current()->is_html("colgroup")) return false;
  pop_current();
  mode_ = Mode::InTable;
  return true;
}

bool TreeBuilder::mode_in_table_body(Token& t) {
  if (t.type == TokenType::StartTag) {
    if (t.name == "tr") {
      clear_stack_to_table_body();
      insert_html(t);
      mode_ = Mode::InRow;
      return false;
    }
    if (t.name == "th" || t.name == "td") {
      clear_stack_to_table_body();
      insert_fake("tr");
      mode_ = Mode::InRow;
      return true;
    }
    if (tag_in(t.name, {"caption", "col", "colgroup", "tbody", "tfoot", "thead"})) {
      if (!has_in_scope_any({"tbody", "thead", "tfoot"}, Scope::Table)) return false;
      clear_stack_to_table_body();
      pop_current();
      mode_ = Mode::InTable;
      return true;
    }
  }
  if (t.type == TokenType::EndTag) {
    if (tag_in(t.name, {"tbody", "tfoot", "thead"})) {
      if (!has_in_scope(t.name, Scope::Table)) return false;
      clear_stack_to_table_body();
      pop_current();
      mode_ = Mode::InTable;
      return false;
    }
    if (t.name == "table") {
      if (!has_in_scope_any({"tbody", "thead", "tfoot"}, Scope::Table)) return false;
      clear_stack_to_table_body();
      pop_current();
      mode_ = Mode::InTable;
      return true;
    }
    if (tag_in(t.name, {"body", "caption", "col", "colgroup", "html", "td", "th", "tr"})) return false;
  }
  return mode_in_table(t);
}

bool TreeBuilder::mode_in_row(Token& t) {
  if (t.type == TokenType::StartTag) {
    if (t.name == "th" || t.name == "td") {
      clear_stack_to_table_row();
      insert_html(t);
      mode_ = Mode::InCell;
      insert_marker();
      return false;
    }
    if (tag_in(t.name, {"caption", "col", "colgroup", "tbody", "tfoot", "thead", "tr"})) {
      if (!has_in_scope("tr", Scope::Table)) return false;
      clear_stack_to_table_row();
      pop_current();
      mode_ = Mode::InTableBody;
      return true;
    }
  }
  if (t.type == TokenType::EndTag) {
    if (t.name == "tr") {
      if (!has_in_scope("tr", Scope::Table)) return false;
      clear_stack_to_table_row();
      pop_current();
      mode_ = Mode::InTableBody;
      return false;
    }
    if (t.name == "table") {
      if (!has_in_scope("tr", Scope::Table)) return false;
      clear_stack_to_table_row();
      pop_current();
      mode_ = Mode::InTableBody;
      return true;
    }
    if (tag_in(t.name, {"tbody", "tfoot", "thead"})) {
      if (!has_in_scope(t.name, Scope::Table)) return false;
      if (!has_in_scope("tr", Scope::Table)) return false;
      clear_stack_to_table_row();
      pop_current();
      mode_ = Mode::InTableBody;
      return true;
    }
    if (tag_in(t.name, {"body", "caption", "col", "colgroup", "html", "td", "th"})) return false;
  }
  return mode_in_table(t);
}

bool TreeBuilder::mode_in_cell(Token& t) {
  if (t.type == TokenType::EndTag) {
    if (t.name == "td" || t.name == "th") {
      if (!has_in_scope(t.name, Scope::Table)) return false;
      generate_implied_end_tags();
      pop_until(t.name);
      clear_afe_to_marker();
      mode_ = Mode::InRow;
      return false;
    }
    if (tag_in(t.name, {"body", "caption", "col", "colgroup", "html"})) return false;
    if (tag_in(t.name, {"table", "tbody", "tfoot", "thead", "tr"})) {
      if (!has_in_scope(t.name, Scope::Table)) return false;
      close_cell();
      return true;
    }
  }
  if (t.type == TokenType::StartTag &&
      tag_in(t.name, {"caption", "col", "colgroup", "tbody", "td", "tfoot", "th", "thead", "tr"})) {
    close_cell();
    return true;
  }
  process_in_body(t);
  return false;
}

bool TreeBuilder::mode_in_template(Token& t) {
  if (t.type == TokenType::Character || t.type == TokenType::Comment || t.type == TokenType::Doctype) {
    process_in_body(t);
    return false;
  }
  if (t.type == TokenType::StartTag) {
    const std::string& n = t.name;
    if (tag_in(n, {"base", "basefont", "bgsound", "link", "meta", "noframes", "script", "style", "template", "title"})) {
      return mode_in_head(t);
    }
    if (tag_in(n, {"caption", "colgroup", "tbody", "tfoot", "thead"})) {
      if (!tpl_modes_.empty()) tpl_modes_.pop_back();
      tpl_modes_.push_back(Mode::InTable);
      mode_ = Mode::InTable;
      return true;
    }
    if (n == "col") {
      if (!tpl_modes_.empty()) tpl_modes_.pop_back();
      tpl_modes_.push_back(Mode::InColumnGroup);
      mode_ = Mode::InColumnGroup;
      return true;
    }
    if (n == "tr") {
      if (!tpl_modes_.empty()) tpl_modes_.pop_back();
      tpl_modes_.push_back(Mode::InTableBody);
      mode_ = Mode::InTableBody;
      return true;
    }
    if (n == "td" || n == "th") {
      if (!tpl_modes_.empty()) tpl_modes_.pop_back();
      tpl_modes_.push_back(Mode::InRow);
      mode_ = Mode::InRow;
      return true;
    }
    if (!tpl_modes_.empty()) tpl_modes_.pop_back();
    tpl_modes_.push_back(Mode::InBody);
    mode_ = Mode::InBody;
    return true;
  }
  if (t.type == TokenType::EndTag) {
    if (t.name == "template") return mode_in_head(t);
    return false;
  }
  if (t.type == TokenType::Eof) {
    if (!has_template_on_stack()) {
      stop_ = true;
      return false;
    }
    pop_until("template");
    clear_afe_to_marker();
    if (!tpl_modes_.empty()) tpl_modes_.pop_back();
    reset_insertion_mode();
    return true;
  }
  return false;
}

bool TreeBuilder::mode_after_body(Token& t) {
  if (t.type == TokenType::Character && is_ws_str(t.data)) {
    process_in_body(t);
    return false;
  }
  if (t.type == TokenType::Comment) {
    insert_comment(t.data, open_.empty() ? doc_.root.get() : open_.front());
    return false;
  }
  if (t.type == TokenType::Doctype) return false;
  if (t.type == TokenType::StartTag && t.name == "html") {
    process_in_body(t);
    return false;
  }
  if (t.type == TokenType::EndTag && t.name == "html") {
    if (context_ != nullptr) return false;
    mode_ = Mode::AfterAfterBody;
    return false;
  }
  if (t.type == TokenType::Eof) {
    stop_ = true;
    return false;
  }
  mode_ = Mode::InBody;
  return true;
}

bool TreeBuilder::mode_in_frameset(Token& t) {
  if (t.type == TokenType::Character && is_ws_str(t.data)) {
    insert_text(t.data);
    return false;
  }
  if (t.type == TokenType::Comment) {
    insert_comment(t.data);
    return false;
  }
  if (t.type == TokenType::Doctype) return false;
  if (t.type == TokenType::StartTag) {
    if (t.name == "html") {
      process_in_body(t);
      return false;
    }
    if (t.name == "frameset") {
      insert_html(t);
      return false;
    }
    if (t.name == "frame") {
      insert_html(t);
      pop_current();
      return false;
    }
    if (t.name == "noframes") return mode_in_head(t);
    return false;
  }
  if (t.type == TokenType::EndTag && t.name == "frameset") {
    if (open_.size() == 1) return false;
    pop_current();
    if (context_ == nullptr && (current() == nullptr || !current()->is_html("frameset"))) {
      mode_ = Mode::AfterFrameset;
    }
    return false;
  }
  if (t.type == TokenType::Eof) {
    stop_ = true;
    return false;
  }
  return false;
}

bool TreeBuilder::mode_after_frameset(Token& t) {
  if (t.type == TokenType::Character && is_ws_str(t.data)) {
    insert_text(t.data);
    return false;
  }
  if (t.type == TokenType::Comment) {
    insert_comment(t.data);
    return false;
  }
  if (t.type == TokenType::Doctype) return false;
  if (t.type == TokenType::StartTag) {
    if (t.name == "html") {
      process_in_body(t);
      return false;
    }
    if (t.name == "noframes") return mode_in_head(t);
    return false;
  }
  if (t.type == TokenType::EndTag && t.name == "html") {
    mode_ = Mode::AfterAfterFrameset;
    return false;
  }
  if (t.type == TokenType::Eof) {
    stop_ = true;
    return false;
  }
  return false;
}

bool TreeBuilder::mode_after_after_body(Token& t) {
  if (t.type == TokenType::Comment) {
    insert_comment(t.data, doc_.root.get());
    return false;
  }
  if (t.type == TokenType::Doctype || (t.type == TokenType::Character && is_ws_str(t.data)) ||
      (t.type == TokenType::StartTag && t.name == "html")) {
    process_in_body(t);
    return false;
  }
  if (t.type == TokenType::Eof) {
    stop_ = true;
    return false;
  }
  mode_ = Mode::InBody;
  return true;
}

bool TreeBuilder::mode_after_after_frameset(Token& t) {
  if (t.type == TokenType::Comment) {
    insert_comment(t.data, doc_.root.get());
    return false;
  }
  if (t.type == TokenType::Doctype || (t.type == TokenType::Character && is_ws_str(t.data)) ||
      (t.type == TokenType::StartTag && t.name == "html")) {
    process_in_body(t);
    return false;
  }
  if (t.type == TokenType::Eof) {
    stop_ = true;
    return false;
  }
  if (t.type == TokenType::StartTag && t.name == "noframes") return mode_in_head(t);
  return false;
}

bool TreeBuilder::excluded_from_selectedcontent(const Node* n) {
  if (n == nullptr || n->type != NodeType::Element) return false;
  if (n->ns == Namespace::Svg && n->name == "script") return true;
  if (n->ns != Namespace::Html) return false;
  return tag_in(n->name, {"script", "frame", "iframe", "embed", "object"});
}

std::unique_ptr<Node> TreeBuilder::clone_node_deep(const Node* n) const {
  if (n == nullptr || excluded_from_selectedcontent(n)) return nullptr;
  auto c = std::make_unique<Node>(n->type);
  c->name = n->name;
  c->text = n->text;
  c->public_id = n->public_id;
  c->system_id = n->system_id;
  c->ns = n->ns;
  c->attrs = n->attrs;
  for (const auto& ch : n->children) {
    auto sub = clone_node_deep(ch.get());
    if (sub != nullptr) c->append(std::move(sub));
  }
  return c;
}

void TreeBuilder::collect_option_list(Node* n, bool in_optgroup, std::vector<Node*>& out) {
  if (n == nullptr) return;
  for (const auto& up : n->children) {
    Node* c = up.get();
    if (c == nullptr) continue;
    if (c->type == NodeType::Element && c->ns == Namespace::Html) {
      if (c->name == "option") {
        out.push_back(c);
        continue;
      }
      if (c->name == "select" || c->name == "hr" || c->name == "datalist" || c->name == "selectedcontent") continue;
      if (c->name == "optgroup") {
        if (!in_optgroup) collect_option_list(c, true, out);
        continue;
      }
    }
    collect_option_list(c, in_optgroup, out);
  }
}

void TreeBuilder::collect_selectedcontents(Node* n, std::vector<Node*>& out) {
  if (n == nullptr) return;
  for (const auto& up : n->children) {
    Node* c = up.get();
    if (c == nullptr) continue;
    if (c->type == NodeType::Element && c->ns == Namespace::Html) {
      if (c->name == "select") continue;
      if (c->name == "selectedcontent") {
        out.push_back(c);
        continue;
      }
    }
    collect_selectedcontents(c, out);
  }
}

void TreeBuilder::finalize_selectedcontent() {
  if (doc_.root == nullptr) return;
  std::vector<Node*> selects;
  struct Walk {
    static void run(Node* n, std::vector<Node*>& out) {
      if (n == nullptr) return;
      if (n->type == NodeType::Element && n->ns == Namespace::Html && n->name == "select") out.push_back(n);
      for (const auto& ch : n->children) run(ch.get(), out);
    }
  };
  Walk::run(doc_.root.get(), selects);
  for (Node* sel : selects) {
    std::vector<Node*> contents;
    collect_selectedcontents(sel, contents);
    if (contents.empty()) continue;
    const bool multiple = sel->has_attr("multiple");
    std::vector<Node*> options;
    collect_option_list(sel, false, options);
    if (options.empty()) {
      for (Node* sc : contents) sc->children.clear();
      continue;
    }
    auto is_disabled = [&](const Node* opt) {
      if (opt->has_attr("disabled")) return true;
      for (const Node* p = opt->parent; p != nullptr && p != sel; p = p->parent) {
        if (p->is_html("optgroup") && p->has_attr("disabled")) return true;
      }
      return false;
    };
    Node* chosen = nullptr;
    if (multiple) {
      for (Node* sc : contents) {
        sc->children.clear();
        for (Node* opt : options) {
          auto clone = clone_node_deep(opt);
          if (clone != nullptr) sc->append(std::move(clone));
        }
      }
      continue;
    }
    for (Node* opt : options) {
      if (opt->has_attr("selected")) chosen = opt;
    }
    if (chosen == nullptr) {
      // Default display size is 1 unless a valid size attribute says otherwise.
      int size = 1;
      if (const std::string* sv = sel->attr("size")) {
        std::string digits;
        for (char c : *sv) {
          if (c == ' ' || c == '\t' || c == '\n' || c == '\f' || c == '\r') continue;
          if (c < '0' || c > '9') { digits.clear(); break; }
          digits.push_back(c);
        }
        if (!digits.empty()) {
          size = 0;
          for (char c : digits) {
            if (size > 100000) break;
            size = size * 10 + (c - '0');
          }
        }
      }
      if (size == 1) {
        for (Node* opt : options) {
          if (!is_disabled(opt)) { chosen = opt; break; }
        }
      }
    }
    for (Node* sc : contents) {
      sc->children.clear();
      if (chosen == nullptr) continue;
      for (const auto& ch : chosen->children) {
        auto clone = clone_node_deep(ch.get());
        if (clone != nullptr) sc->append(std::move(clone));
      }
    }
  }
}

// ------------------------------------------------------------------ foreign content

bool TreeBuilder::foreign_content(Token& t) {
  if (t.type == TokenType::Character) {
    std::string data;
    bool had_nul = false;
    data.reserve(t.data.size());
    for (char c : t.data) {
      if (c == '\0') {
        data.append("\xEF\xBF\xBD");
        had_nul = true;
      } else {
        data.push_back(c);
      }
    }
    insert_text(data);
    // A NUL character token is replaced by U+FFFD without clearing frameset-ok.
    if (!had_nul && !is_ws_str(data)) frameset_ok_ = false;
    return false;
  }
  if (t.type == TokenType::Comment) {
    insert_comment(t.data);
    return false;
  }
  if (t.type == TokenType::Doctype) return false;

  if (t.type == TokenType::StartTag || t.type == TokenType::EndTag) {
    const std::string& n = t.name;
    bool breakout = false;
    if (t.type == TokenType::StartTag) {
      breakout = tag_in(n, {"b", "big", "blockquote", "body", "br", "center", "code", "dd", "div", "dl", "dt", "em",
                            "embed", "h1", "h2", "h3", "h4", "h5", "h6", "head", "hr", "i", "img", "li", "listing",
                            "menu", "meta", "nobr", "ol", "p", "pre", "ruby", "s", "small", "span", "strong",
                            "strike", "sub", "sup", "table", "tt", "u", "ul", "var"}) ||
                (n == "font" && (tok_attr(t, "color") != nullptr || tok_attr(t, "face") != nullptr ||
                                 tok_attr(t, "size") != nullptr));
    } else {
      breakout = n == "br" || n == "p";
    }
    if (breakout) {
      // Pop back to the last HTML element / integration point, then reprocess
      // the token with the current insertion mode in HTML content.
      while (!open_.empty()) {
        Node* c = current();
        if (c->ns == Namespace::Html || is_mathml_text_ip(c) || is_html_integration_point(c)) break;
        open_.pop_back();
      }
      process_html_content(t);
      return false;
    }
  }

  if (t.type == TokenType::StartTag) {
    Node* acn = adjusted_current();
    const Namespace ns = acn != nullptr && acn->ns == Namespace::MathMl ? Namespace::MathMl : Namespace::Svg;
    if (ns == Namespace::MathMl) {
      for (auto& a : t.attrs) {
        if (a.first == "definitionurl") a.first = "definitionURL";
      }
    } else {
      for (auto& a : t.attrs) a.first = adjust_svg_attr_name(a.first);
      t.name = adjust_svg_tag_name(t.name);
    }
    insert_element(t, ns);
    if (t.self_closing) pop_current();
    return false;
  }

  if (t.type == TokenType::EndTag) {
    if (t.name == "script" && current() != nullptr && current()->ns == Namespace::Svg &&
        current()->name == "script") {
      pop_current();
      return false;
    }
    // Scan for a matching foreign element; the first HTML element reached
    // hands the token over to the HTML insertion mode instead.
    for (size_t i = open_.size(); i > 0; --i) {
      Node* node = open_[i - 1];
      if (node->ns != Namespace::Html && iequals(node->name, t.name)) {
        pop_until_node(node);
        return false;
      }
      if (node->ns == Namespace::Html) {
        process_html_content(t);
        return false;
      }
    }
    return false;
  }
  return false;
}

// ------------------------------------------------------------------ entry points

ParseResult parse_html(std::string utf8, const ParseOptions& opts) {
  TreeBuilder tb(std::move(utf8), opts);
  return tb.run_document();
}

ParseResult parse_fragment(std::string utf8, std::string_view context_tag, Namespace context_ns,
                           const ParseOptions& opts) {
  TreeBuilder tb(std::move(utf8), opts);
  return tb.run_fragment(context_tag, context_ns);
}

}  // namespace btui::html
