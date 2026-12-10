#include "cli/config_sync.hpp"

#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <glaze/json/generic.hpp>
#include "core/ipc.hpp"
#include "script/module_loader.hpp"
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

} // namespace

void write_jsconfig(const std::filesystem::path& path) {
  if (path.empty())
    return;

  Json paths = Json::object_t {};
  paths["ura"] = Json::array_t { "./ura.d.ts" };

  auto config = util::config_dir();
  auto packages = util::packages_dir();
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
  auto dir = util::config_dir();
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

} // namespace ura::cli
