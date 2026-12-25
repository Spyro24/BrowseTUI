#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace btui::html {

enum class TokenType { Doctype, StartTag, EndTag, Comment, Character, Eof };

struct Token {
  TokenType type = TokenType::Eof;
  std::string name;      // tag name (ASCII-lowercased) or doctype name
  std::string public_id;  // doctype
  std::string system_id;  // doctype
  bool has_public_id = false;  // doctype: a public identifier was present (even if empty)
  bool has_system_id = false;  // doctype: a system identifier was present (even if empty)
  bool force_quirks = false;
  bool self_closing = false;
  std::vector<std::pair<std::string, std::string>> attrs;
  std::string data;  // character data or comment text
};

// Tokenizer content model, chosen by the tree builder from the tag it just saw.
enum class TextMode { Data, Rcdata, Rawtext, ScriptData, Plaintext };

// WHATWG-style HTML tokenizer: every data / RCDATA / RAWTEXT / script data /
// PLAINTEXT state, tag open/end, attribute states, comments, bogus comments,
// DOCTYPE, CDATA sections and character references.
// Input must already be decoded to UTF-8; CR, CRLF and NUL are normalized here.
class Tokenizer {
 public:
  explicit Tokenizer(std::string input);

  // Next token; consecutive character data is batched into one Character
  // token. Keeps returning Eof once the input is exhausted.
  Token next();

  // Sets how the remaining input is read (data, RCDATA for title/textarea,
  // RAWTEXT for style/xmp/iframe/noembed/noframes, ScriptData for script,
  // Plaintext for plaintext). end_tag is the matching end tag name; empty
  // means the text runs to EOF.
  void set_text_mode(TextMode mode, std::string end_tag = {});

  // When true, "<![CDATA[" opens a CDATA section (foreign content); otherwise
  // it is a bogus comment. The tree builder sets this before each token.
  void set_allow_cdata(bool allow) { allow_cdata_ = allow; }

 private:
  enum class State {
    Data,
    Rcdata,
    Rawtext,
    ScriptData,
    Plaintext,
    TagOpen,
    EndTagOpen,
    TagName,
    BeforeAttributeName,
    AttributeName,
    AfterAttributeName,
    BeforeAttributeValue,
    DoubleQuotedValue,
    SingleQuotedValue,
    UnquotedValue,
    AfterAttributeValueQuoted,
    SelfClosingStartTag,
    BogusComment,
    MarkupDeclarationOpen,
    CdataSection,
    CommentStart,
    CommentStartDash,
    Comment,
    CommentEndDash,
    CommentEnd,
    CommentEndBang,
    Doctype,
    BeforeDoctypeName,
    DoctypeName,
    AfterDoctypeName,
    AfterDoctypeNameWord,
    BeforeDoctypePublicId,
    DoubleQuotedPublicId,
    SingleQuotedPublicId,
    AfterDoctypePublicId,
    BetweenDoctypeIds,
    BeforeDoctypeSystemId,
    DoubleQuotedSystemId,
    SingleQuotedSystemId,
    AfterDoctypeSystemId,
    BogusDoctype,
    // <title> / <textarea> / <style> / ... end-tag scanning:
    RcdataLessThan,
    RcdataEndTagOpen,
    RcdataEndTagName,
    RawtextLessThan,
    RawtextEndTagOpen,
    RawtextEndTagName,
    ScriptDataLessThan,
    ScriptDataEndTagOpen,
    ScriptDataEndTagName,
    ScriptDataEscapeStart,
    ScriptDataEscapeStartDash,
    ScriptDataEscaped,
    ScriptDataEscapedDash,
    ScriptDataEscapedDashDash,
    ScriptDataEscapedLessThan,
    ScriptDataEscapedEndTagOpen,
    ScriptDataEscapedEndTagName,
    ScriptDataDoubleEscapeStart,
    ScriptDataDoubleEscaped,
    ScriptDataDoubleEscapedDash,
    ScriptDataDoubleEscapedDashDash,
    ScriptDataDoubleEscapedLessThan,
    ScriptDataDoubleEscapeEnd,
  };

  Token run();
  bool at_end() const { return pos_ >= input_.size(); }
  char peek(size_t ahead = 0) const { return pos_ + ahead < input_.size() ? input_[pos_ + ahead] : '\0'; }
  bool eof_at(size_t ahead = 0) const { return pos_ + ahead >= input_.size(); }
  char take();
  void reconsume(State s) { state_ = s; }
  bool starts_with_ci(std::string_view what) const;

  void emit_char(char c) { text_.push_back(c); }
  void emit_str(std::string_view s) { text_.append(s); }
  void emit_cp(char32_t cp);
  Token finish(Token t);           // queues/returns t after flushing text
  Token emit_text_or(const Token& t);
  Token eof_token();
  void start_attr();
  void finish_attr_name();
  void finish_attr_value();
  void emit_current_tag();
  bool current_tag_is_end() const { return tag_.type == TokenType::EndTag; }
  bool appropriate_end_tag() const { return !end_tag_.empty() && tag_.name == end_tag_; }
  void run_char_ref(bool in_attribute, std::string& out);

  std::string input_;
  size_t pos_ = 0;
  State state_ = State::Data;
  State return_state_ = State::Data;
  bool allow_cdata_ = false;
  bool eof_returned_ = false;

  TextMode text_mode_ = TextMode::Data;
  std::string end_tag_;            // tag that closes RCDATA/RAWTEXT/script
  std::string temp_tag_;   // ASCII-lowercased temporary tag buffer (raw text end tags)
  std::string temp_raw_;   // original-case characters for the same buffer           // end-tag name being matched
  std::string temp_buf_;           // script double-escape temp buffer
  bool temp_ok_ = false;

  Token tag_;                       // tag being built
  bool tag_is_end_ = false;
  std::string attr_name_;
  std::string attr_value_;
  bool attr_active_ = false;
  bool attr_dropped_ = false;      // duplicate name: value ignored
  std::string comment_;             // comment being built
  std::string doctype_name_;
  std::string doctype_public_;
  std::string doctype_system_;

  std::string text_;                // pending character data
  std::optional<Token> queued_;
};

}  // namespace btui::html
