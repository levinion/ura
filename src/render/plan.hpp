#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <entt/entt.hpp>
#include <hierro/core/world.hpp>
#include "util/rect.hpp"
#include <wayland-server-core.h>
#include "core/wlr.hpp"
#include "core/wlr_fwd.hpp"

namespace ura {

enum class FrameOperationKind {
  Surface,
  Rect,
};

struct FrameSurface {
  wlr_surface* surface = nullptr;
  wlr_texture* texture = nullptr;
  wlr_fbox src_box {};
  wlr_box dst_box {};
  enum wl_output_transform transform = WL_OUTPUT_TRANSFORM_NORMAL;
  float opacity = 1.f;
  wlr_drm_syncobj_timeline* wait_timeline = nullptr;
  uint64_t wait_point = 0;
  uint32_t seq = 0;
  // Stable identity for surfaces without a wlr_surface (frozen render
  // targets). Zero means the identity is the wlr_surface pointer.
  uint64_t content_id = 0;
  // Whole-SceneNode rotation in radians, around this point in output-layout
  // coordinates.
  float rotation = 0.f;
  double rotation_center_x = 0.0;
  double rotation_center_y = 0.0;
  // SceneNode identity used to group multiple surfaces.
  uint64_t owner = 0;
  // Frame callbacks are completed by a single output only.
  bool primary_output = false;
  // Empty means the surface is visible on every output. Layer-shell and lock
  // surfaces are pinned to the output that owns them.
  std::string_view output_name {};
  // Set while the seat is locked: only lock surfaces may be composed.
  bool lock_surface = false;
  // Eligible for direct scanout when the whole frame consists of this surface.
  bool allow_direct_scanout = false;
  // Logical-pixel corner radius; > 0 disables direct scanout and makes
  // the surface non-opaque for occlusion purposes.
  float corner_radius = 0.f;
};

struct FrameRect {
  wlr_box dst_box {};
  std::array<float, 4> color { { 0.f, 0.f, 0.f, 1.f } };
  // Logical-pixel rounded shape: corner_radius is the outer radius and
  // border_width > 0 renders a hollow ring of that width.
  float corner_radius = 0.f;
  float border_width = 0.f;
  uint64_t owner = 0;
  int index = 0;
  float rotation = 0.f;
  double rotation_center_x = 0.0;
  double rotation_center_y = 0.0;
  // Empty means the rectangle is visible on every output.
  std::string_view output_name {};
};

struct OutputFrameState {
  entt::entity output = entt::null;
  wlr_output* native = nullptr;
  bool enabled = false;
  std::string_view name;
  wlr_box logical_box {};
  float scale = 1.f;
  enum wl_output_transform transform = WL_OUTPUT_TRANSFORM_NORMAL;
  bool software_cursor = false;
  wlr_damage_ring* damage_ring = nullptr;
  std::array<float, 4> background_color { { 0.f, 0.f, 0.f, 1.f } };
  // Capture protocols lock attach_render while they wait for a buffer
  // commit. Such a frame must be rendered even when the scene has no damage.
  int attach_render_locks = 0;
};

struct FrameOperation {
  FrameOperationKind kind = FrameOperationKind::Surface;
  std::size_t index = 0;
};

// Immutable scene snapshot consumed by the per-output frame planner. It uses
// the same element types as FramePlan so a culled surface or rectangle can be
// copied over without a field-by-field mirror.
struct FrameScene {
  bool locked = false;
  std::size_t items = 0;
  std::vector<FrameSurface> surfaces;
  std::vector<FrameRect> rects;
  std::vector<FrameOperation> operations;

  void clear() {
    this->locked = false;
    this->items = 0;
    this->surfaces.clear();
    this->rects.clear();
    this->operations.clear();
  }

  void append_surface(FrameSurface surface) {
    this->operations.push_back(
      FrameOperation {
        .kind = FrameOperationKind::Surface,
        .index = this->surfaces.size(),
      }
    );
    this->surfaces.push_back(std::move(surface));
  }

  void append_rect(FrameRect rect) {
    this->operations.push_back(
      FrameOperation {
        .kind = FrameOperationKind::Rect,
        .index = this->rects.size(),
      }
    );
    this->rects.push_back(std::move(rect));
  }
};

struct FramePlan {
  wlr_output* output = nullptr;
  wlr_damage_ring* damage_ring = nullptr;
  wlr_drm_syncobj_timeline* render_timeline = nullptr;
  uint64_t render_point = 0;
  wlr_box logical_box {};
  std::array<float, 4> background_color { { 0.f, 0.f, 0.f, 1.f } };
  // Copied from the scene so the compositor can suppress unlocked-only
  // adornments (the default background logo) on the lock screen.
  bool locked = false;
  std::vector<FrameSurface> surfaces;
  std::vector<FrameRect> rects;
  // Rendering order for surfaces and rectangles.
  std::vector<FrameOperation> operations;
  // Damage rectangles in output-layout coordinates. Empty means no redraw.
  std::vector<wlr_box> damage;
  bool full_redraw = false;
  // Renderer-owned slots used to keep the previous two swapchain buffers
  // alive. May be NULL in tests or non-output clients.
  std::array<wlr_buffer*, 2>* retained_buffers = nullptr;
  // Cached per-output wait-timeline support probe (see OutputRenderState).
  // May be NULL in tests or non-output clients.
  std::optional<bool>* timeline_supported = nullptr;
  // Set only for scene trees that have no additional compositor drawing
  // (borders, future scene rects, ...) outside the surface list.
  bool allow_direct_scanout = false;
};

using RenderSurface = FrameSurface;
using RenderRect = FrameRect;
using RenderOp = FrameOperation;
using RenderScene = FrameScene;

struct PreviousSurface {
  wlr_surface* surface = nullptr;
  uint64_t content_id = 0;
  wlr_box dst_box {};
  enum wl_output_transform transform = WL_OUTPUT_TRANSFORM_NORMAL;
  float opacity = 1.f;
  float corner_radius = 0.f;
  uint32_t seq = 0;
  std::size_t order = 0;
  float rotation = 0.f;
  double rotation_center_x = 0.0;
  double rotation_center_y = 0.0;
};

struct PreviousRect {
  wlr_box dst_box {};
  std::array<float, 4> color { { 0.f, 0.f, 0.f, 1.f } };
  float corner_radius = 0.f;
  float border_width = 0.f;
  uint64_t owner = 0;
  int index = 0;
  std::size_t order = 0;
  float rotation = 0.f;
  double rotation_center_x = 0.0;
  double rotation_center_y = 0.0;
};

// Per-output compositor state. It lives on the Output entity so despawn and
// teardown cannot leave cached plans, damage history or retry timers behind.
struct OutputCompositorState {
  hierro::World* world = nullptr;
  bool needs_render = false;
  bool damage_dirty = true;
  bool scene_dirty = true;
  bool force_full_redraw = true;

  bool initialized = false;
  // False only between a full finish_frame_plan() pass and the next
  // scene extraction/reconfiguration; gates the primary-output fast path.
  bool surfaces_dirty = true;
  std::unordered_set<wlr_surface*> primary_surfaces;
  wlr_box logical_box {};
  float scale = 1.f;
  enum wl_output_transform transform = WL_OUTPUT_TRANSFORM_NORMAL;
  bool software_cursor = false;
  std::unordered_set<wlr_surface*> entered_surfaces;
  std::unordered_map<wlr_surface*, float> notified_scales;
  std::vector<PreviousSurface> previous_surfaces;
  std::vector<PreviousRect> previous_rects;
  std::vector<wlr_box> orphan_damage;

  std::vector<PreviousSurface> scratch_surfaces;
  std::vector<PreviousRect> scratch_rects;
  std::vector<std::pair<uint64_t, std::size_t>> surface_index;
  FramePlan spare_plan;

  wlr::Timer retry_source;
  uint32_t retry_failures = 0;
  entt::entity retry_entity = entt::null;
};

} // namespace ura
