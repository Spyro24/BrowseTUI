#include "html/dom.hpp"

#include <algorithm>

namespace btui::html {

Node::~Node() {
  // Iterative teardown: pathological input can nest thousands of elements deep
  // and a recursive destructor would overflow the stack.
  std::vector<std::unique_ptr<Node>> stack;
  stack.reserve(children.size());
  for (auto& c : children) {
    if (c) stack.push_back(std::move(c));
  }
  children.clear();
  while (!stack.empty()) {
    std::unique_ptr<Node> n = std::move(stack.back());
    stack.pop_back();
    for (auto& c : n->children) {
      if (c) stack.push_back(std::move(c));
    }
    n->children.clear();
    n.reset();
  }
}

const std::string* Node::attr(std::string_view n) const {
  for (const auto& a : attrs) {
    if (a.name == n) return &a.value;
  }
  return nullptr;
}

Node* Node::append(std::unique_ptr<Node> child) {
  if (!child) return nullptr;
  child->parent = this;
  Node* raw = child.get();
  children.push_back(std::move(child));
  return raw;
}

Node* Node::append_text(std::string_view s) {
  if (s.empty()) return nullptr;
  if (!children.empty() && children.back()->type == NodeType::Text) {
    children.back()->text.append(s);
    return children.back().get();
  }
  auto t = std::make_unique<Node>(NodeType::Text);
  t->text.assign(s);
  return append(std::move(t));
}

namespace {

void ensure_template_content(Node& n) {
  if (!n.is_html("template") || n.content() != nullptr) return;
  auto f = std::make_unique<Node>(NodeType::Fragment);
  f->name = "content";
  n.append(std::move(f));
}

}  // namespace

std::unique_ptr<Node> make_element(std::string name, Namespace ns) {
  auto n = std::make_unique<Node>(NodeType::Element);
  n->name = std::move(name);
  n->ns = ns;
  ensure_template_content(*n);
  return n;
}

std::unique_ptr<Node> make_text(std::string text) {
  auto n = std::make_unique<Node>(NodeType::Text);
  n->text = std::move(text);
  return n;
}

void set_attr(Node& node, std::string_view n, std::string value) {
  for (auto& a : node.attrs) {
    if (a.name == n) {
      a.value = std::move(value);
      return;
    }
  }
  node.attrs.push_back(Attr{std::string(n), std::move(value), std::string()});
}

void remove_attr(Node& node, std::string_view n) {
  for (auto it = node.attrs.begin(); it != node.attrs.end(); ++it) {
    if (it->name == n) {
      node.attrs.erase(it);
      return;
    }
  }
}

namespace {

std::unique_ptr<Node> clone_shallow(const Node& src) {
  auto dst = std::make_unique<Node>(src.type);
  dst->name = src.name;
  dst->text = src.text;
  dst->public_id = src.public_id;
  dst->system_id = src.system_id;
  dst->ns = src.ns;
  dst->attrs = src.attrs;
  return dst;
}

}  // namespace

std::unique_ptr<Node> clone_node(const Node& src, bool deep) {
  std::unique_ptr<Node> root = clone_shallow(src);
  if (!deep) {
    ensure_template_content(*root);
    return root;
  }
  std::vector<std::pair<const Node*, Node*>> stack;
  stack.emplace_back(&src, root.get());
  while (!stack.empty()) {
    const Node* s = stack.back().first;
    Node* d = stack.back().second;
    stack.pop_back();
    d->children.reserve(s->children.size());
    for (const auto& c : s->children) {
      if (!c) continue;
      std::unique_ptr<Node> cc = clone_shallow(*c);
      Node* raw = d->append(std::move(cc));
      stack.emplace_back(c.get(), raw);
    }
  }
  ensure_template_content(*root);
  return root;
}

std::unique_ptr<Document> clone_document(const Document& src) {
  auto doc = std::make_unique<Document>();
  doc->charset = src.charset;
  doc->quirks_mode = src.quirks_mode;
  doc->quirks = src.quirks;
  if (src.root) doc->root = clone_node(*src.root, true);
  return doc;
}

const Node* find_first(const Node* n, std::string_view tag) {
  if (n == nullptr) return nullptr;
  std::vector<const Node*> stack;
  stack.push_back(n);
  while (!stack.empty()) {
    const Node* cur = stack.back();
    stack.pop_back();
    if (cur->is_html(tag)) return cur;
    for (auto it = cur->children.rbegin(); it != cur->children.rend(); ++it) {
      if (*it) stack.push_back(it->get());
    }
  }
  return nullptr;
}

namespace {

bool is_space(char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

}  // namespace

std::string find_title(const Document& doc) {
  const Node* t = find_first(doc.root.get(), "title");
  if (t == nullptr) return {};
  std::string out;
  std::vector<const Node*> stack;
  for (auto it = t->children.rbegin(); it != t->children.rend(); ++it) {
    if (*it) stack.push_back(it->get());
  }
  while (!stack.empty() && out.size() < 4096) {
    const Node* cur = stack.back();
    stack.pop_back();
    if (cur->type == NodeType::Text) {
      for (char c : cur->text) {
        if (out.size() >= 4096) break;
        if (is_space(c)) {
          if (!out.empty() && out.back() != ' ') out.push_back(' ');
        } else {
          out.push_back(c);
        }
      }
    } else {
      for (auto it = cur->children.rbegin(); it != cur->children.rend(); ++it) {
        if (*it) stack.push_back(it->get());
      }
    }
  }
  while (!out.empty() && out.back() == ' ') out.pop_back();
  return out;
}

}  // namespace btui::html
