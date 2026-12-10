#pragma once

#include <filesystem>
#include <hierro/core/status.hpp>

namespace ura {

// Locate the startup script. The user configuration wins; the installed
// default is the fallback. A missing script is an error: compositing without
// a configuration leaves the session with no keybindings.
inline hierro::StatusOr<std::filesystem::path> find_init_script(
  const std::filesystem::path& config_dir,
  const std::filesystem::path& system_path = "/etc/ura/init.js"
) {
  std::error_code ec;
  if (!config_dir.empty()) {
    auto candidate = config_dir / "init.js";
    if (std::filesystem::is_regular_file(candidate, ec))
      return candidate;
  }
  if (
    !system_path.empty()
    && std::filesystem::is_regular_file(system_path, ec)
  )
    return system_path;
  return hierro::NotFound(
    "no configuration found; run 'ura init' to create one"
  );
}

} // namespace ura
