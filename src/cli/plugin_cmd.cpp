#include "cli/plugin_cmd.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <print>
#include <string>
#include <string_view>
#include <vector>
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

  // Zero-build plain-JS scaffold: package.json + ura.d.ts (+ the
  // jsconfig.json write_types regenerates beside it) + index.js.
  // Authors who prefer TypeScript compile to JS themselves before
  // publishing; no toolchain runs here.
  auto index_js = R"JS(// @ts-check

/**
 * @param {import("ura").ExtensionAPI} ura
 * @returns {{ greet: () => string }}
 */
export default function example(ura) {
  ura.onDispose(() => {
    ura.log("example plugin disposed");
  });
  return {
    greet: () => "hello from example plugin",
  };
}
)JS";

  bool ok = true;
  ok = write_text_if_absent(
          dir / "package.json",
          "{\n  \"name\": \"" + name
            + "\",\n  \"version\": \"0.1.0\","
              "\n  \"main\": \"index.js\"\n}\n",
          force
        )
    && ok;
  if (force || !std::filesystem::exists(dir / "ura.d.ts", ec))
    ok = write_types(dir / "ura.d.ts") && ok;
  ec.clear();
  ok = write_text_if_absent(dir / "index.js", index_js, force) && ok;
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
  auto config = util::config_dir();
  auto packages = util::packages_dir();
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
