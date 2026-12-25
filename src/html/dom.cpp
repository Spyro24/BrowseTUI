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
    if (a.first == n) return &a.second;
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

std::unique_ptr<Node> make_element(std::string name, Namespace ns) {
  auto n = std::make_unique<Node>(NodeType::Element);
  n->name = std::move(name);
  n->ns = ns;
  return n;
}

std::unique_ptr<Node> make_text(std::string text) {
  auto n = std::make_unique<Node>(NodeType::Text);
  n->text = std::move(text);
  return n;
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
