#include <cerrno>
#include <clocale>
#include <cstdio>
#include <fcntl.h>
#include <string>
#include <unistd.h>

#include "term/screen.hpp"

using btui::term::Cell;
using btui::term::Screen;
using btui::term::Style;

namespace {

int failures = 0;
int checks = 0;

#define EXPECT_TRUE(cond)                                                       \
  do {                                                                          \
    ++checks;                                                                   \
    if (!(cond)) {                                                              \
      ++failures;                                                               \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);               \
    }                                                                           \
  } while (0)

#define EXPECT_EQ(a, b)                                                         \
  do {                                                                          \
    ++checks;                                                                   \
    const auto va = (a);                                                        \
    const auto vb = (b);                                                        \
    if (!(va == vb)) {                                                          \
      ++failures;                                                               \
      std::printf("FAIL %s:%d: %s != %s\n", __FILE__, __LINE__, #a, #b);         \
    }                                                                           \
  } while (0)

std::string drain(int fd) {
  std::string out;
  char buf[4096];
  for (;;) {
    const ssize_t n = ::read(fd, buf, sizeof buf);
    if (n > 0) {
      out.append(buf, static_cast<size_t>(n));
      continue;
    }
    if (n < 0 && errno == EINTR) continue;
    break;
  }
  return out;
}

void test_fit_text() {
  using btui::term::fit_text;
  EXPECT_EQ(fit_text("hello world", 5), std::string("hell…"));
  EXPECT_EQ(fit_text("abc", 5), std::string("abc"));
  EXPECT_EQ(fit_text("abc", 3), std::string("abc"));
  EXPECT_EQ(fit_text("abc", 0), std::string());
  EXPECT_EQ(fit_text("abc", -1), std::string());
  // Wide characters are dropped before the ellipsis, matching the previous
  // truncation rule (when the locale knows the character is wide).
  if (std::setlocale(LC_ALL, "C.UTF-8") != nullptr) {
    EXPECT_EQ(fit_text("a界b", 3), std::string("ab…"));
  }
  // A newline counts as zero width and is preserved when the text fits.
  EXPECT_EQ(fit_text("a\nb", 5), std::string("a\nb"));
}

void test_char_width_ascii() {
  using btui::term::char_width;
  EXPECT_EQ(char_width(0), 0);
  EXPECT_EQ(char_width('a'), 1);
  EXPECT_EQ(char_width(0x7f), 0);
  EXPECT_EQ(char_width(0x1b), 0);
}

void test_fill_clips() {
  int fds[2];
  EXPECT_TRUE(::pipe(fds) == 0);
  if (fds[0] < 0 || fds[1] < 0) return;
  for (int fd : fds) {
    const int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags >= 0) ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
  }
  Screen s(5, 3);
  const Style st{};
  s.fill(-2, 1, 4, 1, U'x', st);
  s.fill(4, 2, 10, 10, U'y', st);
  s.fill(0, 0, 0, 3, U'z', st);
  s.fill(0, 0, 5, -1, U'z', st);
  s.flush(fds[1]);
  drain(fds[0]);
  EXPECT_EQ(s.at(0, 0).ch, U' ');
  EXPECT_EQ(s.at(0, 1).ch, U'x');
  EXPECT_EQ(s.at(1, 1).ch, U'x');
  EXPECT_EQ(s.at(2, 1).ch, U' ');
  EXPECT_EQ(s.at(4, 2).ch, U'y');
  EXPECT_EQ(s.at(3, 2).ch, U' ');
  ::close(fds[0]);
  ::close(fds[1]);
}

void test_flush_diff() {
  int fds[2];
  EXPECT_TRUE(::pipe(fds) == 0);
  if (fds[0] < 0 || fds[1] < 0) return;
  for (int fd : fds) {
    const int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags >= 0) ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
  }
  Screen s(4, 2);
  Style st{};
  st.bold = true;
  s.set(1, 0, U'A', st);
  s.flush(fds[1]);
  const std::string first = drain(fds[0]);
  EXPECT_TRUE(first.find("A") != std::string::npos);
  EXPECT_EQ(s.at(1, 0).ch, U'A');
  s.flush(fds[1]);
  EXPECT_EQ(drain(fds[0]), std::string());
  s.set(2, 1, U'B', st);
  s.flush(fds[1]);
  const std::string third = drain(fds[0]);
  EXPECT_TRUE(third.find("B") != std::string::npos);
  EXPECT_TRUE(third.find("A") == std::string::npos);
  s.clear_all();
  s.flush(fds[1]);
  const std::string cleared = drain(fds[0]);
  EXPECT_TRUE(!cleared.empty());
  ::close(fds[0]);
  ::close(fds[1]);
}

}  // namespace

int main() {
  test_fit_text();
  test_char_width_ascii();
  test_fill_clips();
  test_flush_diff();
  std::printf("%d checks, %d failures\n", checks, failures);
  return failures == 0 ? 0 : 1;
}
