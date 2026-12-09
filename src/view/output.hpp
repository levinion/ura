#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <entt/entt.hpp>
#include <hierro/core/world.hpp>

extern "C" {
#include <wlr/types/wlr_damage_ring.h>
}

#include "core/world_context.hpp"
#include "frame/plan.hpp"
#include "util/rect.hpp"
#include "util/rect.hpp"
#include "scene/layer.hpp"
#include "util/tag.hpp"
#include "wlr_fwd.hpp"
#include "core/wl_listeners.hpp"

namespace ura {

struct OutputContext {
  std::vector<Tag> tags;
  Rect<int> logical_geometry;
  float scale = 1.0f;
};

struct Output {
  WlListenerGroup listeners;
  wlr_output* handle = nullptr;
  std::string name;
  std::array<float, 4> background_color { { 0.f, 0.f, 0.f, 1.f } };
  bool dpms_off = false;
  Rect<int> usable_area;
  float last_notified_scale = 1.f;
  bool last_geometry_enabled = false;
  Rect<int> last_logical_geometry;
  entt::entity session_lock_surface = entt::null;
};

struct OutputTags {
  std::vector<Tag> values;
};

class OutputRenderState {
public:
  OutputRenderState();
  ~OutputRenderState();

  OutputRenderState(const OutputRenderState&) = delete;
  OutputRenderState& operator=(const OutputRenderState&) = delete;
  OutputRenderState(OutputRenderState&& other) noexcept;
  OutputRenderState& operator=(OutputRenderState&& other) noexcept;

  void cleanup();

  std::unique_ptr<wlr_damage_ring> damage_ring;
  std::array<wlr_buffer*, 2> retained_buffers { nullptr, nullptr };
  wlr_drm_syncobj_timeline* render_timeline = nullptr;
  uint64_t render_point = 0;
};

struct SavedOutputConfigs {
  std::unordered_map<std::string, OutputContext> contexts;
};

inline SavedOutputConfigs& saved_output_configs() {
  return resource<SavedOutputConfigs>();
}

namespace output {

  entt::entity spawn(hierro::World& world, wlr_output* handle);
  entt::entity find_by_wlr(hierro::World& world, wlr_output* handle);
  entt::entity find_by_name(hierro::World& world, std::string_view name);
  entt::entity find_by_id(hierro::World& world, uint64_t id);
  entt::entity current(hierro::World& world);
  void wake_all(hierro::World& world);

  void refresh_geometry(hierro::World& world, entt::entity entity);
  void set_scale(hierro::World& world, entt::entity entity, float scale);
  float scale(hierro::World& world, entt::entity entity);
  Rect<int> physical_geometry(hierro::World& world, entt::entity entity);
  Rect<int> logical_geometry(hierro::World& world, entt::entity entity);
  void set_dpms_mode(hierro::World& world, entt::entity entity, bool flag);
  void configure_layers(hierro::World& world, entt::entity entity);
  void
  commit(hierro::World& world, entt::entity entity, const RenderScene& scene);
  void destroy(hierro::World& world, entt::entity entity);
  void apply(
    hierro::World& world,
    entt::entity entity,
    wlr_output_configuration_v1* config
  );
  void
  set_tags(hierro::World& world, entt::entity entity, std::vector<Tag>&& tags);
  uint64_t id(hierro::World& world, entt::entity entity);
  bool enabled(hierro::World& world, entt::entity entity);
  void save_context(hierro::World& world, entt::entity entity);
  std::optional<OutputContext>
  restore_context(hierro::World& world, entt::entity entity);

} // namespace output

} // namespace ura
