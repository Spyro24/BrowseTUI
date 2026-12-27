#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace btui::html {

enum class NodeType { Document, Element, Text, Comment, Doctype, Fragment };
enum class Namespace { Html, Svg, MathMl };
enum class QuirksMode { NoQuirks, Quirks, LimitedQuirks };

// One attribute: local name, value, and namespace prefix ("" for no
// namespace; "xlink", "xml" or "xmlns" for namespaced foreign attributes).
struct Attr {
  std::string name;
  std::string value;
  std::string prefix;
};

// One node of the DOM. Nodes are owned by their parent through children;
// raw Node* back-pointers are kept for the tree builder and text extraction.
// Template elements carry one Fragment child holding their template contents.
struct Node {
  NodeType type = NodeType::Text;
  std::string name;       // element tag name, "content" for fragments, or doctype name
  std::string text;       // character data of text/comment nodes
  std::string public_id;  // doctype
  std::string system_id;  // doctype
  Namespace ns = Namespace::Html;
  std::vector<Attr> attrs;
  std::vector<std::unique_ptr<Node>> children;
  Node* parent = nullptr;

  Node() = default;
  explicit Node(NodeType t) : type(t) {}
  Node(const Node&) = delete;
  Node& operator=(const Node&) = delete;
  ~Node();

  bool is_element() const { return type == NodeType::Element; }
  bool is_element(std::string_view tag) const { return type == NodeType::Element && name == tag; }
  bool is_html(std::string_view tag) const { return is_element(tag) && ns == Namespace::Html; }

  // Attribute lookup by local name (any namespace).
  const std::string* attr(std::string_view n) const;
  bool has_attr(std::string_view n) const { return attr(n) != nullptr; }

  // Template contents fragment of a <template> element, or nullptr.
  Node* content() const {
    for (const auto& c : children) {
      if (c && c->type == NodeType::Fragment) return c.get();
    }
    return nullptr;
  }

  // Appends child (setting its parent) and returns the raw pointer.
  Node* append(std::unique_ptr<Node> child);
  // Appends text, merging with a preceding text node. Returns the text node,
  // or nullptr when s is empty and there is nothing to merge into.
  Node* append_text(std::string_view s);
};

struct Document;
std::unique_ptr<Document> clone_document(const Document& src);

std::unique_ptr<Node> make_element(std::string name, Namespace ns = Namespace::Html);
std::unique_ptr<Node> make_text(std::string text);

// Sets/replaces an attribute by local name, or removes it.
void set_attr(Node& node, std::string_view n, std::string value);
void remove_attr(Node& node, std::string_view n);

// Deep or shallow copy of a node (parent left null). Iterative so deeply
// nested documents cannot overflow the stack.
std::unique_ptr<Node> clone_node(const Node& src, bool deep);

struct Document {
  std::unique_ptr<Node> root;  // always a Document node once parsed
  std::string charset;         // canonical name of the encoding used to decode
  QuirksMode quirks_mode = QuirksMode::NoQuirks;
  bool quirks = false;         // true only in full quirks mode (not limited-quirks)
};

// First element named tag in the HTML namespace, depth-first (nullptr if none).
const Node* find_first(const Node* n, std::string_view tag);

// Text of the first <title> element, whitespace-collapsed; empty if none.
std::string find_title(const Document& doc);

}  // namespace btui::html
