#include "cli/cli.hpp"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <thread>
#include <unistd.h>
#include <vector>

#include <glaze/json/generic.hpp>

#include "core/ipc.hpp"
#include "core/process.hpp"
#include "script/module_loader.hpp"

namespace {

using namespace ura::cli;

class Driver {
public:
  explicit Driver(ura::IpcServer& server) :
    thread_([this, &server] {
      while (!this->stop_.load()) {
        server.poll_once(5);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
    }) {}

  ~Driver() {
    this->stop_.store(true);
    this->thread_.join();
  }

private:
  std::atomic<bool> stop_ { false };
  std::thread thread_;
};

std::string temp_dir(std::string_view suffix) {
  auto path = std::filesystem::temp_directory_path()
    / ("ura-cli-test-" + std::to_string(getpid()) + "-" + std::string(suffix));
  std::error_code ec;
  std::filesystem::create_directories(path, ec);
  return path.string();
}

std::string read_text(const std::filesystem::path& path) {
  std::ifstream file(path);
  return std::string(
    std::istreambuf_iterator<char>(file),
    std::istreambuf_iterator<char>()
  );
}

bool test_types() {
  auto output = std::filesystem::path(temp_dir("types")) / "ura.d.ts";
  Invocation invocation;
  invocation.command = TypesCmd { output.string() };
  if (run(invocation) != 0)
    return false;
  std::ifstream file(output);
  std::string text { std::istreambuf_iterator<char>(file),
                     std::istreambuf_iterator<char>() };
  return text.find("declare module \"ura\"") != std::string::npos
    && text.find("interface ExtensionAPI") != std::string::npos;
}

bool test_eval_cmd() {
  auto path = "/tmp/ura-cli-" + std::to_string(getpid()) + ".sock";
  ura::IpcServer server;
  if (!server.listen(path))
    return false;
  server.register_method("ping", [](const ura::IpcJson&) {
    return ura::IpcJson {
      { "pong", true },
      { "version", "test" },
    };
  });
  server.register_method("script.eval", [](const ura::IpcJson& params) {
    std::string output;
    if (auto* object = params.get_if<ura::IpcJson::object_t>()) {
      if (auto it = object->find("code"); it != object->end())
        output = it->second.get<std::string>() == "1 + 2" ? "3" : "";
    }
    return ura::IpcJson { { "output", output } };
  });
  server.register_method("script.status", [](const ura::IpcJson&) {
    return ura::IpcJson {
      { "running", true },
      { "active_extensions", 0 },
      { "commands", ura::IpcJson::array_t {} },
      { "last_error", "" },
      { "memory_usage", 0 },
    };
  });
  // ura cmd is a pure command.run dispatcher now, including "ping".
  server.register_method("command.run", [](const ura::IpcJson&) {
    return ura::IpcJson { { "result", "pong" } };
  });
  Driver driver(server);

  Invocation ping;
  ping.socket = path;
  ping.command = CmdCmd { "ping", {}, false };
  if (run(ping) != 0)
    return false;

  Invocation eval;
  eval.socket = path;
  eval.command = EvalCmd { "1 + 2", {} };
  if (run(eval) != 0)
    return false;

  Invocation status;
  status.socket = path;
  status.command = StatusCmd {};
  return run(status) == 0;
}

bool test_cmd_dispatch() {
  auto path = "/tmp/ura-cli-dispatch-" + std::to_string(getpid()) + ".sock";
  ura::IpcServer server;
  if (!server.listen(path))
    return false;
  std::string last_command;
  std::vector<std::string> last_args;
  std::atomic<int> status_calls { 0 };
  server.register_method(
    "command.run",
    [&last_command, &last_args](const ura::IpcJson& params) -> ura::IpcJson {
      last_args.clear();
      if (auto* object = params.get_if<ura::IpcJson::object_t>()) {
        if (auto it = object->find("name");
            it != object->end() && it->second.is_string())
          last_command = it->second.get<std::string>();
        if (auto it = object->find("args");
            it != object->end() && it->second.is_array()) {
          for (const auto& value : it->second.get<ura::IpcJson::array_t>())
            if (value.is_string())
              last_args.push_back(value.get<std::string>());
        }
      }
      return ura::IpcJson { { "result", "ran" } };
    }
  );
  server.register_method("script.status", [&status_calls](const ura::IpcJson&) {
    status_calls.fetch_add(1);
    return ura::IpcJson {
      { "running", true },
      { "active_extensions", 0 },
      { "commands", ura::IpcJson::array_t { "alpha", "beta" } },
      { "last_error", "" },
      { "memory_usage", 0 },
    };
  });
  Driver driver(server);

  auto run_cmd = [&](
                   const char* name,
                   std::vector<std::string> args = {},
                   bool json = false,
                   bool list = false
                 ) {
    Invocation invocation;
    invocation.socket = path;
    invocation.command =
      CmdCmd { name, std::move(args), json, list };
    return run(invocation);
  };

  // No command and no --list fails before any IPC is issued.
  if (run_cmd("") == 0 || status_calls.load() != 0)
    return false;
  // Every name forwards to command.run, including the former built-in
  // shortcuts (ping/methods/quit are no longer intercepted by the CLI).
  if (run_cmd("ping") != 0 || last_command != "ping")
    return false;
  if (run_cmd("windows") != 0 || last_command != "windows")
    return false;
  if (run_cmd("focus", { "12" }) != 0 || last_command != "focus"
      || last_args != std::vector<std::string> { "12" })
    return false;
  if (run_cmd("quit") != 0 || last_command != "quit")
    return false;
  if (run_cmd("layout.toggle_monocle") != 0
      || last_command != "layout.toggle_monocle")
    return false;
  // --list queries script.status (plain and --json forms).
  if (run_cmd("", {}, false, true) != 0 || status_calls.load() != 1)
    return false;
  if (run_cmd("", {}, true, true) != 0 || status_calls.load() != 2)
    return false;
  return true;
}

bool test_plugin_source() {
  using ura::parse_plugin_source;
  using ura::plugin_repo_name;

  auto plain = parse_plugin_source("https://github.com/levinion/ura");
  auto fragment =
    parse_plugin_source("https://github.com/levinion/ura#dev:plugins/ura-layouts");
  auto subdir_only =
    parse_plugin_source("https://github.com/levinion/ura#:plugins/ura-layouts");
  auto tree = parse_plugin_source(
    "https://github.com/levinion/ura/tree/dev/plugins/ura-layouts"
  );
  auto tree_ref =
    parse_plugin_source("https://github.com/levinion/ura/tree/dev");

  if (!plain || plain->base_url != "https://github.com/levinion/ura"
      || !plain->ref.empty() || !plain->subdir.empty())
    return false;
  if (
    !fragment || fragment->base_url != "https://github.com/levinion/ura"
    || fragment->ref != "dev" || fragment->subdir != "plugins/ura-layouts"
  )
    return false;
  if (
    !subdir_only || subdir_only->base_url != "https://github.com/levinion/ura"
    || !subdir_only->ref.empty() || subdir_only->subdir != "plugins/ura-layouts"
  )
    return false;
  if (
    !tree || tree->base_url != "https://github.com/levinion/ura"
    || tree->ref != "dev" || tree->subdir != "plugins/ura-layouts"
  )
    return false;
  if (!tree_ref || tree_ref->ref != "dev" || !tree_ref->subdir.empty())
    return false;

  return plugin_repo_name("https://github.com/levinion/ura.git") == "ura"
    && !parse_plugin_source("--evil")
    && !parse_plugin_source("https://github.com/levinion/ura#-ref")
    && !parse_plugin_source("https://github.com/levinion/ura#dev:../etc")
    && !parse_plugin_source("https://github.com/levinion/ura#dev:/etc");
}

void write_text_file(const std::filesystem::path& path, std::string_view text) {
  std::error_code ec;
  std::filesystem::create_directories(path.parent_path(), ec);
  std::ofstream file(path, std::ios::binary | std::ios::trunc);
  file << text;
}

std::filesystem::path
make_plugin(std::filesystem::path dir, std::string_view name) {
  write_text_file(
    dir / "package.json",
    std::string("{\"name\":\"") + std::string(name)
      + "\",\"ura\":{\"extensions\":[\"index.js\"]}}"
  );
  write_text_file(dir / "index.js", "export default function () {}\n");
  write_text_file(dir / "index.d.ts", "declare const value: number;\n");
  return dir;
}

bool test_plugins_json_malformed() {
  auto home = temp_dir("malformed-home");
  auto data = temp_dir("malformed-data");
  auto config = temp_dir("malformed-config");
  setenv("HOME", home.c_str(), 1);
  setenv("XDG_DATA_HOME", data.c_str(), 1);
  setenv("XDG_CONFIG_HOME", config.c_str(), 1);
  auto config_dir = std::filesystem::path(config) / "ura";
  std::filesystem::create_directories(config_dir);

  auto list = [&]() {
    Invocation invocation;
    invocation.command = PluginCmd { "list", "" };
    return run(invocation);
  };

  // Missing file: an empty plugin list, success.
  if (list() != 0)
    return false;

  const std::vector<std::pair<std::string, std::string>> malformed {
    { "not-json", "{oops" },
    { "array-top", "[1,2,3]" },
    { "plugins-number", "{\"plugins\": 42}" },
    { "plugins-non-string", "{\"plugins\": [42]}" },
    { "empty-file", "" },
  };
  for (auto& [name, content] : malformed) {
    (void)name;
    write_text_file(config_dir / "plugins.json", content);
    if (list() == 0)
      return false;
    // install must fail fast too rather than overwriting the bad file.
    Invocation install;
    install.command = PluginCmd { "install", "" };
    if (run(install) == 0)
      return false;
    if (read_text(config_dir / "plugins.json") != content)
      return false;
  }

  // Valid schema again: success.
  write_text_file(config_dir / "plugins.json", "{\"plugins\": []}");
  if (list() != 0)
    return false;
  if (!ura::write_plugin_sources(config_dir, {}))
    return false;
  return list() == 0;
}

bool test_plugins_json_types() {
  auto home = temp_dir("types-home");
  auto data = temp_dir("types-data");
  auto config = temp_dir("types-config");
  setenv("HOME", home.c_str(), 1);
  setenv("XDG_DATA_HOME", data.c_str(), 1);
  setenv("XDG_CONFIG_HOME", config.c_str(), 1);
  auto config_dir = std::filesystem::path(config) / "ura";
  auto packages = std::filesystem::path(data) / "ura" / "packages";
  auto repo = packages / "repos" / "ura";

  // Compiled-TS plugin: types live under dist/, declared via package.json.
  write_text_file(
    repo / "plugins" / "distpkg" / "package.json",
    "{\"name\":\"ura/distpkg\",\"main\":\"dist/index.js\","
    "\"types\":\"dist/index.d.ts\"}"
  );
  write_text_file(
    repo / "plugins" / "distpkg" / "dist" / "index.js",
    "export default function () {}\n"
  );
  write_text_file(
    repo / "plugins" / "distpkg" / "dist" / "index.d.ts",
    "declare const value: number;\n"
  );
  // Plain JS plugin: no declarations anywhere; entry should be mapped.
  write_text_file(
    repo / "plugins" / "plainpkg" / "package.json",
    "{\"name\":\"ura/plainpkg\",\"main\":\"index.js\"}"
  );
  write_text_file(
    repo / "plugins" / "plainpkg" / "index.js",
    "export default function () {}\n"
  );
  // Legacy plugin: root index.d.ts, no types field.
  make_plugin(repo / "plugins" / "ura-legacypkg", "ura/legacypkg");

  const std::vector<std::string> sources {
    "https://github.com/levinion/ura#dev:plugins/distpkg",
    "https://github.com/levinion/ura#dev:plugins/plainpkg",
    "https://github.com/levinion/ura#dev:plugins/ura-legacypkg",
  };
  if (!ura::write_plugin_sources(config_dir, sources))
    return false;

  Invocation types;
  types.command = TypesCmd {};
  if (run(types) != 0)
    return false;
  auto jsconfig = read_text(config_dir / "jsconfig.json");
  return jsconfig.find("plugins/distpkg/dist/index.d.ts") != std::string::npos
    && jsconfig.find("plugins/plainpkg/index.js") != std::string::npos
    && jsconfig.find("plugins/ura-legacypkg/index.d.ts") != std::string::npos;
}

bool test_plugins_json() {
  auto home = temp_dir("plugins-home");
  auto data = temp_dir("plugins-data");
  auto config = temp_dir("plugins-config");
  setenv("HOME", home.c_str(), 1);
  setenv("XDG_DATA_HOME", data.c_str(), 1);
  setenv("XDG_CONFIG_HOME", config.c_str(), 1);

  auto config_dir = std::filesystem::path(config) / "ura";
  auto packages = std::filesystem::path(data) / "ura" / "packages";
  auto repo = packages / "repos" / "ura";
  make_plugin(repo / "plugins" / "ura-layouts", "ura/layouts");
  make_plugin(repo / "plugins" / "ura-animations", "ura/animations");
  make_plugin(repo / "plugins" / "ura-extra", "ura/extra");

  std::vector<std::string> sources {
    "https://github.com/levinion/ura#dev:plugins/ura-layouts",
    "https://github.com/levinion/ura#dev:plugins/ura-animations",
  };
  if (!ura::write_plugin_sources(config_dir, sources))
    return false;

  Invocation install;
  install.command = PluginCmd { "install", "" };
  if (run(install) != 0)
    return false;

  auto declared = ura::load_declared_plugins(config_dir, packages);
  if (declared.size() != 2)
    return false;

  const std::vector<std::string> system { "/usr/share/ura/packages" };
  auto layouts = ura::resolve_package("ura/layouts", config_dir, packages, system);
  if (layouts.find("/repos/ura/plugins/ura-layouts/") == std::string::npos)
    return false;
  auto extra = ura::resolve_package("ura/extra", config_dir, packages, system);
  if (!extra.empty())
    return false;

  Invocation types;
  types.command = TypesCmd {};
  if (run(types) != 0)
    return false;
  auto jsconfig = read_text(config_dir / "jsconfig.json");
  if (
    jsconfig.find("\"ura/layouts\"") == std::string::npos
    || jsconfig.find("\"ura/animations\"") == std::string::npos
    || jsconfig.find("ura-extra") != std::string::npos
  )
    return false;

  Invocation remove_layouts;
  remove_layouts.command = PluginCmd { "remove", "ura/layouts" };
  if (run(remove_layouts) != 0)
    return false;
  std::error_code ec;
  if (ura::read_plugin_sources(config_dir).size() != 1)
    return false;
  if (!std::filesystem::is_directory(repo, ec))
    return false;
  if (!ura::resolve_package("ura/layouts", config_dir, packages, system).empty())
    return false;

  Invocation remove_animations;
  remove_animations.command = PluginCmd { "remove", "ura/animations" };
  if (run(remove_animations) != 0)
    return false;
  return ura::read_plugin_sources(config_dir).empty()
    && !std::filesystem::exists(repo);
}

bool test_plugin_install_source() {
  auto home = temp_dir("install-home");
  auto data = temp_dir("install-data");
  auto config = temp_dir("install-config");
  setenv("HOME", home.c_str(), 1);
  setenv("XDG_DATA_HOME", data.c_str(), 1);
  setenv("XDG_CONFIG_HOME", config.c_str(), 1);

  auto config_dir = std::filesystem::path(config) / "ura";
  auto packages = std::filesystem::path(data) / "ura" / "packages";
  auto repo = packages / "repos" / "ura";
  make_plugin(repo / "plugins" / "ura-layouts", "ura/layouts");

  auto source = "https://github.com/levinion/ura#dev:plugins/ura-layouts";
  Invocation install;
  install.command = PluginCmd { "install", source };
  if (run(install) != 0)
    return false;

  auto sources = ura::read_plugin_sources(config_dir);
  if (sources.size() != 1 || sources.front() != source)
    return false;

  // Installing the same source again must not duplicate the declaration.
  if (run(install) != 0)
    return false;
  if (ura::read_plugin_sources(config_dir).size() != 1)
    return false;

  Invocation invalid;
  invalid.command = PluginCmd { "install", "https://example.com/x#dev:../etc" };
  return run(invalid) != 0;
}

bool test_plugin_init() {
  auto target = std::filesystem::path(temp_dir("plugin-init")) / "myplug";
  auto run_init = [&](bool force) {
    Invocation invocation;
    invocation.command = PluginCmd { "init", target.string(), force };
    return run(invocation);
  };
  if (run_init(false) != 0)
    return false;
  for (const char* file :
       { "package.json", "jsconfig.json", "ura.d.ts", "index.js" })
    if (!std::filesystem::exists(target / file))
      return false;
  if (std::filesystem::exists(
        target / (std::string("tsconfig") + ".json")))
    return false;
  auto package_json = read_text(target / "package.json");
  if (
    package_json.find("\"myplug\"") == std::string::npos
    || package_json.find("\"main\": \"index.js\"") == std::string::npos
  )
    return false;
  if (read_text(target / "ura.d.ts").find("declare module") == std::string::npos)
    return false;
  if (
    read_text(target / "jsconfig.json").find("./ura.d.ts")
    == std::string::npos
  )
    return false;
  if (
    read_text(target / "index.js").find("hello from example plugin")
    == std::string::npos
  )
    return false;

  write_text_file(target / "package.json", "SENTINEL");
  if (run_init(false) != 0)
    return false;
  if (read_text(target / "package.json") != "SENTINEL")
    return false;
  if (run_init(true) != 0)
    return false;
  return read_text(target / "package.json").find("SENTINEL") == std::string::npos;
}

bool test_plugin_install_no_toolchain() {
  if (ura::spawn_process_sync({ "git", "--version" }) != 0)
    return true; // git is unavailable in this environment
  auto home = temp_dir("toolchain-home");
  auto data = temp_dir("toolchain-data");
  auto config = temp_dir("toolchain-config");
  setenv("HOME", home.c_str(), 1);
  setenv("XDG_DATA_HOME", data.c_str(), 1);
  setenv("XDG_CONFIG_HOME", config.c_str(), 1);

  auto packages = std::filesystem::path(data) / "ura" / "packages";
  auto repo = packages / "repos" / "ura";
  make_plugin(repo / "plugins" / "plainx", "ura/plainx");
  // A repo that also carries a tsconfig file (author compiled separately):
  // install must ignore it entirely -- no tsc invocation, no dist output.
  auto tsdir = repo / "plugins" / "tsplug";
  write_text_file(
    tsdir / "package.json",
    "{\"name\":\"ura/tsplug\",\"version\":\"0.1.0\","
    "\"main\":\"src/index.js\",\"types\":\"index.d.ts\"}"
  );
  write_text_file(
    tsdir / (std::string("tsconfig") + ".json"), "{\"compilerOptions\":{}}"
  );
  write_text_file(
    tsdir / "src" / "index.js",
    "export default function () { return { ping: () => \"pong\" }; }\n"
  );
  write_text_file(
    tsdir / "index.d.ts",
    "declare const marker: number;\nexport default marker;\n"
  );

  auto install = [&](const char* source) {
    Invocation invocation;
    invocation.command = PluginCmd { "install", source };
    return run(invocation);
  };
  const char* plain_source =
    "https://github.com/levinion/ura#dev:plugins/plainx";
  const char* ts_source = "https://github.com/levinion/ura#dev:plugins/tsplug";

  // With an empty PATH (the repo cache is pre-seeded, so install needs
  // no git either): both plugins install successfully with zero
  // external toolchain dependency, and no dist/ is produced.
  const char* old_path = std::getenv("PATH");
  std::string saved_path = old_path ? old_path : "";
  auto empty_bin = temp_dir("toolchain-bin");
  std::filesystem::create_directories(empty_bin);
  setenv("PATH", empty_bin.c_str(), 1);
  bool plain_ok = install(plain_source) == 0;
  bool ts_ok = install(ts_source) == 0;
  setenv("PATH", saved_path.c_str(), 1);
  if (!plain_ok || !ts_ok)
    return false;
  return !std::filesystem::exists(tsdir / "dist");
}

bool test_plugin_upgrade() {
  if (ura::spawn_process_sync({ "git", "--version" }) != 0)
    return true; // git is unavailable in this environment

  auto home = temp_dir("upgrade-home");
  auto data = temp_dir("upgrade-data");
  auto config = temp_dir("upgrade-config");
  setenv("HOME", home.c_str(), 1);
  setenv("XDG_DATA_HOME", data.c_str(), 1);
  setenv("XDG_CONFIG_HOME", config.c_str(), 1);

  auto config_dir = std::filesystem::path(config) / "ura";
  auto packages = std::filesystem::path(data) / "ura" / "packages";
  auto repo = packages / "repos" / "ura";
  make_plugin(repo / "plugins" / "ura-layouts", "ura/layouts");
  make_plugin(repo / "plugins" / "ura-animations", "ura/animations");

  auto git = [&](std::initializer_list<std::string> args) {
    std::vector<std::string> command { "git" };
    command.insert(command.end(), args.begin(), args.end());
    return ura::spawn_process_sync(command);
  };
  if (
    git({ "init", "-q", "-b", "master", repo.string() }) != 0
    || git({ "-C", repo.string(), "-c", "user.email=test@example.com",
             "-c", "user.name=test", "commit", "-q", "--allow-empty", "-m",
             "init" }) != 0
    || git({ "-C", repo.string(), "remote", "add", "origin", repo.string() })
      != 0
    || git({ "-C", repo.string(), "fetch", "-q", "origin" }) != 0
    || git({ "-C", repo.string(), "branch", "-q",
             "--set-upstream-to=origin/master", "master" }) != 0
  )
    return false;

  std::vector<std::string> sources {
    "https://github.com/levinion/ura#dev:plugins/ura-layouts",
    "https://github.com/levinion/ura#dev:plugins/ura-animations",
  };
  if (!ura::write_plugin_sources(config_dir, sources))
    return false;

  Invocation upgrade;
  upgrade.command = PluginCmd { "upgrade", "" };
  if (run(upgrade) != 0)
    return false;

  Invocation unknown;
  unknown.command = PluginCmd { "upgrade", "missing" };
  return run(unknown) != 0;
}

bool test_help() {
  Invocation help;
  help.command = HelpCmd { "plugin" };
  if (run(help) != 0)
    return false;
  Invocation unknown;
  unknown.command = HelpCmd { "missing" };
  if (run(unknown) == 0)
    return false;

  char a0[] = "ura";
  char a1[] = "plugin";
  char a2[] = "--help";
  char* argv[] = { a0, a1, a2 };
  auto invocation = parse(3, argv);
  if (!invocation.help || invocation.help_subcommand != "plugin")
    return false;
  if (
    subcommand_help_text("plugin").find("upgrade") == std::string_view::npos
    || subcommand_help_text("cmd").find("--json") == std::string_view::npos
    || subcommand_help_text("cmd").find("outputs") != std::string_view::npos
  )
    return false;

  char b0[] = "ura";
  char b1[] = "help";
  char b2[] = "cmd";
  char* help_argv[] = { b0, b1, b2 };
  auto parsed_help = parse(3, help_argv);
  if (!parsed_help.command)
    return false;
  auto* help_command = std::get_if<HelpCmd>(&*parsed_help.command);
  return help_command && help_command->subcommand == "cmd"
    && run(parsed_help) == 0;
}

bool test_completions_and_init() {
  auto zsh = zsh_completion_text();
  auto bash = bash_completion_text();
  auto fish = fish_completion_text();
  if (
    zsh.find("#compdef ura") == std::string_view::npos
    || zsh.find("init") == std::string_view::npos
    || zsh.find("status") == std::string_view::npos
    || bash.find("_ura_complete") == std::string_view::npos
    || fish.find("complete -c ura") == std::string_view::npos
  )
    return false;
  for (const auto& text : { zsh, bash, fish }) {
    for (const auto* removed : { "windows", "outputs", "focused", "close", "focus" }) {
      if (text.find(removed) != std::string::npos)
        return false;
    }
  }

  for (const auto* shell : { "zsh", "bash", "fish" }) {
    Invocation completion;
    completion.command = CompletionsCmd { shell };
    if (run(completion) != 0)
      return false;
  }

  auto dir = std::filesystem::path(temp_dir("init"));
  // Isolate from the host's real config: write_jsconfig reads
  // plugins.json from the config dir, and a deployed layouts plugin
  // there would legitimately add a "ura/layouts" path mapping.
  auto saved_config_home = std::getenv("XDG_CONFIG_HOME");
  auto saved_home = std::getenv("HOME");
  setenv("XDG_CONFIG_HOME", temp_dir("init-home").c_str(), 1);
  setenv("HOME", temp_dir("init-home").c_str(), 1);
  Invocation init;
  init.command = InitCmd { dir.string(), false };
  if (run(init) != 0)
    return false;
  auto jsconfig = read_text(dir / "jsconfig.json");
  if (saved_config_home)
    setenv("XDG_CONFIG_HOME", saved_config_home, 1);
  else
    unsetenv("XDG_CONFIG_HOME");
  if (saved_home)
    setenv("HOME", saved_home, 1);
  return std::filesystem::exists(dir / "init.js")
    && std::filesystem::exists(dir / "ura.d.ts")
    && jsconfig.find("\"ura\"") != std::string::npos
    && jsconfig.find("ura/layouts") == std::string::npos
    && zsh.find("upgrade") != std::string_view::npos
    && bash.find("upgrade") != std::string_view::npos
    && fish.find("upgrade") != std::string_view::npos;
}

bool test_errors() {
  Invocation missing;
  if (run(missing) == 0)
    return false;
  char arg0[] = "ura";
  char arg1[] = "--bogus";
  char* argv[] = { arg0, arg1 };
  auto parsed = parse(2, argv);
  return !parsed.error.empty();
}

} // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::cerr << "Expected one test case name\n";
    return 2;
  }

  std::string_view name { argv[1] };
  bool passed = false;
  if (name == "types")
    passed = test_types();
  else if (name == "cmd-dispatch")
    passed = test_cmd_dispatch();
  else if (name == "eval-cmd")
    passed = test_eval_cmd();
  else if (name == "plugin-source")
    passed = test_plugin_source();
  else if (name == "plugins-json")
    passed = test_plugins_json();
  else if (name == "plugins-json-malformed")
    passed = test_plugins_json_malformed();
  else if (name == "plugins-json-types")
    passed = test_plugins_json_types();
  else if (name == "plugin-install")
    passed = test_plugin_install_source();
  else if (name == "plugin-upgrade")
    passed = test_plugin_upgrade();
  else if (name == "plugin-init")
    passed = test_plugin_init();
  else if (name == "plugin-install-no-toolchain")
    passed = test_plugin_install_no_toolchain();
  else if (name == "help")
    passed = test_help();
  else if (name == "completions-init")
    passed = test_completions_and_init();
  else if (name == "errors")
    passed = test_errors();
  else {
    std::cerr << "Unknown test case: " << name << '\n';
    return 2;
  }

  if (!passed) {
    std::cerr << "Test failed: " << name << '\n';
    return 1;
  }
  return 0;
}
