#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace ura::cli {

struct Invocation {
  std::string command;
  std::vector<std::string> args;
  std::string error;
  std::string help_output;
  bool help = false;
  bool version = false;
};

std::string help_text();
std::string_view zsh_completion_text();
Invocation parse(int argc, char** argv);
int run(std::string_view command, const std::vector<std::string>& args);

} // namespace ura::cli
