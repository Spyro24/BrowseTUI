// Runs the html5lib tree-construction suite against btui's HTML parser.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "html/parser.hpp"

namespace {

using btui::html::Namespace;
using btui::html::Node;
using btui::html::NodeType;


std::vector<std::string> split_lines(const std::string& text) {
  std::vector<std::string> lines;
  size_t start = 0;
  for (size_t i = 0; i <= text.size(); ++i) {
    if (i == text.size() || text[i] == '\n') {
      lines.push_back(text.substr(start, i - start));
      start = i + 1;
    }
  }
  if (!lines.empty() && lines.back().empty() && (text.empty() || text.back() == '\n')) lines.pop_back();
  return lines;
}

bool is_marker(const std::string& line) {
  return line == "#errors" || line == "#new-errors" || line == "#document-fragment" || line == "#script-on" ||
         line == "#script-off" || line == "#document";
}

struct TestCase {
  std::string data;
  std::string context;
  std::string expected;
  bool fragment = false;
  int script = -1;  // -1 both, 0 off, 1 on
  std::string file;
  int line = 0;
};

std::vector<TestCase> parse_dat(const std::string& text, const std::string& file) {
  std::vector<TestCase> out;
  // Strip a UTF-8 BOM if present.
  std::string src = text;
  if (src.size() >= 3 && static_cast<unsigned char>(src[0]) == 0xEF && static_cast<unsigned char>(src[1]) == 0xBB &&
      static_cast<unsigned char>(src[2]) == 0xBF) {
    src.erase(0, 3);
  }
  const std::vector<std::string> lines = split_lines(src);
  size_t i = 0;
  const size_t n = lines.size();
  while (i < n) {
    if (lines[i] != "#data") {
      ++i;
      continue;
    }
    TestCase tc;
    tc.file = file;
    tc.line = static_cast<int>(i) + 1;
    ++i;
    std::string data;
    bool first = true;
    while (i < n && !is_marker(lines[i])) {
      if (!first) data.push_back('\n');
      data += lines[i];
      first = false;
      ++i;
    }
    tc.data = std::move(data);
    while (i < n && lines[i] != "#data") {
      if (lines[i] == "#errors" || lines[i] == "#new-errors") {
        ++i;
        while (i < n && !is_marker(lines[i])) ++i;
      } else if (lines[i] == "#document-fragment") {
        ++i;
        if (i < n) {
          tc.context = lines[i];
          tc.fragment = true;
          ++i;
        }
      } else if (lines[i] == "#script-on") {
        tc.script = 1;
        ++i;
      } else if (lines[i] == "#script-off") {
        tc.script = 0;
        ++i;
      } else if (lines[i] == "#document") {
        ++i;
        size_t start = i;
        // The expected tree runs until the next test starts; blank lines can
        // be part of text nodes, so only the separator before "#data" is
        // trimmed.
        while (i < n && lines[i] != "#data") ++i;
        size_t stop = i;
        while (stop > start && lines[stop - 1].empty()) --stop;
        std::string exp;
        for (size_t k = start; k < stop; ++k) {
          if (k > start) exp.push_back('\n');
          exp += lines[k];
        }
        tc.expected = std::move(exp);
        break;
      } else {
        ++i;
      }
    }
    if (!tc.expected.empty() || i <= n) out.push_back(std::move(tc));
  }
  return out;
}

std::u16string to_utf16(std::string_view s) {
  std::u16string out;
  size_t i = 0;
  while (i < s.size()) {
    auto byte = [&](size_t k) -> uint32_t { return static_cast<uint32_t>(static_cast<unsigned char>(s[k])); };
    uint32_t cp = byte(i);
    size_t len = 1;
    if (cp >= 0xF0u && i + 3 < s.size()) {
      cp = ((cp & 0x07u) << 18) | ((byte(i + 1) & 0x3Fu) << 12) | ((byte(i + 2) & 0x3Fu) << 6) | (byte(i + 3) & 0x3Fu);
      len = 4;
    } else if (cp >= 0xE0u && i + 2 < s.size()) {
      cp = ((cp & 0x0Fu) << 12) | ((byte(i + 1) & 0x3Fu) << 6) | (byte(i + 2) & 0x3Fu);
      len = 3;
    } else if (cp >= 0xC0u && i + 1 < s.size()) {
      cp = ((cp & 0x1Fu) << 6) | (byte(i + 1) & 0x3Fu);
      len = 2;
    }
    if (cp <= 0xFFFF) {
      out.push_back(static_cast<char16_t>(cp));
    } else {
      cp -= 0x10000;
      out.push_back(static_cast<char16_t>(0xD800 + (cp >> 10)));
      out.push_back(static_cast<char16_t>(0xDC00 + (cp & 0x3FF)));
    }
    i += len;
  }
  return out;
}

std::string attr_name_string(const btui::html::Attr& a) {
  if (a.prefix.empty()) return a.name;
  return a.prefix + " " + a.name;
}

void add_line(std::string& out, int depth, std::string_view content) {
  if (!out.empty()) out.push_back('\n');
  out += "| ";
  out.append(static_cast<size_t>(depth) * 2, ' ');
  out += content;
}

void serialize_node(const Node* n, int depth, std::string& out) {
  if (n == nullptr) return;
  switch (n->type) {
    case NodeType::Text: {
      std::string s = "\"";
      s += n->text;
      s += "\"";
      add_line(out, depth, s);
      return;
    }
    case NodeType::Comment: {
      add_line(out, depth, "<!-- " + n->text + " -->");
      return;
    }
    case NodeType::Doctype: {
      std::string s = "<!DOCTYPE " + n->name;
      if (!n->public_id.empty() || !n->system_id.empty()) {
        s += " \"" + n->public_id + "\" \"" + n->system_id + "\"";
      }
      s += ">";
      add_line(out, depth, s);
      return;
    }
    case NodeType::Fragment: {
      add_line(out, depth, "content");
      for (const auto& c : n->children) serialize_node(c.get(), depth + 1, out);
      return;
    }
    case NodeType::Element: {
      std::string line = "<";
      if (n->ns == Namespace::Svg) line += "svg ";
      else if (n->ns == Namespace::MathMl) line += "math ";
      line += n->name;
      line += ">";
      add_line(out, depth, line);
      std::vector<const btui::html::Attr*> attrs;
      for (const auto& a : n->attrs) attrs.push_back(&a);
      std::sort(attrs.begin(), attrs.end(), [](const btui::html::Attr* a, const btui::html::Attr* b) {
        return to_utf16(attr_name_string(*a)) < to_utf16(attr_name_string(*b));
      });
      for (const btui::html::Attr* a : attrs) {
        add_line(out, depth + 1, attr_name_string(*a) + "=\"" + a->value + "\"");
      }
      for (const auto& c : n->children) serialize_node(c.get(), depth + 1, out);
      return;
    }
    case NodeType::Document: {
      for (const auto& c : n->children) serialize_node(c.get(), depth, out);
      return;
    }
  }
}

std::string serialize_document(const btui::html::Document& doc, bool fragment) {
  std::string out;
  const Node* root = doc.root.get();
  if (root == nullptr) return out;
  if (!fragment) {
    serialize_node(root, 0, out);
    return out;
  }
  const Node* html = nullptr;
  for (const auto& c : root->children) {
    if (c && c->is_html("html")) {
      html = c.get();
      break;
    }
  }
  if (html != nullptr) {
    for (const auto& c : html->children) serialize_node(c.get(), 0, out);
  }
  return out;
}

std::string run_case(const TestCase& tc, bool scripting) {
  btui::html::ParseOptions opts;
  opts.scripting = scripting;
  if (!tc.fragment) {
    const auto res = btui::html::parse_html(tc.data, opts);
    return serialize_document(res.doc, false);
  }
  Namespace ns = Namespace::Html;
  std::string tag = tc.context;
  if (tc.context.rfind("svg ", 0) == 0) {
    ns = Namespace::Svg;
    tag = tc.context.substr(4);
  } else if (tc.context.rfind("math ", 0) == 0) {
    ns = Namespace::MathMl;
    tag = tc.context.substr(5);
  }
  const auto res = btui::html::parse_fragment(tc.data, tag, ns, opts);
  return serialize_document(res.doc, true);
}

std::string show(const std::string& s) {
  std::string out;
  for (char c : s) {
    if (c == '\n') out += "\\n";
    else if (c == '\r') out += "\\r";
    else if (c == '\t') out += "\\t";
    else out.push_back(c);
  }
  return out;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc >= 3 && std::string(argv[1]) == "--dump") {
    TestCase tc;
    tc.data = argv[2];
    if (argc >= 4 && std::string(argv[3]) != "-") {
      tc.fragment = true;
      tc.context = argv[3];
    }
    const bool scripting = argc >= 5 && std::string(argv[4]) == "on";
    std::cout << run_case(tc, scripting) << "\n";
    return 0;
  }
  std::string dir = ".";
#ifdef BTUI_HTML5LIB_DIR
  dir = BTUI_HTML5LIB_DIR;
#else
  if (argc >= 2) dir = argv[1];
#endif
  std::vector<std::string> files;
  int skipped_files = 0;
  std::error_code ec;
  for (const auto& entry : std::filesystem::recursive_directory_iterator(dir, ec)) {
    if (ec) break;
    if (!entry.is_regular_file() || entry.path().extension() != ".dat") continue;
    // scripted/ cases require running page scripts (document.write etc.),
    // which this parser-only test binary does not do.
    const std::string rel = entry.path().lexically_relative(dir).generic_string();
    if (rel.rfind("scripted/", 0) == 0) {
      ++skipped_files;
      continue;
    }
    files.push_back(entry.path().string());
  }
  std::sort(files.begin(), files.end());
  int total_tests = 0;
  int total_runs = 0;
  int failed_runs = 0;
  int failed_tests = 0;
  int shown = 0;
  const int kMaxShown = std::getenv("BTUI_H5_MAX") ? std::atoi(std::getenv("BTUI_H5_MAX")) : 30;
  for (const std::string& file : files) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
      std::cerr << "cannot open " << file << "\n";
      continue;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    const std::string rel = std::filesystem::path(file).lexically_relative(dir).string();
    const auto cases = parse_dat(ss.str(), rel);
    int file_fail = 0;
    for (const auto& tc : cases) {
      ++total_tests;
      bool ok = true;
      const bool modes[2] = {tc.script != 1, tc.script != 0};
      for (bool scripting : modes) {
        if (!scripting && tc.script == 1) continue;
        if (scripting && tc.script == 0) continue;
        ++total_runs;
        const std::string got = run_case(tc, scripting);
        if (got != tc.expected) {
          ok = false;
          ++failed_runs;
          if (shown < kMaxShown) {
            ++shown;
            std::cout << "FAIL " << tc.file << ":" << tc.line << " script=" << (scripting ? "on" : "off")
                      << (tc.fragment ? " fragment=" + tc.context : "") << "\n  data: " << show(tc.data)
                      << "\n  --- expected ---\n"
                      << tc.expected << "\n  --- got ---\n"
                      << got << "\n";
          }
        }
      }
      if (!ok) {
        ++file_fail;
        ++failed_tests;
      }
    }
    std::cout << rel << ": " << (cases.size() - static_cast<size_t>(file_fail)) << "/" << cases.size() << "\n";
  }
  std::cout << "html5lib tree-construction: " << (total_tests - failed_tests) << "/" << total_tests << " tests, "
            << (total_runs - failed_runs) << "/" << total_runs << " runs passed";
  if (skipped_files > 0) std::cout << " (" << skipped_files << " scripted files skipped)";
  std::cout << "\n";
  return failed_runs == 0 ? 0 : 1;
}
