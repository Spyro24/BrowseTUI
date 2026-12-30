#include "html/style_internal.hpp"

#include <cstdlib>

#include "net/url.hpp"

#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace btui::html::detail {

bool matches_selector_list_internal(const SelectorList& list, const Node& el, const MatchState& state,
                                    const Node* scope);

namespace {

std::string lower_name(const Node& n) { return lower_str(n.name); }

bool same_type(const Node& a, const Node& b) {
  return a.is_element() && b.is_element() && a.ns == b.ns && ieq(a.name, b.name);
}

const Node* prev_element(const Node& el) {
  if (el.parent == nullptr) return nullptr;
  const Node* prev = nullptr;
  for (const auto& ch : el.parent->children) {
    if (ch.get() == &el) break;
    if (ch && ch->is_element()) prev = ch.get();
  }
  return prev;
}

const Node* next_element(const Node& el) {
  if (el.parent == nullptr) return nullptr;
  bool seen = false;
  for (const auto& ch : el.parent->children) {
    if (ch.get() == &el) {
      seen = true;
      continue;
    }
    if (seen && ch && ch->is_element()) return ch.get();
  }
  return nullptr;
}

int child_index(const Node& el, bool of_type) {
  if (el.parent == nullptr) return 1;
  int idx = 0;
  for (const auto& ch : el.parent->children) {
    if (!ch || !ch->is_element()) continue;
    if (of_type && !same_type(*ch, el)) continue;
    ++idx;
    if (ch.get() == &el) return idx;
  }
  return 1;
}

int child_count(const Node& el, bool of_type) {
  if (el.parent == nullptr) return 1;
  int count = 0;
  for (const auto& ch : el.parent->children) {
    if (!ch || !ch->is_element()) continue;
    if (of_type && !same_type(*ch, el)) continue;
    ++count;
  }
  return count;
}

const Node* nth_child(const Node& el, int n, bool of_type, bool from_end) {
  if (el.parent == nullptr) return n == 1 ? &el : nullptr;
  std::vector<const Node*> sibs;
  for (const auto& ch : el.parent->children) {
    if (!ch || !ch->is_element()) continue;
    if (of_type && !same_type(*ch, el)) continue;
    sibs.push_back(ch.get());
  }
  if (from_end) {
    if (n < 1 || n > static_cast<int>(sibs.size())) return nullptr;
    return sibs[sibs.size() - static_cast<size_t>(n)];
  }
  if (n < 1 || n > static_cast<int>(sibs.size())) return nullptr;
  return sibs[static_cast<size_t>(n - 1)];
}

bool nth_matches(int a, int b, int index) {
  if (a == 0) return index == b;
  const int diff = index - b;
  if (diff % a != 0) return false;
  return diff / a >= 0;
}

bool parse_attr_selector(std::string_view s, size_t& i, SimpleSelector& sel, const NamespaceMap* namespaces) {
  ++i;  // '['
  while (i < s.size() && is_ws(s[i])) ++i;
  bool explicit_ns = false;
  bool any_ns = false;
  std::string ns_uri;
  std::string name;
  if (i < s.size() && s[i] == '*') {
    if (!(i + 1 < s.size() && s[i + 1] == '|')) return false;
    i += 2;
    explicit_ns = true;
    any_ns = true;
    if (!read_css_ident(s, i, name)) return false;
  } else if (i < s.size() && s[i] == '|') {
    ++i;
    explicit_ns = true;
    any_ns = false;
    ns_uri.clear();
    if (!read_css_ident(s, i, name)) return false;
  } else {
    if (!read_css_ident(s, i, name)) return false;
    if (i < s.size() && s[i] == '|' && !(i + 1 < s.size() && s[i + 1] == '=')) {
      if (namespaces == nullptr) return false;
      const auto it = namespaces->find(name);
      if (it == namespaces->end()) return false;
      ns_uri = it->second;
      explicit_ns = true;
      any_ns = false;
      ++i;
      if (!read_css_ident(s, i, name)) return false;
    }
  }
  if (explicit_ns) {
    if (!any_ns) {
      sel.ns_mode = SimpleSelector::NsMode::Uri;
      sel.ns_uri = std::move(ns_uri);
    }
  } else {
    // Unprefixed attribute selectors match attributes in no namespace; the
    // default namespace does not apply to attribute selectors.
    sel.ns_mode = SimpleSelector::NsMode::Uri;
    sel.ns_uri.clear();
  }
  sel.name = lower_str(name);
  while (i < s.size() && is_ws(s[i])) ++i;
  if (i < s.size() && s[i] == ']') {
    ++i;
    sel.attr_op = AttrOp::Exists;
    return true;
  }
  if (i >= s.size()) return false;
  char op = s[i];
  if (op == '=') {
    sel.attr_op = AttrOp::Equals;
    ++i;
  } else if ((op == '~' || op == '|' || op == '^' || op == '$' || op == '*') && i + 1 < s.size() && s[i + 1] == '=') {
    sel.attr_op = op == '~' ? AttrOp::Includes : op == '|' ? AttrOp::DashMatch : op == '^' ? AttrOp::Prefix
                 : op == '$' ? AttrOp::Suffix : AttrOp::Substring;
    i += 2;
  } else {
    return false;
  }
  while (i < s.size() && is_ws(s[i])) ++i;
  std::string val;
  if (i < s.size() && (s[i] == '"' || s[i] == '\'')) {
    const char q = s[i++];
    while (i < s.size() && s[i] != q) {
      if (s[i] == '\\' && i + 1 < s.size()) {
        ++i;
        val.push_back(s[i++]);
        continue;
      }
      val.push_back(s[i++]);
    }
    if (i >= s.size()) return false;
    ++i;
  } else {
    const size_t start = i;
    while (i < s.size() && !is_ws(s[i]) && s[i] != ']') ++i;
    val = std::string(s.substr(start, i - start));
  }
  sel.value = val;
  while (i < s.size() && is_ws(s[i])) ++i;
  if (i < s.size() && (s[i] == 'i' || s[i] == 'I' || s[i] == 's' || s[i] == 'S')) {
    const char f = s[i];
    bool ok = true;
    if (i + 1 < s.size() && !is_ws(s[i + 1]) && s[i + 1] != ']') ok = false;
    if (ok) {
      sel.attr_ci = (f == 'i' || f == 'I');
      ++i;
    }
  }
  while (i < s.size() && is_ws(s[i])) ++i;
  if (i >= s.size() || s[i] != ']') return false;
  ++i;
  return true;
}

size_t find_matching_paren(std::string_view s, size_t open) {
  int depth = 0;
  char quote = 0;
  for (size_t i = open; i < s.size(); ++i) {
    const char c = s[i];
    if (quote != 0) {
      if (c == '\\') ++i;
      else if (c == quote) quote = 0;
      continue;
    }
    if (c == '\\') { ++i; continue; }
    if (c == '"' || c == '\'') quote = c;
    else if (c == '(') ++depth;
    else if (c == ')') {
      --depth;
      if (depth == 0) return i;
    }
  }
  return std::string_view::npos;
}

PseudoClassKind pseudo_class_from_name(std::string_view lo) {
  if (lo == "root") return PseudoClassKind::Root;
  if (lo == "empty") return PseudoClassKind::Empty;
  if (lo == "first-child") return PseudoClassKind::FirstChild;
  if (lo == "last-child") return PseudoClassKind::LastChild;
  if (lo == "only-child") return PseudoClassKind::OnlyChild;
  if (lo == "first-of-type") return PseudoClassKind::FirstOfType;
  if (lo == "last-of-type") return PseudoClassKind::LastOfType;
  if (lo == "only-of-type") return PseudoClassKind::OnlyOfType;
  if (lo == "nth-child") return PseudoClassKind::NthChild;
  if (lo == "nth-last-child") return PseudoClassKind::NthLastChild;
  if (lo == "nth-of-type") return PseudoClassKind::NthOfType;
  if (lo == "nth-last-of-type") return PseudoClassKind::NthLastOfType;
  if (lo == "not") return PseudoClassKind::Not;
  if (lo == "is" || lo == "matches" || lo == "-webkit-any" || lo == "-moz-any" || lo == "any") return PseudoClassKind::Is;
  if (lo == "where") return PseudoClassKind::Where;
  if (lo == "has") return PseudoClassKind::Has;
  if (lo == "link") return PseudoClassKind::Link;
  if (lo == "any-link") return PseudoClassKind::AnyLink;
  if (lo == "visited") return PseudoClassKind::Visited;
  if (lo == "checked") return PseudoClassKind::Checked;
  if (lo == "indeterminate") return PseudoClassKind::Indeterminate;
  if (lo == "disabled") return PseudoClassKind::Disabled;
  if (lo == "enabled") return PseudoClassKind::Enabled;
  if (lo == "required") return PseudoClassKind::Required;
  if (lo == "optional") return PseudoClassKind::Optional;
  if (lo == "read-only") return PseudoClassKind::ReadOnly;
  if (lo == "read-write") return PseudoClassKind::ReadWrite;
  if (lo == "placeholder-shown") return PseudoClassKind::PlaceholderShown;
  if (lo == "default") return PseudoClassKind::Default;
  if (lo == "valid") return PseudoClassKind::Valid;
  if (lo == "invalid") return PseudoClassKind::Invalid;
  if (lo == "in-range") return PseudoClassKind::InRange;
  if (lo == "out-of-range") return PseudoClassKind::OutOfRange;
  if (lo == "user-valid") return PseudoClassKind::UserValid;
  if (lo == "user-invalid") return PseudoClassKind::UserInvalid;
  if (lo == "autofill" || lo == ":-webkit-autofill") return PseudoClassKind::Autofill;
  if (lo == "defined") return PseudoClassKind::Defined;
  if (lo == "fullscreen") return PseudoClassKind::Fullscreen;
  if (lo == "modal") return PseudoClassKind::Modal;
  if (lo == "popover-open") return PseudoClassKind::PopoverOpen;
  if (lo == "open") return PseudoClassKind::Open;
  if (lo == "playing") return PseudoClassKind::Playing;
  if (lo == "paused") return PseudoClassKind::Paused;
  if (lo == "muted") return PseudoClassKind::Muted;
  if (lo == "focus") return PseudoClassKind::Focus;
  if (lo == "focus-within") return PseudoClassKind::FocusWithin;
  if (lo == "focus-visible") return PseudoClassKind::FocusVisible;
  if (lo == "hover") return PseudoClassKind::Hover;
  if (lo == "active") return PseudoClassKind::Active;
  if (lo == "target") return PseudoClassKind::Target;
  if (lo == "target-within") return PseudoClassKind::TargetWithin;
  if (lo == "lang") return PseudoClassKind::Lang;
  if (lo == "dir") return PseudoClassKind::Dir;
  if (lo == "scope") return PseudoClassKind::Scope;
  if (lo == "blank") return PseudoClassKind::Blank;
  if (lo == "nth-col") return PseudoClassKind::NthCol;
  if (lo == "nth-last-col") return PseudoClassKind::NthLastCol;
  if (lo == "local-link") return PseudoClassKind::LocalLink;
  return PseudoClassKind::Unknown;
}

PseudoElement pseudo_element_from_name(std::string_view lo) {
  if (lo == "before") return PseudoElement::Before;
  if (lo == "after") return PseudoElement::After;
  if (lo == "first-line") return PseudoElement::FirstLine;
  if (lo == "first-letter") return PseudoElement::FirstLetter;
  if (lo == "marker") return PseudoElement::Marker;
  if (lo == "placeholder") return PseudoElement::Placeholder;
  if (lo == "selection") return PseudoElement::Selection;
  if (lo == "backdrop") return PseudoElement::Backdrop;
  if (lo == "file-selector-button") return PseudoElement::FileSelectorButton;
  if (lo == "highlight") return PseudoElement::Highlight;
  if (lo == "view-transition") return PseudoElement::ViewTransition;
  if (lo == "view-transition-group") return PseudoElement::ViewTransitionGroup;
  if (lo == "view-transition-image-pair") return PseudoElement::ViewTransitionImagePair;
  if (lo == "view-transition-old") return PseudoElement::ViewTransitionOld;
  if (lo == "view-transition-new") return PseudoElement::ViewTransitionNew;
  return PseudoElement::Unknown;
}

// Finds a standalone "of" keyword at top level (used by :nth-child(An+B of S)).
size_t find_of_keyword(std::string_view s) {
  int paren = 0;
  int bracket = 0;
  char quote = 0;
  for (size_t i = 0; i < s.size(); ++i) {
    const char c = s[i];
    if (quote != 0) {
      if (c == '\\') ++i;
      else if (c == quote) quote = 0;
      continue;
    }
    if (c == '\\') { ++i; continue; }
    if (c == '"' || c == '\'') quote = c;
    else if (c == '(') ++paren;
    else if (c == ')' && paren > 0) --paren;
    else if (c == '[') ++bracket;
    else if (c == ']' && bracket > 0) --bracket;
    else if (paren == 0 && bracket == 0 && (c == 'o' || c == 'O') && i + 1 < s.size() &&
             (s[i + 1] == 'f' || s[i + 1] == 'F')) {
      const bool before_ok = i == 0 || is_ws(s[i - 1]);
      const bool after_ok = i + 2 >= s.size() || is_ws(s[i + 2]);
      if (before_ok && after_ok) return i;
    }
  }
  return std::string_view::npos;
}

bool parse_compound(std::string_view s, size_t& i, CompoundSelector& out, bool& saw_pseudo_el,
                    const NamespaceMap* namespaces);

bool parse_complex(std::string_view text, bool allow_relative, ComplexSelector& out,
                   const NamespaceMap* namespaces) {
  out = ComplexSelector{};
  size_t i = 0;
  while (i < text.size() && is_ws(text[i])) ++i;
  if (i >= text.size()) return false;
  if (text[i] == '>' || text[i] == '+' || text[i] == '~') {
    if (!allow_relative) return false;
    out.leading = text[i];
    ++i;
    while (i < text.size() && is_ws(text[i])) ++i;
    if (i >= text.size()) return false;
  }
  bool saw_pseudo_el = false;
  for (;;) {
    CompoundSelector comp;
    bool comp_pseudo = false;
    if (!parse_compound(text, i, comp, comp_pseudo, namespaces)) return false;
    out.compounds.push_back(std::move(comp));
    if (comp_pseudo) {
      const SimpleSelector& last = out.compounds.back().parts.back();
      out.pseudo = last.pseudo_el;
      out.pseudo_name = last.value;
      out.compounds.back().parts.pop_back();
      saw_pseudo_el = true;
      while (i < text.size() && is_ws(text[i])) ++i;
      if (i < text.size()) return false;  // pseudo-element must be last
      break;
    }
    const size_t ws_start = i;
    while (i < text.size() && is_ws(text[i])) ++i;
    if (i >= text.size()) break;
    const char c = text[i];
    if (c == '|' && i + 1 < text.size() && text[i + 1] == '|') {
      out.combinators.push_back('|');
      i += 2;
      while (i < text.size() && is_ws(text[i])) ++i;
      if (i >= text.size()) return false;
    } else if (c == '>' || c == '+' || c == '~') {
      out.combinators.push_back(c);
      ++i;
      while (i < text.size() && is_ws(text[i])) ++i;
      if (i >= text.size()) return false;
    } else if (i > ws_start) {
      out.combinators.push_back(' ');
    } else {
      return false;
    }
  }
  (void)saw_pseudo_el;
  if (out.compounds.empty()) return false;
  return true;
}

bool parse_compound(std::string_view s, size_t& i, CompoundSelector& out, bool& saw_pseudo_el,
                    const NamespaceMap* namespaces) {
  saw_pseudo_el = false;
  if (i >= s.size()) return false;
  auto at_ident = [&]() {
    if (i >= s.size()) return false;
    const char c = s[i];
    if (is_digit(c) || c == '-') return false;
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '\\' ||
           static_cast<unsigned char>(c) >= 0x80;
  };
  auto ns_uri_for_prefix = [&](const std::string& prefix, std::string& uri) {
    if (namespaces == nullptr) return false;
    const auto it = namespaces->find(prefix);
    if (it == namespaces->end()) return false;
    uri = it->second;
    return true;
  };
  auto apply_default_ns = [&](SimpleSelector& sel) {
    if (namespaces == nullptr) return;
    const auto it = namespaces->find(std::string());
    if (it != namespaces->end()) {
      sel.ns_mode = SimpleSelector::NsMode::Uri;
      sel.ns_uri = it->second;
    }
  };
  // Type / universal / parent reference.
  if (s[i] == '&') {
    SimpleSelector sel;
    sel.kind = SimpleSelector::Kind::ParentRef;
    out.parts.push_back(sel);
    ++i;
  } else {
    bool saw_type = false;
    bool need_local = false;
    bool explicit_ns = false;
    bool any_ns = false;
    bool universal = false;
    std::string ns_uri;
    std::string tag;
    if (s[i] == '*') {
      if (i + 1 < s.size() && s[i + 1] == '|') {
        explicit_ns = true;
        any_ns = true;
        i += 2;
        need_local = true;
      } else {
        saw_type = true;
        universal = true;
        ++i;
      }
    } else if (s[i] == '|') {
      explicit_ns = true;
      any_ns = false;
      ns_uri.clear();
      ++i;
      need_local = true;
    } else if (at_ident()) {
      std::string first;
      if (!read_css_ident(s, i, first)) return false;
      if (i < s.size() && s[i] == '|' && !(i + 1 < s.size() && s[i + 1] == '=')) {
        ++i;
        if (!ns_uri_for_prefix(first, ns_uri)) return false;
        explicit_ns = true;
        any_ns = false;
        need_local = true;
      } else {
        saw_type = true;
        tag = std::move(first);
      }
    } else if (s[i] != '#' && s[i] != '.' && s[i] != '[' && s[i] != ':') {
      return false;
    }
    if (need_local) {
      if (i >= s.size()) return false;
      if (s[i] == '*') {
        universal = true;
        ++i;
      } else {
        if (!read_css_ident(s, i, tag)) return false;
      }
      saw_type = true;
    }
    if (saw_type) {
      SimpleSelector sel;
      sel.kind = universal ? SimpleSelector::Kind::Universal : SimpleSelector::Kind::Tag;
      if (!universal) sel.name = lower_str(tag);
      if (explicit_ns) {
        if (!any_ns) {
          sel.ns_mode = SimpleSelector::NsMode::Uri;
          sel.ns_uri = std::move(ns_uri);
        }
      } else {
        apply_default_ns(sel);
      }
      out.parts.push_back(std::move(sel));
    }
  }
  // Suffixes.
  while (i < s.size()) {
    const char c = s[i];
    if (c == '#') {
      ++i;
      std::string id;
      if (!read_css_ident(s, i, id)) return false;
      SimpleSelector sel;
      sel.kind = SimpleSelector::Kind::Id;
      sel.name = id;
      out.parts.push_back(sel);
    } else if (c == '.') {
      ++i;
      std::string cls;
      if (!read_css_ident(s, i, cls)) return false;
      SimpleSelector sel;
      sel.kind = SimpleSelector::Kind::Class;
      sel.name = cls;
      out.parts.push_back(sel);
    } else if (c == '[') {
      SimpleSelector sel;
      sel.kind = SimpleSelector::Kind::Attr;
      if (!parse_attr_selector(s, i, sel, namespaces)) return false;
      out.parts.push_back(sel);
    } else if (c == ':') {
      const bool double_colon = i + 1 < s.size() && s[i + 1] == ':';
      i += double_colon ? 2 : 1;
      std::string pname;
      if (!read_css_ident(s, i, pname)) return false;
      const std::string plo = lower_str(pname);
      std::string_view arg;
      bool has_arg = false;
      if (i < s.size() && s[i] == '(') {
        const size_t close = find_matching_paren(s, i);
        if (close == std::string_view::npos) return false;
        arg = s.substr(i + 1, close - i - 1);
        has_arg = true;
        i = close + 1;
      }
      if (double_colon || (!has_arg && (plo == "before" || plo == "after" || plo == "first-line" ||
                                        plo == "first-letter"))) {
        const bool functional_ok = plo == "highlight" || plo == "view-transition-group" ||
                                   plo == "view-transition-image-pair" || plo == "view-transition-old" ||
                                   plo == "view-transition-new";
        if (plo == "highlight" && (!has_arg || trim_sv(arg).empty())) return false;
        if (plo == "view-transition" && has_arg) return false;
        if (has_arg && !functional_ok) {
          // Unknown functional pseudo-elements stay parsed as Unknown; keep arg
          // text in the selector for diagnostics/CSSOM serialization.
        }
        SimpleSelector sel;
        sel.kind = SimpleSelector::Kind::PseudoElement;
        sel.name = plo;
        sel.pseudo_el = pseudo_element_from_name(plo);
        if (has_arg) sel.value = std::string(trim_sv(arg));
        out.parts.push_back(sel);
        saw_pseudo_el = true;
        break;
      }
      SimpleSelector sel;
      sel.kind = SimpleSelector::Kind::PseudoClass;
      sel.name = plo;
      sel.pseudo = pseudo_class_from_name(plo);
      switch (sel.pseudo) {
        case PseudoClassKind::Not:
        case PseudoClassKind::Is:
        case PseudoClassKind::Where:
        case PseudoClassKind::Has: {
          if (!has_arg) {
            if (sel.pseudo == PseudoClassKind::Is || sel.pseudo == PseudoClassKind::Where) break;
            return false;
          }
          const bool forgiving = sel.pseudo == PseudoClassKind::Is || sel.pseudo == PseudoClassKind::Where ||
                                 sel.pseudo == PseudoClassKind::Has;
          auto list = std::make_shared<SelectorList>();
          if (!parse_selector_list(arg, sel.pseudo == PseudoClassKind::Has, forgiving, *list, namespaces)) {
            if (sel.pseudo == PseudoClassKind::Not) return false;
            // Forgiving lists keep whatever parsed; an empty list matches nothing.
          }
          sel.list_arg = list;
          break;
        }
        case PseudoClassKind::NthChild:
        case PseudoClassKind::NthLastChild:
        case PseudoClassKind::NthOfType:
        case PseudoClassKind::NthLastOfType: {
          if (!has_arg) return false;
          std::string_view anb = arg;
          if (sel.pseudo == PseudoClassKind::NthChild || sel.pseudo == PseudoClassKind::NthLastChild) {
            const size_t ofpos = find_of_keyword(arg);
            if (ofpos != std::string_view::npos) {
              anb = arg.substr(0, ofpos);
              auto list = std::make_shared<SelectorList>();
              if (!parse_selector_list(arg.substr(ofpos + 2), false, false, *list, namespaces)) return false;
              sel.list_arg = list;
            }
          }
          if (!parse_an_plus_b(anb, sel.nth_a, sel.nth_b)) return false;
          break;
        }
        case PseudoClassKind::NthCol:
        case PseudoClassKind::NthLastCol: {
          if (!has_arg) return false;
          if (!parse_an_plus_b(arg, sel.nth_a, sel.nth_b)) return false;
          break;
        }
        case PseudoClassKind::Lang:
        case PseudoClassKind::Dir: {
          if (!has_arg) return false;
          std::string a = std::string(trim_sv(arg));
          if (a.size() >= 2 && (a.front() == '"' || a.front() == '\'') && a.back() == a.front())
            a = a.substr(1, a.size() - 2);
          sel.value = lower_str(a);
          break;
        }
        case PseudoClassKind::LocalLink: {
          if (!has_arg) break;
          const std::string_view a = trim_sv(arg);
          if (a.empty()) return false;
          long long n = 0;
          for (char ch : a) {
            if (!is_digit(ch)) return false;
            if (n > 1000000000LL) return false;
            n = n * 10 + (ch - '0');
          }
          sel.value = std::to_string(n);
          break;
        }
        default:
          break;
      }
      out.parts.push_back(sel);
    } else {
      break;
    }
  }
  return !out.parts.empty();
}

bool ws_token_equals(std::string_view list, std::string_view want) {
  if (want.empty()) return false;
  size_t pos = 0;
  while (pos < list.size()) {
    const size_t hit = list.find(want, pos);
    if (hit == std::string_view::npos) return false;
    const bool left_ok = hit == 0 || is_ws(list[hit - 1]);
    const size_t end = hit + want.size();
    const bool right_ok = end == list.size() || is_ws(list[end]);
    if (left_ok && right_ok) return true;
    pos = hit + 1;
  }
  return false;
}

bool is_doc_root(const Node& el) {
  return el.parent != nullptr && el.parent->type == NodeType::Document;
}

bool is_descendant_or_self(const Node* node, const Node* anc) {
  if (node == nullptr || anc == nullptr) return false;
  for (const Node* p = node; p != nullptr; p = p->parent) {
    if (p == anc) return true;
  }
  return false;
}

std::string attr_value(const Node& el, std::string_view name) {
  const std::string* a = el.attr(name);
  return a != nullptr ? *a : std::string();
}

std::vector<std::string> url_path_segments(const std::string& path) {
  std::vector<std::string> out;
  size_t i = 0;
  while (i < path.size()) {
    while (i < path.size() && path[i] == '/') ++i;
    if (i >= path.size()) break;
    size_t start = i;
    while (i < path.size() && path[i] != '/') ++i;
    out.push_back(path.substr(start, i - start));
  }
  return out;
}

bool local_link_matches(const Node& el, const MatchState& state, std::string_view arg) {
  const bool is_link_tag = ieq(el.name, "a") || ieq(el.name, "area") || ieq(el.name, "link");
  if (!is_link_tag) return false;
  const std::string* href = el.attr("href");
  if (href == nullptr) return false;
  if (state.document_url.empty()) return false;
  const auto doc = net::parse_url(state.document_url);
  if (!doc) return false;
  const auto target = net::parse_url(*href, &*doc);
  if (!target) return false;
  const bool functional = !arg.empty();
  if (!functional) {
    // Strip fragments from both URLs; every other component must match.
    return target->serialize(false) == doc->serialize(false);
  }
  // Functional :local-link(n) compares origin and the first n path segments;
  // credentials, query and fragment are ignored. Non-hierarchical document
  // URLs (e.g. about:blank) never match.
  if (!doc->is_special() || doc->path.empty() || doc->path.front() != '/') return false;
  if (target->scheme != doc->scheme || target->host != doc->host ||
      target->effective_port() != doc->effective_port()) return false;
  long long n = 0;
  for (char ch : arg) {
    if (ch < '0' || ch > '9') return false;
    n = n * 10 + (ch - '0');
    if (n > 1000000000LL) n = 1000000000LL;
  }
  const std::vector<std::string> dseg = url_path_segments(doc->path);
  if (static_cast<size_t>(n) > dseg.size()) return false;
  const std::vector<std::string> tseg = url_path_segments(target->path);
  if (tseg.size() < static_cast<size_t>(n)) return false;
  for (size_t i = 0; i < static_cast<size_t>(n); ++i) {
    if (tseg[i] != dseg[i]) return false;
  }
  return true;
}

bool has_attr_ci(const Node& el, std::string_view name) { return el.attr(name) != nullptr; }

bool is_disabled_el(const Node& el) {
  const std::string tag = lower_name(el);
  const bool form_el = tag == "button" || tag == "input" || tag == "select" || tag == "textarea" ||
                       tag == "optgroup" || tag == "option" || tag == "fieldset" || tag == "menuitem";
  if (!form_el) return false;
  if (has_attr_ci(el, "disabled")) return true;
  if (tag == "option" && el.parent != nullptr && el.parent->is_element("optgroup") && has_attr_ci(*el.parent, "disabled"))
    return true;
  return false;
}

std::string value_of(const Node& el) {
  const std::string* v = el.attr("value");
  if (v != nullptr) return *v;
  std::string text;
  for (const auto& ch : el.children) {
    if (ch && ch->type == NodeType::Text) text += ch->text;
  }
  return text;
}

bool value_empty(const Node& el, const MatchState& state) {
  if (state.live_text_empty) {
    const int r = state.live_text_empty(el);
    if (r >= 0) return r != 0;
  }
  return trim_sv(value_of(el)).empty();
}

bool parse_double_simple(std::string_view t, double& out) {
  t = trim_sv(t);
  if (t.empty()) return false;
  size_t i = 0;
  bool neg = false;
  if (t[i] == '+' || t[i] == '-') {
    neg = t[i] == '-';
    ++i;
  }
  bool digits = false;
  double v = 0;
  while (i < t.size() && is_digit(t[i])) {
    v = v * 10 + static_cast<double>(t[i] - '0');
    digits = true;
    ++i;
  }
  if (i < t.size() && t[i] == '.') {
    ++i;
    double scale = 0.1;
    while (i < t.size() && is_digit(t[i])) {
      v += static_cast<double>(t[i] - '0') * scale;
      scale *= 0.1;
      digits = true;
      ++i;
    }
  }
  if (!digits || i != t.size()) return false;
  out = neg ? -v : v;
  return true;
}

struct ValidState {
  bool has_constraints = false;
  bool invalid = false;
  bool has_range = false;
  bool out_of_range = false;
};

ValidState compute_validity(const Node& el, const MatchState& state) {
  ValidState vs;
  const std::string tag = lower_name(el);
  if (tag != "input" && tag != "select" && tag != "textarea") return vs;
  const std::string type = lower_str(attr_value(el, "type"));
  const std::string val = value_of(el);
  const bool empty = value_empty(el, state);
  if (has_attr_ci(el, "required")) {
    vs.has_constraints = true;
    if (empty) vs.invalid = true;
  }
  if (tag == "input") {
    if (type == "email" && !empty) {
      vs.has_constraints = true;
      if (val.find('@') == std::string::npos) vs.invalid = true;
    }
    if (type == "url" && !empty) {
      vs.has_constraints = true;
      if (val.find(':') == std::string::npos) vs.invalid = true;
    }
    if (type == "number" && !empty) {
      double d = 0;
      if (!parse_double_simple(val, d)) {
        vs.has_constraints = true;
        vs.invalid = true;
      }
    }
    const bool numeric_type = type == "number" || type == "range";
    if (numeric_type && (has_attr_ci(el, "min") || has_attr_ci(el, "max"))) {
      double num = 0;
      const bool ok = parse_double_simple(empty ? std::string_view("0") : std::string_view(val), num);
      if (ok) {
        vs.has_range = true;
        double dmin = 0, dmax = 0;
        const std::string min_s = attr_value(el, "min");
        const std::string max_s = attr_value(el, "max");
        if (!min_s.empty() && parse_double_simple(min_s, dmin) && num < dmin) vs.out_of_range = true;
        if (!max_s.empty() && parse_double_simple(max_s, dmax) && num > dmax) vs.out_of_range = true;
      }
    }
  }
  return vs;
}

bool ancestor_lang(const Node& el, std::string& lang) {
  for (const Node* p = &el; p != nullptr; p = p->parent) {
    if (!p->is_element()) continue;
    const std::string* a = p->attr("lang");
    if (a != nullptr) {
      lang = lower_str(*a);
      return true;
    }
  }
  return false;
}

bool ancestor_dir(const Node& el, std::string& dir) {
  for (const Node* p = &el; p != nullptr; p = p->parent) {
    if (!p->is_element()) continue;
    const std::string* a = p->attr("dir");
    if (a != nullptr) {
      dir = lower_str(trim_sv(*a));
      return true;
    }
  }
  return false;
}

std::string_view attr_prefix_uri(std::string_view prefix) {
  if (prefix == "xlink") return "http://www.w3.org/1999/xlink";
  if (prefix == "xml") return "http://www.w3.org/XML/1998/namespace";
  if (prefix == "xmlns") return "http://www.w3.org/2000/xmlns/";
  return {};
}

std::string_view namespace_uri_of(const Node& el) {
  switch (el.ns) {
    case Namespace::Html: return "http://www.w3.org/1999/xhtml";
    case Namespace::Svg: return "http://www.w3.org/2000/svg";
    case Namespace::MathMl: return "http://www.w3.org/1998/Math/MathML";
  }
  return {};
}

int span_attr(const Node& el, const char* name, int def) {
  const std::string* v = el.attr(name);
  if (v == nullptr) return def;
  std::string_view s = trim_sv(*v);
  if (s.empty()) return def;
  long n = 0;
  for (char c : s) {
    if (!is_digit(c)) return def;
    if (n < 100000) n = n * 10 + (c - '0');
  }
  if (n < 1) return def;
  return static_cast<int>(std::min<long>(n, 1000));
}

const Node* nearest_table(const Node& el) {
  for (const Node* p = el.parent; p != nullptr; p = p->parent) {
    if (p->is_element() && lower_name(*p) == "table") return p;
  }
  return nullptr;
}

bool is_table_cell(const Node& el) {
  if (!el.is_element()) return false;
  const std::string tag = lower_name(el);
  return (tag == "td" || tag == "th") && nearest_table(el) != nullptr;
}

struct TableGridInfo {
  std::map<const Node*, std::pair<int, int>> cell_pos;  // start column (1-based), colspan
  int total_cols = 0;
};

TableGridInfo build_table_grid(const Node& table) {
  TableGridInfo info;
  std::vector<const Node*> rows;
  std::function<void(const Node*)> collect_rows = [&](const Node* parent) {
    for (const auto& ch : parent->children) {
      if (!ch || !ch->is_element()) continue;
      const std::string tag = lower_name(*ch);
      if (tag == "table") continue;
      if (tag == "tr") {
        rows.push_back(ch.get());
      } else if (tag == "thead" || tag == "tbody" || tag == "tfoot") {
        collect_rows(ch.get());
      }
    }
  };
  collect_rows(&table);
  std::vector<std::map<int, const Node*>> occupied(rows.size());
  for (size_t r = 0; r < rows.size(); ++r) {
    int col = 0;
    for (const auto& ch : rows[r]->children) {
      if (!ch || !ch->is_element()) continue;
      const std::string tag = lower_name(*ch);
      if (tag != "td" && tag != "th") continue;
      while (occupied[r].find(col) != occupied[r].end()) ++col;
      const int colspan = span_attr(*ch, "colspan", 1);
      const int rowspan = span_attr(*ch, "rowspan", 1);
      info.cell_pos[ch.get()] = {col + 1, colspan};
      const size_t end_row = std::min(rows.size(), r + static_cast<size_t>(rowspan));
      for (size_t rr = r; rr < end_row; ++rr) {
        for (int c = col; c < col + colspan; ++c) occupied[rr].emplace(c, ch.get());
      }
      col += colspan;
      while (occupied[r].find(col) != occupied[r].end()) ++col;
    }
  }
  for (const auto& row : occupied) {
    for (const auto& kv : row) info.total_cols = std::max(info.total_cols, kv.first + 1);
  }
  return info;
}

struct TableColRange {
  const Node* node = nullptr;
  int start = 1;
  int span = 1;
};

std::vector<TableColRange> table_column_elements(const Node& table) {
  std::vector<TableColRange> out;
  int cursor = 0;
  for (const auto& ch : table.children) {
    if (!ch || !ch->is_element()) continue;
    const std::string tag = lower_name(*ch);
    if (tag == "colgroup") {
      bool has_cols = false;
      for (const auto& gc : ch->children) {
        if (gc && gc->is_element() && lower_name(*gc) == "col") {
          has_cols = true;
          break;
        }
      }
      const int group_start = cursor + 1;
      int group_span = 0;
      if (has_cols) {
        for (const auto& gc : ch->children) {
          if (!gc || !gc->is_element() || lower_name(*gc) != "col") continue;
          const int sp = span_attr(*gc, "span", 1);
          out.push_back(TableColRange{gc.get(), cursor + 1, sp});
          cursor += sp;
          group_span += sp;
        }
      } else {
        const int sp = span_attr(*ch, "span", 1);
        cursor += sp;
        group_span += sp;
      }
      if (group_span > 0) out.push_back(TableColRange{ch.get(), group_start, group_span});
    } else if (tag == "col") {
      const int sp = span_attr(*ch, "span", 1);
      out.push_back(TableColRange{ch.get(), cursor + 1, sp});
      cursor += sp;
    }
  }
  return out;
}

bool has_descendant_id(const Node& el, std::string_view id) {
  for (const auto& ch : el.children) {
    if (!ch) continue;
    if (ch->is_element()) {
      const std::string* cid = ch->attr("id");
      if (cid != nullptr && *cid == id) return true;
      if (has_descendant_id(*ch, id)) return true;
    }
  }
  return false;
}

bool matches_complex_impl(const ComplexSelector& sel, const Node& el, const MatchState& state, const Node* scope,
                          const Node* anchor);

bool matches_compound(const CompoundSelector& comp, const Node& el, const MatchState& state, const Node* scope,
                      const Node* anchor) {
  for (const SimpleSelector& ss : comp.parts) {
    switch (ss.kind) {
      case SimpleSelector::Kind::Universal:
        if (ss.ns_mode == SimpleSelector::NsMode::Uri &&
            (!el.is_element() || namespace_uri_of(el) != ss.ns_uri))
          return false;
        break;
      case SimpleSelector::Kind::ParentRef:
        break;
      case SimpleSelector::Kind::PseudoElement:
        break;
      case SimpleSelector::Kind::Tag:
        if (!el.is_element() || !ieq(el.name, ss.name)) return false;
        if (ss.ns_mode == SimpleSelector::NsMode::Uri && namespace_uri_of(el) != ss.ns_uri) return false;
        break;
      case SimpleSelector::Kind::Id: {
        const std::string* id = el.attr("id");
        if (id == nullptr || *id != ss.name) return false;
        break;
      }
      case SimpleSelector::Kind::Class: {
        const std::string* cls = el.attr("class");
        if (cls == nullptr || !ws_token_equals(*cls, ss.name)) return false;
        break;
      }
      case SimpleSelector::Kind::Attr: {
        const std::string* av = nullptr;
        for (const Attr& a : el.attrs) {
          if (a.name != ss.name) continue;
          if (ss.ns_mode == SimpleSelector::NsMode::Any || attr_prefix_uri(a.prefix) == ss.ns_uri) {
            av = &a.value;
            break;
          }
        }
        if (av == nullptr) return false;
        if (ss.attr_op == AttrOp::Exists) break;
        std::string have_buf;
        std::string want_buf;
        std::string_view have = *av;
        std::string_view want = ss.value;
        if (ss.attr_ci) {
          have_buf = lower_str(have);
          want_buf = lower_str(want);
          have = have_buf;
          want = want_buf;
        }
        if (ss.attr_op == AttrOp::Equals) {
          if (have != want) return false;
        } else if (ss.attr_op == AttrOp::Includes) {
          if (want.empty() || want.find_first_of(" \t\n\r\f") != std::string::npos) return false;
          if (!ws_token_equals(have, want)) return false;
        } else if (ss.attr_op == AttrOp::DashMatch) {
          if (!(have == want || (have.size() > want.size() && have.compare(0, want.size(), want) == 0 &&
                                 have[want.size()] == '-')))
            return false;
        } else if (ss.attr_op == AttrOp::Prefix) {
          if (want.empty() || have.size() < want.size() || have.compare(0, want.size(), want) != 0) return false;
        } else if (ss.attr_op == AttrOp::Suffix) {
          if (want.empty() || have.size() < want.size() ||
              have.compare(have.size() - want.size(), want.size(), want) != 0)
            return false;
        } else if (ss.attr_op == AttrOp::Substring) {
          if (want.empty() || have.find(want) == std::string::npos) return false;
        }
        break;
      }
      case SimpleSelector::Kind::PseudoClass: {
        const PseudoClassKind pk = ss.pseudo;
        switch (pk) {
          case PseudoClassKind::Root:
            if (!is_doc_root(el) || (scope != nullptr && &el != scope)) return false;
            break;
          case PseudoClassKind::Empty: {
            for (const auto& ch : el.children) {
              if (!ch) continue;
              if (ch->is_element()) return false;
              if (ch->type == NodeType::Text && !ch->text.empty()) return false;
            }
            break;
          }
          case PseudoClassKind::FirstChild:
            if (prev_element(el) != nullptr) return false;
            break;
          case PseudoClassKind::LastChild:
            if (next_element(el) != nullptr) return false;
            break;
          case PseudoClassKind::OnlyChild:
            if (prev_element(el) != nullptr || next_element(el) != nullptr) return false;
            break;
          case PseudoClassKind::FirstOfType:
            if (child_index(el, true) != 1) return false;
            break;
          case PseudoClassKind::LastOfType:
            if (child_index(el, true) != child_count(el, true)) return false;
            break;
          case PseudoClassKind::OnlyOfType:
            if (child_count(el, true) != 1) return false;
            break;
          case PseudoClassKind::NthCol:
          case PseudoClassKind::NthLastCol: {
            if (!is_table_cell(el)) return false;
            const Node* table = nearest_table(el);
            if (table == nullptr) return false;
            const TableGridInfo grid = build_table_grid(*table);
            const auto it = grid.cell_pos.find(&el);
            if (it == grid.cell_pos.end() || grid.total_cols <= 0) return false;
            const bool from_end = pk == PseudoClassKind::NthLastCol;
            bool any = false;
            for (int c = it->second.first; c < it->second.first + it->second.second; ++c) {
              const int idx = from_end ? grid.total_cols - c + 1 : c;
              if (idx >= 1 && nth_matches(ss.nth_a, ss.nth_b, idx)) {
                any = true;
                break;
              }
            }
            if (!any) return false;
            break;
          }
          case PseudoClassKind::Blank: {
            const std::string tag = lower_name(el);
            bool input_like = tag == "textarea";
            if (tag == "input") {
              const std::string type = lower_str(attr_value(el, "type"));
              input_like = type.empty() || type == "text" || type == "search" || type == "url" ||
                           type == "tel" || type == "email" || type == "password" || type == "number";
            }
            if (!input_like || !value_empty(el, state)) return false;
            break;
          }
          case PseudoClassKind::TargetWithin: {
            if (state.target_id.empty()) return false;
            const std::string* id = el.attr("id");
            if ((id == nullptr || *id != state.target_id) && !has_descendant_id(el, state.target_id)) return false;
            break;
          }
          case PseudoClassKind::NthChild:
          case PseudoClassKind::NthLastChild:
          case PseudoClassKind::NthOfType:
          case PseudoClassKind::NthLastOfType: {
            const bool of_type = pk == PseudoClassKind::NthOfType || pk == PseudoClassKind::NthLastOfType;
            const bool from_end = pk == PseudoClassKind::NthLastChild || pk == PseudoClassKind::NthLastOfType;
            const bool has_of = ss.list_arg != nullptr;
            int idx = 0;
            if (has_of) {
              std::vector<const Node*> filtered;
              if (el.parent != nullptr) {
                for (const auto& ch : el.parent->children) {
                  if (!ch || !ch->is_element()) continue;
                  if (matches_selector_list_internal(*ss.list_arg, *ch, state, scope)) filtered.push_back(ch.get());
                }
              } else if (matches_selector_list_internal(*ss.list_arg, el, state, scope)) {
                filtered.push_back(&el);
              }
              for (size_t k = 0; k < filtered.size(); ++k) {
                if (filtered[k] == &el) {
                  idx = from_end ? static_cast<int>(filtered.size() - k)
                                 : static_cast<int>(k + 1);
                  break;
                }
              }
              if (idx == 0) return false;
            } else {
              idx = child_index(el, of_type);
              if (from_end) idx = child_count(el, of_type) - idx + 1;
            }
            (void)nth_child;
            if (!nth_matches(ss.nth_a, ss.nth_b, idx)) return false;
            break;
          }
          case PseudoClassKind::Not:
            if (ss.list_arg && matches_selector_list_internal(*ss.list_arg, el, state, scope)) return false;
            break;
          case PseudoClassKind::Is:
          case PseudoClassKind::Where:
            if (!ss.list_arg || !matches_selector_list_internal(*ss.list_arg, el, state, scope)) return false;
            break;
          case PseudoClassKind::Has: {
            if (!ss.list_arg) return false;
            bool any = false;
            for (const ComplexSelector& rel : ss.list_arg->selectors) {
              const char lead = rel.leading == 0 ? ' ' : rel.leading;
              std::vector<const Node*> cands;
              if (lead == '>' || lead == ' ') {
                std::vector<const Node*> stack;
                for (const auto& ch : el.children) {
                  if (ch && ch->is_element()) stack.push_back(ch.get());
                }
                while (!stack.empty()) {
                  const Node* n = stack.back();
                  stack.pop_back();
                  cands.push_back(n);
                  if (lead == ' ') {
                    for (const auto& ch : n->children) {
                      if (ch && ch->is_element()) stack.push_back(ch.get());
                    }
                  }
                }
              } else if (lead == '+') {
                if (const Node* n = next_element(el)) cands.push_back(n);
              } else if (lead == '~') {
                for (const Node* n = next_element(el); n != nullptr; n = next_element(*n)) cands.push_back(n);
              }
              for (const Node* cand : cands) {
                if (matches_complex_impl(rel, *cand, state, scope, &el)) {
                  any = true;
                  break;
                }
              }
              if (any) break;
            }
            if (!any) return false;
            break;
          }
          case PseudoClassKind::Link:
          case PseudoClassKind::AnyLink: {
            const bool is_link_tag = ieq(el.name, "a") || ieq(el.name, "area") || ieq(el.name, "link");
            if (!is_link_tag || !has_attr_ci(el, "href")) return false;
            break;
          }
          case PseudoClassKind::Visited:
            return false;
          case PseudoClassKind::LocalLink:
            if (!local_link_matches(el, state, ss.value)) return false;
            break;
          case PseudoClassKind::Checked: {
            if (state.live_checked) {
              const int r = state.live_checked(el);
              if (r >= 0) {
                if (r == 0) return false;
                break;
              }
            }
            if (ieq(el.name, "input")) {
              const std::string type = lower_str(attr_value(el, "type"));
              if ((type == "checkbox" || type == "radio") && has_attr_ci(el, "checked")) break;
              return false;
            }
            if (ieq(el.name, "option") && has_attr_ci(el, "selected")) break;
            return false;
          }
          case PseudoClassKind::Indeterminate:
            return false;
          case PseudoClassKind::Disabled:
            if (!is_disabled_el(el)) return false;
            break;
          case PseudoClassKind::Enabled: {
            const std::string tag = lower_name(el);
            const bool form_el = tag == "button" || tag == "input" || tag == "select" || tag == "textarea" ||
                                 tag == "optgroup" || tag == "option" || tag == "fieldset" || tag == "menuitem";
            if (!form_el || is_disabled_el(el)) return false;
            break;
          }
          case PseudoClassKind::Required:
          case PseudoClassKind::Optional: {
            if (!ieq(el.name, "input") && !ieq(el.name, "select") && !ieq(el.name, "textarea")) return false;
            const bool req = has_attr_ci(el, "required");
            if (pk == PseudoClassKind::Required && !req) return false;
            if (pk == PseudoClassKind::Optional && req) return false;
            break;
          }
          case PseudoClassKind::ReadOnly:
          case PseudoClassKind::ReadWrite: {
            bool rw = false;
            if (ieq(el.name, "input") || ieq(el.name, "textarea")) {
              rw = !has_attr_ci(el, "readonly") && !is_disabled_el(el);
            } else if (const std::string ce = lower_str(attr_value(el, "contenteditable")); !ce.empty()) {
              rw = ce != "false";
            }
            if (pk == PseudoClassKind::ReadWrite && !rw) return false;
            if (pk == PseudoClassKind::ReadOnly && rw) return false;
            break;
          }
          case PseudoClassKind::PlaceholderShown: {
            if ((!ieq(el.name, "input") && !ieq(el.name, "textarea")) || !has_attr_ci(el, "placeholder")) return false;
            if (!value_empty(el, state)) return false;
            break;
          }
          case PseudoClassKind::Default: {
            if (ieq(el.name, "input")) {
              const std::string type = lower_str(attr_value(el, "type"));
              if ((type == "checkbox" || type == "radio") && has_attr_ci(el, "checked")) break;
              if (type == "submit" || type == "image") break;
              return false;
            }
            if (ieq(el.name, "option") && has_attr_ci(el, "selected")) break;
            if (ieq(el.name, "button") && lower_str(attr_value(el, "type")) == "submit") break;
            return false;
          }
          case PseudoClassKind::Valid:
          case PseudoClassKind::Invalid: {
            const std::string tag = lower_name(el);
            if (tag != "input" && tag != "select" && tag != "textarea") return false;
            const ValidState vs = compute_validity(el, state);
            const bool is_valid = !vs.invalid;
            if (pk == PseudoClassKind::Valid && !is_valid) return false;
            if (pk == PseudoClassKind::Invalid && is_valid) return false;
            break;
          }
          case PseudoClassKind::InRange:
          case PseudoClassKind::OutOfRange: {
            if (!ieq(el.name, "input")) return false;
            const ValidState vs = compute_validity(el, state);
            if (!vs.has_range) return false;
            if (pk == PseudoClassKind::InRange && vs.out_of_range) return false;
            if (pk == PseudoClassKind::OutOfRange && !vs.out_of_range) return false;
            break;
          }
          case PseudoClassKind::UserValid:
          case PseudoClassKind::UserInvalid:
          case PseudoClassKind::Autofill:
          case PseudoClassKind::Fullscreen:
          case PseudoClassKind::Modal:
          case PseudoClassKind::PopoverOpen:
          case PseudoClassKind::Playing:
          case PseudoClassKind::Paused:
          case PseudoClassKind::Muted:
            return false;
          case PseudoClassKind::Defined:
            break;
          case PseudoClassKind::Open:
            if (!has_attr_ci(el, "open")) return false;
            break;
          case PseudoClassKind::Focus:
          case PseudoClassKind::FocusVisible:
            if (state.focused == nullptr || state.focused != &el) return false;
            break;
          case PseudoClassKind::FocusWithin: {
            if (state.live_focus_within) {
              const int r = state.live_focus_within(el);
              if (r >= 0) {
                if (r == 0) return false;
                break;
              }
            }
            if (!is_descendant_or_self(state.focused, &el)) return false;
            break;
          }
          case PseudoClassKind::Hover:
            if (!is_descendant_or_self(state.hovered, &el)) return false;
            break;
          case PseudoClassKind::Active:
            if (!is_descendant_or_self(state.active, &el)) return false;
            break;
          case PseudoClassKind::Target:
            if (state.target_id.empty()) return false;
            if (attr_value(el, "id") != state.target_id) return false;
            break;
          case PseudoClassKind::Lang: {
            std::string lang;
            if (!ancestor_lang(el, lang)) return false;
            bool any = false;
            for (const std::string_view part : split_top_level(ss.value, ',')) {
              const std::string want = lower_str(trim_sv(part));
              if (want.empty()) continue;
              if (lang == want || (lang.size() > want.size() && lang.compare(0, want.size(), want) == 0 &&
                                   lang[want.size()] == '-')) {
                any = true;
                break;
              }
            }
            if (!any) return false;
            break;
          }
          case PseudoClassKind::Dir: {
            std::string dir;
            ancestor_dir(el, dir);
            if (dir.empty()) dir = "ltr";
            if (dir == "auto") dir = "ltr";
            if (dir != ss.value) return false;
            break;
          }
          case PseudoClassKind::Scope:
            if (scope != nullptr) {
              if (&el != scope) return false;
            } else if (!is_doc_root(el)) {
              return false;
            }
            break;
          case PseudoClassKind::Unknown:
            return false;
        }
        break;
      }
    }
  }
  (void)anchor;
  return true;
}

bool relation_to_anchor(char lead, const Node& node, const Node* anchor) {
  if (anchor == nullptr) return true;
  if (lead == '>') return node.parent == anchor;
  if (lead == '+') return prev_element(node) == anchor;
  if (lead == '~') {
    for (const Node* p = prev_element(node); p != nullptr; p = prev_element(*p)) {
      if (p == anchor) return true;
    }
    return false;
  }
  return node.parent != nullptr && is_descendant_or_self(node.parent, anchor);
}

bool match_complex_rec(const ComplexSelector& sel, const Node& node, size_t idx, const MatchState& state,
                       const Node* scope, const Node* anchor) {
  if (!matches_compound(sel.compounds[idx], node, state, scope, anchor)) return false;
  if (idx == 0) {
    if (anchor != nullptr) return relation_to_anchor(sel.leading == 0 ? ' ' : sel.leading, node, anchor);
    return true;
  }
  const char comb = idx - 1 < sel.combinators.size() ? sel.combinators[idx - 1] : ' ';
  if (comb == '>') {
    if (node.parent == nullptr || !node.parent->is_element()) return false;
    return match_complex_rec(sel, *node.parent, idx - 1, state, scope, anchor);
  }
  if (comb == ' ') {
    for (const Node* p = node.parent; p != nullptr; p = p->parent) {
      if (p->is_element() && match_complex_rec(sel, *p, idx - 1, state, scope, anchor)) return true;
    }
    return false;
  }
  if (comb == '+') {
    const Node* p = prev_element(node);
    return p != nullptr && match_complex_rec(sel, *p, idx - 1, state, scope, anchor);
  }
  if (comb == '~') {
    for (const Node* p = prev_element(node); p != nullptr; p = prev_element(*p)) {
      if (match_complex_rec(sel, *p, idx - 1, state, scope, anchor)) return true;
    }
    return false;
  }
  if (comb == '|') {
    if (!is_table_cell(node)) return false;
    const Node* table = nearest_table(node);
    if (table == nullptr) return false;
    const TableGridInfo grid = build_table_grid(*table);
    const auto it = grid.cell_pos.find(&node);
    if (it == grid.cell_pos.end()) return false;
    const int cell_start = it->second.first;
    const int cell_end = cell_start + it->second.second - 1;
    for (const TableColRange& cr : table_column_elements(*table)) {
      if (cr.start > cell_end || cr.start + cr.span - 1 < cell_start) continue;
      if (match_complex_rec(sel, *cr.node, idx - 1, state, scope, anchor)) return true;
    }
    return false;
  }
  return false;
}

bool matches_complex_impl(const ComplexSelector& sel, const Node& el, const MatchState& state, const Node* scope,
                          const Node* anchor) {
  if (sel.compounds.empty()) return false;
  return match_complex_rec(sel, el, sel.compounds.size() - 1, state, scope, anchor);
}

}  // namespace

bool matches_selector_list_internal(const SelectorList& list, const Node& el, const MatchState& state,
                                    const Node* scope) {
  for (const ComplexSelector& sel : list.selectors) {
    if (matches_complex_impl(sel, el, state, scope, nullptr)) return true;
  }
  return false;
}

bool matches_selector_list(const SelectorList& list, const Node& el, const MatchState& state) {
  return matches_selector_list_internal(list, el, state, nullptr);
}

bool matches_complex(const ComplexSelector& sel, const Node& el, const MatchState& state, const Node* scope) {
  return matches_complex_impl(sel, el, state, scope, nullptr);
}

bool parse_selector_list(std::string_view text, bool allow_relative, bool forgiving, SelectorList& out,
                         const NamespaceMap* namespaces) {
  out.selectors.clear();
  const auto parts = split_top_level(text, ',');
  for (const std::string_view part : parts) {
    const std::string_view t = trim_sv(part);
    if (t.empty()) {
      if (forgiving) continue;
      return false;
    }
    ComplexSelector sel;
    if (!parse_complex(t, allow_relative, sel, namespaces)) {
      if (forgiving) continue;
      return false;
    }
    out.selectors.push_back(std::move(sel));
  }
  if (out.selectors.empty() && !forgiving) return false;
  return true;
}

namespace {

struct Spec {
  uint32_t a = 0;
  uint32_t b = 0;
  uint32_t c = 0;
};

bool spec_less(const Spec& x, const Spec& y) {
  if (x.a != y.a) return x.a < y.a;
  if (x.b != y.b) return x.b < y.b;
  return x.c < y.c;
}

Spec spec_of_complex(const ComplexSelector& sel);

Spec spec_of_simple(const SimpleSelector& ss) {
  Spec s;
  if (ss.kind == SimpleSelector::Kind::Id) s.a = 1;
  else if (ss.kind == SimpleSelector::Kind::Class || ss.kind == SimpleSelector::Kind::Attr) s.b = 1;
  else if (ss.kind == SimpleSelector::Kind::Tag || ss.kind == SimpleSelector::Kind::PseudoElement) s.c = 1;
  else if (ss.kind == SimpleSelector::Kind::PseudoClass) {
    switch (ss.pseudo) {
      case PseudoClassKind::Where:
        break;
      case PseudoClassKind::Is:
      case PseudoClassKind::Not:
      case PseudoClassKind::Has: {
        Spec best;
        if (ss.list_arg) {
          for (const ComplexSelector& c : ss.list_arg->selectors) {
            Spec cs = spec_of_complex(c);
            if (spec_less(best, cs)) best = cs;
          }
        }
        s = best;
        break;
      }
      case PseudoClassKind::NthChild:
      case PseudoClassKind::NthLastChild: {
        s.b = 1;
        Spec best;
        if (ss.list_arg) {
          for (const ComplexSelector& c : ss.list_arg->selectors) {
            Spec cs = spec_of_complex(c);
            if (spec_less(best, cs)) best = cs;
          }
        }
        s.a += best.a;
        s.b += best.b;
        s.c += best.c;
        break;
      }
      default:
        s.b = 1;
        break;
    }
  }
  return s;
}

Spec spec_of_complex(const ComplexSelector& sel) {
  Spec total;
  for (const CompoundSelector& comp : sel.compounds) {
    for (const SimpleSelector& ss : comp.parts) {
      const Spec s = spec_of_simple(ss);
      total.a += s.a;
      total.b += s.b;
      total.c += s.c;
    }
  }
  return total;
}

}  // namespace

uint32_t specificity_of(const ComplexSelector& sel) {
  const Spec s = spec_of_complex(sel);
  const uint32_t a = std::min<uint32_t>(s.a, 1023);
  const uint32_t b = std::min<uint32_t>(s.b, 1023);
  const uint32_t c = std::min<uint32_t>(s.c, 1023);
  return (a << 20) | (b << 10) | c;
}

}  // namespace btui::html::detail
