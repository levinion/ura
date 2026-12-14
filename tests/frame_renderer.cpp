#include <cmath>
#include <cstdio>
#include <limits>

#include "render/compositor.hpp"
#include "render/renderer.hpp"
#include "core/wlr_headers.hpp"

extern "C" {
#include <drm_fourcc.h>
#include <wlr/backend/headless.h>
#include <wlr/render/drm_syncobj.h>
}

bool check_src_box_clamp() {
  using ura::clamp_texture_src_box;
  auto within = [](const wlr_fbox& box, uint32_t w, uint32_t h) {
    return box.x >= 0.0 && box.y >= 0.0
      && static_cast<uint32_t>(box.x + box.width) <= w
      && static_cast<uint32_t>(box.y + box.height) <= h;
  };

  // Empty box passes through unchanged (full-texture semantics).
  auto empty = clamp_texture_src_box({}, 1280, 720);
  if (!empty || empty->width != 0.0 || empty->height != 0.0)
    return false;

  // Oversized box clamps to the texture extent.
  auto wide = clamp_texture_src_box({ 0, 0, 1920, 1080 }, 1280, 720);
  if (!wide || wide->x != 0.0 || wide->y != 0.0 || wide->width != 1280.0
      || wide->height != 720.0 || !within(*wide, 1280, 720))
    return false;

  // Floating-point overshoot by an epsilon still satisfies the
  // uint32 boundary assert wlroots applies.
  auto eps = clamp_texture_src_box(
    { 0, 0, 486.00000000000006, 486.0 }, 486, 486
  );
  if (!eps || !within(*eps, 486, 486))
    return false;

  // Negative origin clamps to zero, shrinking the visible extent.
  auto neg = clamp_texture_src_box({ -10, -5, 100, 100 }, 1280, 720);
  if (!neg || neg->x != 0.0 || neg->y != 0.0 || neg->width != 90.0
      || neg->height != 95.0 || !within(*neg, 1280, 720))
    return false;

  // Normal in-bounds box is preserved.
  auto normal = clamp_texture_src_box({ 10, 20, 100, 50 }, 1280, 720);
  if (!normal || normal->x != 10.0 || normal->y != 20.0
      || normal->width != 100.0 || normal->height != 50.0)
    return false;

  // Completely out-of-bounds, zero-dimension texture, and
  // non-finite inputs are rejected.
  if (clamp_texture_src_box({ 2000, 0, 100, 100 }, 1280, 720))
    return false;
  if (clamp_texture_src_box({ 0, 0, 100, 100 }, 0, 720))
    return false;
  if (clamp_texture_src_box(
        { std::nan(""), 0, 100, 100 }, 1280, 720
      ))
    return false;
  if (clamp_texture_src_box(
        { 0, 0, std::numeric_limits<double>::infinity(), 100 }, 1280, 720
      ))
    return false;
  return true;
}

int main() {
  if (!check_src_box_clamp()) {
    std::fprintf(stderr, "src_box clamp checks failed\n");
    return 1;
  }
  wlr_log_init(WLR_INFO, nullptr);
  wl_display* display = wl_display_create();
  if (!display)
    return 1;

  wl_event_loop* loop = wl_display_get_event_loop(display);
  wlr_backend* backend = wlr_headless_backend_create(loop);
  if (!backend) {
    wl_display_destroy(display);
    return 77;
  }

  wlr_renderer* renderer = ura_renderer_create(backend);
  if (!renderer) {
    fprintf(stderr, "skipping: renderer could not be created\n");
    wlr_backend_destroy(backend);
    wl_display_destroy(display);
    return 77;
  }

  wlr_allocator* allocator = wlr_allocator_autocreate(backend, renderer);
  if (!allocator) {
    wlr_renderer_destroy(renderer);
    wlr_backend_destroy(backend);
    wl_display_destroy(display);
    return 1;
  }

  wlr_output* output = wlr_headless_add_output(backend, 320, 200);
  if (!output || !wlr_output_init_render(output, allocator, renderer)) {
    wlr_allocator_destroy(allocator);
    wlr_renderer_destroy(renderer);
    wlr_backend_destroy(backend);
    wl_display_destroy(display);
    return 1;
  }

  wlr_output_state state {};
  wlr_output_state_set_enabled(&state, true);
  wlr_output_state_set_custom_mode(&state, 320, 200, 0);
  if (!wlr_output_commit_state(output, &state)) {
    wlr_allocator_destroy(allocator);
    wlr_renderer_destroy(renderer);
    wlr_backend_destroy(backend);
    wl_display_destroy(display);
    return 1;
  }

  ura::FramePlan plan;
  plan.output = output;
  plan.logical_box = { 0, 0, 320, 200 };
  plan.background_color = { 0.1f, 0.2f, 0.3f, 1.f };
  plan.full_redraw = true;

  wlr_drm_syncobj_timeline* timeline = nullptr;
  int drm_fd = wlr_renderer_get_drm_fd(renderer);
  if (drm_fd >= 0)
    timeline = wlr_drm_syncobj_timeline_create(drm_fd);
  plan.render_timeline = timeline;
  plan.render_point = timeline ? 1 : 0;

  bool ok = ura::render_frame(renderer, plan);
  if (ok) {
    plan.full_redraw = false;
    plan.damage = { { 16, 16, 32, 32 } };
    plan.rects.push_back(
      ura::FrameRect {
        .dst_box = { 16, 16, 32, 2 },
        .color = { 1.f, 0.f, 0.f, 1.f },
        .owner = 1,
        .index = 0,
      }
    );
    plan.operations.push_back(
      ura::FrameOperation {
        .kind = ura::FrameOperationKind::Rect,
        .index = 0,
      }
    );
    if (timeline)
      plan.render_point = 2;
    ok = ura::render_frame(renderer, plan);
  }

  // Regression: when post-transform damage clips/rounds to an empty region,
  // render_frame() must skip GPU rendering cleanly (not fail into retry
  // backoff) while still committing an empty output state when needs_frame is
  // set (so hardware cursor moves on DRM are flushed to the cursor plane).
  if (ok) {
    plan.damage_ring = nullptr;
    plan.full_redraw = false;
    plan.damage = { { 1000, 1000, 16, 16 } };
    const uint32_t seq_before = output->commit_seq;
    output->needs_frame = true;
    ok = ura::render_frame(renderer, plan) && !output->needs_frame
      && output->commit_seq == seq_before + 1;
    if (!ok)
      fprintf(
        stderr,
        "empty post-transform damage did not commit needs_frame cleanly\n"
      );
  }

  // A frozen SceneNode has no wlr_surface. Rendering must still sample its
  // renderer-owned texture and skip surface-only presentation/frame callbacks.
  if (ok) {
    uint32_t pixels[16] = {};
    for (auto& pixel : pixels) pixel = 0xFFFF0000u;
    auto* frozen = wlr_texture_from_pixels(
      renderer,
      DRM_FORMAT_ARGB8888,
      4 * sizeof(uint32_t),
      4,
      4,
      pixels
    );
    if (!frozen)
      return 1;

    plan.surfaces.clear();
    plan.rects.clear();
    plan.operations.clear();
    plan.damage.clear();
    plan.full_redraw = true;
    plan.surfaces.push_back(
      ura::FrameSurface {
        .surface = nullptr,
        .texture = frozen,
        .src_box = { 0, 0, 4, 4 },
        .dst_box = { 40, 40, 80, 80 },
        .transform = WL_OUTPUT_TRANSFORM_NORMAL,
        .content_id = 1,
      }
    );
    plan.operations.push_back(
      ura::FrameOperation {
        .kind = ura::FrameOperationKind::Surface,
        .index = 0,
      }
    );
    if (timeline)
      plan.render_point = 3;
    ok = ura::render_frame(renderer, plan);

    wlr_texture_destroy(frozen);
  }

  if (timeline) {
    wlr_drm_syncobj_timeline_signal(timeline, UINT64_MAX);
    wlr_drm_syncobj_timeline_unref(timeline);
  }
  wlr_allocator_destroy(allocator);
  wlr_renderer_destroy(renderer);
  wlr_backend_destroy(backend);
  wl_display_destroy(display);
  return ok ? 0 : 1;
}
