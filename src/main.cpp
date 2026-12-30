#include <cerrno>
#include <clocale>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <unistd.h>

#include "app/browser.hpp"
#include "html/page.hpp"
#include "log.hpp"
#include "net/http1.hpp"
#include "term/screen.hpp"
#include "term/term.hpp"
#include "version.hpp"

namespace {

constexpr std::string_view kUsage = R"(btui — a terminal web browser

Usage:
  btui [options] [URL]

Options:
  -h, --help          Show this help and exit
  -V, --version       Show version and exit
      --dump URL      Fetch URL and print the page to stdout: visible text for
                      HTML, the raw body for anything else
                      (a bare host gets https://; localhost / 127.x get http://)
      --timeout SEC   Network timeout for --dump: connect, idle and total
                      (whole seconds, default 30)
      --config PATH   Use PATH instead of ~/.config/btui/config.toml

Interactive keys:
  Ctrl-L / g / :  focus address bar     Enter  navigate        Esc  cancel
  Alt-← / H       back                  Alt-→ / L  forward     r  reload
  t               new tab               x  close tab           T  reopen closed tab
  1–9             switch tab            ?  / F1  settings menu
  q               quit
  Arrows / PgUp / PgDn / Home / End  move the page cursor; Shift+arrows select
  Space           scroll the page down  Esc  clear the page selection
  Mouse           click places the cursor, drag selects + copies, wheel scrolls
  Shift+Esc       take keys and mouse back from a page that locked them
                  (see btui://capture)
)";

struct Options {
  bool help = false;
  bool version = false;
  std::optional<std::string> dump_url;
  std::optional<int> timeout_s;
  std::optional<std::string> config_path;
  std::optional<std::string> start_url;
};

// Returns std::nullopt and fills err on bad usage.
std::optional<Options> parse_args(int argc, char** argv, std::string& err) {
  Options opts;
  bool positional_only = false;

  for (int i = 1; i < argc; ++i) {
    const std::string_view arg = argv[i];

    if (!positional_only && arg == "--") {
      positional_only = true;
      continue;
    }
    if (!positional_only && (arg == "-h" || arg == "--help")) {
      opts.help = true;
      continue;
    }
    if (!positional_only && (arg == "-V" || arg == "--version")) {
      opts.version = true;
      continue;
    }
    if (!positional_only && (arg == "--dump" || arg == "--config" || arg == "--timeout")) {
      if (i + 1 >= argc) {
        err = "missing value for " + std::string(arg);
        return std::nullopt;
      }
      const std::string value = argv[++i];
      if (arg == "--dump") {
        opts.dump_url = value;
      } else if (arg == "--config") {
        opts.config_path = value;
      } else {
        char* end = nullptr;
        errno = 0;
        const long secs = std::strtol(value.c_str(), &end, 10);
        if (errno != 0 || end == value.c_str() || *end != '\0' || secs < 1 || secs > 3600) {
          err = "--timeout needs a whole number of seconds (1..3600), got '" + value + "'";
          return std::nullopt;
        }
        opts.timeout_s = static_cast<int>(secs);
      }
      continue;
    }
    if (!positional_only && !arg.empty() && arg.front() == '-' && arg != "-") {
      err = "unknown option: " + std::string(arg);
      return std::nullopt;
    }
    if (opts.start_url.has_value()) {
      err = "more than one URL given: " + std::string(arg);
      return std::nullopt;
    }
    opts.start_url = std::string(arg);
  }
  return opts;
}

}  // namespace

int main(int argc, char** argv) {
  // A peer closing the socket while we write must not kill the process.
  std::signal(SIGPIPE, SIG_IGN);

  std::string err;
  const std::optional<Options> opts = parse_args(argc, argv, err);

  if (!opts.has_value()) {
    std::fprintf(stderr, "btui: %s\n\nTry 'btui --help'.\n", err.c_str());
    return 1;
  }
  if (opts->help) {
    std::fwrite(kUsage.data(), 1, kUsage.size(), stdout);
    return 0;
  }
  if (opts->version) {
    std::printf("%s %s\n", btui::kName, btui::kVersion);
    return 0;
  }

  if (const char* log_path = std::getenv("BTUI_LOG"); log_path != nullptr) {
    btui::log::set_file(log_path);
  }
  btui::log::info("btui started");

  if (opts->dump_url.has_value()) {
    btui::net::RequestOptions ro;
    if (opts->timeout_s.has_value()) {
      const int ms = *opts->timeout_s * 1000;
      ro.connect_timeout_ms = ms;
      ro.idle_timeout_ms = ms;
      ro.total_timeout_ms = ms;
    }
    // Accept what the address bar accepts: a bare host gets a scheme.
    std::string input = *opts->dump_url;
    if (input.find("://") == std::string::npos) {
      const bool local = input.rfind("localhost", 0) == 0 || input.rfind("127.", 0) == 0 || input.rfind("[::1]", 0) == 0;
      input = (local ? "http://" : "https://") + input;
    }
    btui::net::HttpClient client;
    const auto res = client.get(input, ro);
    if (!res) {
      std::fprintf(stderr, "btui: %s\n", res.error().message.c_str());
      return 1;
    }
    btui::log::info("dump " + res->url.serialize() + " -> HTTP " + std::to_string(res->status) + " (" +
                    std::to_string(res->body.size()) + " bytes)");
    const std::string* ct = res->header("content-type");
    const btui::html::PageContent page =
        btui::html::parse_page(res->body, ct != nullptr ? std::string_view(*ct) : std::string_view());
    if (page.is_image && !page.image_error.empty()) {
      std::fprintf(stderr, "btui: image decode failed: %s\n", page.image_error.c_str());
    }
    const std::string_view out =
        (page.is_html || page.is_svg || page.is_image) ? std::string_view(page.text) : std::string_view(res->body);
    if (!out.empty()) std::fwrite(out.data(), 1, out.size(), stdout);
    std::fflush(stdout);
    return 0;
  }
  if (opts->timeout_s.has_value()) {
    std::fprintf(stderr, "btui: --timeout is only valid together with --dump\n\nTry 'btui --help'.\n");
    return 1;
  }

  std::setlocale(LC_ALL, "");
  // Keep numeric parsing/formatting locale-independent (UTF-8 text stays active).
  std::setlocale(LC_NUMERIC, "C");

  btui::term::Terminal term;
  std::string terr;
  if (!term.enter(terr)) {
    std::fprintf(stderr, "btui: %s\n", terr.c_str());
    return 2;
  }

  btui::app::Browser browser(opts->start_url);
  const btui::term::WinSize sz = term.size();
  btui::term::Screen screen(sz.cols, sz.rows);

  bool quit = false;
  bool dirty = true;
  std::vector<btui::term::Event> events;
  while (!quit) {
    const btui::term::WinSize cur = term.size();
    if (cur.cols != screen.width() || cur.rows != screen.height()) {
      screen.resize(cur.cols, cur.rows);
      dirty = true;
    }

    if (browser.tick()) dirty = true;
    if (dirty) {
      browser.render(screen);
      screen.flush(STDOUT_FILENO);
      dirty = false;
    }

    events.clear();
    term.poll(events, browser.poll_timeout_ms());
    for (const btui::term::Event& ev : events) {
      if (ev.type == btui::term::EventType::Resize) {
        const btui::term::WinSize s2 = term.size();
        screen.resize(s2.cols, s2.rows);
        dirty = true;
      }
      if (browser.handle(ev, quit)) dirty = true;
      if (quit) break;
    }
  }

  term.leave();
  btui::log::info("btui exited");
  return 0;
}
