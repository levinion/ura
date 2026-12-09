#pragma once

#include <string_view>
#include <vector>

#include <hierro/core/app.hpp>
#include <hierro/core/plugin.hpp>

namespace ura {

class FramePlugin final: public hierro::Plugin {
public:
  std::string_view name() const override;
  hierro::Status build(hierro::App& app) override;
  std::vector<hierro::PluginId> requires_plugins() const override;
};

} // namespace ura
