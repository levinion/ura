#pragma once

#include <filesystem>

namespace ura::cli {

// Write jsconfig.json for `path`, mapping "ura" and declared plugins.
void write_jsconfig(const std::filesystem::path& path);

// Regenerate jsconfig.json for the current configuration directory when one
// already exists.
void sync_jsconfig_if_configured();

} // namespace ura::cli
