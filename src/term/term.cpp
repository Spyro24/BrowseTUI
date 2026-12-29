#include "term/term.hpp"

#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

#include "term/screen.hpp"

namespace btui::term {
namespace {

termios g_orig{};
bool g_has_orig = false;
int g_pipe[2] = {-1, -1};
volatile sig_atomic_t g_winch = 0;

// Mouse: clicks and release (1000), drag motion while a button is held (1002),
// SGR coordinates (1006). modifyOtherKeys level 1 (xterm >4;1m, also honoured
// by kitty, foot, wezterm, vte) makes Shift+Esc and other modified special
// keys distinguishable from their unmodified forms.
constexpr char kEnterSeq[] = "\x1b[?1049h\x1b[?25l\x1b[?1002h\x1b[?1000h\x1b[?1006h\x1b[>4;1m";
constexpr char kLeaveSeq[] = "\x1b[>4;0m\x1b[?1006l\x1b[?1000l\x1b[?1002l\x1b[?25h\x1b[?1049l";

void write_raw(int fd, const char* s, size_t n) {
  size_t off = 0;
  while (off < n) {
    const ssize_t r = ::write(fd, s + off, n - off);
    if (r < 0) {
      if (errno == EINTR) continue;
      break;
    }
    off += static_cast<size_t>(r);
  }
}

void restore_terminal() {
  if (g_has_orig) {
    tcsetattr(STDIN_FILENO, TCSANOW, &g_orig);
    g_has_orig = false;
  }
  write_raw(STDOUT_FILENO, kLeaveSeq, sizeof(kLeaveSeq) - 1);
}

void on_signal(int sig) {
  if (sig == SIGWINCH) {
    g_winch = 1;
    if (g_pipe[1] >= 0) {
      const char b = 1;
      const ssize_t r = ::write(g_pipe[1], &b, 1);
      (void)r;
    }
    return;
  }
  restore_terminal();
  ::signal(sig, SIG_DFL);
  ::raise(sig);
}

int utf8_len(unsigned char b) {
  if (b < 0x80) return 1;
  if ((b & 0xe0) == 0xc0) return 2;
  if ((b & 0xf0) == 0xe0) return 3;
  if ((b & 0xf8) == 0xf0) return 4;
  return 1;
}

}  // namespace

Terminal::Terminal() {
  if (::pipe(g_pipe) == 0) {
    for (int fd : g_pipe) {
      ::fcntl(fd, F_SETFL, O_NONBLOCK);
      ::fcntl(fd, F_SETFD, FD_CLOEXEC);
    }
  } else {
    g_pipe[0] = g_pipe[1] = -1;
  }
}

Terminal::~Terminal() {
  leave();
  for (int fd : g_pipe) {
    if (fd >= 0) ::close(fd);
  }
  g_pipe[0] = g_pipe[1] = -1;
}

bool Terminal::enter(std::string& err) {
  if (active_) return true;
  if (::isatty(STDIN_FILENO) == 0 || ::isatty(STDOUT_FILENO) == 0) {
    err = "interactive UI requires a terminal (stdin and stdout must be a TTY)";
    return false;
  }
  if (tcgetattr(STDIN_FILENO, &g_orig) != 0) {
    err = "tcgetattr failed";
    return false;
  }
  termios raw = g_orig;
  raw.c_iflag &= ~static_cast<tcflag_t>(BRKINT | ICRNL | INPCK | ISTRIP | IXON);
  raw.c_oflag &= ~static_cast<tcflag_t>(OPOST);
  raw.c_cflag |= static_cast<tcflag_t>(CS8);
  raw.c_lflag &= ~static_cast<tcflag_t>(ECHO | ICANON | IEXTEN | ISIG);
  raw.c_cc[VMIN] = 1;
  raw.c_cc[VTIME] = 0;
  if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw) != 0) {
    err = "tcsetattr failed";
    return false;
  }
  g_has_orig = true;
  write_raw(STDOUT_FILENO, kEnterSeq, sizeof(kEnterSeq) - 1);

  struct sigaction sa {};
  sa.sa_handler = on_signal;
  sigemptyset(&sa.sa_mask);
  sa.sa_flags = SA_RESTART;
  for (int sig : {SIGWINCH, SIGINT, SIGTERM, SIGHUP, SIGQUIT, SIGSEGV, SIGABRT, SIGBUS, SIGFPE, SIGILL}) {
    ::sigaction(sig, &sa, nullptr);
  }
  buf_.clear();
  queue_.clear();
  active_ = true;
  return true;
}

void Terminal::leave() {
  if (!active_) return;
  active_ = false;
  restore_terminal();
  for (int sig : {SIGWINCH, SIGINT, SIGTERM, SIGHUP, SIGQUIT, SIGSEGV, SIGABRT, SIGBUS, SIGFPE, SIGILL}) {
    ::signal(sig, SIG_DFL);
  }
}

WinSize Terminal::size() const {
  winsize ws{};
  if (::ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_row > 0) {
    return WinSize{static_cast<int>(ws.ws_col), static_cast<int>(ws.ws_row)};
  }
  return WinSize{80, 24};
}

void Terminal::parse_buffer() {
  auto push_special = [&](KeyKind k, bool ctrl = false, bool alt = false, bool shift = false) {
    Event e;
    e.type = EventType::Key;
    e.key.kind = k;
    e.key.ctrl = ctrl;
    e.key.alt = alt;
    e.key.shift = shift;
    queue_.push_back(e);
  };
  auto push_char = [&](char32_t cp, bool ctrl = false, bool alt = false, bool shift = false) {
    Event e;
    e.type = EventType::Key;
    e.key.kind = KeyKind::Char;
    e.key.ch = cp;
    e.key.ctrl = ctrl;
    e.key.alt = alt;
    e.key.shift = shift;
    queue_.push_back(e);
  };

  auto handle_csi = [&](std::string_view seq, char fin, bool alt0) {
    bool priv = false;
    size_t s0 = 0;
    if (!seq.empty() && (seq[0] == '<' || seq[0] == '=' || seq[0] == '>' || seq[0] == '?')) {
      priv = seq[0] == '<';
      s0 = 1;
    }
    std::vector<int> nums;
    int cur = 0;
    bool have = false;
    for (size_t i = s0; i < seq.size(); ++i) {
      const char c = seq[i];
      if (c >= '0' && c <= '9') {
        cur = cur * 10 + (c - '0');
        have = true;
      } else if (c == ';' || c == ':') {
        nums.push_back(have ? cur : 0);
        cur = 0;
        have = false;
      }
    }
    if (have) nums.push_back(cur);
    const int p0 = !nums.empty() ? nums[0] : 0;
    int mod = nums.size() > 1 ? nums[1] : 1;
    if (mod < 1) mod = 1;
    const bool shift = ((mod - 1) & 1) != 0;
    const bool alt = alt0 || (((mod - 1) & 2) != 0);
    const bool ctrl = ((mod - 1) & 4) != 0;

    if (priv && (fin == 'M' || fin == 'm') && nums.size() >= 3) {
      const int b = nums[0];
      Event e;
      e.type = EventType::Mouse;
      if ((b & 64) != 0) {
        const int wheel = b & 3;
        e.mouse.kind = wheel == 1 ? MouseEvent::Kind::WheelDown
                       : wheel == 2 ? MouseEvent::Kind::WheelLeft
                       : wheel == 3 ? MouseEvent::Kind::WheelRight
                                    : MouseEvent::Kind::WheelUp;
        e.mouse.button = 0;
        e.mouse.shift = (b & 4) != 0;
        e.mouse.alt = (b & 8) != 0;
        e.mouse.ctrl = (b & 16) != 0;
      } else if ((b & 32) != 0) {
        e.mouse.kind = MouseEvent::Kind::Move;
        e.mouse.button = b & 3;
        e.mouse.shift = (b & 4) != 0;
        e.mouse.alt = (b & 8) != 0;
        e.mouse.ctrl = (b & 16) != 0;
      } else if (fin == 'm' || (b & 3) == 3) {
        e.mouse.kind = MouseEvent::Kind::Release;
        e.mouse.button = b & 3;
        e.mouse.shift = (b & 4) != 0;
        e.mouse.alt = (b & 8) != 0;
        e.mouse.ctrl = (b & 16) != 0;
      } else {
        e.mouse.kind = MouseEvent::Kind::Press;
        e.mouse.button = b & 3;
        e.mouse.shift = (b & 4) != 0;
        e.mouse.alt = (b & 8) != 0;
        e.mouse.ctrl = (b & 16) != 0;
      }
      e.mouse.x = nums[1] - 1;
      e.mouse.y = nums[2] - 1;
      queue_.push_back(e);
      return;
    }

    switch (fin) {
      case 'A': push_special(KeyKind::Up, ctrl, alt, shift); break;
      case 'B': push_special(KeyKind::Down, ctrl, alt, shift); break;
      case 'C': push_special(KeyKind::Right, ctrl, alt, shift); break;
      case 'D': push_special(KeyKind::Left, ctrl, alt, shift); break;
      case 'H': push_special(KeyKind::Home, ctrl, alt, shift); break;
      case 'F': push_special(KeyKind::End, ctrl, alt, shift); break;
      case 'Z': push_special(KeyKind::Tab, ctrl, alt, true); break;
      case 'P': push_special(KeyKind::F1); break;
      case 'Q': push_special(KeyKind::F2); break;
      case 'R': push_special(KeyKind::F3); break;
      case 'S': push_special(KeyKind::F4); break;
      case 'u':
        // CSI u (kitty keyboard protocol): the code is the unicode key code.
        if (p0 == 27) push_special(KeyKind::Esc, ctrl, alt, shift);
        else if (p0 == 13) push_special(KeyKind::Enter, ctrl, alt, shift);
        else if (p0 == 9) push_special(KeyKind::Tab, ctrl, alt, shift);
        else if (p0 == 127) push_special(KeyKind::Back, ctrl, alt, shift);
        else if (p0 > 0 && p0 <= 0x10ffff) push_char(static_cast<char32_t>(p0), ctrl, alt, shift);
        break;
      case '~':
        switch (p0) {
          case 1:
          case 7: push_special(KeyKind::Home); break;
          case 2: push_special(KeyKind::Ins); break;
          case 3: push_special(KeyKind::Del); break;
          case 4:
          case 8: push_special(KeyKind::End); break;
          case 5: push_special(KeyKind::PgUp); break;
          case 6: push_special(KeyKind::PgDn); break;
          case 11: push_special(KeyKind::F1); break;
          case 12: push_special(KeyKind::F2); break;
          case 13: push_special(KeyKind::F3); break;
          case 14: push_special(KeyKind::F4); break;
          case 15: push_special(KeyKind::F5); break;
          case 27: push_special(KeyKind::Esc, ctrl, alt, shift); break;  // modifyOtherKeys
          default: break;
        }
        break;
      default: break;
    }
  };

  while (!buf_.empty()) {
    const auto b = static_cast<unsigned char>(buf_[0]);
    if (b == 0x1b) {
      if (buf_.size() == 1) break;
      const auto b1 = static_cast<unsigned char>(buf_[1]);
      if (b1 == '[') {
        size_t pos = 2;
        while (pos < buf_.size() && !(static_cast<unsigned char>(buf_[pos]) >= 0x40 && static_cast<unsigned char>(buf_[pos]) <= 0x7e)) ++pos;
        if (pos >= buf_.size()) {
          if (buf_.size() > 64) {
            buf_.erase(0, 1);
            push_special(KeyKind::Esc);
            continue;
          }
          break;
        }
        const std::string seq = buf_.substr(2, pos - 2);
        const char fin = buf_[pos];
        buf_.erase(0, pos + 1);
        handle_csi(seq, fin, false);
        continue;
      }
      if (b1 == 'O') {
        if (buf_.size() < 3) break;
        const char c = buf_[2];
        buf_.erase(0, 3);
        switch (c) {
          case 'A': push_special(KeyKind::Up); break;
          case 'B': push_special(KeyKind::Down); break;
          case 'C': push_special(KeyKind::Right); break;
          case 'D': push_special(KeyKind::Left); break;
          case 'H': push_special(KeyKind::Home); break;
          case 'F': push_special(KeyKind::End); break;
          case 'P': push_special(KeyKind::F1); break;
          case 'Q': push_special(KeyKind::F2); break;
          case 'R': push_special(KeyKind::F3); break;
          case 'S': push_special(KeyKind::F4); break;
          default: break;
        }
        continue;
      }
      if (b1 == 0x1b) {
        if (buf_.size() >= 3 && buf_[2] == '[') {
          size_t pos = 3;
          while (pos < buf_.size() && !(static_cast<unsigned char>(buf_[pos]) >= 0x40 && static_cast<unsigned char>(buf_[pos]) <= 0x7e)) ++pos;
          if (pos >= buf_.size()) break;
          const std::string seq = buf_.substr(3, pos - 3);
          const char fin = buf_[pos];
          buf_.erase(0, pos + 1);
          handle_csi(seq, fin, true);
          continue;
        }
        if (buf_.size() == 2) break;
        buf_.erase(0, 1);
        push_special(KeyKind::Esc);
        continue;
      }
      if (b1 == 0x7f || b1 == 0x08) {
        buf_.erase(0, 2);
        push_special(KeyKind::Back, false, true, false);
        continue;
      }
      if (b1 == 0x0d || b1 == 0x0a) {
        buf_.erase(0, 2);
        push_special(KeyKind::Enter, false, true, false);
        continue;
      }
      if (b1 == 0x09) {
        buf_.erase(0, 2);
        push_special(KeyKind::Tab, false, true, false);
        continue;
      }
      const int expected = utf8_len(b1);
      if (buf_.size() < static_cast<size_t>(1 + expected)) break;
      size_t i = 1;
      const char32_t cp = next_cp(buf_, i);
      buf_.erase(0, i);
      push_char(cp, false, true, false);
      continue;
    }
    if (b == 0x0d || b == 0x0a) {
      buf_.erase(0, 1);
      push_special(KeyKind::Enter);
      continue;
    }
    if (b == 0x09) {
      buf_.erase(0, 1);
      push_special(KeyKind::Tab);
      continue;
    }
    if (b == 0x7f || b == 0x08) {
      buf_.erase(0, 1);
      push_special(KeyKind::Back);
      continue;
    }
    if (b < 0x20) {
      buf_.erase(0, 1);
      if (b == 0) {
        push_char(0, true, false, false);
      } else {
        push_char(static_cast<char32_t>('a' + (b - 1)), true, false, false);
      }
      continue;
    }
    const int expected = utf8_len(b);
    if (buf_.size() < static_cast<size_t>(expected)) break;
    size_t i = 0;
    const char32_t cp = next_cp(buf_, i);
    buf_.erase(0, i);
    push_char(cp);
  }
}

void Terminal::flush_timeout() {
  if (buf_.empty()) return;
  if (buf_.size() == 1 && static_cast<unsigned char>(buf_[0]) == 0x1b) {
    buf_.clear();
    Event e;
    e.type = EventType::Key;
    e.key.kind = KeyKind::Esc;
    queue_.push_back(e);
    return;
  }
  if (static_cast<unsigned char>(buf_[0]) == 0x1b) {
    buf_.erase(0, 1);
    Event e;
    e.type = EventType::Key;
    e.key.kind = KeyKind::Esc;
    queue_.push_back(e);
    parse_buffer();
    return;
  }
  buf_.clear();
  Event e;
  e.type = EventType::Key;
  e.key.kind = KeyKind::Char;
  e.key.ch = 0xfffd;
  queue_.push_back(e);
}

bool Terminal::poll(std::vector<Event>& out, int timeout_ms) {
  out.clear();
  parse_buffer();
  if (!queue_.empty()) {
    out.swap(queue_);
    return true;
  }

  pollfd fds[2];
  fds[0] = pollfd{STDIN_FILENO, POLLIN, 0};
  fds[1] = pollfd{g_pipe[0], POLLIN, 0};
  const nfds_t nfds = g_pipe[0] >= 0 ? 2 : 1;
  int t = timeout_ms;
  if (!buf_.empty() && (t < 0 || t > 30)) t = 30;

  const int r = ::poll(fds, nfds, t);
  if (r < 0) return false;
  if (r == 0) {
    if (!buf_.empty()) flush_timeout();
    out.swap(queue_);
    return !out.empty();
  }
  if (nfds == 2 && (fds[1].revents & POLLIN) != 0) {
    char tmp[64];
    while (::read(g_pipe[0], tmp, sizeof tmp) > 0) {
    }
    if (g_winch != 0) {
      g_winch = 0;
      Event e;
      e.type = EventType::Resize;
      out.push_back(e);
    }
  }
  if ((fds[0].revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
    char tmp[4096];
    const ssize_t n = ::read(STDIN_FILENO, tmp, sizeof tmp);
    if (n > 0) {
      buf_.append(tmp, static_cast<size_t>(n));
      parse_buffer();
    } else if (n == 0 || (errno != EINTR && errno != EAGAIN)) {
      Event e;
      e.type = EventType::Eof;
      out.push_back(e);
    }
  }
  out.insert(out.end(), queue_.begin(), queue_.end());
  queue_.clear();
  return !out.empty();
}

}  // namespace btui::term
