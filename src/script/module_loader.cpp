#include "script/module_loader.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iterator>
#include <system_error>

#include <glaze/json/generic.hpp>

namespace ura {

namespace {

  struct PluginsFile {
    std::vector<std::string> plugins;
  };

  std::string_view trim(std::string_view value) {
    auto is_space = [](char c) {
      return c == ' ' || c == '\t' || c == '\n' || c == '\r';
    };
    while (!value.empty() && is_space(value.front()))
      value.remove_prefix(1);
    while (!value.empty() && is_space(value.back()))
      value.remove_suffix(1);
    return value;
  }

  std::string trim_trailing_slashes(std::string value) {
    while (!value.empty() && value.back() == '/') value.pop_back();
    return value;
  }

  bool is_inside(
    const std::filesystem::path& parent,
    const std::filesystem::path& child
  ) {
    auto base = normalize_path(parent);
    auto target = normalize_path(child);
    if (base == target)
      return true;
    return target.size() > base.size()
      && target.compare(0, base.size(), base) == 0 && target[base.size()] == '/';
  }

  bool has_path_escape(std::string_view value) {
    return value.find("..") != std::string_view::npos;
  }

} // namespace

bool read_file(const std::string& path, std::string& out) {
  // Only plain files: a FIFO or device node (e.g. a symlinked package.json
  // pointing at /dev/zero) would block forever or grow without bound.
  std::error_code ec;
  if (!std::filesystem::is_regular_file(path, ec))
    return false;
  const auto size = std::filesystem::file_size(path, ec);
  if (ec || size > 32 * 1024 * 1024)
    return false;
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

bool validate_plugin_name(std::string_view name) {
  return !name.empty() && name != "."
    && name.find('/') == std::string_view::npos
    && name.find('\\') == std::string_view::npos
    && name.find("..") == std::string_view::npos;
}

bool validate_package_name(std::string_view name) {
  if (name.empty() || name == "." || name == "..")
    return false;
  if (name.front() == '/' || name.back() == '/')
    return false;
  if (has_path_escape(name))
    return false;
  int slashes = 0;
  for (char c : name) {
    if (c == '/') {
      if (++slashes > 1)
        return false;
      continue;
    }
    auto byte = static_cast<unsigned char>(c);
    if (!std::isalnum(byte) && c != '-' && c != '_' && c != '.')
      return false;
  }
  return true;
}

std::optional<PluginSource> parse_plugin_source(std::string_view value) {
  auto source = trim(value);
  if (source.empty())
    return std::nullopt;

  PluginSource result;
  constexpr std::string_view github = "https://github.com/";

  if (source.starts_with(github)) {
    auto rest = source.substr(github.size());
    auto tree = rest.find("/tree/");
    if (tree != std::string_view::npos) {
      auto after = rest.substr(tree + 6);
      auto slash = after.find('/');
      result.base_url = std::string(github) + std::string(rest.substr(0, tree));
      if (slash == std::string_view::npos) {
        result.ref = std::string(trim(after));
      } else {
        result.ref = std::string(trim(after.substr(0, slash)));
        result.subdir = std::string(trim(after.substr(slash + 1)));
      }
    }
  }

  if (result.base_url.empty()) {
    auto hash = source.rfind('#');
    if (hash == std::string_view::npos) {
      result.base_url = std::string(trim(source));
    } else {
      result.base_url = std::string(trim(source.substr(0, hash)));
      auto fragment = trim(source.substr(hash + 1));
      auto colon = fragment.find(':');
      if (colon == std::string_view::npos) {
        result.ref = std::string(fragment);
      } else {
        result.ref = std::string(fragment.substr(0, colon));
        result.subdir = std::string(trim(fragment.substr(colon + 1)));
      }
    }
  }

  result.base_url = trim_trailing_slashes(std::move(result.base_url));
  result.subdir = std::string(
    trim(trim_trailing_slashes(std::move(result.subdir)))
  );

  if (result.base_url.empty())
    return std::nullopt;
  if (result.base_url.front() == '-')
    return std::nullopt;
  if (!result.ref.empty() && result.ref.front() == '-')
    return std::nullopt;
  if (!result.subdir.empty()) {
    std::filesystem::path subdir(result.subdir);
    if (subdir.is_absolute() || has_path_escape(result.subdir))
      return std::nullopt;
  }
  return result;
}

std::string plugin_repo_name(std::string_view base_url) {
  auto value = trim_trailing_slashes(std::string(base_url));
  constexpr std::string_view suffix = ".git";
  if (value.size() > suffix.size() && value.ends_with(suffix))
    value.resize(value.size() - suffix.size());
  if (auto slash = value.find_last_of("/\\"); slash != std::string::npos)
    value = value.substr(slash + 1);
  else if (auto colon = value.find_last_of(':'); colon != std::string::npos)
    value = value.substr(colon + 1);
  if (!validate_plugin_name(value))
    return {};
  return value;
}

std::string plugin_specifier(const std::filesystem::path& target_dir) {
  std::string source;
  if (
    read_file((target_dir / "package.json").string(), source)
  ) {
    glz::generic value;
    if (!glz::read_json(value, source)) {
      auto* object = value.get_if<glz::generic::object_t>();
      if (object) {
        auto it = object->find("name");
        if (
          it != object->end() && it->second.is_string()
          && validate_package_name(it->second.get<std::string>())
        )
          return it->second.get<std::string>();
      }
    }
  }
  auto name = target_dir.filename().string();
  if (validate_package_name(name))
    return name;
  return {};
}

std::filesystem::path plugins_json_path(
  const std::filesystem::path& config_dir
) {
  return config_dir / "plugins.json";
}

std::vector<std::string>
read_plugin_sources(const std::filesystem::path& config_dir) {
  std::vector<std::string> result;
  if (config_dir.empty())
    return result;
  std::string source;
  if (!read_file(plugins_json_path(config_dir).string(), source))
    return result;
  glz::generic value;
  if (glz::read_json(value, source))
    return result;
  auto* object = value.get_if<glz::generic::object_t>();
  if (!object)
    return result;
  auto it = object->find("plugins");
  if (it == object->end() || !it->second.is_array())
    return result;
  for (const auto& entry : it->second.get<glz::generic::array_t>()) {
    if (entry.is_string())
      result.push_back(entry.get<std::string>());
  }
  return result;
}

bool write_plugin_sources(
  const std::filesystem::path& config_dir,
  const std::vector<std::string>& sources
) {
  if (config_dir.empty())
    return false;
  std::error_code ec;
  std::filesystem::create_directories(config_dir, ec);

  std::string text = "{\n  \"plugins\": [";
  for (std::size_t i = 0; i < sources.size(); i++) {
    auto quoted = glz::write_json(sources[i]);
    if (!quoted)
      return false;
    text += i == 0 ? "\n    " : ",\n    ";
    text += *quoted;
  }
  if (!sources.empty())
    text += "\n  ";
  text += "]\n}\n";

  std::ofstream file(
    plugins_json_path(config_dir),
    std::ios::binary | std::ios::trunc
  );
  if (!file)
    return false;
  file << text;
  return static_cast<bool>(file);
}

std::vector<DeclaredPlugin> load_declared_plugins(
  const std::filesystem::path& config_dir,
  const std::filesystem::path& packages_dir
) {
  std::vector<DeclaredPlugin> result;
  if (config_dir.empty() || packages_dir.empty())
    return result;

  auto repos_dir = packages_dir / "repos";
  for (const auto& source : read_plugin_sources(config_dir)) {
    auto parsed = parse_plugin_source(source);
    if (!parsed)
      continue;
    auto repo_name = plugin_repo_name(parsed->base_url);
    if (repo_name.empty())
      continue;

    DeclaredPlugin entry;
    entry.source = source;
    entry.repo_name = repo_name;
    entry.repo_dir = repos_dir / repo_name;
    entry.target_dir = parsed->subdir.empty()
      ? entry.repo_dir
      : entry.repo_dir / parsed->subdir;
    if (!parsed->subdir.empty() && !is_inside(entry.repo_dir, entry.target_dir))
      continue;
    entry.name = plugin_specifier(entry.target_dir);
    if (entry.name.empty())
      entry.name = repo_name;
    result.push_back(std::move(entry));
  }
  return result;
}

std::string resolve_package(
  const std::string& specifier,
  const std::filesystem::path& config_dir,
  const std::filesystem::path& packages_dir,
  const std::vector<std::string>& package_dirs
) {
  if (specifier.empty())
    return {};

  std::error_code ec;
  for (const auto& entry : load_declared_plugins(config_dir, packages_dir)) {
    if (specifier == entry.name) {
      auto file = entry.target_dir / read_package_entry(entry.target_dir);
      if (std::filesystem::exists(file, ec))
        return normalize_path(file);
      continue;
    }
    auto prefix = entry.name + "/";
    if (!specifier.starts_with(prefix))
      continue;
    std::filesystem::path file =
      entry.target_dir / specifier.substr(prefix.size());
    if (!is_inside(entry.target_dir, file))
      continue;
    if (file.extension().empty())
      file += ".js";
    if (std::filesystem::exists(file, ec))
      return normalize_path(file);
  }

  for (const auto& root : package_dirs) {
    auto slash = specifier.find('/');
    auto package =
      slash == std::string::npos ? specifier : specifier.substr(0, slash);
    auto subpath =
      slash == std::string::npos ? std::string {} : specifier.substr(slash + 1);

    std::filesystem::path package_dir = std::filesystem::path(root) / package;
    if (!std::filesystem::is_directory(package_dir, ec))
      continue;
    std::filesystem::path entry = subpath.empty()
      ? package_dir / read_package_entry(package_dir)
      : package_dir / subpath;
    if (!is_inside(package_dir, entry))
      continue;
    if (entry.extension().empty())
      entry += ".js";
    if (std::filesystem::exists(entry, ec))
      return normalize_path(entry);
  }
  return {};
}

} // namespace ura
