#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>

#include "log.hpp"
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

  // M1 replaces this with the terminal event loop.
  std::fprintf(stderr, "btui: interactive UI is not implemented yet (next: M1, terminal layer)\n");
  return 2;
}
