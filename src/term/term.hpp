#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace btui::term {

struct WinSize {
  int cols = 80;
  int rows = 24;
};

enum class KeyKind {
  Char,
  Enter,
  Tab,
  Back,
  Esc,
  Up,
  Down,
  Left,
  Right,
  Home,
  End,
  PgUp,
  PgDn,
  Del,
  Ins,
  F1,
  F2,
  F3,
  F4,
  F5,
};

struct KeyEvent {
  KeyKind kind = KeyKind::Char;
  char32_t ch = 0;
  bool ctrl = false;
  bool alt = false;
  bool shift = false;
};

struct MouseEvent {
  // Move is motion with a button held (drag); button says which one.
  enum class Kind { Press, Release, Move, WheelUp, WheelDown, WheelLeft, WheelRight };
  Kind kind = Kind::Press;
  int button = 0;  // 0 left, 1 middle, 2 right
  int x = 0;       // 0-based cell
  int y = 0;
  bool shift = false;
  bool ctrl = false;
  bool alt = false;
};

enum class EventType { Key, Mouse, Resize, Eof };

struct Event {
  EventType type = EventType::Key;
  KeyEvent key{};
  MouseEvent mouse{};
};

// Raw-mode terminal guard, ANSI setup/restore, SIGWINCH handling and an input
// decoder (UTF-8, legacy keys, xterm/kitty modifier forms, SGR mouse, paste).
class Terminal {
 public:
  Terminal();
  ~Terminal();
  Terminal(const Terminal&) = delete;
  Terminal& operator=(const Terminal&) = delete;

  // Switches to raw mode + alternate screen. Returns false and sets err if
  // stdin/stdout are not a TTY.
  bool enter(std::string& err);
  void leave();
  bool active() const { return active_; }

  WinSize size() const;

  // Waits for input (or a signal). With timeout_ms < 0, waits indefinitely
  // unless an incomplete escape sequence is pending (then wakes after ~30 ms).
  // Returns true if out contains events.
  bool poll(std::vector<Event>& out, int timeout_ms);

 private:
  void parse_buffer();
  void flush_timeout();

  bool active_ = false;
  std::string buf_;
  std::vector<Event> queue_;
};

}  // namespace btui::term
