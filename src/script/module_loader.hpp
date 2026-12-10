#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace ura {

bool read_file(const std::string& path, std::string& out);
std::string normalize_path(const std::filesystem::path& path);
std::string read_package_entry(const std::filesystem::path& package_dir);
std::string resolve_package(
  const std::string& specifier,
  const std::vector<std::string>& package_dirs
);

} // namespace ura
