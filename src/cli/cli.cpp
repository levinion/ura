#include "cli/cli.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <print>
#include <sstream>
#include <string>
#include <string_view>
#include <type_traits>
#include <unistd.h>
#include <vector>

#include <glaze/json/generic.hpp>
#include <lyra/lyra.hpp>

#include "cli/completions.hpp"
#include "cli/config_sync.hpp"
#include "cli/init.hpp"
#include "cli/plugin_cmd.hpp"
#include "core/ipc.hpp"
#include "core/ipc_client.hpp"
#include "core/process.hpp"
#include "script/module_loader.hpp"
#include "script/runtime.hpp"
#include "util/paths.hpp"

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

  std::optional<uint64_t> parse_id(const std::string& value) {
    if (value.empty())
      return {};
    char* end = nullptr;
    auto id = std::strtoull(value.c_str(), &end, 10);
    if (!end || *end != '\0')
      return {};
    return id;
  }

  hierro::StatusOr<IpcClient> connect_for(const Invocation& invocation) {
    if (invocation.socket.empty())
      return IpcClient::connect();
    return IpcClient::connect(invocation.socket);
  }

  bool write_types(const std::filesystem::path& path) {
    std::error_code ec;
    if (path.has_parent_path())
      std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file)
      return false;
    auto types = builtin_ura_dts();
    file.write(types.data(), static_cast<std::streamsize>(types.size()));
    write_jsconfig(path.parent_path() / "jsconfig.json");
    return true;
  }

  std::string read_stdin() {
    std::string result;
    char buffer[4096];
    while (true) {
      auto n = read(STDIN_FILENO, buffer, sizeof(buffer));
      if (n > 0) {
        result.append(buffer, static_cast<std::size_t>(n));
        continue;
      }
      if (n == -1 && errno == EINTR)
        continue;
      return result;
    }
  }

  int run_eval(const Invocation& invocation, const EvalCmd& command) {
    std::string code = command.code;
    if (code.empty() && !command.file.empty()) {
      std::ifstream file(command.file, std::ios::binary);
      if (!file) {
        std::println(stderr, "ura eval: cannot read {}", command.file);
        return 1;
      }
      code.assign(
        std::istreambuf_iterator<char>(file),
        std::istreambuf_iterator<char>()
      );
    }
    if (code.empty())
      code = read_stdin();
    if (code.empty()) {
      std::println(stderr, "ura eval: provide -c <code>, a file, or stdin");
      return 1;
    }

    auto client = connect_for(invocation);
    if (!client) {
      std::println(stderr, "ura: {}", client.error().message);
      return 1;
    }
    auto result = client->call("script.eval", Json { { "code", code } });
    if (!result) {
      std::println(stderr, "ura: {}", result.error().message);
      return 1;
    }
    const auto* object = result->template get_if<Json::object_t>();
    if (object) {
      if (auto it = object->find("output"); it != object->end()) {
        if (it->second.is_string()) {
          std::println("{}", it->second.get<std::string>());
          return 0;
        }
        print_json(it->second);
        return 0;
      }
    }
    print_json(*result);
    return 0;
  }

  void print_windows(const Json& result) {
    if (!result.is_array()) {
      print_json(result);
      return;
    }
    for (const auto& window : result.get<Json::array_t>()) {
      if (!window.is_object())
        continue;
      auto* object = window.get_if<Json::object_t>();
      auto id = object->find("id");
      auto app = object->find("app_id");
      auto title = object->find("title");
      std::println(
        "{}\t{}\t{}",
        id != object->end() ? json_text(id->second) : "",
        app != object->end() && app->second.is_string()
          ? app->second.get<std::string>()
          : "",
        title != object->end() && title->second.is_string()
          ? title->second.get<std::string>()
          : ""
      );
    }
  }

  void print_outputs(const Json& result) {
    if (!result.is_array()) {
      print_json(result);
      return;
    }
    for (const auto& output : result.get<Json::array_t>()) {
      if (!output.is_object())
        continue;
      auto* object = output.get_if<Json::object_t>();
      auto id = object->find("id");
      auto name = object->find("name");
      auto geometry = object->find("logical_geometry");
      std::string size;
      if (geometry != object->end() && geometry->second.is_object()) {
        auto* geo = geometry->second.get_if<Json::object_t>();
        auto width = geo->find("width");
        auto height = geo->find("height");
        if (width != geo->end() && height != geo->end())
          size = json_text(width->second) + "x" + json_text(height->second);
      }
      std::println(
        "{}\t{}\t{}",
        id != object->end() ? json_text(id->second) : "",
        name != object->end() && name->second.is_string()
          ? name->second.get<std::string>()
          : "",
        size
      );
    }
  }

  int run_cmd(const Invocation& invocation, const CmdCmd& command) {
    auto client = connect_for(invocation);
    if (!client) {
      std::println(stderr, "ura: {}", client.error().message);
      return 1;
    }

    const auto& name = command.name;
    if (name.starts_with('-')) {
      std::println(stderr, "ura cmd: invalid option: {}", name);
      return 1;
    }

    if (name == "ping")
      return ([](auto& client, bool json) {
        auto result = client.call("ping");
        if (!result) {
          std::println(stderr, "ura: {}", result.error().message);
          return 1;
        }
        if (json) {
          print_json(*result);
        } else {
          auto* object = result->template get_if<Json::object_t>();
          auto version = object ? object->find("version") : object->end();
          std::println(
            "Ura {}",
            version != object->end() && version->second.is_string()
              ? version->second.template get<std::string>()
              : ""
          );
        }
        return 0;
      })(*client, command.json);

    auto call = [&](std::string_view method, const Json& params = {}) {
      return client->call(method, params);
    };

    if (name == "methods") {
      auto result = call("methods");
      if (!result)
        return 1;
      if (command.json) {
        print_json(*result);
      } else if (result->is_array()) {
        for (const auto& value : result->get<Json::array_t>())
          if (value.is_string())
            std::println("{}", value.get<std::string>());
      }
      return 0;
    }
    if (name == "windows") {
      auto result = call("window.list");
      if (!result)
        return 1;
      command.json ? print_json(*result) : print_windows(*result);
      return 0;
    }
    if (name == "outputs") {
      auto result = call("output.list");
      if (!result)
        return 1;
      command.json ? print_json(*result) : print_outputs(*result);
      return 0;
    }
    if (name == "focused") {
      auto result = call("window.focused");
      if (!result)
        return 1;
      print_json(*result);
      return 0;
    }
    if (name == "quit") {
      auto result = call("compositor.quit");
      if (!result)
        return 1;
      print_json(*result);
      return 0;
    }
    if (name == "close") {
      std::optional<Json> params;
      if (!command.args.empty()) {
        auto id = parse_id(command.args[0]);
        if (!id) {
          std::println(stderr, "ura cmd close: invalid id");
          return 1;
        }
        params = Json { { "id", *id } };
      }
      auto result =
        params ? call("window.close", *params) : call("window.close");
      if (!result)
        return 1;
      print_json(*result);
      return 0;
    }
    if (name == "focus") {
      if (command.args.empty()) {
        std::println(stderr, "ura cmd focus: missing id");
        return 1;
      }
      auto id = parse_id(command.args[0]);
      if (!id) {
        std::println(stderr, "ura cmd focus: invalid id");
        return 1;
      }
      auto result = call("window.focus", Json { { "id", *id } });
      if (!result)
        return 1;
      print_json(*result);
      return 0;
    }

    Json::array_t forwarded;
    for (const auto& value : command.args) forwarded.emplace_back(value);
    auto result = call(
      "command.run",
      Json {
        { "name", name },
        { "args", Json(std::move(forwarded)) },
      }
    );
    if (!result) {
      std::println(stderr, "ura: {}", result.error().message);
      return 1;
    }
    if (!command.json) {
      if (auto* object = result->template get_if<Json::object_t>()) {
        if (auto it = object->find("result"); it != object->end()) {
          if (it->second.is_string())
            std::println("{}", it->second.get<std::string>());
          else
            print_json(it->second);
          return 0;
        }
      }
    }
    print_json(*result);
    return 0;
  }

  int run_watch(const Invocation& invocation, const WatchCmd& command) {
    Json::array_t events;
    for (const auto& event : command.events) events.emplace_back(event);
    if (events.empty())
      events.emplace_back("*");

    auto client = connect_for(invocation);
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

  int call_and_print(
    const Invocation& invocation,
    std::string_view method,
    const Json& params = {}
  ) {
    auto client = connect_for(invocation);
    if (!client) {
      std::println(stderr, "ura: {}", client.error().message);
      return 1;
    }
    auto result = client->call(method, params);
    if (!result) {
      std::println(stderr, "ura: {}", result.error().message);
      return 1;
    }
    print_json(*result);
    return 0;
  }

  int run_script(const Invocation& invocation, const ScriptCmd& command) {
    auto client = connect_for(invocation);
    if (!client) {
      std::println(stderr, "ura: {}", client.error().message);
      return 1;
    }
    if (command.action == "status")
      return call_and_print(invocation, "script.status");
    if (command.action == "cancel")
      return call_and_print(invocation, "script.cancel");
    if (command.action == "reload")
      return call_and_print(invocation, "script.reload");
    std::println(stderr, "ura script: unknown action: {}", command.action);
    return 1;
  }

  int run_types(const TypesCmd& command) {
    auto output = command.path;
    if (output.empty()) {
      auto dir = util::config_dir();
      if (!dir.empty())
        output = (std::filesystem::path(dir) / "ura.d.ts").string();
    }
    if (output.empty()) {
      std::println(stderr, "ura types: cannot determine HOME");
      return 1;
    }
    if (!write_types(output)) {
      std::println(stderr, "ura types: cannot write {}", output);
      return 1;
    }
    return 0;
  }

  int run_init(const InitCmd& command) {
    auto dir = command.dir.empty() ? util::config_dir() : command.dir;
    if (dir.empty()) {
      std::println(stderr, "ura init: cannot determine HOME");
      return 1;
    }
    std::filesystem::path root(dir);
    std::error_code ec;
    std::filesystem::create_directories(root, ec);
    auto init = root / "init.js";
    if (command.force || !std::filesystem::exists(init, ec)) {
      std::ofstream file(init, std::ios::binary | std::ios::trunc);
      if (!file) {
        std::println(stderr, "ura init: cannot write {}", init.string());
        return 1;
      }
      auto script = init_js();
      file.write(script.data(), static_cast<std::streamsize>(script.size()));
    }
    if (!write_types(root / "ura.d.ts")) {
      std::println(stderr, "ura init: cannot write {}", root.string());
      return 1;
    }
    return 0;
  }

  int run_status(const Invocation& invocation) {
    auto client = connect_for(invocation);
    if (!client) {
      std::println(stderr, "ura: {}", client.error().message);
      return 1;
    }
    auto ping = client->call("ping");
    auto script = client->call("script.status");
    if (!ping || !script) {
      if (!ping)
        std::println(stderr, "ura: {}", ping.error().message);
      if (!script)
        std::println(stderr, "ura: {}", script.error().message);
      return 1;
    }

    auto* ping_object = ping->get_if<Json::object_t>();
    auto* script_object = script->get_if<Json::object_t>();
    auto version = ping_object->find("version");
    auto running = script_object->find("running");
    auto extensions = script_object->find("active_extensions");
    auto commands = script_object->find("commands");
    auto memory = script_object->find("memory_usage");
    auto socket = invocation.socket.empty() ? resolve_ipc_socket_path("")
                                            : invocation.socket;

    std::println("socket:            {}", socket);
    std::println(
      "compositor:        {}",
      version != ping_object->end() && version->second.is_string()
        ? version->second.template get<std::string>()
        : "unknown"
    );
    std::println(
      "script running:    {}",
      running != script_object->end() && running->second.is_boolean()
        && running->second.get<bool>()
    );
    std::println(
      "active extensions: {}",
      extensions != script_object->end() ? json_text(extensions->second) : "0"
    );
    std::println(
      "commands:          {}",
      commands != script_object->end() && commands->second.is_array()
        ? commands->second.get<Json::array_t>().size()
        : 0
    );
    std::println(
      "memory usage:      {} bytes",
      memory != script_object->end() ? json_text(memory->second) : "0"
    );
    return 0;
  }

  int run_completions(const CompletionsCmd& command) {
    if (command.shell == "zsh")
      std::print("{}", zsh_completion_text());
    else if (command.shell == "bash")
      std::print("{}", bash_completion_text());
    else if (command.shell == "fish")
      std::print("{}", fish_completion_text());
    else {
      std::println(
        stderr,
        "ura completions: supported shells: zsh, bash, fish"
      );
      return 1;
    }
    return 0;
  }

} // namespace

std::string_view zsh_completion_text() {
  return zsh_completion();
}

std::string_view bash_completion_text() {
  return bash_completion();
}

std::string_view fish_completion_text() {
  return fish_completion();
}

Invocation parse(int argc, char** argv) {
  Invocation invocation;
  std::string eval_code;
  std::string eval_file;
  std::string cmd_name;
  std::vector<std::string> cmd_args;
  bool cmd_json = false;
  std::vector<std::string> watch_events;
  std::string script_action;
  std::string types_path;
  std::string init_dir;
  bool init_force = false;
  std::string plugin_action;
  std::string plugin_arg;
  std::string completion_shell;

  auto eval_command = lyra::command("eval", [&](const lyra::group&) {
                        invocation.command = EvalCmd { eval_code, eval_file };
                      }).help("Evaluate JavaScript.");
  eval_command.add_argument(
    lyra::opt(eval_code, "code").name("-c").name("--code").optional()
  );
  eval_command.add_argument(lyra::arg(eval_file, "file").optional());

  auto cmd_command = lyra::command("cmd", [&](const lyra::group&) {
                       invocation.command =
                         CmdCmd { cmd_name, cmd_args, cmd_json };
                     }).help("Query or control the compositor.");
  cmd_command.add_argument(lyra::opt(cmd_json).name("--json").optional());
  cmd_command.add_argument(lyra::arg(cmd_name, "command").required());
  cmd_command.add_argument(lyra::arg(cmd_args, "args"));

  auto watch_command = lyra::command("watch", [&](const lyra::group&) {
                         invocation.command = WatchCmd { watch_events };
                       }).help("Stream compositor events.");
  watch_command.add_argument(lyra::arg(watch_events, "events"));

  auto script_command = lyra::command("script", [&](const lyra::group&) {
                          invocation.command = ScriptCmd { script_action };
                        }).help("Manage the script engine.");
  script_command.add_argument(
    lyra::arg(script_action, "action").choices("status", "cancel", "reload")
  );

  auto reload_command = lyra::command("reload", [&](const lyra::group&) {
                          invocation.command = ReloadCmd {};
                        }).help("Reload scripts.");

  auto types_command = lyra::command("types", [&](const lyra::group&) {
                         invocation.command = TypesCmd { types_path };
                       }).help("Write ura.d.ts and jsconfig.json.");
  types_command.add_argument(lyra::arg(types_path, "output_path").optional());

  auto init_command = lyra::command("init", [&](const lyra::group&) {
                        invocation.command = InitCmd { init_dir, init_force };
                      }).help("Write init.js, ura.d.ts, and jsconfig.json.");
  init_command.add_argument(lyra::opt(init_force).name("--force").optional());
  init_command.add_argument(lyra::arg(init_dir, "config_dir").optional());

  auto status_command = lyra::command("status", [&](const lyra::group&) {
                          invocation.command = StatusCmd {};
                        }).help("Show compositor and script status.");

  auto plugin_command = lyra::command("plugin", [&](const lyra::group&) {
                          invocation.command =
                            PluginCmd { plugin_action, plugin_arg };
                        }).help("Manage extension packages.");
  plugin_command.add_argument(
    lyra::arg(plugin_action, "action")
      .choices("list", "install", "upgrade", "remove")
  );
  plugin_command.add_argument(lyra::arg(plugin_arg, "arg").optional());

  auto completions_command =
    lyra::command("completions", [&](const lyra::group&) {
      invocation.command = CompletionsCmd { completion_shell };
    }).help("Write a shell completion script.");
  completions_command.add_argument(
    lyra::arg(completion_shell, "shell").choices("zsh", "bash", "fish")
  );

  std::string help_topic;
  auto help_command = lyra::command("help", [&](const lyra::group&) {
                        invocation.command = HelpCmd { help_topic };
                      }).help("Show help for a command.");
  help_command.add_argument(lyra::arg(help_topic, "subcommand").optional());

  lyra::group global;
  global.add_argument(lyra::help(invocation.help));
  global.add_argument(
    lyra::opt(invocation.version).name("-v").name("--version").optional()
  );
  global.add_argument(
    lyra::opt(invocation.socket, "path").name("--socket").optional()
  );

  lyra::group commands;
  commands.require(0, 1);
  commands.add_argument(eval_command);
  commands.add_argument(cmd_command);
  commands.add_argument(watch_command);
  commands.add_argument(script_command);
  commands.add_argument(reload_command);
  commands.add_argument(types_command);
  commands.add_argument(init_command);
  commands.add_argument(status_command);
  commands.add_argument(plugin_command);
  commands.add_argument(completions_command);
  commands.add_argument(help_command);

  for (auto* command : { &eval_command,
                         &cmd_command,
                         &watch_command,
                         &script_command,
                         &reload_command,
                         &types_command,
                         &init_command,
                         &status_command,
                         &plugin_command,
                         &completions_command,
                         &help_command })
    command->add_argument(lyra::help(invocation.help));

  auto cli = lyra::cli().add_argument(global).add_argument(commands);
  auto result = cli.parse({ argc, argv });

  // Handle -h/--help manually: the subcommand action still runs when lyra
  // parses the flag, so record the request and the subcommand it belongs to.
  static constexpr std::string_view known[] = {
    "init",   "types", "status", "cmd",       "eval", "watch",
    "script", "reload", "plugin", "completions", "help",
  };
  for (int i = 1; i < argc; i++) {
    std::string_view value = argv[i] ? argv[i] : "";
    if (value == "--socket") {
      i++;
      continue;
    }
    if (value == "-h" || value == "--help") {
      invocation.help = true;
      continue;
    }
    if (invocation.help_subcommand.empty() && !value.empty()
        && value.front() != '-') {
      for (auto name : known) {
        if (value == name) {
          invocation.help_subcommand = std::string(name);
          break;
        }
      }
    }
  }
  std::ostringstream help;
  help << cli;
  invocation.help_output = help.str();
  if (!result)
    invocation.error = result.message();
  return invocation;
}

int run(const Invocation& invocation) {
  if (invocation.help) {
    if (!invocation.help_subcommand.empty()) {
      auto text = subcommand_help_text(invocation.help_subcommand);
      if (!text.empty()) {
        std::print("{}", text);
        std::print("\n");
        return 0;
      }
    }
    std::print("{}", help_text());
    return 0;
  }
  if (!invocation.command) {
    std::println(stderr, "ura: missing command");
    return 1;
  }
  return std::visit(
    [&](const auto& command) -> int {
      using T = std::decay_t<decltype(command)>;
      if constexpr (std::is_same_v<T, EvalCmd>)
        return run_eval(invocation, command);
      else if constexpr (std::is_same_v<T, CmdCmd>)
        return run_cmd(invocation, command);
      else if constexpr (std::is_same_v<T, WatchCmd>)
        return run_watch(invocation, command);
      else if constexpr (std::is_same_v<T, ScriptCmd>)
        return run_script(invocation, command);
      else if constexpr (std::is_same_v<T, ReloadCmd>)
        return call_and_print(invocation, "script.reload");
      else if constexpr (std::is_same_v<T, TypesCmd>)
        return run_types(command);
      else if constexpr (std::is_same_v<T, InitCmd>)
        return run_init(command);
      else if constexpr (std::is_same_v<T, StatusCmd>)
        return run_status(invocation);
      else if constexpr (std::is_same_v<T, PluginCmd>)
        return run_plugin(command);
      else if constexpr (std::is_same_v<T, CompletionsCmd>)
        return run_completions(command);
      else if constexpr (std::is_same_v<T, HelpCmd>) {
        if (command.subcommand.empty()) {
          std::print("{}", help_text());
          return 0;
        }
        auto text = subcommand_help_text(command.subcommand);
        if (text.empty()) {
          std::println(
            stderr,
            "ura help: unknown subcommand: {}",
            command.subcommand
          );
          return 1;
        }
        std::print("{}", text);
        std::print("\n");
        return 0;
      }
      return 1;
    },
    *invocation.command
  );
}

} // namespace ura::cli
