#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace ura::cli {

struct EvalCmd {
  std::string code;
  std::string file;
};

struct CmdCmd {
  std::string name;
  std::vector<std::string> args;
  bool json = false;
  bool list = false;
};

struct WatchCmd {
  std::vector<std::string> events;
};

struct ScriptCmd {
  std::string action;
};

struct ReloadCmd {};

struct TypesCmd {
  std::string path;
};

struct InitCmd {
  std::string dir;
  bool force = false;
};

struct StatusCmd {};

struct PluginCmd {
  std::string action;
  std::string arg;
  bool force = false;
};

struct CompletionsCmd {
  std::string shell;
};

struct HelpCmd {
  std::string subcommand;
};

using Command = std::variant<
  EvalCmd,
  CmdCmd,
  WatchCmd,
  ScriptCmd,
  ReloadCmd,
  TypesCmd,
  InitCmd,
  StatusCmd,
  PluginCmd,
  CompletionsCmd,
  HelpCmd>;

struct Invocation {
  std::optional<Command> command;
  std::string socket;
  std::string error;
  std::string help_output;
  std::string help_subcommand;
  bool help = false;
  bool version = false;
};

std::string help_text();
std::string_view subcommand_help_text(std::string_view name);
std::string_view zsh_completion_text();
std::string_view bash_completion_text();
std::string_view fish_completion_text();
Invocation parse(int argc, char** argv);
int run(const Invocation& invocation);

} // namespace ura::cli
