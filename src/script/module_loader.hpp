#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ura {

struct PluginSource {
  std::string base_url;
  std::string ref;
  std::string subdir;
};

struct DeclaredPlugin {
  std::string name;
  std::string source;
  std::string repo_name;
  std::filesystem::path repo_dir;
  std::filesystem::path target_dir;
};

bool read_file(const std::string& path, std::string& out);
std::string normalize_path(const std::filesystem::path& path);
std::string read_package_entry(const std::filesystem::path& package_dir);

// Repository names are single path segments; package names may additionally
// use one slash for scoped names such as `ura/layouts`.
bool validate_plugin_name(std::string_view name);
bool validate_package_name(std::string_view name);

std::optional<PluginSource> parse_plugin_source(std::string_view source);
std::string plugin_repo_name(std::string_view base_url);
std::string plugin_specifier(const std::filesystem::path& target_dir);

std::filesystem::path plugins_json_path(
  const std::filesystem::path& config_dir
);
std::vector<std::string>
read_plugin_sources(const std::filesystem::path& config_dir);
bool write_plugin_sources(
  const std::filesystem::path& config_dir,
  const std::vector<std::string>& sources
);

std::vector<DeclaredPlugin> load_declared_plugins(
  const std::filesystem::path& config_dir,
  const std::filesystem::path& packages_dir
);

std::string resolve_package(
  const std::string& specifier,
  const std::filesystem::path& config_dir,
  const std::filesystem::path& packages_dir,
  const std::vector<std::string>& package_dirs
);

} // namespace ura
