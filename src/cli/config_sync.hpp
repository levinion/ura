#pragma once

#include <filesystem>

namespace ura::cli {

// Write ura.d.ts to `path` and refresh the jsconfig.json next to it.
bool write_types(const std::filesystem::path& path);

// Write jsconfig.json for `path`, mapping "ura" and declared plugins.
void write_jsconfig(const std::filesystem::path& path);

// Regenerate jsconfig.json for the current configuration directory when one
// already exists.
void sync_jsconfig_if_configured();

} // namespace ura::cli
