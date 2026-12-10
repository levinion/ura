#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace ura::cli {

std::string help_text();
int run(std::string_view command, const std::vector<std::string>& args);

} // namespace ura::cli
