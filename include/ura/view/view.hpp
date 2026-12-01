#pragma once

#include <memory>
#include <unordered_map>
#include "ura/geometry_types.hpp"
#include "ura/wlr_fwd.hpp"
#include "ura/scene/frame_clock.hpp"
#include "ura/scene/frame_planner.hpp"
#include "ura/scene/frame_profile.hpp"
#include "ura/scene/frame_scheduler.hpp"
#include "ura/scene/layer.hpp"
#include "ura/scene/scene.hpp"
#include "ura/view/output.hpp"

namespace ura {

class UraAnimationSystem;
class UraClient;
class UraLayerShell;
class UraToplevel;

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

class UraView {
public:
  std::unique_ptr<UraScene> scene;
  std::unique_ptr<UraAnimationSystem> animations;
  std::unique_ptr<UraFramePlanner> frame_planner;
  std::unique_ptr<UraFrameProfiler> frame_profiler;
  std::unique_ptr<UraFrameScheduler> frame_scheduler;
  std::unordered_map<std::string, UraOutput*> outputs;
  std::unordered_map<std::string, UraOutputContext> output_contexts;
  Vec<UraToplevel*> toplevels;
  Vec<UraLayerShell*> layer_shell_surfaces;

  ~UraView();

  static std::unique_ptr<UraView> init(UraEntityRegistry& entities);

  // Capture the currently attached client buffer into a renderer-owned
  // texture. Used for close animations and other frozen-content effects.
  uint64_t
  capture_surface(wlr_surface* surface, int window_x = 0, int window_y = 0);
  const RenderTargetResource* render_target(uint64_t handle) const;
  uint64_t allocate_content_id();
  void release_render_target(uint64_t handle);
  void clear_render_targets();
  void destroy_scene_entity(entt::entity entity);
  UraOutput* current_output();
  UraOutput* get_output_by_name(std::string_view name);
  std::optional<UraClient> foreground_client();
  std::optional<UraClient> client_at(double lx, double ly);
  int get_z_index_by_type(UraLayerShellLayer type);
  Vec<UraLayerShell*> layer_shells();
  void notify_scale(wlr_surface* surface, double scale);
  void track_surface(wlr_surface* surface);
  void schedule_surface(wlr_surface* surface);
  void schedule_frames();
  void wake_outputs();
  void schedule_visual_change(
    const Rect<double>& previous,
    const Rect<double>& current
  );
  // Samples animations at most once per frame epoch. The first output frame
  // in an event-loop dispatch performs the sample; later outputs reuse it.
  // Returns true when animation state changed.
  bool begin_frame(AnimationTimePoint now);
  // Runs after planning/rendering, when the current FramePlan no longer holds
  // any pointers to scene entities that may be destroyed by close animations.
  void end_frame();
  // Advances the shared frame epoch once per event-loop dispatch.
  void advance_frame_epoch();

private:
  struct SurfaceListener;
  std::unordered_map<wlr_surface*, std::unique_ptr<SurfaceListener>>
    surface_listeners;
  std::unordered_map<uint64_t, RenderTargetResource> render_targets;
  uint64_t next_render_target = 1;
  uint64_t next_content_id = 1;
  UraFrameClock frame_clock;
  uint64_t frame_epoch = 0;

  void schedule_animation_frame();

  static void handle_surface_commit(wl_listener* listener, void* data);
  static void handle_surface_destroy(wl_listener* listener, void* data);
};
} // namespace ura
