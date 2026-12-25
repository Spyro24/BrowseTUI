#include "log.hpp"

#include <cstdio>
#include <ctime>
#include <filesystem>
#include <mutex>

namespace btui::log {
namespace {

std::mutex g_mutex;
std::FILE* g_file = nullptr;
bool g_configured = false;

void ensure_open() {
  if (g_configured) return;
  g_configured = true;
  g_file = std::fopen("btui.log", "a");
}

void write_line(const char* level, std::string_view msg) {
  std::lock_guard lock(g_mutex);
  ensure_open();
  if (g_file == nullptr) return;

  const std::time_t now = std::time(nullptr);
  std::tm tm{};
  localtime_r(&now, &tm);
  char stamp[32];
  std::strftime(stamp, sizeof stamp, "%Y-%m-%d %H:%M:%S", &tm);

  std::fprintf(g_file, "%s [%s] %.*s\n", stamp, level, static_cast<int>(msg.size()), msg.data());
  std::fflush(g_file);
}

}  // namespace

void set_file(const std::string& path) {
  std::lock_guard lock(g_mutex);
  if (g_file != nullptr) {
    std::fclose(g_file);
    g_file = nullptr;
  }
  g_configured = true;
  if (path.empty()) return;
  std::error_code ec;
  const std::filesystem::path p(path);
  if (p.has_parent_path()) std::filesystem::create_directories(p.parent_path(), ec);
  g_file = std::fopen(path.c_str(), "a");
}

void info(std::string_view msg) { write_line("info", msg); }
void warn(std::string_view msg) { write_line("warn", msg); }
void error(std::string_view msg) { write_line("error", msg); }

}  // namespace btui::log
