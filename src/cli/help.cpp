#include "cli/cli.hpp"

#include <string>
#include <string_view>

namespace ura::cli {

std::string help_text() {
  return R"TEXT(Usage: ura [--socket <path>] <command> [args...]

Commands:
  eval [-c <code> | <file>]     Evaluate JavaScript
  cmd [--json] <command> [args] Query or control the compositor
  watch [events...]             Stream compositor events
  script <status|cancel|reload> Manage the script engine
  reload                        Reload scripts
  types [output_path]           Write ura.d.ts and jsconfig.json
  init [config_dir] [--force]   Write init.js, ura.d.ts, and jsconfig.json
  status                        Show compositor and script status
  plugin <list|install|upgrade|remove|init> [source|name]
                                Manage plugin packages
  completions <zsh|bash|fish>   Write shell completion script
  help [subcommand]             Show help

Global options:
  --socket <path>               Override the IPC socket path
  -h, --help                    Show this help
  -v, --version                 Show version information
)TEXT";
}

std::string_view subcommand_help_text(std::string_view name) {
  if (name == "init")
    return R"TEXT(Usage: ura init [config_dir] [--force]

Write init.js, ura.d.ts, and jsconfig.json to the configuration directory,
or to config_dir when given. An existing init.js is kept unless --force is
passed.

Options:
  --force    Overwrite an existing init.js

Examples:
  ura init
  ura init --force
  ura init ~/scratch/ura)TEXT";
  if (name == "types")
    return R"TEXT(Usage: ura types [output_path]

Write ura.d.ts and jsconfig.json. The default output is ura.d.ts in the
configuration directory.

Examples:
  ura types
  ura types ./ura.d.ts)TEXT";
  if (name == "status")
    return R"TEXT(Usage: ura status

Print the socket path, compositor version, script state, extension count,
registered command count, and script memory usage.

Examples:
  ura status)TEXT";
  if (name == "cmd")
    return R"TEXT(Usage: ura cmd [--json] [--list] <command> [args...]

Dispatch a registered script command through command.run. There are no
built-in commands: every name is forwarded with its arguments to a
handler registered in init.js with ura.registerCommand or
ura.registerCommands. With --list, prints the registered command names
instead of running one.

Options:
  --json    Print the raw JSON result
  --list    List registered commands, one per line

Examples:
  ura cmd --list
  ura cmd layout.toggle_monocle
  ura cmd --json windows)TEXT";
  if (name == "eval")
    return R"TEXT(Usage: ura eval [-c|--code <code> | <file>]

Evaluate JavaScript in the running script engine and print the result. The
snippet is read from stdin when neither -c nor a file is given. Non-module
snippets run in a lexical block; module errors report the message and stack.

Options:
  -c, --code <code>    Inline snippet

Examples:
  ura eval -c "1 + 1"
  ura eval ./probe.js
  printf 'ura.tag.all()' | ura eval)TEXT";
  if (name == "watch")
    return R"TEXT(Usage: ura watch [events...]

Subscribe to compositor events and print one JSON object per line. With no
arguments every event is streamed. Each line is {"event":...,"data":...}.

Examples:
  ura watch window.map window.close
  ura watch '*')TEXT";
  if (name == "script")
    return R"TEXT(Usage: ura script <status|cancel|reload>

Talk to the script engine directly and print the raw JSON result.

Actions:
  status    Engine state, commands, last error, memory usage
  cancel    Interrupt the running snippet
  reload    Reload extensions and re-evaluate init.js

Examples:
  ura script status
  ura script cancel)TEXT";
  if (name == "reload")
    return R"TEXT(Usage: ura reload

Reload extensions and re-evaluate init.js from disk. Prints {"ok":true}.

Examples:
  ura reload)TEXT";
  if (name == "plugin")
    return R"TEXT(Usage: ura plugin <list|install|upgrade|remove|init> [source|name] [--force]

Manage plugins declared in plugins.json and the repository cache under
$XDG_DATA_HOME/ura/packages/repos.

Actions:
  list               List declared plugins and their repository state
  install [source]   Clone and declare a plugin, or sync every entry when
                     source is omitted
  upgrade [name]     git pull --ff-only once per repository
  remove <name>      Remove the declaration and prune the unused repository
  init [dir]         Scaffold a plain-JavaScript plugin in dir (default: .);
                     existing files are kept unless --force is given

Sources accept https://github.com/<owner>/<repo>/tree/<ref>[/<subdir>] and
<url>#<ref>[:<subdir>] forms; ref and subdir are optional.

Examples:
  ura plugin install https://github.com/levinion/ura#main:plugins/ura-layouts
  ura plugin install
  ura plugin upgrade
  ura plugin remove ura-layouts
  ura plugin init ./my-plugin)TEXT";
  if (name == "completions")
    return R"TEXT(Usage: ura completions <zsh|bash|fish>

Write a shell completion script to stdout.

Examples:
  ura completions zsh > ~/.zfunc/_ura
  ura completions fish > ~/.config/fish/completions/ura.fish)TEXT";
  if (name == "help")
    return R"TEXT(Usage: ura help [subcommand]

Print the top-level synopsis, or the help block for one subcommand.

Examples:
  ura help
  ura help plugin)TEXT";
  return {};
}

} // namespace ura::cli
