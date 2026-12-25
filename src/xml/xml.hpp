#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace btui::xml {

enum class NodeType { Element, Text, Comment, ProcessingInstruction };

struct Attr {
  std::string name;    // local name
  std::string prefix;  // "" when unprefixed
  std::string ns;      // namespace URI ("" for none)
  std::string value;
};

struct Node {
  NodeType type = NodeType::Element;
  std::string name;    // local name (target for processing instructions)
  std::string prefix;
  std::string ns;      // namespace URI
  std::string text;    // character data, comment or PI data
  std::vector<Attr> attrs;
  std::vector<std::unique_ptr<Node>> children;
  Node* parent = nullptr;

  Node() = default;
  explicit Node(NodeType t) : type(t) {}
  Node(const Node&) = delete;
  Node& operator=(const Node&) = delete;
  ~Node();

  bool is_element() const { return type == NodeType::Element; }
  const std::string* attr(std::string_view local) const;
  bool has_attr(std::string_view local) const { return attr(local) != nullptr; }
  Node* append(std::unique_ptr<Node> child);
};

struct Document {
  std::unique_ptr<Node> root;
};

// Parses an XML document (UTF-8), resolving namespaces, entities, CDATA and
// comments. Malformed input is handled defensively: the parser stops at the
// damage and returns whatever was built so far. Returns an empty Document
// (root == nullptr) when no root element is present.
Document parse(std::string_view input);

}  // namespace btui::xml
