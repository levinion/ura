#include "cli/cli.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <print>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

#include <glaze/json/generic.hpp>

#include "core/ipc.hpp"
#include "core/ipc_client.hpp"
#include "script/runtime.hpp"
#include "cli/completions.hpp"

#include <lyra/lyra.hpp>

namespace ura::cli {

namespace {

  using Json = IpcJson;

  std::string json_text(const Json& value) {
    std::string result;
    if (glz::write_json(value, result))
      return {};
    return result;
  }

  void print_json(const Json& value) {
    auto text = json_text(value);
    if (!text.empty())
      std::println("{}", text);
  }

  std::string home_path(std::string_view suffix) {
    const auto* home = std::getenv("HOME");
    if (!home || !*home)
      return {};
    return (std::filesystem::path(home) / suffix).string();
  }

  std::string packages_path() {
    return home_path(".local/share/ura/packages");
  }

  bool validate_plugin_name(std::string_view name) {
    return !name.empty() && name != "."
      && name.find('/') == std::string_view::npos
      && name.find('\\') == std::string_view::npos
      && name.find("..") == std::string_view::npos;
  }

  int run_process(const std::vector<std::string>& arguments) {
    if (arguments.empty())
      return 1;
    auto pid = fork();
    if (pid == -1)
      return 1;
    if (pid == 0) {
      std::vector<char*> argv;
      argv.reserve(arguments.size() + 1);
      for (const auto& value : arguments)
        argv.push_back(const_cast<char*>(value.c_str()));
      argv.push_back(nullptr);
      execvp(argv[0], argv.data());
      _exit(127);
    }
    int status = 0;
    while (waitpid(pid, &status, 0) == -1 && errno == EINTR) {}
    return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
  }

  int call_and_print(
    IpcClient& client,
    std::string_view method,
    const Json& params = {}
  ) {
    auto result = client.call(method, params);
    if (!result) {
      std::println(stderr, "ura: {}", result.error().message);
      return 1;
    }
    print_json(*result);
    return 0;
  }

  int run_eval(const std::vector<std::string>& args) {
    std::string code;
    if (!args.empty() && args[0] == "-c") {
      if (args.size() < 2) {
        std::println(stderr, "ura eval: -c requires code");
        return 1;
      }
      code = args[1];
    } else if (!args.empty()) {
      std::ifstream file(args[0], std::ios::binary);
      if (!file) {
        std::println(stderr, "ura eval: cannot read {}", args[0]);
        return 1;
      }
      code.assign(
        std::istreambuf_iterator<char>(file),
        std::istreambuf_iterator<char>()
      );
    } else if (!isatty(STDIN_FILENO)) {
      code.assign(
        std::istreambuf_iterator<char>(std::cin),
        std::istreambuf_iterator<char>()
      );
    } else {
      std::println(stderr, "ura eval: provide -c <code>, a file, or stdin");
      return 1;
    }

    auto client = IpcClient::connect();
    if (!client) {
      std::println(stderr, "ura: {}", client.error().message);
      return 1;
    }
    auto result = client->call("script.eval", Json { { "code", code } });
    if (!result) {
      std::println(stderr, "ura: {}", result.error().message);
      return 1;
    }
    const auto* object = result->get_if<Json::object_t>();
    if (!object) {
      print_json(*result);
      return 0;
    }
    auto it = object->find("output");
    if (it == object->end()) {
      print_json(*result);
    } else if (it->second.is_string()) {
      std::println("{}", it->second.get<std::string>());
    } else {
      print_json(it->second);
    }
    return 0;
  }

  int run_cmd(const std::vector<std::string>& args) {
    if (args.empty()) {
      std::println(stderr, "ura cmd: missing command");
      return 1;
    }
    if (args[0].starts_with('-')) {
      std::println(stderr, "ura cmd: invalid option: {}", args[0]);
      return 1;
    }
    auto client = IpcClient::connect();
    if (!client) {
      std::println(stderr, "ura: {}", client.error().message);
      return 1;
    }

    auto parse_id = [](const std::string& value) -> std::optional<uint64_t> {
      if (value.empty())
        return {};
      char* end = nullptr;
      auto id = std::strtoull(value.c_str(), &end, 10);
      if (!end || *end != '\0')
        return {};
      return id;
    };

    const auto& command = args[0];
    if (command == "ping")
      return call_and_print(*client, "ping");
    if (command == "methods")
      return call_and_print(*client, "methods");
    if (command == "windows")
      return call_and_print(*client, "window.list");
    if (command == "focused")
      return call_and_print(*client, "window.focused");
    if (command == "outputs")
      return call_and_print(*client, "output.list");
    if (command == "quit")
      return call_and_print(*client, "compositor.quit");
    if (command == "close") {
      if (args.size() < 2)
        return call_and_print(*client, "window.close");
      auto id = parse_id(args[1]);
      if (!id) {
        std::println(stderr, "ura cmd close: invalid id");
        return 1;
      }
      return call_and_print(*client, "window.close", Json { { "id", *id } });
    }
    if (command == "focus") {
      if (args.size() < 2) {
        std::println(stderr, "ura cmd focus: missing id");
        return 1;
      }
      auto id = parse_id(args[1]);
      if (!id) {
        std::println(stderr, "ura cmd focus: invalid id");
        return 1;
      }
      return call_and_print(*client, "window.focus", Json { { "id", *id } });
    }

    Json::array_t forwarded;
    for (std::size_t i = 1; i < args.size(); ++i)
      forwarded.emplace_back(args[i]);
    auto result = client->call(
      "command.run",
      Json {
        { "name", command },
        { "args", Json(std::move(forwarded)) },
      }
    );
    if (!result) {
      std::println(stderr, "ura: {}", result.error().message);
      return 1;
    }
    if (auto* object = result->get_if<Json::object_t>()) {
      if (auto it = object->find("result"); it != object->end()) {
        if (it->second.is_string())
          std::println("{}", it->second.get<std::string>());
        else
          print_json(it->second);
        return 0;
      }
    }
    print_json(*result);
    return 0;
  }

  int run_watch(const std::vector<std::string>& args) {
    Json::array_t events;
    for (const auto& event : args) events.emplace_back(event);
    if (events.empty())
      events.emplace_back("*");

    auto client = IpcClient::connect();
    if (!client) {
      std::println(stderr, "ura: {}", client.error().message);
      return 1;
    }
    auto result =
      client->call("subscribe", Json { { "events", Json(std::move(events)) } });
    if (!result) {
      std::println(stderr, "ura: {}", result.error().message);
      return 1;
    }
    while (true) {
      auto event = client->read_event();
      if (!event)
        return 0;
      print_json(*event);
      std::fflush(stdout);
    }
  }

  int run_script(const std::vector<std::string>& args) {
    if (args.empty()) {
      std::println(stderr, "ura script: expected status, cancel, or reload");
      return 1;
    }
    auto client = IpcClient::connect();
    if (!client) {
      std::println(stderr, "ura: {}", client.error().message);
      return 1;
    }
    const auto& command = args[0];
    if (command == "status")
      return call_and_print(*client, "script.status");
    if (command == "cancel")
      return call_and_print(*client, "script.cancel");
    if (command == "reload")
      return call_and_print(*client, "script.reload");
    std::println(stderr, "ura script: unknown action: {}", command);
    return 1;
  }

  int run_repl(const std::vector<std::string>& args) {
    auto client = IpcClient::connect();
    if (!client) {
      std::println(stderr, "ura: {}", client.error().message);
      return 1;
    }

    if (!args.empty() && args[0] == "--editor") {
      char path[] = "/tmp/ura-js-XXXXXX.js";
      int fd = mkstemps(path, 3);
      if (fd == -1) {
        std::println(stderr, "ura repl: cannot create temporary file");
        return 1;
      }
      close(fd);
      auto editor = std::getenv("EDITOR");
      std::string editor_name = editor && *editor ? editor : "nvim";
      auto status = run_process({ editor_name, path });
      if (status != 0) {
        unlink(path);
        return status;
      }
      std::ifstream file(path, std::ios::binary);
      std::string code { std::istreambuf_iterator<char>(file),
                         std::istreambuf_iterator<char>() };
      unlink(path);
      if (code.empty())
        return 0;
      auto result = client->call("script.eval", Json { { "code", code } });
      if (!result) {
        std::println(stderr, "ura: {}", result.error().message);
        return 1;
      }
      if (auto* object = result->get_if<Json::object_t>()) {
        if (auto it = object->find("output"); it != object->end()) {
          if (it->second.is_string())
            std::println("{}", it->second.get<std::string>());
          else
            print_json(it->second);
        }
      }
      return 0;
    }

    std::string line;
    while (true) {
      std::print("> ");
      std::fflush(stdout);
      if (!std::getline(std::cin, line))
        break;
      if (line == ".exit" || line == "exit")
        break;
      if (line.empty())
        continue;
      auto result = client->call("script.eval", Json { { "code", line } });
      if (!result) {
        std::println(stderr, "ura: {}", result.error().message);
        continue;
      }
      if (auto* object = result->get_if<Json::object_t>()) {
        if (auto it = object->find("output"); it != object->end()) {
          if (it->second.is_string())
            std::println("{}", it->second.get<std::string>());
          else
            print_json(it->second);
        }
      }
    }
    return 0;
  }

  int run_types(const std::vector<std::string>& args) {
    std::string output =
      args.empty() ? home_path(".config/ura/ura.d.ts") : args[0];
    if (output.empty()) {
      std::println(stderr, "ura types: cannot determine HOME");
      return 1;
    }
    std::filesystem::path path(output);
    std::error_code ec;
    if (path.has_parent_path())
      std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) {
      std::println(stderr, "ura types: cannot write {}", path.string());
      return 1;
    }
    auto types = builtin_ura_dts();
    file.write(types.data(), static_cast<std::streamsize>(types.size()));
    file.close();

    auto jsconfig = path.parent_path() / "jsconfig.json";
    if (!std::filesystem::exists(jsconfig, ec)) {
      std::ofstream config(jsconfig, std::ios::binary | std::ios::trunc);
      if (config) {
        config << R"JSON({
  "compilerOptions": {
    "allowJs": true,
    "checkJs": true,
    "module": "ESNext",
    "target": "ES2022"
  },
  "include": ["**/*.js", "**/*.ts", "ura.d.ts"]
}
)JSON";
      }
    }
    return 0;
  }

  int run_plugin(const std::vector<std::string>& args) {
    if (args.empty()) {
      std::println(
        stderr,
        "ura plugin: expected list, install, update, or remove"
      );
      return 1;
    }
    const auto& action = args[0];
    auto local = packages_path();
    auto system = std::string("/usr/share/ura/packages");

    if (action == "list") {
      for (const auto& root : { local, system }) {
        std::error_code ec;
        if (!std::filesystem::is_directory(root, ec))
          continue;
        for (const auto& entry :
             std::filesystem::directory_iterator(root, ec)) {
          if (entry.is_directory())
            std::println("{}", entry.path().filename().string());
        }
      }
      return 0;
    }

    if (action == "install") {
      if (args.size() < 2) {
        std::println(stderr, "ura plugin install: missing URL");
        return 1;
      }
      const auto& url = args[1];
      auto name = url;
      while (!name.empty() && name.back() == '/') name.pop_back();
      if (name.ends_with(".git"))
        name.resize(name.size() - 4);
      if (auto slash = name.find_last_of('/'); slash != std::string::npos)
        name = name.substr(slash + 1);
      if (!validate_plugin_name(name)) {
        std::println(stderr, "ura plugin install: invalid package name");
        return 1;
      }
      auto destination = std::filesystem::path(local) / name;
      std::error_code ec;
      std::filesystem::create_directories(local, ec);
      return run_process({ "git", "clone", "--", url, destination.string() });
    }

    if (action == "remove") {
      if (args.size() < 2 || !validate_plugin_name(args[1])) {
        std::println(stderr, "ura plugin remove: invalid package name");
        return 1;
      }
      std::error_code ec;
      auto path = std::filesystem::path(local) / args[1];
      std::filesystem::remove_all(path, ec);
      if (ec) {
        std::println(stderr, "ura plugin remove: {}", ec.message());
        return 1;
      }
      return 0;
    }

    if (action == "update") {
      if (args.size() >= 2 && !validate_plugin_name(args[1])) {
        std::println(stderr, "ura plugin update: invalid package name");
        return 1;
      }
      std::vector<std::filesystem::path> targets;
      if (args.size() >= 2) {
        targets.emplace_back(std::filesystem::path(local) / args[1]);
      } else {
        std::error_code ec;
        if (!std::filesystem::is_directory(local, ec))
          return 0;
        for (const auto& entry : std::filesystem::directory_iterator(local, ec))
          if (entry.is_directory())
            targets.push_back(entry.path());
      }
      for (const auto& target : targets) {
        auto status =
          run_process({ "git", "-C", target.string(), "pull", "--ff-only" });
        if (status != 0)
          return status;
      }
      return 0;
    }

    std::println(stderr, "ura plugin: unknown action: {}", action);
    return 1;
  }

} // namespace

Invocation parse(int argc, char** argv) {
  Invocation invocation;
  std::string eval_code;
  std::string eval_file;
  std::string cmd_name;
  std::vector<std::string> cmd_args;
  std::vector<std::string> watch_events;
  std::string script_action;
  bool repl_editor = false;
  std::string types_path;
  std::string plugin_action;
  std::string plugin_arg;
  std::string completion_shell;

  auto eval_command = lyra::command("eval", [&](const lyra::group&) {
                        invocation.command = "eval";
                        if (!eval_code.empty())
                          invocation.args = { "-c", eval_code };
                        else if (!eval_file.empty())
                          invocation.args = { eval_file };
                      }).help("Evaluate JavaScript.");
  eval_command.add_argument(
    lyra::opt(eval_code, "code").name("-c").name("--code").optional()
  );
  eval_command.add_argument(lyra::arg(eval_file, "file").optional());

  auto cmd_command = lyra::command("cmd", [&](const lyra::group&) {
                       invocation.command = "cmd";
                       invocation.args.push_back(cmd_name);
                       invocation.args.insert(
                         invocation.args.end(),
                         cmd_args.begin(),
                         cmd_args.end()
                       );
                     }).help("Query or control the compositor.");
  cmd_command.add_argument(lyra::arg(cmd_name, "command").required());
  cmd_command.add_argument(lyra::arg(cmd_args, "args"));
  ;
  auto watch_command = lyra::command("watch", [&](const lyra::group&) {
                         invocation.command = "watch";
                         invocation.args = watch_events;
                       }).help("Stream compositor events.");
  watch_command.add_argument(lyra::arg(watch_events, "events"));

  auto script_command = lyra::command("script", [&](const lyra::group&) {
                          invocation.command = "script";
                          invocation.args = { script_action };
                        }).help("Manage the script engine.");
  script_command.add_argument(
    lyra::arg(script_action, "action").choices("status", "cancel", "reload")
  );

  auto reload_command = lyra::command("reload", [&](const lyra::group&) {
                          invocation.command = "reload";
                        }).help("Reload scripts.");

  auto repl_command = lyra::command("repl", [&](const lyra::group&) {
                        invocation.command = "repl";
                        if (repl_editor)
                          invocation.args.push_back("--editor");
                      }).help("Interactive JavaScript REPL.");
  repl_command.add_argument(lyra::opt(repl_editor).name("--editor").optional());

  auto types_command = lyra::command("types", [&](const lyra::group&) {
                         invocation.command = "types";
                         if (!types_path.empty())
                           invocation.args.push_back(types_path);
                       }).help("Write ura.d.ts and jsconfig.json.");
  types_command.add_argument(lyra::arg(types_path, "output_path").optional());

  auto plugin_command = lyra::command("plugin", [&](const lyra::group&) {
                          invocation.command = "plugin";
                          invocation.args.push_back(plugin_action);
                          if (!plugin_arg.empty())
                            invocation.args.push_back(plugin_arg);
                        }).help("Manage extension packages.");
  plugin_command.add_argument(
    lyra::arg(plugin_action, "action")
      .choices("list", "install", "update", "remove")
  );
  plugin_command.add_argument(lyra::arg(plugin_arg, "arg").optional());

  auto completions_command =
    lyra::command("completions", [&](const lyra::group&) {
      invocation.command = "completions";
      invocation.args = { completion_shell };
    }).help("Write a shell completion script.");
  completions_command.add_argument(
    lyra::arg(completion_shell, "shell").choices("zsh")
  );

  auto help_command = lyra::command("help", [&](const lyra::group&) {
                        invocation.command = "help";
                      }).help("Show this help.");

  lyra::group global;
  global.add_argument(lyra::help(invocation.help));
  global.add_argument(
    lyra::opt(invocation.version).name("-v").name("--version").optional()
  );

  lyra::group commands;
  commands.require(0, 1);
  commands.add_argument(eval_command);
  commands.add_argument(cmd_command);
  commands.add_argument(watch_command);
  commands.add_argument(script_command);
  commands.add_argument(reload_command);
  commands.add_argument(repl_command);
  commands.add_argument(types_command);
  commands.add_argument(plugin_command);
  commands.add_argument(completions_command);
  commands.add_argument(help_command);

  for (auto* command : { &eval_command,
                         &cmd_command,
                         &watch_command,
                         &script_command,
                         &reload_command,
                         &repl_command,
                         &types_command,
                         &plugin_command,
                         &completions_command,
                         &help_command })
    command->add_argument(lyra::help(invocation.help));

  auto cli = lyra::cli().add_argument(global).add_argument(commands);
  auto result = cli.parse({ argc, argv });
  std::ostringstream help;
  help << cli;
  invocation.help_output = help.str();
  if (!result)
    invocation.error = result.message();
  return invocation;
}

std::string_view zsh_completion_text() {
  return zsh_completion();
}

std::string help_text() {
  return R"TEXT(Usage: ura [compositor flags]
       ura <command> [args...]

Commands:
  eval [-c <code> | <file>]     Evaluate JavaScript
  cmd <command> [args...]       Query or control the compositor
  watch [events...]             Stream compositor events
  script <status|cancel|reload> Manage the script engine
  reload                        Reload scripts
  repl [--editor]               Interactive JavaScript REPL
  types [output_path]           Write ura.d.ts and jsconfig.json
  plugin <list|install|update|remove> Manage extension packages
  completions <zsh>             Write shell completion script
  help                          Show this help

Compositor options:
  -h, --help                    Show this help
  -v, --version                 Show version information
)TEXT";
}

int run(std::string_view command, const std::vector<std::string>& args) {
  if (command == "help") {
    std::print("{}", help_text());
    return 0;
  }
  if (
    std::find(args.begin(), args.end(), "--help") != args.end()
    || std::find(args.begin(), args.end(), "-h") != args.end()
  ) {
    std::print("{}", help_text());
    return 0;
  }
  if (command == "eval")
    return run_eval(args);
  if (command == "cmd")
    return run_cmd(args);
  if (command == "watch")
    return run_watch(args);
  if (command == "script")
    return run_script(args);
  if (command == "reload")
    return run_script({ "reload" });
  if (command == "repl")
    return run_repl(args);
  if (command == "types")
    return run_types(args);
  if (command == "plugin")
    return run_plugin(args);
  if (command == "completions") {
    if (args.size() != 1 || args[0] != "zsh") {
      std::println(stderr, "ura completions: supported shells: zsh");
      return 1;
    }
    std::print("{}", zsh_completion_text());
    return 0;
  }
  if (command == "--help" || command == "-h") {
    std::print("{}", help_text());
    return 0;
  }
  std::println(stderr, "ura: unknown command: {}", command);
  std::print(stderr, "{}", help_text());
  return 1;
}

} // namespace ura::cli
