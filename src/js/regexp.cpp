// Backtracking regular expression engine for the btui JS runtime.
#include "js/internal.hpp"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace btui::js {
namespace {

struct RNode;
using RPtr = std::shared_ptr<RNode>;

struct RNode {
  enum class T {
    Empty,
    Char,
    Any,
    Class,
    Start,
    End,
    WordBoundary,
    NotWordBoundary,
    Concat,
    Alt,
    Group,
    Repeat,
    Backref,
    Lookahead,
    Lookbehind,
  };
  T t = T::Empty;
  char16_t ch = 0;
  bool negate = false;
  std::vector<std::pair<uint32_t, uint32_t>> ranges;
  std::vector<RPtr> kids;
  int group = -1;
  int min = 0;
  int max = -1;
  bool greedy = true;
  int ref = 0;
  bool positive = true;
};

struct Flags {
  bool global = false;
  bool ignore_case = false;
  bool multiline = false;
  bool dot_all = false;
  bool unicode = false;
  bool sticky = false;
  bool has_indices = false;
};

bool is_line_term(char16_t c) {
  return c == u'\n' || c == u'\r' || c == 0x2028 || c == 0x2029;
}

bool is_word_char(char16_t c) {
  return (c >= u'a' && c <= u'z') || (c >= u'A' && c <= u'Z') || (c >= u'0' && c <= u'9') ||
         c == u'_';
}

char16_t fold_case(char16_t c, bool icase) {
  if (!icase) return c;
  if (c >= u'A' && c <= u'Z') return static_cast<char16_t>(c + 32);
  return c;
}

void add_space_ranges(std::vector<std::pair<uint32_t, uint32_t>>& out) {
  out.push_back({0x09, 0x0D});
  out.push_back({0x20, 0x20});
  out.push_back({0xA0, 0xA0});
  out.push_back({0x1680, 0x1680});
  out.push_back({0x2000, 0x200A});
  out.push_back({0x2028, 0x2029});
  out.push_back({0x202F, 0x202F});
  out.push_back({0x205F, 0x205F});
  out.push_back({0x3000, 0x3000});
  out.push_back({0xFEFF, 0xFEFF});
}

void add_word_ranges(std::vector<std::pair<uint32_t, uint32_t>>& out) {
  out.push_back({u'0', u'9'});
  out.push_back({u'A', u'Z'});
  out.push_back({u'_', u'_'});
  out.push_back({u'a', u'z'});
}

std::vector<std::pair<uint32_t, uint32_t>> complement_ranges(
    const std::vector<std::pair<uint32_t, uint32_t>>& in) {
  std::vector<std::pair<uint32_t, uint32_t>> sorted = in;
  std::sort(sorted.begin(), sorted.end());
  std::vector<std::pair<uint32_t, uint32_t>> out;
  uint32_t next = 0;
  for (const auto& r : sorted) {
    if (r.first > next) out.push_back({next, r.first - 1});
    if (r.second + 1 > next) next = r.second + 1;
  }
  if (next <= 0xFFFF) out.push_back({next, 0xFFFF});
  return out;
}

bool match_ranges(const std::vector<std::pair<uint32_t, uint32_t>>& ranges, char16_t c,
                  bool icase) {
  const uint32_t v = fold_case(c, icase);
  for (const auto& r : ranges) {
    const uint32_t lo = r.first;
    const uint32_t hi = r.second;
    if (v >= lo && v <= hi) return true;
    if (icase) {
      // Also check folded range endpoints for ASCII letters.
      char16_t from = static_cast<char16_t>(lo);
      char16_t to = static_cast<char16_t>(hi);
      if (from >= u'A' && from <= u'Z') from = static_cast<char16_t>(from + 32);
      else if (from >= u'a' && from <= u'z') from = static_cast<char16_t>(from - 32);
      if (to >= u'A' && to <= u'Z') to = static_cast<char16_t>(to + 32);
      else if (to >= u'a' && to <= u'z') to = static_cast<char16_t>(to - 32);
      if (c >= from && c <= to) return true;
    }
  }
  return false;
}

struct RegexParser {
  Runtime::Impl& rt;
  const std::u16string& pat;
  size_t pos = 0;
  int ngroups = 0;
  int depth = 0;
  std::vector<std::pair<int, std::u16string>> group_names;

  RegexParser(Runtime::Impl& r, const std::u16string& p) : rt(r), pat(p) {}

  [[noreturn]] void fail(const std::string& msg) { rt.throw_error("SyntaxError", msg); }

  RPtr parse() {
    RPtr root = parse_alt();
    if (pos != pat.size()) fail("Invalid regular expression: unexpected ')'");
    return root;
  }

  RPtr parse_alt() {
    std::vector<RPtr> alts;
    alts.push_back(parse_concat());
    while (pos < pat.size() && pat[pos] == u'|') {
      ++pos;
      alts.push_back(parse_concat());
    }
    if (alts.size() == 1) return alts[0];
    auto n = std::make_shared<RNode>();
    n->t = RNode::T::Alt;
    n->kids = std::move(alts);
    return n;
  }

  RPtr parse_concat() {
    std::vector<RPtr> items;
    while (pos < pat.size() && pat[pos] != u'|' && pat[pos] != u')') {
      items.push_back(parse_quantifier());
    }
    if (items.empty()) {
      auto n = std::make_shared<RNode>();
      n->t = RNode::T::Empty;
      return n;
    }
    if (items.size() == 1) return items[0];
    auto n = std::make_shared<RNode>();
    n->t = RNode::T::Concat;
    n->kids = std::move(items);
    return n;
  }

  bool parse_int(int& out) {
    const size_t start = pos;
    int v = 0;
    while (pos < pat.size() && pat[pos] >= u'0' && pat[pos] <= u'9') {
      v = v * 10 + static_cast<int>(pat[pos] - u'0');
      if (v > 1000000) v = 1000000;
      ++pos;
    }
    if (pos == start) return false;
    out = v;
    return true;
  }

  RPtr parse_quantifier() {
    RPtr atom = parse_atom();
    if (pos >= pat.size()) return atom;
    const char16_t c = pat[pos];
    int mn = 0, mx = -1;
    bool has_q = false;
    if (c == u'*') { mn = 0; mx = -1; has_q = true; ++pos; }
    else if (c == u'+') { mn = 1; mx = -1; has_q = true; ++pos; }
    else if (c == u'?') { mn = 0; mx = 1; has_q = true; ++pos; }
    else if (c == u'{') {
      const size_t save = pos;
      ++pos;
      int a = 0, b = -1;
      if (parse_int(a)) {
        bool comma = false;
        if (pos < pat.size() && pat[pos] == u',') {
          comma = true;
          ++pos;
          if (!parse_int(b)) b = -1;
        }
        if (pos < pat.size() && pat[pos] == u'}') {
          ++pos;
          if (comma && b == -1) mx = -1;
          else if (comma) mx = b;
          else mx = a;
          mn = a;
          has_q = true;
          if (mx != -1 && mx < mn) fail("Invalid regular expression: numbers out of order in {} quantifier");
        } else {
          pos = save;
        }
      } else {
        pos = save;
      }
    }
    if (!has_q) return atom;
    auto n = std::make_shared<RNode>();
    n->t = RNode::T::Repeat;
    n->kids.push_back(std::move(atom));
    n->min = mn;
    n->max = mx;
    n->greedy = true;
    if (pos < pat.size() && pat[pos] == u'?') {
      n->greedy = false;
      ++pos;
    }
    return n;
  }

  char16_t parse_escape_in_class_or_atom(bool in_class, bool& is_class_escape, RNode& out) {
    if (pos >= pat.size()) fail("Invalid regular expression: trailing backslash");
    const char16_t c = pat[pos++];
    is_class_escape = false;
    switch (c) {
      case u'n': return u'\n';
      case u'r': return u'\r';
      case u't': return u'\t';
      case u'f': return u'\f';
      case u'v': return u'\v';
      case u'0':
        if (pos < pat.size() && pat[pos] >= u'0' && pat[pos] <= u'9' && !in_class) {
          --pos;
          return u'0';
        }
        return u'\0';
      case u'x': {
        if (pos + 2 > pat.size()) return u'x';
        auto hex = [&](char16_t h) -> int {
          if (h >= u'0' && h <= u'9') return static_cast<int>(h - u'0');
          if (h >= u'a' && h <= u'f') return static_cast<int>(h - u'a' + 10);
          if (h >= u'A' && h <= u'F') return static_cast<int>(h - u'A' + 10);
          return -1;
        };
        const int a = hex(pat[pos]);
        const int b = hex(pat[pos + 1]);
        if (a < 0 || b < 0) return u'x';
        pos += 2;
        return static_cast<char16_t>((a << 4) | b);
      }
      case u'u': {
        if (pos < pat.size() && pat[pos] == u'{') {
          size_t p = pos + 1;
          uint32_t v = 0;
          while (p < pat.size() && pat[p] != u'}') {
            int d = -1;
            if (pat[p] >= u'0' && pat[p] <= u'9') d = static_cast<int>(pat[p] - u'0');
            else if (pat[p] >= u'a' && pat[p] <= u'f') d = static_cast<int>(pat[p] - u'a' + 10);
            else if (pat[p] >= u'A' && pat[p] <= u'F') d = static_cast<int>(pat[p] - u'A' + 10);
            if (d < 0 || v > 0x10FFFF) return u'u';
            v = v * 16 + static_cast<uint32_t>(d);
            ++p;
          }
          if (p < pat.size() && pat[p] == u'}' && v <= 0x10FFFF) {
            pos = p + 1;
            if (v <= 0xFFFF) return static_cast<char16_t>(v);
            v -= 0x10000;
            if (v >= 0x400) return static_cast<char16_t>(0xDC00 + (v & 0x3FF));
            return static_cast<char16_t>(0xD800 + (v >> 10));
          }
          return u'u';
        }
        if (pos + 4 > pat.size()) return u'u';
        auto hex = [&](char16_t h) -> int {
          if (h >= u'0' && h <= u'9') return static_cast<int>(h - u'0');
          if (h >= u'a' && h <= u'f') return static_cast<int>(h - u'a' + 10);
          if (h >= u'A' && h <= u'F') return static_cast<int>(h - u'A' + 10);
          return -1;
        };
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i) {
          const int d = hex(pat[pos + static_cast<size_t>(i)]);
          if (d < 0) return u'u';
          v = v * 16 + static_cast<uint32_t>(d);
        }
        pos += 4;
        return static_cast<char16_t>(v);
      }
      case u'd': is_class_escape = true; out.t = RNode::T::Class; out.ranges.push_back({u'0', u'9'}); return 0;
      case u'D': is_class_escape = true; out.t = RNode::T::Class; { std::vector<std::pair<uint32_t,uint32_t>> d; d.push_back({u'0', u'9'}); out.ranges = complement_ranges(d); } return 0;
      case u'w': is_class_escape = true; out.t = RNode::T::Class; add_word_ranges(out.ranges); return 0;
      case u'W': is_class_escape = true; out.t = RNode::T::Class; { std::vector<std::pair<uint32_t,uint32_t>> d; add_word_ranges(d); out.ranges = complement_ranges(d); } return 0;
      case u's': is_class_escape = true; out.t = RNode::T::Class; add_space_ranges(out.ranges); return 0;
      case u'S': is_class_escape = true; out.t = RNode::T::Class; { std::vector<std::pair<uint32_t,uint32_t>> d; add_space_ranges(d); out.ranges = complement_ranges(d); } return 0;
      case u'b': return in_class ? static_cast<char16_t>(0x08) : u'b';
      default:
        if (c >= u'1' && c <= u'9') return c;
        return c;
    }
  }

  RPtr parse_class() {
    auto n = std::make_shared<RNode>();
    n->t = RNode::T::Class;
    if (pos < pat.size() && pat[pos] == u'^') {
      n->negate = true;
      ++pos;
    }
    bool first = true;
    while (pos < pat.size() && (pat[pos] != u']' || first)) {
      first = false;
      const char16_t c = pat[pos];
      if (c == u'\\') {
        ++pos;
        RNode esc;
        bool is_cls = false;
        const char16_t e = parse_escape_in_class_or_atom(true, is_cls, esc);
        if (is_cls) {
          n->ranges.insert(n->ranges.end(), esc.ranges.begin(), esc.ranges.end());
          continue;
        }
        if (pos < pat.size() && pat[pos] == u'-' && pos + 1 < pat.size() && pat[pos + 1] != u']') {
          ++pos;
          char16_t hi = pat[pos];
          if (hi == u'\\') {
            ++pos;
            RNode esc2;
            bool cls2 = false;
            hi = parse_escape_in_class_or_atom(true, cls2, esc2);
            if (cls2) fail("Invalid regular expression: invalid character class range");
          } else {
            ++pos;
          }
          if (hi < e) fail("Invalid regular expression: range out of order in character class");
          n->ranges.push_back({e, hi});
        } else {
          n->ranges.push_back({e, e});
        }
        continue;
      }
      ++pos;
      if (pos < pat.size() && pat[pos] == u'-' && pos + 1 < pat.size() && pat[pos + 1] != u']') {
        ++pos;
        char16_t hi = pat[pos];
        if (hi == u'\\') {
          ++pos;
          RNode esc2;
          bool cls2 = false;
          hi = parse_escape_in_class_or_atom(true, cls2, esc2);
          if (cls2) fail("Invalid regular expression: invalid character class range");
        } else {
          ++pos;
        }
        if (hi < c) fail("Invalid regular expression: range out of order in character class");
        n->ranges.push_back({c, hi});
      } else {
        n->ranges.push_back({c, c});
      }
    }
    if (pos >= pat.size() || pat[pos] != u']') fail("Invalid regular expression: unterminated character class");
    ++pos;
    return n;
  }

  RPtr parse_atom() {
    if (pos >= pat.size()) {
      auto n = std::make_shared<RNode>();
      n->t = RNode::T::Empty;
      return n;
    }
    const char16_t c = pat[pos];
    if (c == u'^') {
      ++pos;
      auto n = std::make_shared<RNode>();
      n->t = RNode::T::Start;
      return n;
    }
    if (c == u'$') {
      ++pos;
      auto n = std::make_shared<RNode>();
      n->t = RNode::T::End;
      return n;
    }
    if (c == u'.') {
      ++pos;
      auto n = std::make_shared<RNode>();
      n->t = RNode::T::Any;
      return n;
    }
    if (c == u'[') {
      ++pos;
      return parse_class();
    }
    if (c == u'(') {
      ++pos;
      if (++depth > 256) fail("Invalid regular expression: too deeply nested");
      std::string kind;
      bool lookahead = false, lookbehind = false, positive = true, capturing = true, named = false;
      std::u16string group_name;
      if (pos < pat.size() && pat[pos] == u'?') {
        ++pos;
        if (pos >= pat.size()) fail("Invalid regular expression: invalid group");
        const char16_t k = pat[pos];
        if (k == u':') {
          capturing = false;
          ++pos;
        } else if (k == u'=' || k == u'!') {
          capturing = false;
          lookahead = true;
          positive = k == u'=';
          ++pos;
        } else if (k == u'<') {
          ++pos;
          if (pos < pat.size() && (pat[pos] == u'=' || pat[pos] == u'!')) {
            capturing = false;
            lookbehind = true;
            positive = pat[pos] == u'=';
            ++pos;
          } else {
            named = true;
            group_name.clear();
            while (pos < pat.size() && pat[pos] != u'>') group_name.push_back(pat[pos++]);
            if (pos >= pat.size()) fail("Invalid regular expression: unterminated group name");
            if (group_name.empty()) fail("Invalid regular expression: invalid group name");
            ++pos;
          }
        } else {
          fail("Invalid regular expression: invalid group");
        }
      }
      RPtr inner = parse_alt();
      if (pos >= pat.size() || pat[pos] != u')') fail("Invalid regular expression: unterminated group");
      ++pos;
      --depth;
      if (lookahead || lookbehind) {
        auto n = std::make_shared<RNode>();
        n->t = lookahead ? RNode::T::Lookahead : RNode::T::Lookbehind;
        n->positive = positive;
        n->kids.push_back(std::move(inner));
        return n;
      }
      if (capturing) {
        auto n = std::make_shared<RNode>();
        n->t = RNode::T::Group;
        n->group = ++ngroups;
        n->kids.push_back(std::move(inner));
        if (named) group_names.push_back({ngroups, group_name});
        return n;
      }
      return inner;
    }
    if (c == u'\\') {
      ++pos;
      RNode esc;
      bool is_cls = false;
      const char16_t e = parse_escape_in_class_or_atom(false, is_cls, esc);
      if (is_cls) return std::make_shared<RNode>(esc);
      if ((e == u'b' || e == u'B') && pos >= 1 && pat[pos - 1] == e) {
        auto n = std::make_shared<RNode>();
        n->t = e == u'b' ? RNode::T::WordBoundary : RNode::T::NotWordBoundary;
        return n;
      }
      if (e >= u'1' && e <= u'9') {
        auto n = std::make_shared<RNode>();
        n->t = RNode::T::Backref;
        n->ref = static_cast<int>(e - u'0');
        return n;
      }
      auto n = std::make_shared<RNode>();
      n->t = RNode::T::Char;
      n->ch = e;
      return n;
    }
    ++pos;
    auto n = std::make_shared<RNode>();
    n->t = RNode::T::Char;
    n->ch = c;
    return n;
  }
};

struct Capture {
  bool matched = false;
  size_t start = 0;
  size_t end = 0;
};

struct MState {
  std::vector<Capture> caps;
};

using Cont = std::function<bool(size_t, MState)>;

struct Engine {
  Runtime::Impl& rt;
  const std::u16string& input;
  Flags flags;
  uint64_t steps = 0;
  int depth = 0;

  Engine(Runtime::Impl& r, const std::u16string& in, Flags f) : rt(r), input(in), flags(f) {}

  void step() {
    ++steps;
    if (steps > 200000000ull) rt.abort_sandbox("regex step limit exceeded");
    if (rt.config.regex_step_limit != 0 && steps > rt.config.regex_step_limit) {
      rt.last_regex_steps = steps;
      rt.abort_sandbox("regex step limit exceeded");
    }
  }

  bool word_at(size_t pos) const {
    if (pos == 0 || pos > input.size()) return false;
    return is_word_char(input[pos - 1]);
  }

  bool match_seq(const std::vector<RPtr>& seq, size_t idx, size_t pos, MState st,
                 const Cont& cont) {
    step();
    if (idx >= seq.size()) return cont(pos, std::move(st));
    Cont next = [this, &seq, idx, &cont](size_t p2, MState st2) -> bool {
      return match_seq(seq, idx + 1, p2, std::move(st2), cont);
    };
    return match_node(*seq[idx], pos, std::move(st), next);
  }

  bool match_node(const RNode& n, size_t pos, MState st, const Cont& cont) {
    step();
    if (++depth > 2048) {
      --depth;
      rt.abort_sandbox("regex recursion limit exceeded");
    }
    bool result = false;
    switch (n.t) {
      case RNode::T::Empty:
        result = cont(pos, std::move(st));
        break;
      case RNode::T::Char:
        if (pos < input.size() &&
            fold_case(input[pos], flags.ignore_case) == fold_case(n.ch, flags.ignore_case)) {
          result = cont(pos + 1, std::move(st));
        }
        break;
      case RNode::T::Any:
        if (pos < input.size() && (flags.dot_all || !is_line_term(input[pos]))) {
          result = cont(pos + 1, std::move(st));
        }
        break;
      case RNode::T::Class: {
        if (pos < input.size()) {
          bool in = match_ranges(n.ranges, input[pos], flags.ignore_case);
          if (n.negate) in = !in;
          if (in) result = cont(pos + 1, std::move(st));
        }
        break;
      }
      case RNode::T::Start:
        if (pos == 0 || (flags.multiline && pos > 0 && is_line_term(input[pos - 1]))) {
          result = cont(pos, std::move(st));
        }
        break;
      case RNode::T::End:
        if (pos == input.size() ||
            (flags.multiline && pos < input.size() && is_line_term(input[pos])) ||
            (!flags.multiline && pos + 1 == input.size() && is_line_term(input[pos]))) {
          result = cont(pos, std::move(st));
        }
        break;
      case RNode::T::WordBoundary:
      case RNode::T::NotWordBoundary: {
        const bool left = word_at(pos);
        const bool right = pos < input.size() && is_word_char(input[pos]);
        bool b = left != right;
        if (n.t == RNode::T::NotWordBoundary) b = !b;
        if (b) result = cont(pos, std::move(st));
        break;
      }
      case RNode::T::Concat:
        result = match_seq(n.kids, 0, pos, std::move(st), cont);
        break;
      case RNode::T::Alt:
        for (const auto& kid : n.kids) {
          if (match_node(*kid, pos, st, cont)) { result = true; break; }
        }
        break;
      case RNode::T::Group: {
        MState s2 = st;
        if (n.group >= 0 && static_cast<size_t>(n.group) < s2.caps.size()) {
          s2.caps[static_cast<size_t>(n.group)].matched = true;
          s2.caps[static_cast<size_t>(n.group)].start = pos;
        }
        Cont after = [this, n, &cont](size_t p2, MState s3) -> bool {
          if (n.group >= 0 && static_cast<size_t>(n.group) < s3.caps.size()) {
            s3.caps[static_cast<size_t>(n.group)].end = p2;
          }
          return cont(p2, std::move(s3));
        };
        result = match_node(*n.kids[0], pos, std::move(s2), after);
        break;
      }
      case RNode::T::Backref: {
        if (n.ref >= 0 && static_cast<size_t>(n.ref) < st.caps.size()) {
          const Capture& cp = st.caps[static_cast<size_t>(n.ref)];
          if (!cp.matched) {
            result = cont(pos, std::move(st));
          } else {
            const size_t len = cp.end - cp.start;
            if (pos + len <= input.size()) {
              bool eq = true;
              for (size_t i = 0; i < len; ++i) {
                if (fold_case(input[pos + i], flags.ignore_case) !=
                    fold_case(input[cp.start + i], flags.ignore_case)) {
                  eq = false;
                  break;
                }
              }
              if (eq) result = cont(pos + len, std::move(st));
            }
          }
        }
        break;
      }
      case RNode::T::Lookahead: {
        MState s2 = st;
        bool ok = match_node(*n.kids[0], pos, st, [&](size_t, MState s3) {
          s2 = std::move(s3);
          return true;
        });
        if (n.positive) {
          if (ok) result = cont(pos, std::move(s2));
        } else if (!ok) {
          result = cont(pos, std::move(st));
        }
        break;
      }
      case RNode::T::Lookbehind: {
        bool ok = false;
        MState matched_st = st;
        for (size_t try_pos = pos + 1; try_pos-- > 0;) {
          MState s2 = st;
          bool hit = match_node(*n.kids[0], try_pos, st,
                                [&](size_t p2, MState s3) { (void)s3; return p2 == pos; });
          if (hit) {
            ok = true;
            matched_st = std::move(s2);
            break;
          }
          if (try_pos == 0) break;
        }
        if (n.positive) {
          if (ok) result = cont(pos, std::move(matched_st));
        } else if (!ok) {
          result = cont(pos, std::move(st));
        }
        break;
      }
      case RNode::T::Repeat: {
        result = match_repeat(n, pos, std::move(st), 0, cont);
        break;
      }
    }
    --depth;
    return result;
  }

  bool match_repeat(const RNode& n, size_t pos, MState st, int count, const Cont& cont) {
    step();
    const int max = n.max;
    auto try_cont = [&]() -> bool {
      if (count < n.min) return false;
      return cont(pos, st);
    };
    if (!n.greedy) {
      if (try_cont()) return true;
      if (max != -1 && count >= max) return false;
      return match_one_more(n, pos, std::move(st), count, cont);
    }
    if (max == -1 || count < max) {
      if (match_one_more(n, pos, st, count, cont)) return true;
    }
    return try_cont();
  }

  bool match_one_more(const RNode& n, size_t pos, MState st, int count, const Cont& cont) {
    const int max = n.max;
    if (max != -1 && count >= max) return false;
    bool result = false;
    Cont after = [this, &n, pos, count, &cont](size_t p2, MState st2) -> bool {
      if (p2 == pos) {
        if (count + 1 < n.min) {
          return match_repeat(n, p2, std::move(st2), count + 1, cont);
        }
        if (n.greedy) {
          if (count + 1 >= n.min && cont(p2, st2)) return true;
          return false;
        }
        if (count + 1 >= n.min && cont(p2, st2)) return true;
        return false;
      }
      return match_repeat(n, p2, std::move(st2), count + 1, cont);
    };
    result = match_node(*n.kids[0], pos, std::move(st), after);
    return result;
  }
};

Flags parse_flags(Runtime::Impl& rt, const std::u16string& flag_str) {
  Flags f;
  bool seen[128] = {false};
  for (char16_t c : flag_str) {
    if (c >= 128 || seen[c]) rt.throw_error("SyntaxError", "Invalid regular expression flags");
    seen[c] = true;
    switch (c) {
      case u'g': f.global = true; break;
      case u'i': f.ignore_case = true; break;
      case u'm': f.multiline = true; break;
      case u's': f.dot_all = true; break;
      case u'u': f.unicode = true; break;
      case u'y': f.sticky = true; break;
      case u'd': f.has_indices = true; break;
      default: rt.throw_error("SyntaxError", "Invalid regular expression flags");
    }
  }
  return f;
}

std::u16string canonical_flags(const Flags& f) {
  std::u16string s;
  if (f.has_indices) s.push_back(u'd');
  if (f.global) s.push_back(u'g');
  if (f.ignore_case) s.push_back(u'i');
  if (f.multiline) s.push_back(u'm');
  if (f.dot_all) s.push_back(u's');
  if (f.unicode) s.push_back(u'u');
  if (f.sticky) s.push_back(u'y');
  return s;
}

}  // namespace

Value regexp_create(Runtime::Impl& rt, const std::u16string& pattern,
                    const std::u16string& flags_str) {
  const Flags f = parse_flags(rt, flags_str);
  RegexParser parser(rt, pattern);
  RPtr root = parser.parse();
  (void)root;
  if (pattern.size() > rt.config.max_string_length) {
    rt.abort_sandbox("maximum string length exceeded");
  }
  auto re = rt.new_object(ObjectKind::RegExp, rt.regexp_proto);
  re->regex_pattern = pattern;
  re->regex_flags = canonical_flags(f);
  re->regex_group_names = parser.group_names;
  rt.define_data(re, PropertyKey(u"lastIndex"), Value::number(0.0), true, false, false);
  rt.define_data(re, PropertyKey(u"source"), rt.make_string(pattern.empty() ? u"(?:)" : pattern), false, false, true);
  rt.define_data(re, PropertyKey(u"flags"), rt.make_string(re->regex_flags), false, false, true);
  rt.define_data(re, PropertyKey(u"global"), Value::boolean(f.global), false, false, true);
  rt.define_data(re, PropertyKey(u"ignoreCase"), Value::boolean(f.ignore_case), false, false, true);
  rt.define_data(re, PropertyKey(u"multiline"), Value::boolean(f.multiline), false, false, true);
  rt.define_data(re, PropertyKey(u"dotAll"), Value::boolean(f.dot_all), false, false, true);
  rt.define_data(re, PropertyKey(u"unicode"), Value::boolean(f.unicode), false, false, true);
  rt.define_data(re, PropertyKey(u"sticky"), Value::boolean(f.sticky), false, false, true);
  rt.define_data(re, PropertyKey(u"hasIndices"), Value::boolean(f.has_indices), false, false, true);
  return Value::object(re);
}

bool regexp_exec(Runtime::Impl& rt, const std::shared_ptr<Object>& re,
                 const std::u16string& input, std::vector<std::u16string>& captures,
                 size_t& match_start, size_t& match_end, int& index,
                 std::vector<bool>* capture_matched,
                 std::vector<int64_t>* capture_starts,
                 std::vector<int64_t>* capture_ends) {
  captures.clear();
  if (capture_matched) capture_matched->clear();
  if (capture_starts) capture_starts->clear();
  if (capture_ends) capture_ends->clear();
  if (!re || re->kind != ObjectKind::RegExp) {
    rt.throw_error("TypeError", "Method called on incompatible receiver");
  }
  const Flags flags = parse_flags(rt, re->regex_flags);
  RegexParser parser(rt, re->regex_pattern);
  RPtr root = parser.parse();
  const int ngroups = parser.ngroups;
  Engine eng(rt, input, flags);
  size_t search_start = 0;
  if (flags.sticky || flags.global) {
    Value li = rt.get_property(Value::object(re), PropertyKey(u"lastIndex"));
    const double ld = rt.to_number(li);
    if (std::isnan(ld) || ld < 0) search_start = 0;
    else if (ld > static_cast<double>(input.size())) search_start = input.size() + 1;
    else search_start = static_cast<size_t>(std::trunc(ld));
  }
  const size_t input_len = input.size();
  bool found = false;
  MState found_state;
  size_t found_start = 0;
  size_t found_end = 0;
  const size_t last_start = flags.sticky ? search_start : input_len;
  if (search_start <= input_len) {
    for (size_t s = search_start; s <= last_start; ++s) {
      MState st;
      st.caps.resize(static_cast<size_t>(ngroups) + 1);
      size_t end_pos = 0;
      bool ok = eng.match_node(*root, s, std::move(st), [&](size_t p2, MState s2) {
        end_pos = p2;
        found_state = std::move(s2);
        return true;
      });
      if (ok) {
        found = true;
        found_start = s;
        found_end = end_pos;
        break;
      }
      if (flags.sticky) break;
    }
  }
  rt.last_regex_steps = eng.steps;
  if (!found) {
    if (flags.global || flags.sticky) {
      rt.set_property(Value::object(re), PropertyKey(u"lastIndex"), Value::number(0.0), true);
    }
    return false;
  }
  captures.push_back(input.substr(found_start, found_end - found_start));
  if (capture_matched) capture_matched->push_back(true);
  if (capture_starts) capture_starts->push_back(static_cast<int64_t>(found_start));
  if (capture_ends) capture_ends->push_back(static_cast<int64_t>(found_end));
  for (int g = 1; g <= ngroups; ++g) {
    const Capture& cp = found_state.caps[static_cast<size_t>(g)];
    if (cp.matched) {
      captures.push_back(input.substr(cp.start, cp.end - cp.start));
      if (capture_matched) capture_matched->push_back(true);
      if (capture_starts) capture_starts->push_back(static_cast<int64_t>(cp.start));
      if (capture_ends) capture_ends->push_back(static_cast<int64_t>(cp.end));
    } else {
      captures.push_back(u"");
      if (capture_matched) capture_matched->push_back(false);
      if (capture_starts) capture_starts->push_back(-1);
      if (capture_ends) capture_ends->push_back(-1);
    }
  }
  match_start = found_start;
  match_end = found_end;
  index = static_cast<int>(found_start);
  if (flags.global || flags.sticky) {
    const double next = static_cast<double>(found_end);
    rt.set_property(Value::object(re), PropertyKey(u"lastIndex"), Value::number(next), true);
  }
  return true;
}

bool regexp_test(Runtime::Impl& rt, const std::shared_ptr<Object>& re,
                 const std::u16string& input) {
  std::vector<std::u16string> captures;
  size_t ms = 0, me = 0;
  int idx = 0;
  return regexp_exec(rt, re, input, captures, ms, me, idx, nullptr);
}

std::u16string regexp_replace_all(
    Runtime::Impl& rt, const std::shared_ptr<Object>& re, const std::u16string& input,
    const std::function<std::u16string(const std::u16string&, size_t,
                                       const std::vector<std::u16string>&, size_t)>& repl,
    bool& ok) {
  ok = false;
  if (!re || re->kind != ObjectKind::RegExp) return u"";
  const Flags flags = parse_flags(rt, re->regex_flags);
  rt.set_property(Value::object(re), PropertyKey(u"lastIndex"), Value::number(0.0), true);
  std::u16string out;
  size_t last = 0;
  size_t count = 0;
  for (;;) {
    std::vector<std::u16string> captures;
    size_t ms = 0, me = 0;
    int idx = 0;
    if (!regexp_exec(rt, re, input, captures, ms, me, idx, nullptr)) break;
    if (ms < last) break;
    out += input.substr(last, ms - last);
    out += repl(captures.empty() ? u"" : captures[0], ms, captures, count);
    last = me;
    ++count;
    if (!flags.global) break;
    if (me == ms) {
      if (ms >= input.size()) break;
      out.push_back(input[ms]);
      last = ms + 1;
      rt.set_property(Value::object(re), PropertyKey(u"lastIndex"),
                      Value::number(static_cast<double>(ms + 1)), true);
    }
    if (count > input.size() + 1) break;
  }
  if (last <= input.size()) out += input.substr(last);
  ok = true;
  return out;
}

}  // namespace btui::js

