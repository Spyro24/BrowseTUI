#pragma once

#include <string>
#include <string_view>

namespace btui::log {

// File logging only; never writes to the terminal.
// Empty path disables logging. Without a call, the first write opens "btui.log".
void set_file(const std::string& path);

void info(std::string_view msg);
void warn(std::string_view msg);
void error(std::string_view msg);

}  // namespace btui::log
