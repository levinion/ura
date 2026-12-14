#pragma once

#include <cstdint>
#include <unordered_map>
#include <vector>
#include <entt/entt.hpp>
#include "core/entity.hpp"
#include "core/wlr.hpp"
#include "core/wlr_fwd.hpp"
#include "scene/components.hpp"

namespace ura {

class Toplevel;

// One immutable surface captured from a client surface tree. Positions are in
// window-content coordinates (relative to the xdg window geometry origin).
struct FrozenSurface {
  wlr_texture* texture = nullptr;
  wlr_fbox src_box {};
  wlr_box dst_box {};
  enum wl_output_transform transform = WL_OUTPUT_TRANSFORM_NORMAL;
  float opacity = 1.f;
  uint64_t content_id = 0;
};

struct RenderTargetResource {
  std::vector<FrozenSurface> surfaces;
};

// Owns renderer-side frozen content used by close animations and effect
// snapshots. It never owns scene entities; destroy_scene_entity releases the
// texture handle before removing the ECS node.
class FrozenSurfaceStore {
public:
  hierro::World* world = nullptr;
  uint64_t
  capture_surface(wlr_surface* surface, int window_x = 0, int window_y = 0);
  const RenderTargetResource* render_target(uint64_t handle) const;
  uint64_t allocate_content_id();
  void release_render_target(uint64_t handle);
  bool spawn_close_animation(
    hierro::World& world,
    Toplevel& toplevel,
    const Rect<double>& to,
    const AnimationOptions& options
  );
  void clear();
  void destroy_scene_entity(hierro::World& world, entt::entity entity);

private:
  std::unordered_map<uint64_t, RenderTargetResource> render_targets;
  uint64_t next_render_target = 1;
  uint64_t next_content_id = 1;
};

} // namespace ura
