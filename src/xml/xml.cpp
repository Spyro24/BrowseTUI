#include "xml/xml.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace btui::xml {

namespace {

bool is_ws(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

bool name_char(char c) {
  const unsigned char u = static_cast<unsigned char>(c);
  if (u >= 0x80) return true;
  if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '/' || c == '>' || c == '<' || c == '=' ||
      c == '"' || c == '\'' || c == '!' || c == '?') {
    return false;
  }
  return true;
}

void append_utf8(std::string& out, uint32_t cp) {
  if (cp == 0 || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) cp = 0xFFFD;
  if (cp < 0x80) {
    out.push_back(static_cast<char>(cp));
  } else if (cp < 0x800) {
    out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else if (cp < 0x10000) {
    out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else {
    out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  }
}

std::string decode_entities(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  size_t i = 0;
  while (i < s.size()) {
    if (s[i] != '&') {
      out.push_back(s[i++]);
      continue;
    }
    const size_t semi = s.find(';', i + 1);
    if (semi == std::string_view::npos || semi - i > 16) {
      out.push_back(s[i++]);
      continue;
    }
    const std::string_view ent = s.substr(i + 1, semi - i - 1);
    bool ok = true;
    if (ent == "lt") out.push_back('<');
    else if (ent == "gt") out.push_back('>');
    else if (ent == "amp") out.push_back('&');
    else if (ent == "quot") out.push_back('"');
    else if (ent == "apos") out.push_back('\'');
    else if (!ent.empty() && ent[0] == '#') {
      uint32_t cp = 0;
      bool hex = ent.size() > 1 && (ent[1] == 'x' || ent[1] == 'X');
      size_t k = hex ? 2 : 1;
      if (k >= ent.size()) ok = false;
      for (; ok && k < ent.size(); ++k) {
        const char c = ent[k];
        uint32_t d = 0;
        if (c >= '0' && c <= '9') d = static_cast<uint32_t>(c - '0');
        else if (hex && c >= 'a' && c <= 'f') d = static_cast<uint32_t>(c - 'a' + 10);
        else if (hex && c >= 'A' && c <= 'F') d = static_cast<uint32_t>(c - 'A' + 10);
        else { ok = false; break; }
        cp = cp * (hex ? 16u : 10u) + d;
        if (cp > 0x10FFFF) { ok = false; break; }
      }
      if (ok) append_utf8(out, cp);
    } else {
      ok = false;
    }
    if (ok) {
      i = semi + 1;
    } else {
      out.push_back(s[i++]);
    }
  }
  return out;
}

struct QName {
  std::string prefix;
  std::string local;
};

QName split_qname(std::string_view q) {
  const size_t colon = q.find(':');
  if (colon == std::string_view::npos) return {"", std::string(q)};
  return {std::string(q.substr(0, colon)), std::string(q.substr(colon + 1))};
}

struct RawAttr {
  std::string qname;
  std::string value;
};

class Parser {
 public:
  explicit Parser(std::string_view src) : s_(src) {}

  Document run() {
    Document doc;
    if (s_.size() >= 3 && static_cast<unsigned char>(s_[0]) == 0xEF && static_cast<unsigned char>(s_[1]) == 0xBB &&
        static_cast<unsigned char>(s_[2]) == 0xBF) {
      pos_ = 3;
    }
    std::unordered_map<std::string, std::string> ns;
    ns["xml"] = "http://www.w3.org/XML/1998/namespace";
    skip_misc();
    while (pos_ < s_.size()) {
      if (s_[pos_] == '<' && pos_ + 1 < s_.size() && s_[pos_ + 1] != '/' && s_[pos_ + 1] != '!' && s_[pos_ + 1] != '?') {
        auto root = parse_element(ns, 0);
        if (root != nullptr && doc.root == nullptr) doc.root = std::move(root);
        if (doc.root != nullptr) break;
      }
      skip_misc();
      if (doc.root != nullptr) break;
      ++pos_;
    }
    return doc;
  }

 private:
  void skip_ws() {
    while (pos_ < s_.size() && is_ws(s_[pos_])) ++pos_;
  }

  void skip_comment() {
    if (s_.compare(pos_, 4, "<!--") == 0) {
      const size_t e = s_.find("-->", pos_ + 4);
      pos_ = e == std::string_view::npos ? s_.size() : e + 3;
    }
  }

  void skip_pi() {
    if (s_.compare(pos_, 2, "<?") == 0) {
      const size_t e = s_.find("?>", pos_ + 2);
      pos_ = e == std::string_view::npos ? s_.size() : e + 2;
    }
  }

  void skip_doctype() {
    // pos_ points at "<!"; skip to the matching ">" outside quotes and [...].
    ++pos_;
    int bracket = 0;
    char quote = 0;
    while (pos_ < s_.size()) {
      const char c = s_[pos_++];
      if (quote != 0) {
        if (c == quote) quote = 0;
      } else if (c == '"' || c == '\'') {
        quote = c;
      } else if (c == '[') {
        ++bracket;
      } else if (c == ']') {
        if (bracket > 0) --bracket;
      } else if (c == '>' && bracket == 0) {
        return;
      }
    }
  }

  void skip_misc() {
    for (;;) {
      skip_ws();
      if (s_.compare(pos_, 4, "<!--") == 0) {
        skip_comment();
      } else if (s_.compare(pos_, 2, "<?") == 0) {
        skip_pi();
      } else if (s_.compare(pos_, 9, "<!DOCTYPE") == 0 || s_.compare(pos_, 9, "<!doctype") == 0) {
        skip_doctype();
      } else {
        return;
      }
    }
  }

  std::string parse_name() {
    const size_t start = pos_;
    while (pos_ < s_.size() && name_char(s_[pos_])) ++pos_;
    return std::string(s_.substr(start, pos_ - start));
  }

  std::string parse_attr_value() {
    skip_ws();
    if (pos_ >= s_.size()) return {};
    const char q = s_[pos_];
    if (q != '"' && q != '\'') {
      const size_t start = pos_;
      while (pos_ < s_.size() && !is_ws(s_[pos_]) && s_[pos_] != '>' && s_[pos_] != '/') ++pos_;
      return decode_entities(s_.substr(start, pos_ - start));
    }
    ++pos_;
    const size_t start = pos_;
    while (pos_ < s_.size() && s_[pos_] != q) ++pos_;
    const std::string_view raw = s_.substr(start, pos_ - start);
    if (pos_ < s_.size()) ++pos_;
    return decode_entities(raw);
  }

  std::unique_ptr<Node> parse_element(const std::unordered_map<std::string, std::string>& parent_ns, int depth) {
    if (depth > 256 || pos_ >= s_.size() || s_[pos_] != '<') return nullptr;
    ++pos_;
    const std::string qname = parse_name();
    if (qname.empty()) return nullptr;
    std::vector<RawAttr> raw_attrs;
    bool self_closing = false;
    while (pos_ < s_.size()) {
      skip_ws();
      if (pos_ >= s_.size()) break;
      if (s_[pos_] == '>') {
        ++pos_;
        break;
      }
      if (s_[pos_] == '/') {
        ++pos_;
        if (pos_ < s_.size() && s_[pos_] == '>') {
          ++pos_;
          self_closing = true;
        }
        break;
      }
      std::string an = parse_name();
      if (an.empty()) {
        ++pos_;
        continue;
      }
      skip_ws();
      std::string av;
      if (pos_ < s_.size() && s_[pos_] == '=') {
        ++pos_;
        av = parse_attr_value();
      }
      raw_attrs.push_back(RawAttr{std::move(an), std::move(av)});
    }

    std::unordered_map<std::string, std::string> ns = parent_ns;
    for (const auto& ra : raw_attrs) {
      if (ra.qname == "xmlns") {
        ns[""] = ra.value;
      } else if (ra.qname.rfind("xmlns:", 0) == 0) {
        ns[ra.qname.substr(6)] = ra.value;
      }
    }

    auto el = std::make_unique<Node>(NodeType::Element);
    const QName eq = split_qname(qname);
    el->prefix = eq.prefix;
    el->name = eq.local;
    if (!eq.prefix.empty()) {
      if (const auto it = ns.find(eq.prefix); it != ns.end()) el->ns = it->second;
    } else {
      if (const auto it = ns.find(""); it != ns.end()) el->ns = it->second;
    }

    for (const auto& ra : raw_attrs) {
      if (ra.qname == "xmlns" || ra.qname.rfind("xmlns:", 0) == 0) continue;
      const QName aq = split_qname(ra.qname);
      Attr a;
      a.name = aq.local;
      a.prefix = aq.prefix;
      a.value = ra.value;
      if (!aq.prefix.empty()) {
        if (const auto it = ns.find(aq.prefix); it != ns.end()) a.ns = it->second;
      }
      el->attrs.push_back(std::move(a));
    }

    if (!self_closing) {
      parse_children(el.get(), ns, depth + 1);
    }
    return el;
  }

  void parse_children(Node* el, const std::unordered_map<std::string, std::string>& ns, int depth) {
    while (pos_ < s_.size()) {
      if (s_[pos_] == '<') {
        if (s_.compare(pos_, 4, "<!--") == 0) {
          const size_t start = pos_ + 4;
          const size_t e = s_.find("-->", start);
          if (e == std::string_view::npos) {
            pos_ = s_.size();
            return;
          }
          auto c = std::make_unique<Node>(NodeType::Comment);
          c->text = std::string(s_.substr(start, e - start));
          el->append(std::move(c));
          pos_ = e + 3;
          continue;
        }
        if (s_.compare(pos_, 9, "<![CDATA[") == 0) {
          const size_t start = pos_ + 9;
          const size_t e = s_.find("]]>", start);
          if (e == std::string_view::npos) {
            pos_ = s_.size();
            return;
          }
          auto t = std::make_unique<Node>(NodeType::Text);
          t->text = std::string(s_.substr(start, e - start));
          el->append(std::move(t));
          pos_ = e + 3;
          continue;
        }
        if (s_.compare(pos_, 2, "<?") == 0) {
          const size_t start = pos_ + 2;
          const size_t e = s_.find("?>", start);
          if (e == std::string_view::npos) {
            pos_ = s_.size();
            return;
          }
          std::string_view body = s_.substr(start, e - start);
          const size_t sp = body.find_first_of(" \t\r\n");
          auto pi = std::make_unique<Node>(NodeType::ProcessingInstruction);
          if (sp == std::string_view::npos) {
            pi->name = std::string(body);
          } else {
            pi->name = std::string(body.substr(0, sp));
            size_t ds = sp;
            while (ds < body.size() && is_ws(body[ds])) ++ds;
            pi->text = std::string(body.substr(ds));
          }
          el->append(std::move(pi));
          pos_ = e + 2;
          continue;
        }
        if (s_.compare(pos_, 2, "</") == 0) {
          pos_ += 2;
          const std::string end_name = parse_name();
          const size_t gt = s_.find('>', pos_);
          pos_ = gt == std::string_view::npos ? s_.size() : gt + 1;
          (void)end_name;
          return;
        }
        if (s_.compare(pos_, 2, "<!") == 0) {
          skip_doctype();
          continue;
        }
        const size_t before = pos_;
        auto child = parse_element(ns, depth);
        if (child != nullptr) {
          el->append(std::move(child));
        } else if (pos_ == before) {
          // Refused element (depth limit): consume a character so the loop
          // always makes progress.
          ++pos_;
        }
        continue;
      }
      const size_t start = pos_;
      while (pos_ < s_.size() && s_[pos_] != '<') ++pos_;
      const std::string decoded = decode_entities(s_.substr(start, pos_ - start));
      if (!decoded.empty()) {
        auto t = std::make_unique<Node>(NodeType::Text);
        t->text = decoded;
        el->append(std::move(t));
      }
    }
  }

  std::string_view s_;
  size_t pos_ = 0;
};

}  // namespace

Node::~Node() = default;

const std::string* Node::attr(std::string_view local) const {
  for (const auto& a : attrs) {
    if (a.name == local) return &a.value;
  }
  return nullptr;
}

Node* Node::append(std::unique_ptr<Node> child) {
  if (child == nullptr) return nullptr;
  Node* raw = child.get();
  raw->parent = this;
  if (raw->type == NodeType::Text && !children.empty() && children.back()->type == NodeType::Text) {
    children.back()->text += raw->text;
    return children.back().get();
  }
  children.push_back(std::move(child));
  return raw;
}

Document parse(std::string_view input) {
  Parser p(input);
  return p.run();
}

}  // namespace btui::xml
