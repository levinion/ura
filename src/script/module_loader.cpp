#include "script/module_loader.hpp"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

#include <glaze/json/generic.hpp>

namespace ura {

bool read_file(const std::string& path, std::string& out) {
  std::ifstream file(path, std::ios::binary);
  if (!file)
    return false;
  out.assign(
    std::istreambuf_iterator<char>(file),
    std::istreambuf_iterator<char>()
  );
  return true;
}

std::string normalize_path(const std::filesystem::path& path) {
  std::error_code ec;
  auto absolute = std::filesystem::weakly_canonical(path, ec);
  if (ec)
    return path.lexically_normal().string();
  return absolute.string();
}

std::string read_package_entry(const std::filesystem::path& package_dir) {
  auto package_json = package_dir / "package.json";
  std::string source;
  if (!read_file(package_json.string(), source))
    return "index.js";

  glz::generic value;
  if (glz::read_json(value, source) || !value.is_object())
    return "index.js";

  auto* object = value.get_if<glz::generic::object_t>();
  if (!object)
    return "index.js";
  if (auto it = object->find("ura"); it != object->end()) {
    if (it->second.is_string())
      return it->second.get<std::string>();
    if (it->second.is_object()) {
      auto* ura = it->second.get_if<glz::generic::object_t>();
      if (ura) {
        if (
          auto main = ura->find("main");
          main != ura->end() && main->second.is_string()
        )
          return main->second.get<std::string>();
      }
    }
  }
  if (
    auto it = object->find("main");
    it != object->end() && it->second.is_string()
  )
    return it->second.get<std::string>();
  return "index.js";
}

std::string resolve_package(
  const std::string& specifier,
  const std::vector<std::string>& package_dirs
) {
  auto slash = specifier.find('/');
  auto package =
    slash == std::string::npos ? specifier : specifier.substr(0, slash);
  auto subpath =
    slash == std::string::npos ? std::string {} : specifier.substr(slash + 1);

  for (const auto& root : package_dirs) {
    std::filesystem::path package_dir = std::filesystem::path(root) / package;
    std::error_code ec;
    if (!std::filesystem::is_directory(package_dir, ec))
      continue;
    std::filesystem::path entry = subpath.empty()
      ? package_dir / read_package_entry(package_dir)
      : package_dir / subpath;
    if (entry.extension().empty())
      entry += ".js";
    if (std::filesystem::exists(entry, ec))
      return normalize_path(entry);
  }
  return {};
}

} // namespace ura
