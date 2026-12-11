#include "cli/plugin_cmd.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <print>
#include <string>
#include <string_view>
#include <vector>
#include <unistd.h>
#include <glaze/json/generic.hpp>
#include "cli/config_sync.hpp"
#include "core/process.hpp"
#include "script/module_loader.hpp"
#include "util/paths.hpp"

namespace ura::cli {

namespace {

std::filesystem::path packages_dir() {
  return std::filesystem::path(util::packages_dir());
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

// A missing plugins.json is an empty list. An existing file that cannot be
// read, parsed, or matched to the expected schema is a hard error so a
// corrupt file never silently drops every plugin.
bool plugins_json_malformed(std::string& error) {
  auto config = util::config_dir();
  if (config.empty())
    return false;
  auto path = plugins_json_path(config);
  std::error_code ec;
  if (!std::filesystem::exists(path, ec))
    return false;

  std::string content;
  if (!read_file(path.string(), content)) {
    error = "cannot read " + path.string();
    return true;
  }
  glz::generic value;
  if (glz::read_json(value, content)) {
    error = "invalid JSON in " + path.string();
    return true;
  }
  auto* object = value.get_if<glz::generic::object_t>();
  if (!object) {
    error = "expected a JSON object in " + path.string();
    return true;
  }
  auto it = object->find("plugins");
  if (it != object->end()) {
    if (!it->second.is_array()) {
      error = "\"plugins\" must be an array in " + path.string();
      return true;
    }
    for (auto& entry : it->second.get<glz::generic::array_t>())
      if (!entry.is_string()) {
        error = "\"plugins\" entries must be strings in " + path.string();
        return true;
      }
  }
  return false;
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

bool find_in_path(const std::string& program) {
  const char* path_env = std::getenv("PATH");
  if (!path_env || !*path_env)
    return false;
  std::string all(path_env);
  std::size_t at = 0;
  while (at <= all.size()) {
    auto colon = all.find(':', at);
    auto dir = all.substr(
      at,
      colon == std::string::npos ? std::string::npos : colon - at
    );
    if (!dir.empty()
        && access((std::filesystem::path(dir) / program).string().c_str(), X_OK) == 0)
      return true;
    if (colon == std::string::npos)
      break;
    at = colon + 1;
  }
  return false;
}

std::string json_escape_string(const std::string& value) {
  std::string result;
  result.reserve(value.size());
  for (char ch : value) {
    if (ch == '"' || ch == '\\')
      result.push_back('\\');
    result.push_back(ch);
  }
  return result;
}

// TypeScript plugins (those carrying a tsconfig.json) are compiled on
// demand with the host `tsc`; plain JavaScript plugins skip this entirely
// and need no Node toolchain. A temporary tsconfig in the packages
// directory extends the plugin's tsconfig and pins the "ura" module to
// the current <packages>/ura.d.ts, so installed plugins never depend on
// checkout-relative paths inside their own tsconfig.
int compile_plugin_if_typescript(const std::filesystem::path& target_dir) {
  std::error_code ec;
  auto tsconfig = target_dir / "tsconfig.json";
  if (!std::filesystem::is_regular_file(tsconfig, ec)) {
    ec.clear();
    return 0;
  }
  if (!find_in_path("tsc")) {
    std::println(
      stderr,
      "tsc not found in PATH; install TypeScript (tsc) to build TypeScript plugins"
    );
    return 1;
  }
  auto packages = packages_dir();
  std::filesystem::create_directories(packages, ec);
  if (!write_types(packages / "ura.d.ts")) {
    std::println(
      stderr,
      "ura plugin: cannot write {}",
      (packages / "ura.d.ts").string()
    );
    return 1;
  }
  auto temp = packages
    / (".ura-tsconfig-" + std::to_string(static_cast<long long>(getpid()))
       + ".json");
  {
    std::ofstream file(temp, std::ios::binary | std::ios::trunc);
    if (!file) {
      std::println(stderr, "ura plugin: cannot write {}", temp.string());
      return 1;
    }
    file << "{\n  \"extends\": \""
         << json_escape_string(
              std::filesystem::absolute(tsconfig, ec).string()
            )
         << "\",\n  \"compilerOptions\": {\n    \"paths\": { \"ura\": [\""
         << json_escape_string((packages / "ura.d.ts").string())
         << "\"] }\n  }\n}\n";
  }
  auto status = spawn_process_sync({ "tsc", "-p", temp.string() });
  std::filesystem::remove(temp, ec);
  ec.clear();
  if (status != 0) {
    std::println(stderr, "ura plugin: tsc failed for {}", target_dir.string());
    return 1;
  }
  auto entry = target_dir / read_package_entry(target_dir);
  if (!std::filesystem::is_regular_file(entry, ec)) {
    std::println(
      stderr,
      "ura plugin: tsc succeeded but {} was not produced",
      entry.string()
    );
    return 1;
  }
  return 0;
}

bool write_text_if_absent(
  const std::filesystem::path& path,
  std::string_view content,
  bool force
) {
  std::error_code ec;
  if (!force && std::filesystem::exists(path, ec)) {
    ec.clear();
    return true;
  }
  if (path.has_parent_path())
    std::filesystem::create_directories(path.parent_path(), ec);
  std::ofstream file(path, std::ios::binary | std::ios::trunc);
  if (!file)
    return false;
  file << content;
  return static_cast<bool>(file);
}

int plugin_init(const std::string& arg, bool force) {
  std::filesystem::path dir =
    arg.empty() ? std::filesystem::path(".") : std::filesystem::path(arg);
  std::error_code ec;
  std::filesystem::create_directories(dir, ec);
  if (ec) {
    std::println(stderr, "ura plugin init: cannot create {}", dir.string());
    return 1;
  }
  auto absolute = std::filesystem::absolute(dir, ec);
  auto base = absolute.filename().string();
  auto name = validate_plugin_name(base) ? base : std::string("ura-plugin");

  auto tsconfig = R"JSON({
  "compilerOptions": {
    "strict": true,
    "target": "ES2022",
    "module": "ESNext",
    "moduleResolution": "bundler",
    "lib": ["ES2022"],
    "declaration": true,
    "rootDir": "src",
    "outDir": "dist",
    "skipLibCheck": true,
    "paths": {
      "ura": ["./ura.d.ts"]
    }
  },
  "include": ["src"]
}
)JSON";
  auto index_ts = R"TS(import type { ExtensionAPI } from "ura";

/** Controller handle returned to the caller of ura.use(). */
export interface ExampleController {
  greet(): string;
}

export default function example(
  ura: ExtensionAPI,
  _options: Record<string, unknown> = {},
): ExampleController {
  ura.onDispose(() => {
    ura.log("example plugin disposed");
  });
  return {
    greet: () => "hello from example plugin",
  };
}
)TS";

  bool ok = true;
  ok = write_text_if_absent(
          dir / "package.json",
          "{\n  \"name\": \"" + name
            + "\",\n  \"version\": \"0.1.0\","
              "\n  \"main\": \"dist/index.js\","
              "\n  \"types\": \"dist/index.d.ts\"\n}\n",
          force
        )
    && ok;
  ok = write_text_if_absent(dir / "tsconfig.json", tsconfig, force) && ok;
  if (force || !std::filesystem::exists(dir / "ura.d.ts", ec))
    ok = write_types(dir / "ura.d.ts") && ok;
  ec.clear();
  ok = write_text_if_absent(dir / "src" / "index.ts", index_ts, force) && ok;
  if (!ok) {
    std::println(stderr, "ura plugin init: cannot write files in {}", dir.string());
    return 1;
  }
  std::println("ura plugin init: scaffolded {} in {}", name, dir.string());
  return 0;
}

std::string
source_repo_name(std::string_view source) {
  auto parsed = parse_plugin_source(source);
  if (!parsed)
    return {};
  return plugin_repo_name(parsed->base_url);
}

int plugin_list() {
  auto config = util::config_dir();
  auto packages = util::packages_dir();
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
  auto config = util::config_dir();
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
    for (const auto& declared :
         load_declared_plugins(config, util::packages_dir()))
      if (compile_plugin_if_typescript(declared.target_dir) != 0)
        return 1;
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
  if (compile_plugin_if_typescript(target) != 0)
    return 1;
  sync_jsconfig_if_configured();
  return 0;
}

int plugin_upgrade(const std::string& name) {
  auto config = util::config_dir();
  auto packages = util::packages_dir();
  std::vector<std::string> repos;
  std::vector<std::filesystem::path> targets;
  std::vector<std::filesystem::path> plugin_targets;
  for (const auto& plugin : load_declared_plugins(config, packages)) {
    if (
      !name.empty() && plugin.name != name && plugin.repo_name != name
    )
      continue;
    if (std::find(plugin_targets.begin(), plugin_targets.end(), plugin.target_dir)
        == plugin_targets.end())
      plugin_targets.push_back(plugin.target_dir);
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
  for (const auto& target : plugin_targets)
    if (compile_plugin_if_typescript(target) != 0)
      return 1;
  sync_jsconfig_if_configured();
  return 0;
}

int plugin_remove(const std::string& name) {
  if (name.empty()) {
    std::println(stderr, "ura plugin remove: missing package name");
    return 1;
  }
  auto config = util::config_dir();
  auto packages = util::packages_dir();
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

} // namespace

int run_plugin(const PluginCmd& command) {
  if (
    command.action == "list" || command.action == "install"
    || command.action == "upgrade" || command.action == "remove"
  ) {
    std::string error;
    if (plugins_json_malformed(error)) {
      std::println(stderr, "ura plugin: malformed plugins.json: {}", error);
      return 1;
    }
  }
  if (command.action == "list")
    return plugin_list();
  if (command.action == "install")
    return plugin_install(command.arg);
  if (command.action == "upgrade")
    return plugin_upgrade(command.arg);
  if (command.action == "remove")
    return plugin_remove(command.arg);
  if (command.action == "init")
    return plugin_init(command.arg, command.force);
  std::println(stderr, "ura plugin: unknown action: {}", command.action);
  return 1;
}

} // namespace ura::cli
