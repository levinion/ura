#pragma once

#include <string_view>
#include <vector>

#include <entt/entt.hpp>
#include <hierro/core/app.hpp>
#include <hierro/core/plugin.hpp>

#include "core/app.hpp"
#include "core/wlr_fwd.hpp"
#include "util/rect.hpp"

namespace ura {

void request_output_frame(hierro::World& world, entt::entity output);
void request_all_output_frames(hierro::World& world, bool invalidate_world);
void schedule_surface(hierro::World& world, wlr_surface* surface);
void schedule_visual_change(
  hierro::World& world,
  const Rect<double>& previous,
  const Rect<double>& current
);
void wake_outputs(hierro::World& world);
void drain_output_frame_requests(hierro::World& world);

class HierroRenderPlugin final: public hierro::Plugin {
public:
  std::string_view name() const override;
  hierro::Status build(hierro::App& app) override;
  std::vector<hierro::PluginId> requires_plugins() const override;
};

class FramePlugin final: public hierro::Plugin {
public:
  std::string_view name() const override;
  hierro::Status build(hierro::App& app) override;
  std::vector<hierro::PluginId> requires_plugins() const override;
};

} // namespace ura
