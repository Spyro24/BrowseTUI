#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace btui::term {

// -1 = terminal default colour; 0..255 = indexed palette.
struct Color {
  int v = -1;
  bool operator==(const Color&) const = default;
};

enum class DecorationStyle : uint8_t { Solid, Double, Dotted, Dashed, Wavy };
enum class DecorationSkipInk : uint8_t { Auto, None, All };

struct Style {
  Color fg{};
  Color bg{};
  bool bold = false;
  bool dim = false;
  bool underline = false;
  bool reverse = false;
  bool strike = false;
  bool overline = false;
  // Text decoration attributes. decoration_color -1 uses the text colour.
  Color decoration_color{};
  DecorationStyle decoration_style = DecorationStyle::Solid;
  int decoration_thickness = 1;  // approximate cells; terminal paints one row
  int underline_offset = 0;      // approximate cells; terminal paints one row
  DecorationSkipInk decoration_skip_ink = DecorationSkipInk::Auto;
  bool operator==(const Style&) const = default;
};

struct Cell {
  char32_t ch = U' ';
  Style st{};
  bool operator==(const Cell&) const = default;
};

// Display width of a Unicode code point in terminal cells (0, 1 or 2).
int char_width(char32_t cp);

// Decode one UTF-8 code point at s[i], advancing i. Invalid bytes become U+FFFD.
char32_t next_cp(std::string_view s, size_t& i);

// Encode one code point as UTF-8.
void append_utf8(std::string& out, char32_t cp);

// Truncate/ellipsize s to at most max_w display cells.
std::string fit_text(std::string_view s, int max_w);

// Double-buffered cell grid. All coordinates are 0-based cells.
class Screen {
 public:
  Screen(int w, int h);

  void resize(int w, int h);
  int width() const { return w_; }
  int height() const { return h_; }

  void clear_all();
  const Cell& at(int x, int y) const;
  void set(int x, int y, char32_t ch, const Style& st);
  void fill(int x, int y, int w, int h, char32_t ch, const Style& st);
  // Write UTF-8 text clipped to [x, x+max_w). Returns the x after the text.
  int put(int x, int y, std::string_view utf8, const Style& st, int max_w);
  // Single-line box with borders; interior is filled with inner style.
  void box(int x, int y, int w, int h, const Style& border, const Style& inner);

  // Diff the back buffer against the front buffer and write ANSI to out_fd.
  void flush(int out_fd);

 private:
  Cell& back(int x, int y) { return back_[static_cast<size_t>(y) * static_cast<size_t>(w_) + static_cast<size_t>(x)]; }
  const Cell& front(int x, int y) const { return front_[static_cast<size_t>(y) * static_cast<size_t>(w_) + static_cast<size_t>(x)]; }

  int w_ = 0;
  int h_ = 0;
  std::vector<Cell> front_;
  std::vector<Cell> back_;
  bool full_ = true;
};

}  // namespace btui::term
