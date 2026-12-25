#include "html/tokenizer.hpp"

#include <algorithm>
#include <cstdint>

#include "html/entities.hpp"

namespace btui::html {

namespace {

bool is_ascii_alpha(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

bool is_ascii_alnum(char c) {
  return is_ascii_alpha(c) || (c >= '0' && c <= '9');
}

char ascii_lower(char c) {
  return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

bool is_html_space(char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\f' || c == '\r';
}

// Tag names longer than this are truncated (resource cap against pathological
// input; no real markup has tag names anywhere near this long).
constexpr size_t kMaxNameLength = 65536;
constexpr size_t kMaxTextLength = 8u << 20;  // per Character token flush cap, see emit_text_or

}  // namespace

Tokenizer::Tokenizer(std::string input) {
  // Input stream preprocessing: CRLF / CR -> LF. U+0000 is kept as-is: the
  // tokenizer emits it in the data state and the tree builder decides whether
  // to drop it (HTML) or replace it (foreign content / text modes).
  input_.reserve(input.size());
  for (size_t i = 0; i < input.size(); ++i) {
    const unsigned char c = static_cast<unsigned char>(input[i]);
    if (c == '\r') {
      input_.push_back('\n');
      if (i + 1 < input.size() && input[i + 1] == '\n') ++i;
    } else {
      input_.push_back(static_cast<char>(c));
    }
  }
}

char Tokenizer::take() {
  return pos_ < input_.size() ? input_[pos_++] : '\0';
}

bool Tokenizer::starts_with_ci(std::string_view what) const {
  if (pos_ + what.size() > input_.size()) return false;
  for (size_t i = 0; i < what.size(); ++i) {
    if (ascii_lower(input_[pos_ + i]) != ascii_lower(what[i])) return false;
  }
  return true;
}

void Tokenizer::emit_cp(char32_t cp) {
  append_code_point(text_, cp);
}

Token Tokenizer::eof_token() {
  eof_returned_ = true;
  Token t;
  t.type = TokenType::Eof;
  return t;
}

Token Tokenizer::finish(Token t) {
  if (text_.empty()) return t;
  queued_ = std::move(t);
  Token chars;
  chars.type = TokenType::Character;
  chars.data = std::move(text_);
  text_.clear();
  return chars;
}

void Tokenizer::set_text_mode(TextMode mode, std::string end_tag) {
  text_mode_ = mode;
  end_tag_ = std::move(end_tag);
  switch (mode) {
    case TextMode::Data: state_ = State::Data; break;
    case TextMode::Rcdata: state_ = State::Rcdata; break;
    case TextMode::Rawtext: state_ = State::Rawtext; break;
    case TextMode::ScriptData: state_ = State::ScriptData; break;
    case TextMode::Plaintext: state_ = State::Plaintext; break;
  }
}

// Attribute helpers -----------------------------------------------------------

void Tokenizer::start_attr() {
  // Commit any attribute that was left pending (e.g. "<p/x/y/z>").
  if (attr_active_) finish_attr_value();
  attr_active_ = true;
  attr_dropped_ = false;
  attr_name_.clear();
  attr_value_.clear();
}

void Tokenizer::finish_attr_name() {
  if (!attr_active_) return;
  // Duplicate attributes are dropped (the first occurrence wins).
  for (const auto& a : tag_.attrs) {
    if (a.first == attr_name_) {
      attr_dropped_ = true;
      break;
    }
  }
}

void Tokenizer::finish_attr_value() {
  if (!attr_active_) return;
  if (!attr_dropped_ && tag_.attrs.size() < 1024) {
    tag_.attrs.emplace_back(attr_name_, attr_value_);
  }
  attr_active_ = false;
  attr_dropped_ = false;
  attr_name_.clear();
  attr_value_.clear();
}

void Tokenizer::emit_current_tag() {
  finish_attr_name();
  finish_attr_value();
  tag_.type = tag_is_end_ ? TokenType::EndTag : TokenType::StartTag;
  if (tag_is_end_) {
    tag_.attrs.clear();  // end tags carry no attributes
  }
}

// Character references ---------------------------------------------------------

void Tokenizer::run_char_ref(bool in_attribute, std::string& out) {
  // Called with pos_ just past '&'.
  const std::string_view rest = std::string_view(input_).substr(pos_);
  if (rest.empty()) {
    out.push_back('&');
    return;
  }
  if (rest[0] == '#') {
    size_t consumed = 0;
    if (decode_numeric_ref(rest.substr(1), consumed, out)) {
      pos_ += 1 + consumed;
      return;
    }
    out.push_back('&');
    return;
  }
  size_t consumed = 0;
  if (decode_named_ref(rest, in_attribute, consumed, out)) {
    pos_ += consumed;
    return;
  }
  out.push_back('&');
}

// Main state machine -----------------------------------------------------------

Token Tokenizer::next() {
  if (queued_) {
    Token t = std::move(*queued_);
    queued_.reset();
    return t;
  }
  if (eof_returned_) {
    Token t;
    t.type = TokenType::Eof;
    return t;
  }
  return run();
}

Token Tokenizer::run() {
  for (;;) {
    // Guard against runaway text accumulation in a single token (huge
    // documents are chunked into several Character tokens).
    if (text_.size() >= kMaxTextLength) {
      Token t;
      t.type = TokenType::Character;
      t.data = std::move(text_);
      text_.clear();
      return t;
    }
    switch (state_) {
      case State::Data: {
        if (at_end()) {
          state_ = State::Data;
          return finish(eof_token());
        }
        const char c = take();
        if (c == '&') {
          run_char_ref(false, text_);
        } else if (c == '<') {
          state_ = State::TagOpen;
        } else {
          emit_char(c);
        }
        break;
      }

      case State::Rcdata: {
        if (at_end()) {
          // End of input ends RCDATA and then EOF.
          state_ = State::Data;
          return finish(eof_token());
        }
        const char c = take();
        if (c == '&') {
          run_char_ref(false, text_);
        } else if (c == '<') {
          state_ = State::RcdataLessThan;
        } else if (c == 0) {
          emit_cp(0xFFFD);
        } else {
          emit_char(c);
        }
        break;
      }

      case State::Rawtext: {
        if (at_end()) {
          state_ = State::Data;
          return finish(eof_token());
        }
        const char c = take();
        if (c == '<') {
          state_ = State::RawtextLessThan;
        } else if (c == 0) {
          emit_cp(0xFFFD);
        } else {
          emit_char(c);
        }
        break;
      }

      case State::ScriptData: {
        if (at_end()) {
          state_ = State::Data;
          return finish(eof_token());
        }
        const char c = take();
        if (c == '<') {
          state_ = State::ScriptDataLessThan;
        } else if (c == 0) {
          emit_cp(0xFFFD);
        } else {
          emit_char(c);
        }
        break;
      }

      case State::Plaintext: {
        if (at_end()) {
          state_ = State::Data;
          return finish(eof_token());
        }
        {
          const char c = take();
          if (c == 0) {
            emit_cp(0xFFFD);
          } else {
            emit_char(c);
          }
        }
        break;
      }

      case State::TagOpen: {
        if (at_end()) {
          emit_char('<');
          state_ = State::Data;
          return finish(eof_token());
        }
        const char c = take();
        if (c == '!') {
          state_ = State::MarkupDeclarationOpen;
        } else if (c == '/') {
          state_ = State::EndTagOpen;
        } else if (is_ascii_alpha(c)) {
          tag_ = Token{};
          tag_is_end_ = false;
          tag_.name.push_back(ascii_lower(c));
          state_ = State::TagName;
        } else if (c == '?') {
          comment_.clear();
          comment_.push_back('?');
          state_ = State::BogusComment;
        } else {
          emit_char('<');
          pos_--;
          state_ = State::Data;
        }
        break;
      }

      case State::EndTagOpen: {
        if (at_end()) {
          emit_str("</");
          state_ = State::Data;
          return finish(eof_token());
        }
        const char c = take();
        if (is_ascii_alpha(c)) {
          tag_ = Token{};
          tag_is_end_ = true;
          tag_.name.push_back(ascii_lower(c));
          state_ = State::TagName;
        } else if (c == '>') {
          state_ = State::Data;  // missing-end-tag-name: ignored
        } else {
          comment_.clear();
          pos_--;
          state_ = State::BogusComment;
        }
        break;
      }

      case State::TagName: {
        if (at_end()) {
          state_ = State::Data;
          return finish(eof_token());
        }
        const char c = take();
        if (is_html_space(c)) {
          state_ = State::BeforeAttributeName;
        } else if (c == '/') {
          state_ = State::SelfClosingStartTag;
        } else if (c == '>') {
          emit_current_tag();
          state_ = State::Data;
          return finish(std::move(tag_));
        } else if (c == 0) {
          if (tag_.name.size() < kMaxNameLength) emit_cp(0xFFFD);
        } else {
          if (tag_.name.size() < kMaxNameLength) tag_.name.push_back(ascii_lower(c));
        }
        break;
      }

      case State::BeforeAttributeName: {
        if (at_end()) {
          state_ = State::Data;
          return finish(eof_token());
        }
        const char c = take();
        if (is_html_space(c)) break;
        if (c == '/') {
          state_ = State::SelfClosingStartTag;
        } else if (c == '>') {
          emit_current_tag();
          state_ = State::Data;
          return finish(std::move(tag_));
        } else if (c == '=') {
          start_attr();
          attr_name_.push_back('=');
          state_ = State::AttributeName;
        } else {
          start_attr();
          pos_--;
          state_ = State::AttributeName;
        }
        break;
      }

      case State::AttributeName: {
        if (at_end()) {
          state_ = State::Data;
          return finish(eof_token());
        }
        const char c = take();
        if (is_html_space(c) || c == '/' || c == '>') {
          finish_attr_name();
          pos_--;
          state_ = State::AfterAttributeName;
        } else if (c == '=') {
          finish_attr_name();
          state_ = State::BeforeAttributeValue;
        } else if (c == 0) {
          if (attr_name_.size() < kMaxNameLength) emit_cp(0xFFFD);
        } else {
          if (attr_name_.size() < kMaxNameLength) attr_name_.push_back(ascii_lower(c));
        }
        break;
      }

      case State::AfterAttributeName: {
        if (at_end()) {
          state_ = State::Data;
          return finish(eof_token());
        }
        const char c = take();
        if (is_html_space(c)) break;
        if (c == '/') {
          state_ = State::SelfClosingStartTag;
        } else if (c == '=') {
          state_ = State::BeforeAttributeValue;
        } else if (c == '>') {
          emit_current_tag();
          state_ = State::Data;
          return finish(std::move(tag_));
        } else {
          finish_attr_value();  // the previous attribute had no value ("")
          start_attr();
          pos_--;
          state_ = State::AttributeName;
        }
        break;
      }

      case State::BeforeAttributeValue: {
        if (at_end()) {
          state_ = State::Data;
          return finish(eof_token());
        }
        const char c = take();
        if (is_html_space(c)) break;
        if (c == '"') {
          state_ = State::DoubleQuotedValue;
        } else if (c == '\'') {
          state_ = State::SingleQuotedValue;
        } else if (c == '>') {
          finish_attr_value();
          emit_current_tag();
          state_ = State::Data;
          return finish(std::move(tag_));
        } else {
          pos_--;
          state_ = State::UnquotedValue;
        }
        break;
      }

      case State::DoubleQuotedValue:
      case State::SingleQuotedValue: {
        const char quote = state_ == State::DoubleQuotedValue ? '"' : '\'';
        if (at_end()) {
          state_ = State::Data;
          return finish(eof_token());
        }
        const char c = take();
        if (c == quote) {
          finish_attr_value();
          state_ = State::AfterAttributeValueQuoted;
        } else if (c == '&') {
          run_char_ref(true, attr_value_);
        } else if (c == 0) {
          if (attr_value_.size() < kMaxTextLength) emit_cp(0xFFFD);
        } else {
          if (attr_value_.size() < kMaxTextLength) attr_value_.push_back(c);
        }
        break;
      }

      case State::UnquotedValue: {
        if (at_end()) {
          state_ = State::Data;
          return finish(eof_token());
        }
        const char c = take();
        if (is_html_space(c)) {
          finish_attr_value();
          state_ = State::BeforeAttributeName;
        } else if (c == '&') {
          run_char_ref(true, attr_value_);
        } else if (c == '>') {
          finish_attr_value();
          emit_current_tag();
          state_ = State::Data;
          return finish(std::move(tag_));
        } else if (c == 0) {
          if (attr_value_.size() < kMaxTextLength) emit_cp(0xFFFD);
        } else {
          if (attr_value_.size() < kMaxTextLength) attr_value_.push_back(c);
        }
        break;
      }

      case State::AfterAttributeValueQuoted: {
        if (at_end()) {
          state_ = State::Data;
          return finish(eof_token());
        }
        const char c = take();
        if (is_html_space(c)) {
          state_ = State::BeforeAttributeName;
        } else if (c == '/') {
          state_ = State::SelfClosingStartTag;
        } else if (c == '>') {
          emit_current_tag();
          state_ = State::Data;
          return finish(std::move(tag_));
        } else {
          pos_--;
          state_ = State::BeforeAttributeName;
        }
        break;
      }

      case State::SelfClosingStartTag: {
        if (at_end()) {
          state_ = State::Data;
          return finish(eof_token());
        }
        const char c = take();
        if (c == '>') {
          emit_current_tag();
          tag_.self_closing = true;
          state_ = State::Data;
          return finish(std::move(tag_));
        }
        if (attr_active_) finish_attr_value();
        pos_--;
        state_ = State::BeforeAttributeName;
        break;
      }

      case State::BogusComment: {
        if (at_end()) {
          state_ = State::Data;
          Token t;
          t.type = TokenType::Comment;
          t.data = std::move(comment_);
          comment_.clear();
          queued_ = eof_token();
          return finish(std::move(t));
        }
        const char c = take();
        if (c == '>') {
          Token t;
          t.type = TokenType::Comment;
          t.data = std::move(comment_);
          comment_.clear();
          state_ = State::Data;
          return finish(std::move(t));
        }
        if (c == 0) {
          comment_.append("\xEF\xBF\xBD");
        } else {
          comment_.push_back(c);
        }
        break;
      }

      case State::MarkupDeclarationOpen: {
        if (input_.compare(pos_, 2, "--") == 0) {
          pos_ += 2;
          comment_.clear();
          state_ = State::CommentStart;
        } else if (starts_with_ci("doctype")) {
          pos_ += 7;
          tag_ = Token{};
          tag_.type = TokenType::Doctype;
          doctype_name_.clear();
          doctype_public_.clear();
          doctype_system_.clear();
          state_ = State::Doctype;
        } else if (allow_cdata_ && input_.compare(pos_, 7, "[CDATA[") == 0) {
          pos_ += 7;
          state_ = State::CdataSection;
        } else {
          comment_.clear();
          state_ = State::BogusComment;
        }
        break;
      }

      case State::CdataSection: {
        if (at_end()) {
          state_ = State::Data;
          return finish(eof_token());
        }
        if (input_.compare(pos_, 3, "]]>") == 0) {
          pos_ += 3;
          state_ = State::Data;
          break;
        }
        const char c = take();
        if (c == 0) {
          emit_cp(0xFFFD);
        } else {
          emit_char(c);
        }
        break;
      }

      case State::CommentStart: {
        if (at_end()) {
          state_ = State::Data;
          Token t;
          t.type = TokenType::Comment;
          t.data = std::move(comment_);
          comment_.clear();
          queued_ = eof_token();
          return finish(std::move(t));
        }
        const char c = take();
        if (c == '-') {
          state_ = State::CommentStartDash;
        } else if (c == '>') {
          state_ = State::Data;
          Token t;
          t.type = TokenType::Comment;
          t.data = std::move(comment_);
          comment_.clear();
          return finish(std::move(t));
        } else {
          pos_--;
          state_ = State::Comment;
        }
        break;
      }

      case State::CommentStartDash: {
        if (at_end()) {
          state_ = State::Data;
          Token t;
          t.type = TokenType::Comment;
          t.data = std::move(comment_);
          comment_.clear();
          queued_ = eof_token();
          return finish(std::move(t));
        }
        const char c = take();
        if (c == '-') {
          state_ = State::CommentEnd;
        } else if (c == '>') {
          state_ = State::Data;
          Token t;
          t.type = TokenType::Comment;
          t.data = std::move(comment_);
          comment_.clear();
          return finish(std::move(t));
        } else {
          comment_.push_back('-');
          pos_--;
          state_ = State::Comment;
        }
        break;
      }

      case State::Comment: {
        if (at_end()) {
          state_ = State::Data;
          Token t;
          t.type = TokenType::Comment;
          t.data = std::move(comment_);
          comment_.clear();
          queued_ = eof_token();
          return finish(std::move(t));
        }
        const char c = take();
        if (c == '<') {
          comment_.push_back('<');
        } else if (c == '-') {
          state_ = State::CommentEndDash;
        } else if (c == 0) {
          comment_.append("\xEF\xBF\xBD");
        } else {
          comment_.push_back(c);
        }
        break;
      }

      case State::CommentEndDash: {
        if (at_end()) {
          state_ = State::Data;
          Token t;
          t.type = TokenType::Comment;
          t.data = std::move(comment_);
          comment_.clear();
          queued_ = eof_token();
          return finish(std::move(t));
        }
        const char c = take();
        if (c == '-') {
          state_ = State::CommentEnd;
        } else {
          comment_.push_back('-');
          pos_--;
          state_ = State::Comment;
        }
        break;
      }

      case State::CommentEnd: {
        if (at_end()) {
          state_ = State::Data;
          Token t;
          t.type = TokenType::Comment;
          t.data = std::move(comment_);
          comment_.clear();
          queued_ = eof_token();
          return finish(std::move(t));
        }
        const char c = take();
        if (c == '>') {
          state_ = State::Data;
          Token t;
          t.type = TokenType::Comment;
          t.data = std::move(comment_);
          comment_.clear();
          return finish(std::move(t));
        }
        if (c == '!') {
          state_ = State::CommentEndBang;
        } else if (c == '-') {
          comment_.push_back('-');
        } else {
          comment_.append("--");
          pos_--;
          state_ = State::Comment;
        }
        break;
      }

      case State::CommentEndBang: {
        if (at_end()) {
          state_ = State::Data;
          Token t;
          t.type = TokenType::Comment;
          t.data = std::move(comment_);
          comment_.clear();
          queued_ = eof_token();
          return finish(std::move(t));
        }
        const char c = take();
        if (c == '-') {
          comment_.append("--!");
          state_ = State::CommentEndDash;
        } else if (c == '>') {
          state_ = State::Data;
          Token t;
          t.type = TokenType::Comment;
          t.data = std::move(comment_);
          comment_.clear();
          return finish(std::move(t));
        } else {
          comment_.append("--!");
          pos_--;
          state_ = State::Comment;
        }
        break;
      }

      case State::Doctype: {
        if (at_end()) {
          tag_.force_quirks = true;
          state_ = State::Data;
          queued_ = eof_token();
          return finish(std::move(tag_));
        }
        const char c = take();
        if (is_html_space(c)) {
          state_ = State::BeforeDoctypeName;
        } else if (c == '>') {
          tag_.force_quirks = true;
          state_ = State::Data;
          return finish(std::move(tag_));
        } else {
          pos_--;
          state_ = State::BeforeDoctypeName;
        }
        break;
      }

      case State::BeforeDoctypeName: {
        if (at_end()) {
          tag_.force_quirks = true;
          state_ = State::Data;
          queued_ = eof_token();
          return finish(std::move(tag_));
        }
        const char c = take();
        if (is_html_space(c)) break;
        if (c == '>') {
          tag_.force_quirks = true;
          state_ = State::Data;
          return finish(std::move(tag_));
        }
        if (c == 0) {
          doctype_name_.append("\xEF\xBF\xBD");
        } else {
          doctype_name_.push_back(ascii_lower(c));
        }
        state_ = State::DoctypeName;
        break;
      }

      case State::DoctypeName: {
        if (at_end()) {
          tag_.force_quirks = true;
          state_ = State::Data;
          queued_ = eof_token();
          tag_.name = doctype_name_;
          return finish(std::move(tag_));
        }
        const char c = take();
        if (is_html_space(c)) {
          state_ = State::AfterDoctypeName;
        } else if (c == '>') {
          tag_.name = doctype_name_;
          state_ = State::Data;
          return finish(std::move(tag_));
        } else if (c == 0) {
          doctype_name_.append("\xEF\xBF\xBD");
        } else {
          doctype_name_.push_back(ascii_lower(c));
        }
        break;
      }

      case State::AfterDoctypeName: {
        if (at_end()) {
          tag_.name = doctype_name_;
          tag_.force_quirks = true;
          state_ = State::Data;
          queued_ = eof_token();
          return finish(std::move(tag_));
        }
        const char c = take();
        if (is_html_space(c)) break;
        if (c == '>') {
          tag_.name = doctype_name_;
          state_ = State::Data;
          return finish(std::move(tag_));
        }
        pos_--;
        if (starts_with_ci("public")) {
          pos_ += 6;
          state_ = State::AfterDoctypeNameWord;
          doctype_public_.clear();
          doctype_system_.clear();
          // Reuse temp_tag_ to remember whether PUBLIC or SYSTEM was seen.
          temp_tag_ = "public";
        } else if (starts_with_ci("system")) {
          pos_ += 6;
          state_ = State::BeforeDoctypeSystemId;
          doctype_public_.clear();
          doctype_system_.clear();
        } else {
          tag_.name = doctype_name_;
          tag_.force_quirks = true;
          state_ = State::BogusDoctype;
        }
        break;
      }

      case State::AfterDoctypeNameWord: {
        // After the PUBLIC keyword: whitespace then the public identifier.
        if (at_end()) {
          tag_.name = doctype_name_;
          tag_.force_quirks = true;
          state_ = State::Data;
          queued_ = eof_token();
          return finish(std::move(tag_));
        }
        const char c = take();
        if (is_html_space(c)) {
          state_ = State::BeforeDoctypePublicId;
        } else if (c == '"') {
          tag_.has_public_id = true;
          state_ = State::DoubleQuotedPublicId;
        } else if (c == '\'') {
          tag_.has_public_id = true;
          state_ = State::SingleQuotedPublicId;
        } else if (c == '>') {
          tag_.name = doctype_name_;
          tag_.force_quirks = true;
          state_ = State::Data;
          return finish(std::move(tag_));
        } else {
          tag_.name = doctype_name_;
          tag_.force_quirks = true;
          state_ = State::BogusDoctype;
        }
        break;
      }

      case State::BeforeDoctypePublicId: {
        if (at_end()) {
          tag_.name = doctype_name_;
          tag_.force_quirks = true;
          state_ = State::Data;
          queued_ = eof_token();
          return finish(std::move(tag_));
        }
        const char c = take();
        if (is_html_space(c)) break;
        if (c == '"') {
          tag_.has_public_id = true;
          state_ = State::DoubleQuotedPublicId;
        } else if (c == '\'') {
          tag_.has_public_id = true;
          state_ = State::SingleQuotedPublicId;
        } else if (c == '>') {
          tag_.name = doctype_name_;
          tag_.force_quirks = true;
          state_ = State::Data;
          return finish(std::move(tag_));
        } else {
          tag_.name = doctype_name_;
          tag_.force_quirks = true;
          state_ = State::BogusDoctype;
        }
        break;
      }

      case State::DoubleQuotedPublicId:
      case State::SingleQuotedPublicId: {
        const char quote = state_ == State::DoubleQuotedPublicId ? '"' : '\'';
        if (at_end()) {
          tag_.name = doctype_name_;
          tag_.public_id = doctype_public_;
          tag_.force_quirks = true;
          state_ = State::Data;
          queued_ = eof_token();
          return finish(std::move(tag_));
        }
        const char c = take();
        if (c == quote) {
          state_ = State::AfterDoctypePublicId;
        } else if (c == 0) {
          doctype_public_.append("\xEF\xBF\xBD");
        } else if (c == '>') {
          tag_.name = doctype_name_;
          tag_.public_id = doctype_public_;
          tag_.force_quirks = true;
          state_ = State::Data;
          return finish(std::move(tag_));
        } else {
          doctype_public_.push_back(c);
        }
        break;
      }

      case State::AfterDoctypePublicId: {
        if (at_end()) {
          tag_.name = doctype_name_;
          tag_.public_id = doctype_public_;
          tag_.force_quirks = true;
          state_ = State::Data;
          queued_ = eof_token();
          return finish(std::move(tag_));
        }
        const char c = take();
        if (is_html_space(c)) {
          state_ = State::BetweenDoctypeIds;
        } else if (c == '>') {
          tag_.name = doctype_name_;
          tag_.public_id = doctype_public_;
          state_ = State::Data;
          return finish(std::move(tag_));
        } else if (c == '"') {
          tag_.has_system_id = true;
          state_ = State::DoubleQuotedSystemId;
        } else if (c == '\'') {
          tag_.has_system_id = true;
          state_ = State::SingleQuotedSystemId;
        } else {
          tag_.name = doctype_name_;
          tag_.public_id = doctype_public_;
          tag_.force_quirks = true;
          state_ = State::BogusDoctype;
        }
        break;
      }

      case State::BetweenDoctypeIds: {
        if (at_end()) {
          tag_.name = doctype_name_;
          tag_.public_id = doctype_public_;
          tag_.force_quirks = true;
          state_ = State::Data;
          queued_ = eof_token();
          return finish(std::move(tag_));
        }
        const char c = take();
        if (is_html_space(c)) break;
        if (c == '>') {
          tag_.name = doctype_name_;
          tag_.public_id = doctype_public_;
          state_ = State::Data;
          return finish(std::move(tag_));
        }
        if (c == '"') {
          tag_.has_system_id = true;
          state_ = State::DoubleQuotedSystemId;
        } else if (c == '\'') {
          tag_.has_system_id = true;
          state_ = State::SingleQuotedSystemId;
        } else {
          tag_.name = doctype_name_;
          tag_.public_id = doctype_public_;
          tag_.force_quirks = true;
          state_ = State::BogusDoctype;
        }
        break;
      }

      case State::BeforeDoctypeSystemId: {
        if (at_end()) {
          tag_.name = doctype_name_;
          tag_.force_quirks = true;
          state_ = State::Data;
          queued_ = eof_token();
          return finish(std::move(tag_));
        }
        const char c = take();
        if (is_html_space(c)) break;
        if (c == '"') {
          tag_.has_system_id = true;
          state_ = State::DoubleQuotedSystemId;
        } else if (c == '\'') {
          tag_.has_system_id = true;
          state_ = State::SingleQuotedSystemId;
        } else if (c == '>') {
          tag_.name = doctype_name_;
          tag_.force_quirks = true;
          state_ = State::Data;
          return finish(std::move(tag_));
        } else {
          tag_.name = doctype_name_;
          tag_.force_quirks = true;
          state_ = State::BogusDoctype;
        }
        break;
      }

      case State::DoubleQuotedSystemId:
      case State::SingleQuotedSystemId: {
        const char quote = state_ == State::DoubleQuotedSystemId ? '"' : '\'';
        if (at_end()) {
          tag_.name = doctype_name_;
          tag_.public_id = doctype_public_;
          tag_.system_id = doctype_system_;
          tag_.force_quirks = true;
          state_ = State::Data;
          queued_ = eof_token();
          return finish(std::move(tag_));
        }
        const char c = take();
        if (c == quote) {
          state_ = State::AfterDoctypeSystemId;
        } else if (c == 0) {
          doctype_system_.append("\xEF\xBF\xBD");
        } else if (c == '>') {
          tag_.name = doctype_name_;
          tag_.public_id = doctype_public_;
          tag_.system_id = doctype_system_;
          tag_.force_quirks = true;
          state_ = State::Data;
          return finish(std::move(tag_));
        } else {
          doctype_system_.push_back(c);
        }
        break;
      }

      case State::AfterDoctypeSystemId: {
        if (at_end()) {
          tag_.name = doctype_name_;
          tag_.public_id = doctype_public_;
          tag_.system_id = doctype_system_;
          tag_.force_quirks = true;
          state_ = State::Data;
          queued_ = eof_token();
          return finish(std::move(tag_));
        }
        const char c = take();
        if (is_html_space(c)) break;
        if (c == '>') {
          tag_.name = doctype_name_;
          tag_.public_id = doctype_public_;
          tag_.system_id = doctype_system_;
          state_ = State::Data;
          return finish(std::move(tag_));
        }
        tag_.name = doctype_name_;
        tag_.public_id = doctype_public_;
        tag_.system_id = doctype_system_;
        tag_.force_quirks = true;
        state_ = State::BogusDoctype;
        break;
      }

      case State::BogusDoctype: {
        if (at_end()) {
          tag_.name = doctype_name_;
          tag_.public_id = doctype_public_;
          tag_.system_id = doctype_system_;
          state_ = State::Data;
          queued_ = eof_token();
          return finish(std::move(tag_));
        }
        const char c = take();
        if (c == '>') {
          tag_.name = doctype_name_;
          tag_.public_id = doctype_public_;
          tag_.system_id = doctype_system_;
          state_ = State::Data;
          return finish(std::move(tag_));
        }
        break;
      }

      // ---- RCDATA / RAWTEXT / script data end-tag scanning -----------------
      // The end tag is only a real end tag when it is followed by whitespace,
      // '/' or '>'; otherwise the consumed "<", "/" and name go out as text.

      case State::RcdataLessThan: {
        if (!at_end() && peek() == '/') {
          take();
          temp_tag_.clear();
          temp_raw_.clear();
          state_ = State::RcdataEndTagOpen;
        } else {
          emit_char('<');
          state_ = State::Rcdata;
        }
        break;
      }

      case State::RcdataEndTagOpen: {
        if (!at_end() && is_ascii_alpha(peek())) {
          temp_tag_.clear();
          temp_raw_.clear();
          state_ = State::RcdataEndTagName;
        } else {
          emit_str("</");
          state_ = State::Rcdata;
        }
        break;
      }

      case State::RcdataEndTagName: {
        if (at_end()) {
          emit_str("</");
          emit_str(temp_raw_);
          state_ = State::Rcdata;
          break;
        }
        const char c = peek();
        if (is_ascii_alpha(c) && temp_tag_.size() < kMaxNameLength) {
          take();
          temp_tag_.push_back(ascii_lower(c));
          temp_raw_.push_back(c);
        } else if (!end_tag_.empty() && temp_tag_ == end_tag_ && (is_html_space(c) || c == '/' || c == '>')) {
          // Real end tag: reset tag state and hand over to the tag states.
          tag_ = Token{};
          tag_is_end_ = true;
          tag_.name = temp_tag_;
          if (is_html_space(c)) {
            take();
            state_ = State::BeforeAttributeName;
          } else if (c == '/') {
            take();
            state_ = State::SelfClosingStartTag;
          } else {
            take();
            emit_current_tag();
            state_ = State::Data;
            return finish(std::move(tag_));
          }
        } else if (is_ascii_alnum(c)) {
          // Part of the name: consume it even though the tag does not match.
          take();
          if (temp_tag_.size() < kMaxNameLength) {
            temp_tag_.push_back(ascii_lower(c));
            temp_raw_.push_back(c);
          }
        } else {
          // Does not match: emit the characters consumed so far as text.
          emit_str("</");
          emit_str(temp_raw_);
          state_ = State::Rcdata;
        }
        break;
      }

      case State::RawtextLessThan: {
        if (!at_end() && peek() == '/') {
          take();
          temp_tag_.clear();
          temp_raw_.clear();
          state_ = State::RawtextEndTagOpen;
        } else {
          emit_char('<');
          state_ = State::Rawtext;
        }
        break;
      }

      case State::RawtextEndTagOpen: {
        if (!at_end() && is_ascii_alpha(peek())) {
          temp_tag_.clear();
          temp_raw_.clear();
          state_ = State::RawtextEndTagName;
        } else {
          emit_str("</");
          state_ = State::Rawtext;
        }
        break;
      }

      case State::RawtextEndTagName: {
        if (at_end()) {
          emit_str("</");
          emit_str(temp_raw_);
          state_ = State::Rawtext;
          break;
        }
        const char c = peek();
        if (is_ascii_alpha(c) && temp_tag_.size() < kMaxNameLength) {
          take();
          temp_tag_.push_back(ascii_lower(c));
          temp_raw_.push_back(c);
        } else if (!end_tag_.empty() && temp_tag_ == end_tag_ && (is_html_space(c) || c == '/' || c == '>')) {
          tag_ = Token{};
          tag_is_end_ = true;
          tag_.name = temp_tag_;
          if (is_html_space(c)) {
            take();
            state_ = State::BeforeAttributeName;
          } else if (c == '/') {
            take();
            state_ = State::SelfClosingStartTag;
          } else {
            take();
            emit_current_tag();
            state_ = State::Data;
            return finish(std::move(tag_));
          }
        } else if (is_ascii_alnum(c)) {
          take();
          if (temp_tag_.size() < kMaxNameLength) {
            temp_tag_.push_back(ascii_lower(c));
            temp_raw_.push_back(c);
          }
        } else {
          emit_str("</");
          emit_str(temp_raw_);
          state_ = State::Rawtext;
        }
        break;
      }

      case State::ScriptDataLessThan: {
        if (!at_end() && peek() == '/') {
          take();
          temp_tag_.clear();
          temp_raw_.clear();
          state_ = State::ScriptDataEndTagOpen;
        } else if (!at_end() && peek() == '!') {
          take();
          emit_str("<!");
          state_ = State::ScriptDataEscapeStart;
        } else {
          emit_char('<');
          state_ = State::ScriptData;
        }
        break;
      }

      case State::ScriptDataEndTagOpen: {
        if (!at_end() && is_ascii_alpha(peek())) {
          temp_tag_.clear();
          temp_raw_.clear();
          state_ = State::ScriptDataEndTagName;
        } else {
          emit_str("</");
          state_ = State::ScriptData;
        }
        break;
      }

      case State::ScriptDataEndTagName: {
        if (at_end()) {
          emit_str("</");
          emit_str(temp_raw_);
          state_ = State::ScriptData;
          break;
        }
        const char c = peek();
        if (is_ascii_alpha(c) && temp_tag_.size() < kMaxNameLength) {
          take();
          temp_tag_.push_back(ascii_lower(c));
          temp_raw_.push_back(c);
        } else if (!end_tag_.empty() && temp_tag_ == end_tag_ && (is_html_space(c) || c == '/' || c == '>')) {
          tag_ = Token{};
          tag_is_end_ = true;
          tag_.name = temp_tag_;
          if (is_html_space(c)) {
            take();
            state_ = State::BeforeAttributeName;
          } else if (c == '/') {
            take();
            state_ = State::SelfClosingStartTag;
          } else {
            take();
            emit_current_tag();
            state_ = State::Data;
            return finish(std::move(tag_));
          }
        } else if (is_ascii_alnum(c)) {
          take();
          if (temp_tag_.size() < kMaxNameLength) {
            temp_tag_.push_back(ascii_lower(c));
            temp_raw_.push_back(c);
          }
        } else {
          emit_str("</");
          emit_str(temp_raw_);
          state_ = State::ScriptData;
        }
        break;
      }

      // Script data escaped / double-escaped states are carried through so
      // that "<!-- <script> ... </script> -->" inside a script does not end
      // the element early.
      case State::ScriptDataEscapeStart: {
        if (!at_end() && peek() == '-') {
          take();
          emit_char('-');
          state_ = State::ScriptDataEscapeStartDash;
        } else {
          state_ = State::ScriptData;
        }
        break;
      }

      case State::ScriptDataEscapeStartDash: {
        if (!at_end() && peek() == '-') {
          take();
          emit_char('-');
          state_ = State::ScriptDataEscapedDashDash;
        } else {
          state_ = State::ScriptData;
        }
        break;
      }

      case State::ScriptDataEscaped: {
        if (at_end()) {
          state_ = State::Data;
          return finish(eof_token());
        }
        const char c = take();
        if (c == '-') {
          emit_char('-');
          state_ = State::ScriptDataEscapedDash;
        } else if (c == '<') {
          state_ = State::ScriptDataEscapedLessThan;
        } else if (c == 0) {
          emit_cp(0xFFFD);
        } else {
          emit_char(c);
        }
        break;
      }

      case State::ScriptDataEscapedDash: {
        if (at_end()) {
          state_ = State::Data;
          return finish(eof_token());
        }
        const char c = take();
        if (c == '-') {
          emit_char('-');
          state_ = State::ScriptDataEscapedDashDash;
        } else if (c == '<') {
          state_ = State::ScriptDataEscapedLessThan;
        } else if (c == 0) {
          emit_cp(0xFFFD);
          state_ = State::ScriptDataEscaped;
        } else {
          emit_char(c);
          state_ = State::ScriptDataEscaped;
        }
        break;
      }

      case State::ScriptDataEscapedDashDash: {
        if (at_end()) {
          state_ = State::Data;
          return finish(eof_token());
        }
        const char c = take();
        if (c == '-') {
          emit_char('-');
        } else if (c == '<') {
          state_ = State::ScriptDataEscapedLessThan;
        } else if (c == '>') {
          emit_char('>');
          state_ = State::ScriptData;
        } else if (c == 0) {
          emit_cp(0xFFFD);
          state_ = State::ScriptDataEscaped;
        } else {
          emit_char(c);
          state_ = State::ScriptDataEscaped;
        }
        break;
      }

      case State::ScriptDataEscapedLessThan: {
        if (!at_end() && peek() == '/') {
          take();
          temp_tag_.clear();
          temp_raw_.clear();
          state_ = State::ScriptDataEscapedEndTagOpen;
        } else if (!at_end() && is_ascii_alpha(peek())) {
          const char c = take();
          temp_buf_.clear();
          temp_buf_.push_back(ascii_lower(c));
          emit_char('<');
          emit_char(c);
          state_ = State::ScriptDataDoubleEscapeStart;
        } else {
          emit_char('<');
          state_ = State::ScriptDataEscaped;
        }
        break;
      }

      case State::ScriptDataEscapedEndTagOpen: {
        if (!at_end() && is_ascii_alpha(peek())) {
          temp_tag_.clear();
          temp_raw_.clear();
          state_ = State::ScriptDataEscapedEndTagName;
        } else {
          emit_str("</");
          state_ = State::ScriptDataEscaped;
        }
        break;
      }

      case State::ScriptDataEscapedEndTagName: {
        if (at_end()) {
          emit_str("</");
          emit_str(temp_raw_);
          state_ = State::ScriptDataEscaped;
          break;
        }
        const char c = peek();
        if (is_ascii_alpha(c) && temp_tag_.size() < kMaxNameLength) {
          take();
          temp_tag_.push_back(ascii_lower(c));
          temp_raw_.push_back(c);
        } else if (!end_tag_.empty() && temp_tag_ == end_tag_ && (is_html_space(c) || c == '/' || c == '>')) {
          tag_ = Token{};
          tag_is_end_ = true;
          tag_.name = temp_tag_;
          if (is_html_space(c)) {
            take();
            state_ = State::BeforeAttributeName;
          } else if (c == '/') {
            take();
            state_ = State::SelfClosingStartTag;
          } else {
            take();
            emit_current_tag();
            state_ = State::Data;
            return finish(std::move(tag_));
          }
        } else if (is_ascii_alnum(c)) {
          take();
          if (temp_tag_.size() < kMaxNameLength) {
            temp_tag_.push_back(ascii_lower(c));
            temp_raw_.push_back(c);
          }
        } else {
          emit_str("</");
          emit_str(temp_raw_);
          state_ = State::ScriptDataEscaped;
        }
        break;
      }

      case State::ScriptDataDoubleEscapeStart: {
        if (at_end() || is_html_space(peek()) || peek() == '/' || peek() == '>') {
          if (!at_end()) {
            emit_char(take());
          }
          state_ = temp_buf_ == "script" ? State::ScriptDataDoubleEscaped : State::ScriptDataEscaped;
        } else if (is_ascii_alpha(peek())) {
          const char c = take();
          temp_buf_.push_back(ascii_lower(c));
          emit_char(c);
        } else {
          state_ = State::ScriptDataEscaped;
        }
        break;
      }

      case State::ScriptDataDoubleEscaped: {
        if (at_end()) {
          state_ = State::Data;
          return finish(eof_token());
        }
        const char c = take();
        if (c == '-') {
          emit_char('-');
          state_ = State::ScriptDataDoubleEscapedDash;
        } else if (c == '<') {
          emit_char('<');
          state_ = State::ScriptDataDoubleEscapedLessThan;
        } else if (c == 0) {
          emit_cp(0xFFFD);
        } else {
          emit_char(c);
        }
        break;
      }

      case State::ScriptDataDoubleEscapedDash: {
        if (at_end()) {
          state_ = State::Data;
          return finish(eof_token());
        }
        const char c = take();
        if (c == '-') {
          emit_char('-');
          state_ = State::ScriptDataDoubleEscapedDashDash;
        } else if (c == '<') {
          emit_char('<');
          state_ = State::ScriptDataDoubleEscapedLessThan;
        } else if (c == 0) {
          emit_cp(0xFFFD);
          state_ = State::ScriptDataDoubleEscaped;
        } else {
          emit_char(c);
          state_ = State::ScriptDataDoubleEscaped;
        }
        break;
      }

      case State::ScriptDataDoubleEscapedDashDash: {
        if (at_end()) {
          state_ = State::Data;
          return finish(eof_token());
        }
        const char c = take();
        if (c == '-') {
          emit_char('-');
        } else if (c == '<') {
          emit_char('<');
          state_ = State::ScriptDataDoubleEscapedLessThan;
        } else if (c == '>') {
          emit_char('>');
          state_ = State::ScriptData;
        } else if (c == 0) {
          emit_cp(0xFFFD);
          state_ = State::ScriptDataDoubleEscaped;
        } else {
          emit_char(c);
          state_ = State::ScriptDataDoubleEscaped;
        }
        break;
      }

      case State::ScriptDataDoubleEscapedLessThan: {
        if (!at_end() && peek() == '/') {
          take();
          emit_char('/');
          temp_buf_.clear();
          state_ = State::ScriptDataDoubleEscapeEnd;
        } else {
          state_ = State::ScriptDataDoubleEscaped;
        }
        break;
      }

      case State::ScriptDataDoubleEscapeEnd: {
        if (at_end() || is_html_space(peek()) || peek() == '/' || peek() == '>') {
          if (!at_end()) {
            emit_char(take());
          }
          state_ = temp_buf_ == "script" ? State::ScriptDataEscaped : State::ScriptDataDoubleEscaped;
        } else if (is_ascii_alpha(peek())) {
          const char c = take();
          temp_buf_.push_back(ascii_lower(c));
          emit_char(c);
        } else {
          state_ = State::ScriptDataDoubleEscaped;
        }
        break;
      }
    }
  }
}

}  // namespace btui::html
