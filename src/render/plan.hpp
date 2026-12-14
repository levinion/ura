#pragma once

#include <array>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <chrono>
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
  // Surface-local -> output-layout mapping for transforming accumulated
  // per-output pending damage (see OutputCompositorState::pending_surface_damage).
  double damage_origin_x = 0.0;
  double damage_origin_y = 0.0;
  double damage_scale_x = 1.0;
  double damage_scale_y = 1.0;
  // True when per-output pending_surface_damage can be mapped directly into
  // output-layout coordinates (false for rotated surfaces, which fall back to
  // full-box damage on content changes).
  bool has_surface_damage = false;
};

inline bool same_box(const wlr_box& lhs, const wlr_box& rhs) {
  return lhs.x == rhs.x && lhs.y == rhs.y && lhs.width == rhs.width
    && lhs.height == rhs.height;
}

inline wlr_box rotated_box(
  const wlr_box& box,
  float rotation,
  double center_x,
  double center_y
) {
  if (rotation == 0.f)
    return box;
  const auto c = std::cos(rotation);
  const auto s = std::sin(rotation);
  auto rotate = [&](double x, double y) {
    const auto dx = x - center_x;
    const auto dy = y - center_y;
    return std::array<double, 2> {
      center_x + dx * c - dy * s,
      center_y + dx * s + dy * c,
    };
  };
  const auto p0 = rotate(box.x, box.y);
  const auto p1 = rotate(box.x + box.width, box.y);
  const auto p2 = rotate(box.x + box.width, box.y + box.height);
  const auto p3 = rotate(box.x, box.y + box.height);
  const auto left = std::min({ p0[0], p1[0], p2[0], p3[0] });
  const auto top = std::min({ p0[1], p1[1], p2[1], p3[1] });
  const auto right = std::max({ p0[0], p1[0], p2[0], p3[0] });
  const auto bottom = std::max({ p0[1], p1[1], p2[1], p3[1] });
  const int x = static_cast<int>(std::floor(left));
  const int y = static_cast<int>(std::floor(top));
  return { x, y, static_cast<int>(std::ceil(right)) - x,
           static_cast<int>(std::ceil(bottom)) - y };
}

// Clamp a texture source box to the texture bounds so it always
// satisfies wlroots' render-pass assertion (non-negative origin and
// x+width / y+height within the texture). An empty input passes
// through as empty (wlroots treats that as the full texture);
// degenerate or non-finite boxes yield nullopt (skip the surface).
inline std::optional<wlr_fbox> clamp_texture_src_box(
  const wlr_fbox& src,
  uint32_t tex_width,
  uint32_t tex_height
) {
  if (tex_width == 0 || tex_height == 0)
    return std::nullopt;
  if (wlr_fbox_empty(&src))
    return wlr_fbox {};
  if (!std::isfinite(src.x) || !std::isfinite(src.y)
      || !std::isfinite(src.width) || !std::isfinite(src.height))
    return std::nullopt;

  const double max_w = static_cast<double>(tex_width);
  const double max_h = static_cast<double>(tex_height);
  const double x = std::clamp(src.x, 0.0, max_w);
  const double y = std::clamp(src.y, 0.0, max_h);
  const double right = std::clamp(src.x + src.width, x, max_w);
  const double bottom = std::clamp(src.y + src.height, y, max_h);
  double width = right - x;
  double height = bottom - y;
  if (width <= 0.0 || height <= 0.0)
    return std::nullopt;
  // Guard against floating-point rounding pushing the far edge just
  // past the texture bounds (e.g. 486.00000000000006 vs 486).
  while (static_cast<uint32_t>(x + width) > tex_width)
    width = std::nextafter(width, 0.0);
  while (static_cast<uint32_t>(y + height) > tex_height)
    height = std::nextafter(height, 0.0);
  if (width <= 0.0 || height <= 0.0)
    return std::nullopt;
  return wlr_fbox { .x = x, .y = y, .width = width, .height = height };
}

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
  std::vector<FrameSurface> surfaces;
  std::vector<FrameRect> rects;
  std::vector<FrameOperation> operations;

  void clear() {
    this->locked = false;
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

using RenderScene = FrameScene;

// Delivers `now` to every surface that owns its frame callbacks on this
// output. Both the presented and the skipped-present paths in output::commit
// must run this: a surface that committed only frame callbacks (or an empty
// buffer update) produces no damage, but its client still waits for
// frame_done before it draws the next frame.
template<typename Send>
void deliver_frame_done(
  const FramePlan& plan,
  const timespec& now,
  Send&& send
) {
  for (const auto& frame_surface : plan.surfaces) {
    if (!frame_surface.surface || !frame_surface.primary_output)
      continue;
    send(frame_surface.surface, now);
  }
}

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
// URA_FRAME_TRACE: reports hitches between two consecutive output.frame
// callbacks. Gaps shorter than one 60 Hz frame are normal (the output runs at
// up to 120 Hz) and gaps above the upper bound mean the compositor was idle or
// suspended rather than behind.
struct FrameTrace {
  static constexpr double slow_ms = 16.0;
  static constexpr double idle_ms = 250.0;

  bool valid = false;
  std::chrono::steady_clock::time_point last {};

  // Returns the interval in milliseconds when it should be reported, else 0.
  double observe(
    std::chrono::steady_clock::time_point now,
    bool enabled_now
  ) {
    if (!enabled_now)
      return 0.0;
    double interval_ms = 0.0;
    if (this->valid) {
      interval_ms = std::chrono::duration<double, std::milli>(now - this->last)
                       .count();
    }
    this->valid = true;
    this->last = now;
    if (interval_ms > slow_ms && interval_ms < idle_ms)
      return interval_ms;
    return 0.0;
  }
};

// Owned pixman region storing surface-local damage accumulated across every
// commit between two output frames.
struct PendingSurfaceDamage {
  pixman_region32_t region {};

  PendingSurfaceDamage() {
    pixman_region32_init(&this->region);
  }

  ~PendingSurfaceDamage() {
    pixman_region32_fini(&this->region);
  }

  PendingSurfaceDamage(const PendingSurfaceDamage&) = delete;
  PendingSurfaceDamage& operator=(const PendingSurfaceDamage&) = delete;

  PendingSurfaceDamage(PendingSurfaceDamage&& other) noexcept {
    pixman_region32_init(&this->region);
    pixman_region32_copy(&this->region, &other.region);
    pixman_region32_clear(&other.region);
  }

  PendingSurfaceDamage& operator=(PendingSurfaceDamage&& other) noexcept {
    if (this != &other) {
      pixman_region32_copy(&this->region, &other.region);
      pixman_region32_clear(&other.region);
    }
    return *this;
  }
};

struct OutputCompositorState {
  hierro::World* world = nullptr;
  bool needs_render = false;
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
  // Surface-local effective damage accumulated across all commits since this
  // output last presented. Cleared when commit_frame_state() promotes a frame.
  std::unordered_map<wlr_surface*, PendingSurfaceDamage> pending_surface_damage;

  std::vector<PreviousSurface> scratch_surfaces;
  std::vector<PreviousRect> scratch_rects;
  std::vector<std::pair<uint64_t, std::size_t>> surface_index;
  std::vector<uint8_t> scratch_matched;
  std::unordered_set<wlr_surface*> scratch_entered;
  FramePlan spare_plan;

  wlr::Timer retry_source;
  uint32_t retry_failures = 0;
  entt::entity retry_entity = entt::null;

  // URA_FRAME_TRACE only.
  FrameTrace frame_trace;
};

} // namespace ura
