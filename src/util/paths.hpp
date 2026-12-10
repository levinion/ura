#pragma once

#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>

namespace ura::util {

// XDG base-directory lookups shared by the compositor and the CLI. An unset
// HOME yields an empty string so callers can skip the lookup instead of
// resolving paths relative to the current directory.

inline std::string home_path(std::string_view suffix) {
  const auto* home = std::getenv("HOME");
  if (!home || !*home)
    return {};
  return (std::filesystem::path(home) / suffix).string();
}

inline std::string config_dir() {
  if (const auto* path = std::getenv("XDG_CONFIG_HOME"); path && *path)
    return (std::filesystem::path(path) / "ura").string();
  return home_path(".config/ura");
}

inline std::string data_dir() {
  if (const auto* path = std::getenv("XDG_DATA_HOME"); path && *path)
    return (std::filesystem::path(path) / "ura").string();
  return home_path(".local/share/ura");
}

inline std::string packages_dir() {
  auto data = data_dir();
  if (data.empty())
    return "/usr/share/ura/packages";
  return (std::filesystem::path(data) / "packages").string();
}

} // namespace ura::util
