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
#include "cli/init.hpp"
#include "core/ipc.hpp"
#include "core/ipc_client.hpp"
#include "core/process.hpp"
#include "script/module_loader.hpp"
#include "script/runtime.hpp"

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

  std::string data_home() {
    if (const auto* path = std::getenv("XDG_DATA_HOME"); path && *path)
      return path;
    return home_path(".local/share");
  }

  std::string config_path() {
    if (const auto* path = std::getenv("XDG_CONFIG_HOME"); path && *path)
      return (std::filesystem::path(path) / "ura").string();
    return home_path(".config/ura");
  }

  std::string packages_path() {
    auto data = data_home();
    if (data.empty())
      return {};
    return (std::filesystem::path(data) / "ura" / "packages").string();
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

  void write_jsconfig(const std::filesystem::path& path) {
    if (path.empty())
      return;

    Json paths = Json::object_t {};
    paths["ura"] = Json::array_t { "./ura.d.ts" };

    auto config = config_path();
    auto packages = packages_path();
    std::error_code ec;
    if (!config.empty() && !packages.empty()) {
      for (const auto& plugin : load_declared_plugins(config, packages)) {
        if (plugin.name.empty() || plugin.name == "ura")
          continue;
        if (!std::filesystem::is_directory(plugin.target_dir, ec))
          continue;
        auto declaration = plugin.target_dir / "index.d.ts";
        if (!std::filesystem::is_regular_file(declaration, ec))
          declaration = plugin.target_dir / read_package_entry(plugin.target_dir);
        auto absolute = std::filesystem::absolute(declaration, ec);
        if (ec) {
          ec.clear();
          absolute = declaration;
        }
        paths[plugin.name] = Json::array_t {
          absolute.lexically_normal().string()
        };
      }
    }

    Json compiler = Json::object_t {
      { "allowJs", true },           { "checkJs", true },
      { "module", "ESNext" },        { "target", "ES2022" },
      { "paths", std::move(paths) },
    };
    Json config_file = Json::object_t {
      { "compilerOptions", std::move(compiler) },
      { "include", Json::array_t { "**/*.js", "**/*.ts", "ura.d.ts" } },
    };
    auto text = json_text(config_file);
    if (text.empty())
      return;

    if (path.has_parent_path())
      std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file)
      return;
    file << text << '\n';
  }

  void sync_jsconfig_if_configured() {
    auto dir = config_path();
    if (dir.empty())
      return;
    std::error_code ec;
    std::filesystem::path root(dir);
    if (
      !std::filesystem::exists(root / "jsconfig.json", ec)
      && !std::filesystem::exists(root / "init.js", ec)
    )
      return;
    write_jsconfig(root / "jsconfig.json");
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
      auto dir = config_path();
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
    auto dir = command.dir.empty() ? config_path() : command.dir;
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

  std::filesystem::path packages_dir() {
    return std::filesystem::path(packages_path());
  }

  bool plugin_target_inside(
    const std::filesystem::path& repo,
    const std::filesystem::path& target
  ) {
    auto base = normalize_path(repo);
    auto value = normalize_path(target);
    return value == base
      || (value.size() > base.size() && value.rfind(base + "/", 0) == 0);
  }

  int clone_plugin_repo(
    const PluginSource& parsed,
    const std::string& repo_name,
    std::filesystem::path& repo_dir
  ) {
    auto repos = packages_dir() / "repos";
    std::error_code ec;
    std::filesystem::create_directories(repos, ec);
    repo_dir = repos / repo_name;
    if (std::filesystem::is_directory(repo_dir, ec))
      return 0;

    std::vector<std::string> args { "git", "clone" };
    if (!parsed.ref.empty()) {
      args.push_back("--branch");
      args.push_back(parsed.ref);
    }
    args.push_back("--");
    args.push_back(parsed.base_url);
    args.push_back(repo_dir.string());
    auto status = spawn_process_sync(args);
    if (status != 0)
      std::println(
        stderr,
        "ura plugin: git clone failed for {}",
        parsed.base_url
      );
    return status;
  }

  std::string
  source_repo_name(std::string_view source) {
    auto parsed = parse_plugin_source(source);
    if (!parsed)
      return {};
    return plugin_repo_name(parsed->base_url);
  }

  int plugin_list() {
    auto config = config_path();
    auto packages = packages_path();
    std::error_code ec;
    for (const auto& plugin : load_declared_plugins(config, packages)) {
      auto present = std::filesystem::is_directory(plugin.target_dir, ec);
      std::println(
        "{}\t{}\t{}",
        plugin.name,
        plugin.source,
        present ? "present" : "missing"
      );
    }
    const std::filesystem::path system = "/usr/share/ura/packages";
    if (std::filesystem::is_directory(system, ec)) {
      for (const auto& entry : std::filesystem::directory_iterator(system, ec))
        if (entry.is_directory())
          std::println("{}\tsystem\tpresent", entry.path().filename().string());
    }
    return 0;
  }

  int plugin_install(const std::string& source) {
    auto config = config_path();
    if (config.empty()) {
      std::println(stderr, "ura plugin install: HOME is not set");
      return 1;
    }

    if (source.empty()) {
      std::vector<std::string> cloned;
      for (const auto& declared : read_plugin_sources(config)) {
        auto parsed = parse_plugin_source(declared);
        if (!parsed) {
          std::println(stderr, "ura plugin install: invalid source: {}", declared);
          continue;
        }
        auto repo_name = plugin_repo_name(parsed->base_url);
        if (repo_name.empty())
          continue;
        if (std::find(cloned.begin(), cloned.end(), repo_name) != cloned.end())
          continue;
        cloned.push_back(repo_name);
        std::filesystem::path repo_dir;
        if (auto status = clone_plugin_repo(*parsed, repo_name, repo_dir); status != 0)
          return status;
      }
      sync_jsconfig_if_configured();
      return 0;
    }

    auto parsed = parse_plugin_source(source);
    if (!parsed) {
      std::println(stderr, "ura plugin install: invalid source: {}", source);
      return 1;
    }
    auto repo_name = plugin_repo_name(parsed->base_url);
    if (repo_name.empty()) {
      std::println(stderr, "ura plugin install: invalid repository name");
      return 1;
    }

    std::filesystem::path repo_dir;
    if (auto status = clone_plugin_repo(*parsed, repo_name, repo_dir); status != 0)
      return status;

    auto target = parsed->subdir.empty()
      ? repo_dir
      : repo_dir / parsed->subdir;
    std::error_code ec;
    if (
      !std::filesystem::is_directory(target, ec)
      || !plugin_target_inside(repo_dir, target)
    ) {
      std::println(
        stderr,
        "ura plugin install: plugin directory not found: {}",
        target.string()
      );
      return 1;
    }

    auto sources = read_plugin_sources(config);
    if (std::find(sources.begin(), sources.end(), source) == sources.end()) {
      sources.push_back(source);
      if (!write_plugin_sources(config, sources)) {
        std::println(stderr, "ura plugin install: cannot write plugins.json");
        return 1;
      }
    }
    sync_jsconfig_if_configured();
    return 0;
  }

  int plugin_upgrade(const std::string& name) {
    auto config = config_path();
    auto packages = packages_path();
    std::vector<std::string> repos;
    std::vector<std::filesystem::path> targets;
    for (const auto& plugin : load_declared_plugins(config, packages)) {
      if (
        !name.empty() && plugin.name != name && plugin.repo_name != name
      )
        continue;
      if (std::find(repos.begin(), repos.end(), plugin.repo_name) != repos.end())
        continue;
      repos.push_back(plugin.repo_name);
      targets.push_back(plugin.repo_dir);
    }

    if (targets.empty()) {
      if (!name.empty()) {
        std::println(stderr, "ura plugin upgrade: unknown plugin: {}", name);
        return 1;
      }
      return 0;
    }

    for (const auto& target : targets) {
      auto status = spawn_process_sync(
        { "git", "-C", target.string(), "pull", "--ff-only" }
      );
      if (status != 0)
        return status;
    }
    sync_jsconfig_if_configured();
    return 0;
  }

  int plugin_remove(const std::string& name) {
    if (name.empty()) {
      std::println(stderr, "ura plugin remove: missing package name");
      return 1;
    }
    auto config = config_path();
    auto packages = packages_path();
    auto sources = read_plugin_sources(config);

    std::string removed_source;
    std::string removed_repo;
    for (const auto& plugin : load_declared_plugins(config, packages)) {
      if (plugin.name == name || plugin.source == name) {
        removed_source = plugin.source;
        removed_repo = plugin.repo_name;
        break;
      }
    }
    if (removed_source.empty()) {
      std::println(stderr, "ura plugin remove: unknown plugin: {}", name);
      return 1;
    }

    sources.erase(
      std::remove(sources.begin(), sources.end(), removed_source),
      sources.end()
    );
    if (!write_plugin_sources(config, sources)) {
      std::println(stderr, "ura plugin remove: cannot write plugins.json");
      return 1;
    }

    bool referenced = false;
    for (const auto& source : sources) {
      if (source_repo_name(source) == removed_repo) {
        referenced = true;
        break;
      }
    }
    if (!referenced && !removed_repo.empty()) {
      std::error_code ec;
      std::filesystem::remove_all(
        std::filesystem::path(packages) / "repos" / removed_repo,
        ec
      );
    }

    sync_jsconfig_if_configured();
    return 0;
  }

  int run_plugin(const PluginCmd& command) {
    if (command.action == "list")
      return plugin_list();
    if (command.action == "install")
      return plugin_install(command.arg);
    if (command.action == "upgrade")
      return plugin_upgrade(command.arg);
    if (command.action == "remove")
      return plugin_remove(command.arg);
    std::println(stderr, "ura plugin: unknown action: {}", command.action);
    return 1;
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
  plugin <list|install|upgrade|remove> [source|name]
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
    return R"TEXT(Usage: ura cmd [--json] <command> [args...]

Query or control a running compositor. Built-in commands: ping, methods,
windows, outputs, focused, close [id], focus <id>, quit. Any other name is
dispatched as a registered script command.

Options:
  --json    Print the raw JSON result

Examples:
  ura cmd windows
  ura cmd --json outputs
  ura cmd close 12
  ura cmd layout.toggle_monocle)TEXT";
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
    return R"TEXT(Usage: ura plugin <list|install|upgrade|remove> [source|name]

Manage plugins declared in plugins.json and the repository cache under
$XDG_DATA_HOME/ura/packages/repos.

Actions:
  list               List declared plugins and their repository state
  install [source]   Clone and declare a plugin, or sync every entry when
                     source is omitted
  upgrade [name]     git pull --ff-only once per repository
  remove <name>      Remove the declaration and prune the unused repository

Sources accept https://github.com/<owner>/<repo>/tree/<ref>[/<subdir>] and
<url>#<ref>[:<subdir>] forms; ref and subdir are optional.

Examples:
  ura plugin install https://github.com/levinion/ura#dev:plugins/ura-layouts
  ura plugin install
  ura plugin upgrade
  ura plugin remove ura-layouts)TEXT";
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
