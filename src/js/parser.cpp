// Lexer and recursive-descent/Pratt parser for the btui JavaScript engine.
#include "js/ast.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "js/js.hpp"

namespace btui::js::ast {
namespace {

bool is_digit(char16_t c) { return c >= u'0' && c <= u'9'; }
bool is_hex_digit(char16_t c) {
  return (c >= u'0' && c <= u'9') || (c >= u'a' && c <= u'f') || (c >= u'A' && c <= u'F');
}
int hex_val(char16_t c) {
  if (c >= u'0' && c <= u'9') return static_cast<int>(c - u'0');
  if (c >= u'a' && c <= u'f') return static_cast<int>(c - u'a' + 10);
  if (c >= u'A' && c <= u'F') return static_cast<int>(c - u'A' + 10);
  return -1;
}
bool is_id_start(char16_t c) {
  return (c >= u'a' && c <= u'z') || (c >= u'A' && c <= u'Z') || c == u'_' || c == u'$' || c >= 0x80;
}
bool is_id_part(char16_t c) { return is_id_start(c) || is_digit(c); }
bool is_ws(char16_t c) {
  return c == u' ' || c == u'\t' || c == u'\v' || c == u'\f' || c == 0x00A0 || c == 0xFEFF;
}
bool is_line_term(char16_t c) {
  return c == u'\n' || c == u'\r' || c == 0x2028 || c == 0x2029;
}
bool is_reserved_word(const std::u16string& s) {
  static const char16_t* const kWords[] = {
      u"break", u"case", u"catch", u"class", u"const", u"continue", u"debugger", u"default",
      u"delete", u"do", u"else", u"export", u"extends", u"finally", u"for", u"function", u"if",
      u"import", u"in", u"instanceof", u"new", u"return", u"super", u"switch", u"this", u"throw",
      u"try", u"typeof", u"var", u"void", u"while", u"with", u"null", u"true", u"false"};
  for (const char16_t* w : kWords) {
    if (s == w) return true;
  }
  return false;
}
[[maybe_unused]] bool is_contextual_keyword(const std::u16string& s) {
  return s == u"let" || s == u"static" || s == u"async" || s == u"await" || s == u"yield" ||
         s == u"get" || s == u"set" || s == u"of" || s == u"as" || s == u"from" || s == u"target" ||
         s == u"meta" || s == u"constructor" || s == u"arguments" || s == u"eval";
}

enum class TKind { End, Ident, Number, String, TemplateHead, TemplateMiddle, TemplateTail, TemplateNoSub, Regex, Punct };

struct Token {
  TKind kind = TKind::End;
  std::u16string text;
  std::u16string flags;
  std::u16string raw;
  double num = 0.0;
  int line = 1;
  bool nl_before = false;
};

struct ParseError {
  std::string msg;
  int line;
};

class Lexer {
 public:
  Lexer(const std::u16string& src, std::string& err) : s_(src), err_(err) {}

  bool run(std::vector<Token>& out) {
    if (s_.size() >= 2 && s_[0] == u'#' && s_[1] == u'!') {
      while (pos_ < s_.size() && !is_line_term(s_[pos_])) ++pos_;
    }
    for (;;) {
      bool nl = skip_trivia();
      if (pos_ >= s_.size()) {
        Token t;
        t.kind = TKind::End;
        t.line = line_;
        t.nl_before = nl;
        out.push_back(std::move(t));
        return true;
      }
      Token t;
      t.line = line_;
      t.nl_before = nl;
      const char16_t c = s_[pos_];
      if (c == u'\'' || c == u'"') {
        ++pos_;
        if (!read_string(c, t.text)) return false;
        t.kind = TKind::String;
        regex_allowed_ = false;
        out.push_back(std::move(t));
        continue;
      }
      if (c == u'`') {
        ++pos_;
        if (!read_template_chunk(true, t)) return false;
        regex_allowed_ = t.kind == TKind::TemplateHead || t.kind == TKind::TemplateMiddle;
        out.push_back(std::move(t));
        continue;
      }
      if (is_digit(c) || (c == u'.' && is_digit(peek(1)))) {
        if (!read_number(t)) return false;
        t.kind = TKind::Number;
        regex_allowed_ = false;
        out.push_back(std::move(t));
        continue;
      }
      if (is_id_start(c) || (c == u'\\' && peek(1) == u'u')) {
        if (!read_identifier(t.text)) return false;
        t.kind = TKind::Ident;
        regex_allowed_ = ident_allows_regex(t.text);
        out.push_back(std::move(t));
        continue;
      }
      if (c == u'/' && regex_allowed_ && peek(1) != u'/' && peek(1) != u'*') {
        if (!read_regex(t)) return false;
        regex_allowed_ = false;
        out.push_back(std::move(t));
        continue;
      }
      if (c == u'}') {
        if (!tpl_braces_.empty() && tpl_braces_.back() == 0) {
          tpl_braces_.pop_back();
          ++pos_;
          if (!read_template_chunk(false, t)) return false;
          regex_allowed_ = t.kind == TKind::TemplateHead || t.kind == TKind::TemplateMiddle;
          out.push_back(std::move(t));
          continue;
        }
        if (!tpl_braces_.empty()) --tpl_braces_.back();
      }
      if (c == u'{' && !tpl_braces_.empty()) ++tpl_braces_.back();
      if (!read_punct(t)) return false;
      if (t.text == u")" || t.text == u"]" || t.text == u"}" || t.text == u"++" || t.text == u"--") {
        regex_allowed_ = false;
      } else {
        regex_allowed_ = true;
      }
      out.push_back(std::move(t));
    }
  }

 private:
  const std::u16string& s_;
  std::string& err_;
  size_t pos_ = 0;
  int line_ = 1;
  bool regex_allowed_ = true;
  std::vector<int> tpl_braces_;

  char16_t peek(size_t off = 0) const {
    return pos_ + off < s_.size() ? s_[pos_ + off] : static_cast<char16_t>(0);
  }
  bool fail(const std::string& msg) {
    err_ = "SyntaxError: " + msg + " (line " + std::to_string(line_) + ")";
    return false;
  }
  static bool ident_allows_regex(const std::u16string& w) {
    return w == u"return" || w == u"throw" || w == u"case" || w == u"delete" || w == u"void" ||
           w == u"typeof" || w == u"new" || w == u"in" || w == u"of" || w == u"instanceof" ||
           w == u"else" || w == u"do" || w == u"yield" || w == u"await" || w == u"extends";
  }
  // Returns whether a line terminator was crossed.
  bool skip_trivia() {
    bool nl = false;
    for (;;) {
      if (pos_ >= s_.size()) return nl;
      const char16_t c = s_[pos_];
      if (c == u'\r') {
        ++pos_;
        if (pos_ < s_.size() && s_[pos_] == u'\n') ++pos_;
        ++line_;
        nl = true;
        continue;
      }
      if (is_line_term(c)) {
        ++pos_;
        ++line_;
        nl = true;
        continue;
      }
      if (is_ws(c)) {
        ++pos_;
        continue;
      }
      if (c == u'/' && peek(1) == u'/') {
        pos_ += 2;
        while (pos_ < s_.size() && !is_line_term(s_[pos_])) ++pos_;
        continue;
      }
      if (c == u'/' && peek(1) == u'*') {
        pos_ += 2;
        for (;;) {
          if (pos_ + 1 >= s_.size()) {
            err_ = "SyntaxError: unterminated block comment (line " + std::to_string(line_) + ")";
            return nl;
          }
          if (s_[pos_] == u'*' && s_[pos_ + 1] == u'/') {
            pos_ += 2;
            break;
          }
          if (s_[pos_] == u'\n') {
            ++line_;
            nl = true;
          } else if (s_[pos_] == u'\r') {
            if (pos_ + 1 < s_.size() && s_[pos_ + 1] == u'\n') ++pos_;
            ++line_;
            nl = true;
          }
          ++pos_;
        }
        continue;
      }
      if (c == u'<' && peek(1) == u'!' && peek(2) == u'-' && peek(3) == u'-') {
        while (pos_ < s_.size() && !is_line_term(s_[pos_])) ++pos_;
        continue;
      }
      if (nl && c == u'-' && peek(1) == u'-' && peek(2) == u'>') {
        while (pos_ < s_.size() && !is_line_term(s_[pos_])) ++pos_;
        continue;
      }
      return nl;
    }
  }

  bool read_escape(std::u16string& out) {
    if (pos_ >= s_.size()) return fail("unterminated escape sequence");
    const char16_t e = s_[pos_++];
    switch (e) {
      case u'n': out.push_back(u'\n'); return true;
      case u't': out.push_back(u'\t'); return true;
      case u'r': out.push_back(u'\r'); return true;
      case u'b': out.push_back(u'\b'); return true;
      case u'f': out.push_back(u'\f'); return true;
      case u'v': out.push_back(u'\v'); return true;
      case u'0':
        if (is_digit(peek())) {
          // legacy octal escape
          int v = 0;
          for (int i = 0; i < 2 && peek() >= u'0' && peek() <= u'7'; ++i) {
            v = v * 8 + static_cast<int>(peek() - u'0');
            ++pos_;
          }
          out.push_back(static_cast<char16_t>(v));
          return true;
        }
        out.push_back(0);
        return true;
      case u'x': {
        const int h1 = hex_val(peek());
        const int h2 = hex_val(peek(1));
        if (h1 < 0 || h2 < 0) return fail("invalid hexadecimal escape");
        pos_ += 2;
        out.push_back(static_cast<char16_t>((h1 << 4) | h2));
        return true;
      }
      case u'u': {
        if (peek() == u'{') {
          ++pos_;
          uint32_t cp = 0;
          bool any = false;
          while (pos_ < s_.size() && peek() != u'}') {
            const int h = hex_val(peek());
            if (h < 0) return fail("invalid unicode escape");
            cp = cp * 16u + static_cast<uint32_t>(h);
            if (cp > 0x10FFFFu) return fail("unicode escape out of range");
            ++pos_;
            any = true;
          }
          if (!any || peek() != u'}') return fail("invalid unicode escape");
          ++pos_;
          if (cp <= 0xFFFFu) {
            out.push_back(static_cast<char16_t>(cp));
          } else {
            cp -= 0x10000u;
            out.push_back(static_cast<char16_t>(0xD800u + (cp >> 10)));
            out.push_back(static_cast<char16_t>(0xDC00u + (cp & 0x3FFu)));
          }
          return true;
        }
        int v = 0;
        for (int i = 0; i < 4; ++i) {
          const int h = hex_val(peek());
          if (h < 0) return fail("invalid unicode escape");
          v = v * 16 + h;
          ++pos_;
        }
        out.push_back(static_cast<char16_t>(v));
        return true;
      }
      case u'\r':
        if (peek() == u'\n') ++pos_;
        ++line_;
        return true;
      case u'\n':
      case 0x2028:
      case 0x2029:
        ++line_;
        return true;
      default:
        out.push_back(e);
        return true;
    }
  }

  bool read_string(char16_t quote, std::u16string& out) {
    out.clear();
    for (;;) {
      if (pos_ >= s_.size()) return fail("unterminated string literal");
      const char16_t c = s_[pos_++];
      if (c == quote) return true;
      if (is_line_term(c) && c != 0x2028 && c != 0x2029) return fail("unterminated string literal");
      if (c == u'\\') {
        if (!read_escape(out)) return false;
      } else {
        out.push_back(c);
      }
    }
  }

  bool read_template_chunk(bool initial, Token& t) {
    std::u16string text;
    std::u16string raw;
    for (;;) {
      if (pos_ >= s_.size()) {
        err_ = "SyntaxError: unterminated template literal (line " + std::to_string(line_) + ")";
        return false;
      }
      const size_t start = pos_;
      const char16_t c = s_[pos_++];
      if (c == u'`') {
        t.kind = initial ? TKind::TemplateNoSub : TKind::TemplateTail;
        t.text = std::move(text);
        t.raw = std::move(raw);
        return true;
      }
      if (c == u'$' && peek() == u'{') {
        ++pos_;
        tpl_braces_.push_back(0);
        t.kind = initial ? TKind::TemplateHead : TKind::TemplateMiddle;
        t.text = std::move(text);
        t.raw = std::move(raw);
        return true;
      }
      if (c == u'\\') {
        if (!read_escape(text)) return false;
        for (size_t k = start; k < pos_; ++k) {
          char16_t rc = s_[k];
          if (rc == u'\r') {
            if (k + 1 < pos_ && s_[k + 1] == u'\n') ++k;
            raw.push_back(u'\n');
          } else {
            raw.push_back(rc);
          }
        }
        continue;
      }
      if (c == u'\r') {
        if (peek() == u'\n') ++pos_;
        ++line_;
        text.push_back(u'\n');
        raw.push_back(u'\n');
        continue;
      }
      if (c == u'\n') {
        ++line_;
        text.push_back(u'\n');
        raw.push_back(u'\n');
        continue;
      }
      text.push_back(c);
      raw.push_back(c);
    }
  }

  bool read_identifier(std::u16string& out) {
    out.clear();
    bool first = true;
    for (;;) {
      const char16_t c = peek();
      if (c == u'\\' && peek(1) == u'u') {
        pos_ += 2;
        uint32_t cp = 0;
        if (peek() == u'{') {
          ++pos_;
          bool any = false;
          while (pos_ < s_.size() && peek() != u'}') {
            const int h = hex_val(peek());
            if (h < 0) return fail("invalid identifier escape");
            cp = cp * 16u + static_cast<uint32_t>(h);
            if (cp > 0x10FFFFu) return fail("identifier escape out of range");
            ++pos_;
            any = true;
          }
          if (!any || peek() != u'}') return fail("invalid identifier escape");
          ++pos_;
        } else {
          for (int i = 0; i < 4; ++i) {
            const int h = hex_val(peek());
            if (h < 0) return fail("invalid identifier escape");
            cp = cp * 16u + static_cast<uint32_t>(h);
            ++pos_;
          }
        }
        if (cp <= 0xFFFFu) {
          out.push_back(static_cast<char16_t>(cp));
        } else {
          cp -= 0x10000u;
          out.push_back(static_cast<char16_t>(0xD800u + (cp >> 10)));
          out.push_back(static_cast<char16_t>(0xDC00u + (cp & 0x3FFu)));
        }
        first = false;
        continue;
      }
      const bool ok = first ? is_id_start(c) : is_id_part(c);
      if (!ok) break;
      out.push_back(c);
      ++pos_;
      first = false;
    }
    if (out.empty()) return fail("expected identifier");
    return true;
  }

  bool read_number(Token& t) {
    const size_t start = pos_;
    auto skip_digits = [&](auto&& pred) {
      while (pos_ < s_.size() && (pred(s_[pos_]) || (s_[pos_] == u'_' && pos_ + 1 < s_.size() && pred(s_[pos_ + 1])))) {
        ++pos_;
      }
    };
    auto to_ascii = [&](size_t a, size_t b) {
      std::string r;
      for (size_t i = a; i < b; ++i) {
        if (s_[i] != u'_') r.push_back(static_cast<char>(s_[i]));
      }
      return r;
    };
    if (peek() == u'0' && (peek(1) == u'x' || peek(1) == u'X')) {
      pos_ += 2;
      const size_t d0 = pos_;
      skip_digits([](char16_t c) { return is_hex_digit(c); });
      if (pos_ == d0) return fail("invalid hexadecimal literal");
      const std::string digits = to_ascii(d0, pos_);
      uint64_t v = 0;
      for (char c : digits) v = v * 16u + static_cast<uint64_t>(hex_val(static_cast<char16_t>(c)));
      t.num = static_cast<double>(v);
    } else if (peek() == u'0' && (peek(1) == u'b' || peek(1) == u'B')) {
      pos_ += 2;
      const size_t d0 = pos_;
      skip_digits([](char16_t c) { return c == u'0' || c == u'1'; });
      if (pos_ == d0) return fail("invalid binary literal");
      uint64_t v = 0;
      for (size_t i = d0; i < pos_; ++i) {
        if (s_[i] == u'_') continue;
        v = v * 2u + static_cast<uint64_t>(s_[i] - u'0');
      }
      t.num = static_cast<double>(v);
    } else if (peek() == u'0' && (peek(1) == u'o' || peek(1) == u'O')) {
      pos_ += 2;
      const size_t d0 = pos_;
      skip_digits([](char16_t c) { return c >= u'0' && c <= u'7'; });
      if (pos_ == d0) return fail("invalid octal literal");
      uint64_t v = 0;
      for (size_t i = d0; i < pos_; ++i) {
        if (s_[i] == u'_') continue;
        v = v * 8u + static_cast<uint64_t>(s_[i] - u'0');
      }
      t.num = static_cast<double>(v);
    } else if (peek() == u'0' && is_digit(peek(1)) && peek(1) <= u'7' &&
               !(peek(2) == u'.' || peek(2) == u'e' || peek(2) == u'E')) {
      // legacy octal
      ++pos_;
      uint64_t v = 0;
      while (peek() >= u'0' && peek() <= u'7') {
        v = v * 8u + static_cast<uint64_t>(peek() - u'0');
        ++pos_;
      }
      t.num = static_cast<double>(v);
    } else {
      skip_digits([](char16_t c) { return is_digit(c); });
      if (peek() == u'.') {
        ++pos_;
        skip_digits([](char16_t c) { return is_digit(c); });
      }
      if (peek() == u'e' || peek() == u'E') {
        ++pos_;
        if (peek() == u'+' || peek() == u'-') ++pos_;
        const size_t e0 = pos_;
        skip_digits([](char16_t c) { return is_digit(c); });
        if (pos_ == e0) return fail("invalid exponent");
      }
      const std::string text = to_ascii(start, pos_);
      t.num = std::strtod(text.c_str(), nullptr);
    }
    if (peek() == u'n') {
      return fail("BigInt literals are not supported yet");
    }
    if (is_id_start(peek())) return fail("identifier directly after number");
    const std::string num_text = to_ascii(start, pos_);
    t.text.assign(num_text.begin(), num_text.end());
    return true;
  }

  bool read_regex(Token& t) {
    ++pos_;  // '/'
    std::u16string pattern;
    bool in_class = false;
    for (;;) {
      if (pos_ >= s_.size() || is_line_term(s_[pos_])) return fail("unterminated regular expression");
      const char16_t c = s_[pos_++];
      if (c == u'\\') {
        if (pos_ >= s_.size() || is_line_term(s_[pos_])) return fail("unterminated regular expression");
        pattern.push_back(c);
        pattern.push_back(s_[pos_++]);
        continue;
      }
      if (c == u'[') in_class = true;
      else if (c == u']') in_class = false;
      else if (c == u'/' && !in_class) break;
      pattern.push_back(c);
    }
    std::u16string flags;
    while (is_id_part(peek())) flags.push_back(s_[pos_++]);
    t.kind = TKind::Regex;
    t.text = std::move(pattern);
    t.flags = std::move(flags);
    return true;
  }

  bool read_punct(Token& t) {
    static const char16_t* const kPunct[] = {
        u">>>=", u"===", u"!==", u">>>", u"<<=", u">>=", u"**=", u"&&=", u"||=", u"?" "?=",
        u"...", u"=>", u"==", u"!=", u"<=", u">=", u"&&", u"||", u"??", u"?.", u"++", u"--",
        u"<<", u">>", u"**", u"+=", u"-=", u"*=", u"/=", u"%=", u"&=", u"|=", u"^=",
        u"{", u"}", u"(", u")", u"[", u"]", u";", u",", u"<", u">", u"+", u"-", u"*", u"/",
        u"%", u"&", u"|", u"^", u"!", u"~", u"?", u":", u"=", u"."};
    for (const char16_t* p : kPunct) {
      const size_t len = std::char_traits<char16_t>::length(p);
      if (pos_ + len > s_.size()) continue;
      if (s_.compare(pos_, len, p) != 0) continue;
      if (p[0] == u'?' && p[1] == u'.' && is_digit(peek(2))) continue;
      t.kind = TKind::Punct;
      t.text = p;
      pos_ += len;
      return true;
    }
    err_ = "SyntaxError: unexpected character (line " + std::to_string(line_) + ")";
    return false;
  }
};

class Parser {
 public:
  Parser(std::vector<Token> toks, const std::u16string& source, const std::u16string& filename)
      : toks_(std::move(toks)), source_(source), filename_(filename) {}

  std::shared_ptr<Program> parse() {
    auto prog = std::make_shared<Program>();
    prog->source = source_;
    prog->filename = filename_;
    NodePtr body = std::make_unique<Node>();
    body->kind = NodeKind::Block;
    body->line = 1;
    while (cur().kind != TKind::End) {
      body->list.push_back(parse_statement());
    }
    prog->strict = apply_directives(*body);
    delete_body_guard(body);
    prog->body = std::move(body);
    return prog;
  }

 private:
  std::vector<Token> toks_;
  size_t pos_ = 0;
  const std::u16string& source_;
  const std::u16string& filename_;
  int depth_ = 0;
  bool in_generator_ = false;
  bool in_async_ = false;
  bool no_in_ = false;

  const Token& cur() const { return toks_[pos_]; }
  const Token& peek(size_t n = 1) const {
    const size_t i = pos_ + n;
    return i < toks_.size() ? toks_[i] : toks_.back();
  }
  bool is_punct(const char16_t* p) const { return cur().kind == TKind::Punct && cur().text == p; }
  bool is_punct_at(size_t n, const char16_t* p) const {
    const Token& t = peek(n);
    return t.kind == TKind::Punct && t.text == p;
  }
  bool is_kw(const char16_t* k) const { return cur().kind == TKind::Ident && cur().text == k; }
  bool is_kw_at(size_t n, const char16_t* k) const {
    const Token& t = peek(n);
    return t.kind == TKind::Ident && t.text == k;
  }
  bool eat_punct(const char16_t* p) {
    if (is_punct(p)) {
      ++pos_;
      return true;
    }
    return false;
  }
  bool eat_kw(const char16_t* k) {
    if (is_kw(k)) {
      ++pos_;
      return true;
    }
    return false;
  }
  void expect_punct(const char16_t* p) {
    if (!eat_punct(p)) error(std::string("expected '") + std::string(p, p + std::char_traits<char16_t>::length(p)) + "'");
  }
  void expect_kw(const char16_t* k) {
    if (!eat_kw(k)) error("expected keyword");
  }
  [[noreturn]] void error(const std::string& msg) { throw ParseError{msg, cur().line}; }
  void discard_after_newline() { /* token-based; line info is on tokens */ }

  // Consumes an optional semicolon using ASI rules.
  void consume_semicolon() {
    if (eat_punct(u";")) return;
    if (cur().kind == TKind::End || is_punct(u"}") || cur().nl_before) return;
    error("expected ';'");
  }

  struct DepthGuard {
    int& d;
    explicit DepthGuard(int& depth) : d(depth) {
      if (++d > 400) throw ParseError{"maximum nesting depth exceeded", 0};
    }
    ~DepthGuard() { --d; }
  };

  static bool apply_directives(Node& block) {
    bool strict = false;
    for (NodePtr& st : block.list) {
      if (st->kind != NodeKind::ExprStmt || !st->left || st->left->kind != NodeKind::String) break;
      if (st->left->text == u"use strict") strict = true;
    }
    block.strict_mode = strict;
    return strict;
  }
  static void delete_body_guard(NodePtr&) {}

  bool is_statement_keyword() const {
    if (cur().kind != TKind::Ident) return false;
    const std::u16string& w = cur().text;
    return w == u"var" || w == u"const" || w == u"function" || w == u"class" || w == u"if" ||
           w == u"while" || w == u"do" || w == u"for" || w == u"switch" || w == u"break" ||
           w == u"continue" || w == u"return" || w == u"throw" || w == u"try" ||
           w == u"debugger" || w == u"with";
  }

  bool looks_like_declaration() const {
    if (is_kw(u"var") || is_kw(u"const")) return true;
    if (is_kw(u"let")) {
      const Token& n = peek(1);
      return n.kind == TKind::Ident || (n.kind == TKind::Punct && (n.text == u"[" || n.text == u"{"));
    }
    return false;
  }

  NodePtr parse_statement() {
    DepthGuard guard(depth_);
    if (is_punct(u"{")) return parse_block();
    if (is_punct(u";")) {
      auto n = std::make_unique<Node>();
      n->kind = NodeKind::Empty;
      n->line = cur().line;
      ++pos_;
      return n;
    }
    if (is_kw(u"var") || looks_like_declaration()) {
      const std::string kind = cur().text == u"var" ? "var" : (cur().text == u"const" ? "const" : "let");
      ++pos_;
      NodePtr decl = parse_var_decl(kind, false);
      consume_semicolon();
      return decl;
    }
    if (is_kw(u"function")) return parse_function(true, false);
    if (is_kw(u"async") && is_kw_at(1, u"function") && !peek(1).nl_before) {
      ++pos_;
      return parse_function(true, true);
    }
    if (is_kw(u"class")) return parse_class(true);
    if (is_kw(u"if")) {
      const int line = cur().line;
      ++pos_;
      expect_punct(u"(");
      NodePtr test = parse_expression();
      expect_punct(u")");
      NodePtr cons = parse_statement();
      NodePtr alt;
      if (eat_kw(u"else")) alt = parse_statement();
      auto n = std::make_unique<Node>();
      n->kind = NodeKind::If;
      n->line = line;
      n->left = std::move(test);
      n->right = std::move(cons);
      n->third = std::move(alt);
      return n;
    }
    if (is_kw(u"while")) {
      const int line = cur().line;
      ++pos_;
      expect_punct(u"(");
      NodePtr test = parse_expression();
      expect_punct(u")");
      NodePtr body = parse_statement();
      auto n = std::make_unique<Node>();
      n->kind = NodeKind::While;
      n->line = line;
      n->left = std::move(test);
      n->right = std::move(body);
      return n;
    }
    if (is_kw(u"do")) {
      const int line = cur().line;
      ++pos_;
      NodePtr body = parse_statement();
      expect_kw(u"while");
      expect_punct(u"(");
      NodePtr test = parse_expression();
      expect_punct(u")");
      eat_punct(u";");
      auto n = std::make_unique<Node>();
      n->kind = NodeKind::DoWhile;
      n->line = line;
      n->left = std::move(body);
      n->right = std::move(test);
      return n;
    }
    if (is_kw(u"for")) return parse_for();
    if (is_kw(u"switch")) {
      const int line = cur().line;
      ++pos_;
      expect_punct(u"(");
      NodePtr disc = parse_expression();
      expect_punct(u")");
      expect_punct(u"{");
      auto n = std::make_unique<Node>();
      n->kind = NodeKind::Switch;
      n->line = line;
      n->left = std::move(disc);
      while (!is_punct(u"}")) {
        if (cur().kind == TKind::End) error("unterminated switch");
        const int cline = cur().line;
        NodePtr test;
        if (eat_kw(u"case")) {
          test = parse_expression();
          expect_punct(u":");
        } else if (eat_kw(u"default")) {
          expect_punct(u":");
        } else {
          error("expected case or default");
        }
        auto c = std::make_unique<Node>();
        c->kind = NodeKind::Case;
        c->line = cline;
        c->left = std::move(test);
        while (!is_punct(u"}") && !is_kw(u"case") && !is_kw(u"default")) {
          c->list.push_back(parse_statement());
        }
        n->list.push_back(std::move(c));
      }
      ++pos_;
      return n;
    }
    if (is_kw(u"break") || is_kw(u"continue")) {
      const bool is_break = is_kw(u"break");
      const int line = cur().line;
      ++pos_;
      auto n = std::make_unique<Node>();
      n->kind = is_break ? NodeKind::Break : NodeKind::Continue;
      n->line = line;
      if (cur().kind == TKind::Ident && !cur().nl_before && !is_reserved_word(cur().text)) {
        n->text = cur().text;
        ++pos_;
      }
      consume_semicolon();
      return n;
    }
    if (is_kw(u"return")) {
      const int line = cur().line;
      ++pos_;
      auto n = std::make_unique<Node>();
      n->kind = NodeKind::Return;
      n->line = line;
      if (!cur().nl_before && !is_punct(u";") && !is_punct(u"}") && cur().kind != TKind::End) {
        n->left = parse_expression();
      }
      consume_semicolon();
      return n;
    }
    if (is_kw(u"throw")) {
      const int line = cur().line;
      ++pos_;
      if (cur().nl_before) error("illegal newline after throw");
      auto n = std::make_unique<Node>();
      n->kind = NodeKind::Throw;
      n->line = line;
      n->left = parse_expression();
      consume_semicolon();
      return n;
    }
    if (is_kw(u"try")) {
      const int line = cur().line;
      ++pos_;
      NodePtr block = parse_block();
      NodePtr catch_block, catch_pattern;
      NodePtr finally_block;
      if (eat_kw(u"catch")) {
        if (eat_punct(u"(")) {
          catch_pattern = parse_binding_pattern();
          expect_punct(u")");
        }
        catch_block = parse_block();
      }
      if (eat_kw(u"finally")) finally_block = parse_block();
      if (!catch_block && !finally_block) error("try requires catch or finally");
      auto n = std::make_unique<Node>();
      n->kind = NodeKind::Try;
      n->line = line;
      n->left = std::move(block);
      n->right = std::move(catch_block);
      n->third = std::move(finally_block);
      if (catch_pattern) n->params.push_back(std::move(catch_pattern));
      return n;
    }
    if (is_kw(u"debugger")) {
      ++pos_;
      consume_semicolon();
      auto n = std::make_unique<Node>();
      n->kind = NodeKind::Empty;
      return n;
    }
    if (is_kw(u"with")) error("with statement is not supported");
    // Labelled statement: identifier ':' statement
    if (cur().kind == TKind::Ident && !is_reserved_word(cur().text) && peek(1).kind == TKind::Punct &&
        peek(1).text == u":") {
      auto n = std::make_unique<Node>();
      n->kind = NodeKind::Labeled;
      n->line = cur().line;
      n->text = cur().text;
      pos_ += 2;
      n->left = parse_statement();
      return n;
    }
    const int line = cur().line;
    NodePtr expr = parse_expression();
    consume_semicolon();
    auto n = std::make_unique<Node>();
    n->kind = NodeKind::ExprStmt;
    n->line = line;
    n->left = std::move(expr);
    return n;
  }

  NodePtr parse_block() {
    DepthGuard guard(depth_);
    const int line = cur().line;
    expect_punct(u"{");
    auto n = std::make_unique<Node>();
    n->kind = NodeKind::Block;
    n->line = line;
    while (!is_punct(u"}")) {
      if (cur().kind == TKind::End) error("unterminated block");
      n->list.push_back(parse_statement());
    }
    ++pos_;
    apply_directives(*n);
    return n;
  }

  NodePtr parse_var_decl(const std::string& kind, bool in_for) {
    auto n = std::make_unique<Node>();
    n->kind = NodeKind::VarDecl;
    n->line = cur().line;
    n->text = utf8_to_u16(kind);
    for (;;) {
      auto d = std::make_unique<Node>();
      d->kind = NodeKind::VarDeclarator;
      d->line = cur().line;
      d->left = parse_binding_pattern();
      if (eat_punct(u"=")) {
        d->right = parse_assignment();
      } else if (!in_for && kind == "const") {
        // Defer error to runtime? Spec requires initializer for const except for-in/of.
        error("missing initializer in const declaration");
      }
      n->list.push_back(std::move(d));
      if (!eat_punct(u",")) break;
    }
    return n;
  }

  NodePtr parse_for() {
    const int line = cur().line;
    expect_kw(u"for");
    bool is_await = false;
    if (is_kw(u"await")) {
      is_await = true;
      ++pos_;
    }
    expect_punct(u"(");
    // for-in / for-of with declaration
    if (is_kw(u"var") || looks_like_declaration()) {
      const std::string kind = cur().text == u"var" ? "var" : (cur().text == u"const" ? "const" : "let");
      ++pos_;
      NodePtr decl = parse_var_decl(kind, true);
      if (is_kw(u"in") || is_kw(u"of")) {
        const bool is_of = is_kw(u"of");
        ++pos_;
        if (decl->list.size() != 1) error("for-in/of loop may declare only one variable");
        if (decl->list[0]->right) error("for-in/of loop variable may not have initializer");
        NodePtr iterable = is_of ? parse_assignment_no_in() : parse_expression();
        expect_punct(u")");
        NodePtr body = parse_statement();
        auto n = std::make_unique<Node>();
        n->kind = is_of ? NodeKind::ForOf : NodeKind::ForIn;
        n->line = line;
        n->left = std::move(decl);
        n->right = std::move(iterable);
        n->list.push_back(std::move(body));
        n->flag = is_await;
        return n;
      }
      expect_punct(u";");
      NodePtr init = std::move(decl);
      return parse_for_tail(line, std::move(init));
    }
    if (is_punct(u";")) {
      ++pos_;
      return parse_for_tail(line, nullptr);
    }
    const bool saved_no_in = no_in_;
    no_in_ = true;
    NodePtr init_expr = parse_expression();
    no_in_ = saved_no_in;
    if (is_kw(u"in") || is_kw(u"of")) {
      const bool is_of = is_kw(u"of");
      ++pos_;
      NodePtr iterable = is_of ? parse_assignment_no_in() : parse_expression();
      expect_punct(u")");
      NodePtr body = parse_statement();
      NodePtr target = std::move(init_expr);
      if (target->kind == NodeKind::ArrayLit || target->kind == NodeKind::ObjectLit) {
        std::string perr;
        NodePtr pat = convert_to_pattern_impl(std::move(target), perr);
        if (!pat) error(perr.empty() ? "invalid loop target" : perr);
        target = std::move(pat);
      }
      auto n = std::make_unique<Node>();
      n->kind = is_of ? NodeKind::ForOf : NodeKind::ForIn;
      n->line = line;
      n->left = std::move(target);
      n->right = std::move(iterable);
      n->list.push_back(std::move(body));
      n->flag = is_await;
      return n;
    }
    expect_punct(u";");
    return parse_for_tail(line, std::move(init_expr));
  }

  NodePtr parse_for_tail(int line, NodePtr init) {
    NodePtr test;
    if (!is_punct(u";")) test = parse_expression();
    expect_punct(u";");
    NodePtr update;
    if (!is_punct(u")")) update = parse_expression();
    expect_punct(u")");
    NodePtr body = parse_statement();
    auto n = std::make_unique<Node>();
    n->kind = NodeKind::For;
    n->line = line;
    n->left = std::move(init);
    n->right = std::move(test);
    n->third = std::move(update);
    n->list.push_back(std::move(body));
    return n;
  }

  NodePtr parse_binding_pattern() {
    DepthGuard guard(depth_);
    if (cur().kind == TKind::Ident) {
      if (is_reserved_word(cur().text)) error("reserved word as binding identifier");
      auto n = std::make_unique<Node>();
      n->kind = NodeKind::Identifier;
      n->line = cur().line;
      n->text = cur().text;
      ++pos_;
      return n;
    }
    if (eat_punct(u"[")) {
      auto n = std::make_unique<Node>();
      n->kind = NodeKind::ArrayPattern;
      n->line = cur().line;
      while (!is_punct(u"]")) {
        if (cur().kind == TKind::End) error("unterminated array pattern");
        if (eat_punct(u",")) {
          n->list.push_back(nullptr);
          continue;
        }
        if (eat_punct(u"...")) {
          auto rest = std::make_unique<Node>();
          rest->kind = NodeKind::RestPattern;
          rest->line = cur().line;
          rest->left = parse_binding_pattern();
          n->list.push_back(std::move(rest));
          eat_punct(u",");
          break;
        }
        NodePtr pat = parse_binding_pattern();
        if (eat_punct(u"=")) {
          auto ap = std::make_unique<Node>();
          ap->kind = NodeKind::AssignPattern;
          ap->line = pat->line;
          ap->right = parse_assignment();
          ap->left = std::move(pat);
          pat = std::move(ap);
        }
        n->list.push_back(std::move(pat));
        if (!eat_punct(u",")) break;
      }
      expect_punct(u"]");
      return n;
    }
    if (eat_punct(u"{")) {
      auto n = std::make_unique<Node>();
      n->kind = NodeKind::ObjectPattern;
      n->line = cur().line;
      while (!is_punct(u"}")) {
        if (cur().kind == TKind::End) error("unterminated object pattern");
        if (eat_punct(u"...")) {
          auto rest = std::make_unique<Node>();
          rest->kind = NodeKind::Property;
          rest->text = u"rest";
          rest->line = cur().line;
          rest->right = parse_binding_pattern();
          n->list.push_back(std::move(rest));
          eat_punct(u",");
          break;
        }
        auto prop = std::make_unique<Node>();
        prop->kind = NodeKind::Property;
        prop->text = u"init";
        prop->line = cur().line;
        NodePtr key;
        bool computed = false;
        if (eat_punct(u"[")) {
          computed = true;
          key = parse_assignment();
          expect_punct(u"]");
        } else {
          key = parse_property_name_node();
        }
        prop->computed = computed;
        prop->left = std::move(key);
        NodePtr target;
        if (eat_punct(u":")) {
          target = parse_binding_pattern();
        } else {
          if (computed || prop->left->kind != NodeKind::Identifier) error("missing ':' in object pattern");
          auto id = std::make_unique<Node>();
          id->kind = NodeKind::Identifier;
          id->line = prop->left->line;
          id->text = prop->left->text;
          target = std::move(id);
        }
        if (eat_punct(u"=")) {
          auto ap = std::make_unique<Node>();
          ap->kind = NodeKind::AssignPattern;
          ap->line = target->line;
          ap->right = parse_assignment();
          ap->left = std::move(target);
          target = std::move(ap);
        }
        prop->right = std::move(target);
        n->list.push_back(std::move(prop));
        if (!eat_punct(u",")) break;
      }
      expect_punct(u"}");
      return n;
    }
    error("expected binding pattern");
  }

  NodePtr parse_property_name_node() {
    if (cur().kind == TKind::Ident) {
      auto n = std::make_unique<Node>();
      n->kind = NodeKind::Identifier;
      n->line = cur().line;
      n->text = cur().text;
      ++pos_;
      return n;
    }
    if (cur().kind == TKind::String) {
      auto n = std::make_unique<Node>();
      n->kind = NodeKind::String;
      n->line = cur().line;
      n->text = cur().text;
      ++pos_;
      return n;
    }
    if (cur().kind == TKind::Number) {
      auto n = std::make_unique<Node>();
      n->kind = NodeKind::Number;
      n->line = cur().line;
      n->number = cur().num;
      ++pos_;
      return n;
    }
    error("expected property name");
  }

  void parse_params(std::vector<NodePtr>& params, std::vector<NodePtr>& defaults, NodePtr& rest) {
    expect_punct(u"(");
    bool saw_rest = false;
    while (!is_punct(u")")) {
      if (cur().kind == TKind::End) error("unterminated parameter list");
      if (saw_rest) error("rest parameter must be last");
      if (eat_punct(u"...")) {
        rest = parse_binding_pattern();
        saw_rest = true;
        break;
      }
      NodePtr pat = parse_binding_pattern();
      if (eat_punct(u"=")) {
        defaults.push_back(parse_assignment());
      } else {
        defaults.push_back(nullptr);
      }
      params.push_back(std::move(pat));
      if (!eat_punct(u",")) break;
    }
    expect_punct(u")");
  }

  NodePtr parse_function(bool is_decl, bool is_async) {
    DepthGuard guard(depth_);
    const int line = cur().line;
    expect_kw(u"function");
    const bool generator = eat_punct(u"*");
    std::u16string name;
    if (cur().kind == TKind::Ident) {
      if (is_reserved_word(cur().text)) error("reserved word as function name");
      name = cur().text;
      ++pos_;
    } else if (is_decl) {
      error("function declaration requires a name");
    }
    auto n = std::make_unique<Node>();
    n->kind = is_decl ? NodeKind::FunctionDecl : NodeKind::FunctionExpr;
    n->line = line;
    n->text = name;
    n->is_async = is_async;
    n->is_generator = generator;
    parse_params(n->params, n->defaults, n->rest_param);
    const bool saved_gen = in_generator_;
    const bool saved_async = in_async_;
    in_generator_ = generator;
    in_async_ = is_async;
    n->left = parse_block();
    in_generator_ = saved_gen;
    in_async_ = saved_async;
    n->strict_mode = n->left->strict_mode;
    return n;
  }

  NodePtr parse_class(bool is_decl) {
    DepthGuard guard(depth_);
    const int line = cur().line;
    expect_kw(u"class");
    auto n = std::make_unique<Node>();
    n->kind = is_decl ? NodeKind::ClassDecl : NodeKind::ClassExpr;
    n->line = line;
    if (cur().kind == TKind::Ident && !is_kw(u"extends")) {
      if (is_reserved_word(cur().text)) error("reserved word as class name");
      n->text = cur().text;
      ++pos_;
    } else if (is_decl) {
      error("class declaration requires a name");
    }
    if (eat_kw(u"extends")) {
      n->left = parse_left_hand_side(true);
    }
    expect_punct(u"{");
    while (!is_punct(u"}")) {
      if (cur().kind == TKind::End) error("unterminated class body");
      if (eat_punct(u";")) continue;
      auto m = std::make_unique<Node>();
      m->kind = NodeKind::ClassMember;
      m->line = cur().line;
      if (is_kw(u"static") && !is_punct_at(1, u"(") && !is_punct_at(1, u"=") && !is_punct_at(1, u";") &&
          !is_punct_at(1, u"}")) {
        m->is_static = true;
        ++pos_;
      }
      std::u16string kind = u"method";
      bool is_async = false;
      bool is_gen = false;
      if ((is_kw(u"get") || is_kw(u"set")) && !is_punct_at(1, u"(") && !is_punct_at(1, u"=") &&
          !is_punct_at(1, u";") && !is_punct_at(1, u"}")) {
        kind = cur().text;
        ++pos_;
      } else if (is_kw(u"async") && !peek(1).nl_before && !is_punct_at(1, u"(") &&
                 !is_punct_at(1, u"=") && !is_punct_at(1, u";") && !is_punct_at(1, u"}")) {
        is_async = true;
        ++pos_;
      }
      if (eat_punct(u"*")) is_gen = true;
      NodePtr key;
      bool computed = false;
      if (eat_punct(u"[")) {
        computed = true;
        key = parse_assignment();
        expect_punct(u"]");
      } else {
        key = parse_property_name_node();
      }
      m->computed = computed;
      m->left = std::move(key);
      m->is_async = is_async;
      m->is_generator = is_gen;
      if (is_punct(u"(")) {
        parse_params(m->params, m->defaults, m->rest_param);
        const bool saved_gen = in_generator_;
        const bool saved_async = in_async_;
        in_generator_ = is_gen;
        in_async_ = is_async;
        m->right = parse_block();
        in_generator_ = saved_gen;
        in_async_ = saved_async;
        m->strict_mode = m->right->strict_mode;
        if (!computed && !m->is_static && kind == u"method" && m->left->kind == NodeKind::Identifier &&
            m->left->text == u"constructor" && !is_async && !is_gen) {
          kind = u"constructor";
        }
        m->text = kind;
      } else {
        if (kind != u"method" || is_async || is_gen) error("invalid class field modifier");
        m->text = u"field";
        if (eat_punct(u"=")) m->right = parse_assignment();
        consume_semicolon();
      }
      n->list.push_back(std::move(m));
    }
    ++pos_;
    return n;
  }

  NodePtr parse_arrow_body(bool is_async) {
    const bool saved_gen = in_generator_;
    const bool saved_async = in_async_;
    in_generator_ = false;
    in_async_ = is_async;
    auto n = std::make_unique<Node>();
    n->kind = NodeKind::Arrow;
    n->line = cur().line;
    n->is_async = is_async;
    if (is_punct(u"{")) {
      n->left = parse_block();
      n->strict_mode = n->left->strict_mode;
    } else {
      n->flag2 = true;
      n->left = parse_assignment();
    }
    in_generator_ = saved_gen;
    in_async_ = saved_async;
    return n;
  }

  NodePtr try_parse_arrow() {
    const size_t save = pos_;
    const int line = cur().line;
    bool is_async = false;
    try {
      if (is_kw(u"async") && !peek(1).nl_before &&
          (peek(1).kind == TKind::Ident || is_punct_at(1, u"("))) {
        // Only treat as async arrow if followed by ident => or (...) =>
        const bool maybe = (peek(1).kind == TKind::Ident && !peek(2).nl_before && is_punct_at(2, u"=>")) ||
                           is_punct_at(1, u"(");
        if (maybe) {
          is_async = true;
          ++pos_;
        }
      }
      if (cur().kind == TKind::Ident && !is_reserved_word(cur().text) && !is_punct_at(1, u":") &&
          is_punct_at(1, u"=>") && !peek(1).nl_before) {
        auto param = std::make_unique<Node>();
        param->kind = NodeKind::Identifier;
        param->line = cur().line;
        param->text = cur().text;
        ++pos_;  // ident
        ++pos_;  // =>
        NodePtr arrow = parse_arrow_body(is_async);
        arrow->params.push_back(std::move(param));
        arrow->defaults.push_back(nullptr);
        arrow->line = line;
        return arrow;
      }
      if (is_punct(u"(")) {
        std::vector<NodePtr> params;
        std::vector<NodePtr> defaults;
        NodePtr rest;
        ++pos_;
        bool saw_rest = false;
        while (!is_punct(u")")) {
          if (cur().kind == TKind::End) error("unterminated parameter list");
          if (saw_rest) error("rest parameter must be last");
          if (eat_punct(u"...")) {
            rest = parse_binding_pattern();
            saw_rest = true;
            break;
          }
          NodePtr pat = parse_binding_pattern();
          if (eat_punct(u"=")) {
            defaults.push_back(parse_assignment());
          } else {
            defaults.push_back(nullptr);
          }
          params.push_back(std::move(pat));
          if (!eat_punct(u",")) break;
        }
        if (!is_punct(u")")) error("expected ')'");
        ++pos_;
        if (!is_punct(u"=>") || cur().nl_before) {
          pos_ = save;
          return nullptr;
        }
        ++pos_;
        NodePtr arrow = parse_arrow_body(is_async);
        arrow->line = line;
        arrow->params = std::move(params);
        arrow->defaults = std::move(defaults);
        arrow->rest_param = std::move(rest);
        return arrow;
      }
    } catch (const ParseError&) {
      pos_ = save;
      return nullptr;
    }
    pos_ = save;
    return nullptr;
  }

  NodePtr parse_expression() {
    NodePtr first = parse_assignment();
    if (!is_punct(u",")) return first;
    auto seq = std::make_unique<Node>();
    seq->kind = NodeKind::Sequence;
    seq->line = first->line;
    seq->list.push_back(std::move(first));
    while (eat_punct(u",")) {
      seq->list.push_back(parse_assignment());
    }
    return seq;
  }

  NodePtr parse_assignment_no_in() {
    const bool saved = no_in_;
    no_in_ = true;
    NodePtr e = parse_assignment();
    no_in_ = saved;
    return e;
  }

  NodePtr parse_assignment() {
    DepthGuard guard(depth_);
    if (is_kw(u"yield") && in_generator_) {
      const int line = cur().line;
      ++pos_;
      auto n = std::make_unique<Node>();
      n->kind = NodeKind::Yield;
      n->line = line;
      if (!cur().nl_before) {
        if (eat_punct(u"*")) n->flag = true;
        if (!cur().nl_before && !is_punct(u";") && !is_punct(u")") && !is_punct(u"]") &&
            !is_punct(u"}") && !is_punct(u",") && cur().kind != TKind::End) {
          n->left = parse_assignment();
        }
      }
      return n;
    }
    NodePtr arrow = try_parse_arrow();
    if (arrow) return arrow;
    NodePtr left = parse_conditional();
    static const char16_t* const kAssignOps[] = {
        u"=", u"+=", u"-=", u"*=", u"/=", u"%=", u"**=", u"<<=", u">>=", u">>>=",
        u"&=", u"|=", u"^=", u"&&=", u"||=", u"?" "?="};
    for (const char16_t* op : kAssignOps) {
      if (is_punct(op)) {
        const std::u16string opstr = op;
        const int line = cur().line;
        ++pos_;
        NodePtr right = parse_assignment();
        if (opstr == u"=" && (left->kind == NodeKind::ArrayLit || left->kind == NodeKind::ObjectLit)) {
          std::string perr;
          NodePtr pat = convert_to_pattern_impl(std::move(left), perr);
          if (!pat) error(perr.empty() ? "invalid assignment target" : perr);
          left = std::move(pat);
        } else {
          validate_assign_target(*left);
        }
        auto n = std::make_unique<Node>();
        n->kind = NodeKind::Assign;
        n->line = line;
        n->text = opstr;
        n->left = std::move(left);
        n->right = std::move(right);
        return n;
      }
    }
    return left;
  }

  void validate_assign_target(const Node& n) {
    if (n.kind == NodeKind::Identifier || n.kind == NodeKind::Member) return;
    if (n.kind == NodeKind::ArrayPattern || n.kind == NodeKind::ObjectPattern ||
        n.kind == NodeKind::AssignPattern) {
      return;
    }
    error("invalid assignment target");
  }

  NodePtr convert_to_pattern_impl(NodePtr expr, std::string& perr) {
    if (!expr) return nullptr;
    switch (expr->kind) {
      case NodeKind::Identifier:
      case NodeKind::Member:
        return expr;
      case NodeKind::ArrayLit: {
        auto n = std::make_unique<Node>();
        n->kind = NodeKind::ArrayPattern;
        n->line = expr->line;
        for (size_t i = 0; i < expr->list.size(); ++i) {
          NodePtr& el = expr->list[i];
          if (!el) {
            n->list.push_back(nullptr);
            continue;
          }
          if (el->kind == NodeKind::Spread) {
            if (i + 1 != expr->list.size()) {
              perr = "rest element must be last";
              return nullptr;
            }
            auto rest = std::make_unique<Node>();
            rest->kind = NodeKind::RestPattern;
            rest->line = el->line;
            NodePtr inner = convert_to_pattern_impl(std::move(el->left), perr);
            if (!inner) return nullptr;
            rest->left = std::move(inner);
            n->list.push_back(std::move(rest));
            continue;
          }
          NodePtr pat = convert_to_pattern_impl(std::move(el), perr);
          if (!pat) return nullptr;
          n->list.push_back(std::move(pat));
        }
        return n;
      }
      case NodeKind::ObjectLit: {
        auto n = std::make_unique<Node>();
        n->kind = NodeKind::ObjectPattern;
        n->line = expr->line;
        for (size_t i = 0; i < expr->list.size(); ++i) {
          NodePtr& prop = expr->list[i];
          if (prop->kind == NodeKind::Property && prop->text == u"spread") {
            if (i + 1 != expr->list.size()) {
              perr = "rest element must be last";
              return nullptr;
            }
            NodePtr inner = convert_to_pattern_impl(std::move(prop->right), perr);
            if (!inner) return nullptr;
            auto out = std::make_unique<Node>();
            out->kind = NodeKind::Property;
            out->text = u"rest";
            out->line = prop->line;
            out->right = std::move(inner);
            n->list.push_back(std::move(out));
            continue;
          }
          if (prop->kind != NodeKind::Property || prop->text != u"init") {
            perr = "invalid destructuring target";
            return nullptr;
          }
          NodePtr target;
          if (prop->right->kind == NodeKind::Assign && prop->right->text == u"=") {
            NodePtr inner = convert_to_pattern_impl(std::move(prop->right->left), perr);
            if (!inner) return nullptr;
            auto ap = std::make_unique<Node>();
            ap->kind = NodeKind::AssignPattern;
            ap->line = prop->right->line;
            ap->left = std::move(inner);
            ap->right = std::move(prop->right->right);
            target = std::move(ap);
          } else {
            target = convert_to_pattern_impl(std::move(prop->right), perr);
            if (!target) return nullptr;
          }
          prop->right = std::move(target);
          n->list.push_back(std::move(prop));
        }
        return n;
      }
      case NodeKind::Assign: {
        if (expr->text != u"=") {
          perr = "invalid destructuring default target";
          return nullptr;
        }
        auto ap = std::make_unique<Node>();
        ap->kind = NodeKind::AssignPattern;
        ap->line = expr->line;
        NodePtr inner = convert_to_pattern_impl(std::move(expr->left), perr);
        if (!inner) return nullptr;
        ap->left = std::move(inner);
        ap->right = std::move(expr->right);
        return ap;
      }
      default:
        perr = "invalid assignment target";
        return nullptr;
    }
  }

  NodePtr parse_conditional() {
    NodePtr test = parse_binary(0);
    if (eat_punct(u"?")) {
      NodePtr cons = parse_assignment();
      expect_punct(u":");
      NodePtr alt = parse_assignment();
      auto n = std::make_unique<Node>();
      n->kind = NodeKind::Conditional;
      n->line = test->line;
      n->left = std::move(test);
      n->right = std::move(cons);
      n->third = std::move(alt);
      return n;
    }
    return test;
  }

  struct BinOp {
    const char16_t* op;
    int prec;
    bool right_assoc;
    bool logical;
  };
  static int binary_prec(const Token& t, bool no_in, BinOp& out) {
    out.right_assoc = false;
    out.logical = false;
    if (t.kind == TKind::Punct) {
      const std::u16string& s = t.text;
      if (s == u"||") { out = {u"||", 1, false, true}; return 1; }
      if (s == u"??") { out = {u"??", 1, false, true}; return 1; }
      if (s == u"&&") { out = {u"&&", 2, false, true}; return 2; }
      if (s == u"|") { out = {u"|", 3, false, false}; return 3; }
      if (s == u"^") { out = {u"^", 4, false, false}; return 4; }
      if (s == u"&") { out = {u"&", 5, false, false}; return 5; }
      if (s == u"==") { out = {u"==", 6, false, false}; return 6; }
      if (s == u"!=") { out = {u"!=", 6, false, false}; return 6; }
      if (s == u"===") { out = {u"===", 6, false, false}; return 6; }
      if (s == u"!==") { out = {u"!==", 6, false, false}; return 6; }
      if (s == u"<") { out = {u"<", 7, false, false}; return 7; }
      if (s == u">") { out = {u">", 7, false, false}; return 7; }
      if (s == u"<=") { out = {u"<=", 7, false, false}; return 7; }
      if (s == u">=") { out = {u">=", 7, false, false}; return 7; }
      if (!no_in && s == u"in") { out = {u"in", 7, false, false}; return 7; }
      if (s == u"instanceof") { out = {u"instanceof", 7, false, false}; return 7; }
      if (s == u"<<") { out = {u"<<", 8, false, false}; return 8; }
      if (s == u">>") { out = {u">>", 8, false, false}; return 8; }
      if (s == u">>>") { out = {u">>>", 8, false, false}; return 8; }
      if (s == u"+") { out = {u"+", 9, false, false}; return 9; }
      if (s == u"-") { out = {u"-", 9, false, false}; return 9; }
      if (s == u"*") { out = {u"*", 10, false, false}; return 10; }
      if (s == u"/") { out = {u"/", 10, false, false}; return 10; }
      if (s == u"%") { out = {u"%", 10, false, false}; return 10; }
      if (s == u"**") { out = {u"**", 11, true, false}; return 11; }
      return 0;
    }
    if (t.kind == TKind::Ident) {
      if (!no_in && t.text == u"in") { out = {u"in", 7, false, false}; return 7; }
      if (t.text == u"instanceof") { out = {u"instanceof", 7, false, false}; return 7; }
    }
    return 0;
  }

  NodePtr parse_binary(int min_prec) {
    NodePtr left = parse_unary();
    for (;;) {
      BinOp op{};
      const int prec = binary_prec(cur(), no_in_, op);
      if (prec == 0 || prec < min_prec) break;
      const int line = cur().line;
      ++pos_;
      NodePtr right = parse_binary(op.right_assoc ? prec : prec + 1);
      auto n = std::make_unique<Node>();
      n->kind = op.logical ? NodeKind::Logical : NodeKind::Binary;
      n->line = line;
      n->text = op.op;
      n->left = std::move(left);
      n->right = std::move(right);
      left = std::move(n);
    }
    return left;
  }

  NodePtr parse_unary() {
    DepthGuard guard(depth_);
    if (is_punct(u"!") || is_punct(u"~") || is_punct(u"+") || is_punct(u"-") || is_kw(u"typeof") ||
        is_kw(u"void") || is_kw(u"delete")) {
      const int line = cur().line;
      std::u16string op = cur().text;
      ++pos_;
      auto n = std::make_unique<Node>();
      n->kind = NodeKind::Unary;
      n->line = line;
      n->text = std::move(op);
      n->left = parse_unary();
      return n;
    }
    if (is_punct(u"++") || is_punct(u"--")) {
      const int line = cur().line;
      std::u16string op = cur().text;
      ++pos_;
      auto n = std::make_unique<Node>();
      n->kind = NodeKind::Update;
      n->line = line;
      n->text = std::move(op);
      n->flag = true;  // prefix
      n->left = parse_unary();
      validate_assign_target(*n->left);
      return n;
    }
    if (is_kw(u"await") && in_async_) {
      const int line = cur().line;
      ++pos_;
      auto n = std::make_unique<Node>();
      n->kind = NodeKind::Await;
      n->line = line;
      n->left = parse_unary();
      return n;
    }
    NodePtr lhs = parse_left_hand_side(true);
    while ((is_punct(u"++") || is_punct(u"--")) && !cur().nl_before) {
      const int line = cur().line;
      std::u16string op = cur().text;
      ++pos_;
      auto n = std::make_unique<Node>();
      n->kind = NodeKind::Update;
      n->line = line;
      n->text = std::move(op);
      n->flag = false;
      validate_assign_target(*lhs);
      n->left = std::move(lhs);
      lhs = std::move(n);
    }
    return lhs;
  }

  NodePtr parse_arguments() {
    expect_punct(u"(");
    std::vector<NodePtr> args;
    while (!is_punct(u")")) {
      if (cur().kind == TKind::End) error("unterminated argument list");
      if (eat_punct(u"...")) {
        auto sp = std::make_unique<Node>();
        sp->kind = NodeKind::Spread;
        sp->line = cur().line;
        sp->left = parse_assignment();
        args.push_back(std::move(sp));
      } else {
        args.push_back(parse_assignment());
      }
      if (!eat_punct(u",")) break;
    }
    expect_punct(u")");
    return nullptr;
  }

  NodePtr parse_left_hand_side(bool allow_call) {
    DepthGuard guard(depth_);
    NodePtr lhs;
    if (is_kw(u"new")) {
      const int line = cur().line;
      ++pos_;
      if (is_punct(u".") && is_kw_at(1, u"target")) {
        pos_ += 2;
        lhs = std::make_unique<Node>();
        lhs->kind = NodeKind::NewTarget;
        lhs->line = line;
      } else {
        NodePtr callee = parse_left_hand_side(false);
        auto n = std::make_unique<Node>();
        n->kind = NodeKind::New;
        n->line = line;
        n->left = std::move(callee);
        if (is_punct(u"(")) {
          ++pos_;
          while (!is_punct(u")")) {
            if (cur().kind == TKind::End) error("unterminated argument list");
            if (eat_punct(u"...")) {
              auto sp = std::make_unique<Node>();
              sp->kind = NodeKind::Spread;
              sp->line = cur().line;
              sp->left = parse_assignment();
              n->list.push_back(std::move(sp));
            } else {
              n->list.push_back(parse_assignment());
            }
            if (!eat_punct(u",")) break;
          }
          expect_punct(u")");
        }
        lhs = std::move(n);
      }
    } else {
      lhs = parse_primary();
    }
    for (;;) {
      if (is_punct(u".")) {
        ++pos_;
        if (cur().kind != TKind::Ident) error("expected property name after '.'");
        auto n = std::make_unique<Node>();
        n->kind = NodeKind::Member;
        n->line = cur().line;
        n->text = cur().text;
        ++pos_;
        n->left = std::move(lhs);
        lhs = std::move(n);
        continue;
      }
      if (is_punct(u"?.")) {
        ++pos_;
        if (is_punct(u"(") && allow_call) {
          auto n = std::make_unique<Node>();
          n->kind = NodeKind::Call;
          n->line = cur().line;
          n->left = std::move(lhs);
          n->flag2 = true;
          ++pos_;
          while (!is_punct(u")")) {
            if (cur().kind == TKind::End) error("unterminated argument list");
            if (eat_punct(u"...")) {
              auto sp = std::make_unique<Node>();
              sp->kind = NodeKind::Spread;
              sp->line = cur().line;
              sp->left = parse_assignment();
              n->list.push_back(std::move(sp));
            } else {
              n->list.push_back(parse_assignment());
            }
            if (!eat_punct(u",")) break;
          }
          expect_punct(u")");
          lhs = std::move(n);
          continue;
        }
        if (eat_punct(u"[")) {
          auto n = std::make_unique<Node>();
          n->kind = NodeKind::Member;
          n->line = cur().line;
          n->left = std::move(lhs);
          n->computed = true;
          n->flag2 = true;
          n->right = parse_expression();
          expect_punct(u"]");
          lhs = std::move(n);
          continue;
        }
        if (cur().kind != TKind::Ident) error("expected property name after '?.'");
        auto n = std::make_unique<Node>();
        n->kind = NodeKind::Member;
        n->line = cur().line;
        n->text = cur().text;
        ++pos_;
        n->left = std::move(lhs);
        n->flag2 = true;
        lhs = std::move(n);
        continue;
      }
      if (is_punct(u"[")) {
        ++pos_;
        auto n = std::make_unique<Node>();
        n->kind = NodeKind::Member;
        n->line = cur().line;
        n->left = std::move(lhs);
        n->computed = true;
        n->right = parse_expression();
        expect_punct(u"]");
        lhs = std::move(n);
        continue;
      }
      if (allow_call && is_punct(u"(")) {
        auto n = std::make_unique<Node>();
        n->kind = NodeKind::Call;
        n->line = cur().line;
        n->left = std::move(lhs);
        ++pos_;
        while (!is_punct(u")")) {
          if (cur().kind == TKind::End) error("unterminated argument list");
          if (eat_punct(u"...")) {
            auto sp = std::make_unique<Node>();
            sp->kind = NodeKind::Spread;
            sp->line = cur().line;
            sp->left = parse_assignment();
            n->list.push_back(std::move(sp));
          } else {
            n->list.push_back(parse_assignment());
          }
          if (!eat_punct(u",")) break;
        }
        expect_punct(u")");
        lhs = std::move(n);
        continue;
      }
      if (cur().kind == TKind::TemplateNoSub || cur().kind == TKind::TemplateHead) {
        auto n = std::make_unique<Node>();
        n->kind = NodeKind::TaggedTemplate;
        n->line = cur().line;
        n->left = std::move(lhs);
        n->right = parse_template();
        lhs = std::move(n);
        continue;
      }
      break;
    }
    return lhs;
  }

  NodePtr parse_template() {
    auto n = std::make_unique<Node>();
    n->kind = NodeKind::Template;
    n->line = cur().line;
    if (cur().kind == TKind::TemplateNoSub) {
      n->parts.push_back(cur().text);
      n->raw_parts.push_back(cur().raw);
      ++pos_;
      return n;
    }
    if (cur().kind != TKind::TemplateHead) error("expected template literal");
    n->parts.push_back(cur().text);
    n->raw_parts.push_back(cur().raw);
    ++pos_;
    for (;;) {
      NodePtr expr = parse_expression();
      n->list.push_back(std::move(expr));
      if (cur().kind == TKind::TemplateMiddle) {
        n->parts.push_back(cur().text);
        n->raw_parts.push_back(cur().raw);
        ++pos_;
        continue;
      }
      if (cur().kind == TKind::TemplateTail) {
        n->parts.push_back(cur().text);
        n->raw_parts.push_back(cur().raw);
        ++pos_;
        break;
      }
      error("unterminated template literal");
    }
    return n;
  }

  NodePtr parse_primary() {
    DepthGuard guard(depth_);
    const int line = cur().line;
    if (cur().kind == TKind::Number) {
      auto n = std::make_unique<Node>();
      n->kind = NodeKind::Number;
      n->line = line;
      n->number = cur().num;
      ++pos_;
      return n;
    }
    if (cur().kind == TKind::String) {
      auto n = std::make_unique<Node>();
      n->kind = NodeKind::String;
      n->line = line;
      n->text = cur().text;
      ++pos_;
      return n;
    }
    if (cur().kind == TKind::Regex) {
      auto n = std::make_unique<Node>();
      n->kind = NodeKind::RegExpLit;
      n->line = line;
      n->text = cur().text;
      n->text2 = cur().flags;
      ++pos_;
      return n;
    }
    if (cur().kind == TKind::TemplateNoSub || cur().kind == TKind::TemplateHead) {
      return parse_template();
    }
    if (is_kw(u"true") || is_kw(u"false")) {
      auto n = std::make_unique<Node>();
      n->kind = NodeKind::Boolean;
      n->line = line;
      n->boolean_value = cur().text == u"true";
      ++pos_;
      return n;
    }
    if (is_kw(u"null")) {
      auto n = std::make_unique<Node>();
      n->kind = NodeKind::Null;
      n->line = line;
      ++pos_;
      return n;
    }
    if (is_kw(u"this")) {
      auto n = std::make_unique<Node>();
      n->kind = NodeKind::This;
      n->line = line;
      ++pos_;
      return n;
    }
    if (is_kw(u"super")) {
      auto n = std::make_unique<Node>();
      n->kind = NodeKind::Super;
      n->line = line;
      ++pos_;
      return n;
    }
    if (is_kw(u"function")) return parse_function(false, false);
    if (is_kw(u"async") && is_kw_at(1, u"function") && !peek(1).nl_before) {
      ++pos_;
      return parse_function(false, true);
    }
    if (is_kw(u"class")) return parse_class(false);
    if (is_punct(u"(")) {
      ++pos_;
      NodePtr e = parse_expression();
      expect_punct(u")");
      return e;
    }
    if (is_punct(u"[")) {
      ++pos_;
      auto n = std::make_unique<Node>();
      n->kind = NodeKind::ArrayLit;
      n->line = line;
      while (!is_punct(u"]")) {
        if (cur().kind == TKind::End) error("unterminated array literal");
        if (eat_punct(u",")) {
          n->list.push_back(nullptr);
          continue;
        }
        if (eat_punct(u"...")) {
          auto sp = std::make_unique<Node>();
          sp->kind = NodeKind::Spread;
          sp->line = cur().line;
          sp->left = parse_assignment();
          n->list.push_back(std::move(sp));
        } else {
          n->list.push_back(parse_assignment());
        }
        if (!eat_punct(u",")) break;
      }
      expect_punct(u"]");
      return n;
    }
    if (is_punct(u"{")) return parse_object_literal();
    if (cur().kind == TKind::Ident) {
      if (is_reserved_word(cur().text)) error("unexpected reserved word " + u16_to_utf8(cur().text));
      auto n = std::make_unique<Node>();
      n->kind = NodeKind::Identifier;
      n->line = line;
      n->text = cur().text;
      ++pos_;
      return n;
    }
    error("unexpected token");
  }

  NodePtr parse_object_literal() {
    DepthGuard guard(depth_);
    const int line = cur().line;
    expect_punct(u"{");
    auto n = std::make_unique<Node>();
    n->kind = NodeKind::ObjectLit;
    n->line = line;
    while (!is_punct(u"}")) {
      if (cur().kind == TKind::End) error("unterminated object literal");
      if (eat_punct(u"...")) {
        auto p = std::make_unique<Node>();
        p->kind = NodeKind::Property;
        p->text = u"spread";
        p->line = cur().line;
        p->right = parse_assignment();
        n->list.push_back(std::move(p));
        if (!eat_punct(u",")) break;
        continue;
      }
      auto p = std::make_unique<Node>();
      p->kind = NodeKind::Property;
      p->line = cur().line;
      std::u16string kind = u"init";
      bool is_async = false;
      bool is_gen = false;
      auto terminator_next = [&](size_t off) {
        const Token& t = peek(off);
        return t.kind == TKind::Punct &&
               (t.text == u":" || t.text == u"," || t.text == u"}" || t.text == u"(" || t.text == u"=");
      };
      if (is_kw(u"async") && !peek(1).nl_before && !terminator_next(1)) {
        is_async = true;
        ++pos_;
      } else if ((is_kw(u"get") || is_kw(u"set")) && !terminator_next(1)) {
        kind = cur().text;
        ++pos_;
      }
      if (eat_punct(u"*")) is_gen = true;
      NodePtr key;
      bool computed = false;
      if (eat_punct(u"[")) {
        computed = true;
        key = parse_assignment();
        expect_punct(u"]");
      } else {
        key = parse_property_name_node();
      }
      p->computed = computed;
      p->left = std::move(key);
      if (is_punct(u"(")) {
        parse_params(p->params, p->defaults, p->rest_param);
        const bool saved_gen = in_generator_;
        const bool saved_async = in_async_;
        in_generator_ = is_gen;
        in_async_ = is_async;
        p->right = parse_block();
        in_generator_ = saved_gen;
        in_async_ = saved_async;
        p->is_async = is_async;
        p->is_generator = is_gen;
        p->strict_mode = p->right->strict_mode;
        p->text = (kind == u"get" || kind == u"set") ? kind : u"method";
      } else if (eat_punct(u":")) {
        p->right = parse_assignment();
        p->text = u"init";
      } else {
        // shorthand property
        if (computed || p->left->kind != NodeKind::Identifier || kind != u"init" || is_async || is_gen) {
          error("expected ':' in object literal");
        }
        auto val = std::make_unique<Node>();
        val->kind = NodeKind::Identifier;
        val->line = p->left->line;
        val->text = p->left->text;
        if (eat_punct(u"=")) {
          // Cover grammar for destructuring default; evaluated object literal
          // treats this as an assignment expression.
          auto a = std::make_unique<Node>();
          a->kind = NodeKind::Assign;
          a->line = p->left->line;
          a->text = u"=";
          a->left = std::move(val);
          a->right = parse_assignment();
          val = std::move(a);
        }
        p->right = std::move(val);
        p->text = u"init";
      }
      n->list.push_back(std::move(p));
      if (!eat_punct(u",")) break;
    }
    expect_punct(u"}");
    return n;
  }
};

}  // namespace

bool parse_program(const std::u16string& source, const std::u16string& filename,
                   std::shared_ptr<Program>& out, std::string& err) {
  std::vector<Token> toks;
  Lexer lex(source, err);
  if (!lex.run(toks)) return false;
  if (!err.empty()) return false;
  try {
    Parser parser(std::move(toks), source, filename);
    out = parser.parse();
    return true;
  } catch (const ParseError& e) {
    err = "SyntaxError: " + e.msg + " (line " + std::to_string(e.line) + ")";
    return false;
  } catch (const std::exception& e) {
    err = std::string("SyntaxError: ") + e.what();
    return false;
  }
}

}  // namespace btui::js::ast
