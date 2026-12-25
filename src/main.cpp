#include <clocale>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <unistd.h>

#include "app/browser.hpp"
#include "log.hpp"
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
      --dump URL      Fetch URL and print its text to stdout (lands in M3)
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
    if (!positional_only && (arg == "--dump" || arg == "--config")) {
      if (i + 1 >= argc) {
        err = "missing value for " + std::string(arg);
        return std::nullopt;
      }
      std::string value = argv[++i];
      if (arg == "--dump") {
        opts.dump_url = std::move(value);
      } else {
        opts.config_path = std::move(value);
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
    // M2 wires this to the HTTP client, M3 to the HTML text extractor.
    std::fprintf(stderr, "btui: --dump is not implemented yet: %s\n", opts->dump_url->c_str());
    return 2;
  }

  std::setlocale(LC_ALL, "");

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
  std::vector<btui::term::Event> events;
  while (!quit) {
    const btui::term::WinSize cur = term.size();
    if (cur.cols != screen.width() || cur.rows != screen.height()) screen.resize(cur.cols, cur.rows);

    browser.render(screen);
    screen.flush(STDOUT_FILENO);

    events.clear();
    term.poll(events, -1);
    for (const btui::term::Event& ev : events) {
      if (ev.type == btui::term::EventType::Resize) {
        const btui::term::WinSize s2 = term.size();
        screen.resize(s2.cols, s2.rows);
      }
      browser.handle(ev, quit);
      if (quit) break;
    }
  }

  term.leave();
  btui::log::info("btui exited");
  return 0;
}
