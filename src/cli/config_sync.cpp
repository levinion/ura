#include "cli/config_sync.hpp"

#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <glaze/json/generic.hpp>
#include "core/ipc.hpp"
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

} // namespace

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
      std::filesystem::path declaration;
      // Honor package.json "types" first (e.g. dist/index.d.ts for compiled
      // TypeScript plugins), then a root index.d.ts, then the JS entry so
      // plain-JS plugins still get inference through jsconfig.
      std::string package_json;
      if (read_file((plugin.target_dir / "package.json").string(), package_json)) {
        Json manifest;
        if (!glz::read_json(manifest, package_json) && manifest.is_object()) {
          if (auto* manifest_object = manifest.get_if<Json::object_t>()) {
            auto it = manifest_object->find("types");
            if (it != manifest_object->end() && it->second.is_string()) {
              auto candidate = std::filesystem::weakly_canonical(
                plugin.target_dir / it->second.get<std::string>(), ec
              );
              auto base =
                std::filesystem::weakly_canonical(plugin.target_dir, ec);
              bool inside = candidate == base
                || (candidate.string().size() > base.string().size()
                    && candidate.string().starts_with(base.string() + "/"));
              if (inside && std::filesystem::is_regular_file(candidate, ec))
                declaration = candidate;
              ec.clear();
            }
          }
        }
      }
      if (declaration.empty()) {
        declaration = plugin.target_dir / "index.d.ts";
        if (!std::filesystem::is_regular_file(declaration, ec)) {
          ec.clear();
          declaration =
            plugin.target_dir / read_package_entry(plugin.target_dir);
        }
      }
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
