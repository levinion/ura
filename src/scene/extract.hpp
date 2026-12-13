#pragma once

#include <hierro/core/world.hpp>
#include "render/plan.hpp"
#include "scene/scene.hpp"

namespace ura {

struct Toplevel;

// Builds the immutable FrameScene consumed by the frame-planning stage. This
// must run on the main thread: it walks wlroots surface trees, reads surface
// textures and timelines, and is not safe to parallelize with wlroots. The
// scene's lazy entity order and the builder's output vectors keep their
// capacity, so steady-state frames do not allocate.
void extract_render_scene(hierro::World& world, FrameScene& out);

class RenderSceneExtractor {
public:
  void build(hierro::World& world, FrameScene& out);

private:
  struct EmitContext {
    FrameScene* scene = nullptr;
    double bounds_x = 0.0;
    double bounds_y = 0.0;
    double scale_x = 1.0;
    double scale_y = 1.0;
    // Offset in root-surface coordinates before scaling. For a toplevel this
    // is -window_geometry.origin; for a popup it is the popup offset relative
    // to the parent window geometry.
    double offset_x = 0.0;
    double offset_y = 0.0;
    float rotation = 0.f;
    double rotation_center_x = 0.0;
    double rotation_center_y = 0.0;
    uint64_t owner = 0;
  };

  static void
  collect_surface_cb(wlr_surface* surface, int sx, int sy, void* data);
  void emit_entity(
    hierro::World& world,
    FrameScene& out,
    const Scene& scene,
    entt::entity entity,
    SceneRole role
  );
  void emit_toplevel(
    hierro::World& world,
    FrameScene& out,
    const Scene& scene,
    entt::entity entity
  );
  void emit_toplevel_borders(
    FrameScene& out,
    const Toplevel& toplevel,
    const SceneNode& node,
    float corner_radius
  );
  void emit_layer_shell(
    hierro::World& world,
    FrameScene& out,
    const Scene& scene,
    entt::entity entity
  );
  void emit_session_lock(
    hierro::World& world,
    FrameScene& out,
    const Scene& scene,
    entt::entity entity
  );
  void emit_frozen(
    hierro::World& world,
    FrameScene& out,
    const Scene& scene,
    entt::entity entity,
    uint64_t resource_id
  );
};

} // namespace ura
