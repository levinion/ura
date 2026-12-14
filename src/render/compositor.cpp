#include "core/log.hpp"
#include "core/wlr.hpp"
#include "render/compositor.hpp"
#include "render/bridge/internal.hpp"
#include "render/renderer.hpp"
#include <algorithm>
#include <cmath>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <vector>
#include "core/wlr_headers.hpp"
extern "C" {
#include <wlr/render/swapchain.h>
#include <wlr/util/region.h>
#include <wlr/util/transform.h>
}

extern "C" {}

namespace ura {

namespace {

  int scale_length(int length, int offset, float scale) {
    return static_cast<int>(std::round((offset + length) * scale))
      - static_cast<int>(std::round(offset * scale));
  }

  void scale_box(wlr_box* box, float scale) {
    box->width = scale_length(box->width, box->x, scale);
    box->height = scale_length(box->height, box->y, scale);
    box->x = static_cast<int>(std::round(box->x * scale));
    box->y = static_cast<int>(std::round(box->y * scale));
  }

  bool same_box(const wlr_box& lhs, const wlr_box& rhs) {
    return lhs.x == rhs.x && lhs.y == rhs.y && lhs.width == rhs.width
      && lhs.height == rhs.height;
  }

  bool has_software_cursor(wlr_output* output) {
    bool found = false;
    wlr::for_each<wlr_output_cursor>(
      &output->cursors,
      &wlr_output_cursor::link,
      [&](wlr_output_cursor& cursor) {
        if (
          cursor.enabled && cursor.visible && &cursor != output->hardware_cursor
        )
          found = true;
      }
    );
    return found;
  }

  bool should_composite_cursor(wlr_output* output) {
    // Capture protocols lock attach_render while a frame is being grabbed and
    // only lock software cursors when the capture requested the cursor. Keep
    // the cursor out of cursor-off captures even when it is a software cursor.
    return output->attach_render_locks == 0
      || output->software_cursor_locks > 0;
  }

  struct RegionGuard {
    pixman_region32_t region {};

    RegionGuard() {
      pixman_region32_init(&this->region);
    }

    RegionGuard(int x, int y, int width, int height) {
      pixman_region32_init_rect(&this->region, x, y, width, height);
    }

    ~RegionGuard() {
      pixman_region32_fini(&this->region);
    }

    RegionGuard(const RegionGuard&) = delete;
    RegionGuard& operator=(const RegionGuard&) = delete;
  };

  struct OutputStateGuard {
    wlr_output_state state {};

    OutputStateGuard() {
      wlr_output_state_init(&this->state);
    }

    ~OutputStateGuard() {
      wlr_output_state_finish(&this->state);
    }

    OutputStateGuard(const OutputStateGuard&) = delete;
    OutputStateGuard& operator=(const OutputStateGuard&) = delete;
  };

  constexpr int logo_size = 256;
  inline constexpr std::uint8_t logo_alpha[] = {
#embed URA_LOGO_ALPHA_FILE
  };
  static_assert(sizeof(logo_alpha) == logo_size * logo_size);

  wlr_texture* cached_logo_texture = nullptr;
  wlr_renderer* cached_logo_renderer = nullptr;
  wlr_renderer* failed_logo_renderer = nullptr;
  bool logo_renderer_listener_registered = false;

  void clear_cached_logo_texture(wl_listener* listener, void*) {
    if (listener)
      wl_list_remove(&listener->link);
    cached_logo_texture = nullptr;
    cached_logo_renderer = nullptr;
    failed_logo_renderer = nullptr;
    logo_renderer_listener_registered = false;
  }

  wl_listener logo_renderer_destroy_listener {};

  void unregister_logo_renderer_listener() {
    if (!logo_renderer_listener_registered)
      return;
    wl_list_remove(&logo_renderer_destroy_listener.link);
    logo_renderer_listener_registered = false;
  }

  void destroy_cached_logo_texture(wlr_renderer* renderer) {
    if (cached_logo_texture) {
      if (renderer && cached_logo_renderer != renderer)
        return;
      unregister_logo_renderer_listener();
      wlr_texture_destroy(cached_logo_texture);
      cached_logo_texture = nullptr;
      cached_logo_renderer = nullptr;
    } else if (renderer && failed_logo_renderer != renderer) {
      return;
    }
    failed_logo_renderer = nullptr;
  }

  wlr_texture* logo_texture(wlr_renderer* renderer) {
    if (!renderer)
      return nullptr;
    if (cached_logo_texture && cached_logo_renderer == renderer)
      return cached_logo_texture;
    if (cached_logo_texture) {
      // A renderer was replaced without the shutdown hook running. The
      // old texture belongs to that renderer; drop the stale pointer
      // instead of destroying it through the wrong renderer.
      unregister_logo_renderer_listener();
      cached_logo_texture = nullptr;
      cached_logo_renderer = nullptr;
      failed_logo_renderer = nullptr;
    }
    if (failed_logo_renderer == renderer)
      return nullptr;

    std::vector<std::uint32_t> pixels(logo_size * logo_size);
    for (std::size_t i = 0; i < pixels.size(); ++i) {
      const auto alpha = static_cast<std::uint32_t>(logo_alpha[i]);
      const auto premultiply = [alpha](std::uint32_t channel) {
        return (channel * alpha + 127) / 255;
      };
      pixels[i] = (alpha << 24) | (premultiply(0x1D) << 16)
        | (premultiply(0x72) << 8) | premultiply(0x7A);
    }

    auto* texture = wlr_texture_from_pixels(
      renderer,
      DRM_FORMAT_ARGB8888,
      static_cast<std::uint32_t>(logo_size * sizeof(std::uint32_t)),
      logo_size,
      logo_size,
      pixels.data()
    );
    if (!texture) {
      failed_logo_renderer = renderer;
      log::error("failed to create the default background logo texture");
      return nullptr;
    }

    cached_logo_texture = texture;
    cached_logo_renderer = renderer;
    logo_renderer_destroy_listener.notify = &clear_cached_logo_texture;
    wl_signal_add(&renderer->events.destroy, &logo_renderer_destroy_listener);
    logo_renderer_listener_registered = true;
    return texture;
  }

  class FrameRenderer {
  public:
    FrameRenderer(
      wlr_renderer* renderer,
      const FramePlan& plan,
      FrameTimings* timings
    ) :
      renderer(renderer),
      plan(plan),
      output(plan.output),
      timings(timings) {
      pixman_region32_init(&this->damage);
      this->damage_initialized = true;
      wlr_output_state_init(&this->state);
      this->state_initialized = true;
    }

    ~FrameRenderer() {
      if (this->buffer_locked && this->buffer)
        wlr_buffer_unlock(this->buffer);
      if (this->damage_initialized)
        pixman_region32_fini(&this->damage);
      if (this->state_initialized)
        wlr_output_state_finish(&this->state);
    }

    FrameRenderer(const FrameRenderer&) = delete;
    FrameRenderer& operator=(const FrameRenderer&) = delete;

    bool execute() {
      if (!this->renderer || !this->output || !this->output->enabled)
        return false;
      if (plan.logical_box.width <= 0 || plan.logical_box.height <= 0)
        return false;
      if (this->try_direct_scanout())
        return true;
      if (!this->acquire_buffer()) {
        ura::log::error(
          "frame render failed for output {}: acquire_buffer",
          this->output->name
        );
        return false;
      }
      if (!this->build_damage()) {
        if (pixman_region32_empty(&this->damage)) {
          // Damage rounded/clipped down to an empty region after rotating
          // the damage ring: skip GPU rendering cleanly rather than treating
          // it as a render failure, still committing an empty output state if
          // needs_frame is set (e.g. a pending hardware cursor move).
          if (this->buffer_locked && this->buffer) {
            wlr_buffer_unlock(this->buffer);
            this->buffer = nullptr;
            this->buffer_locked = false;
          }
          if (this->output->needs_frame) {
            if (!wlr_output_commit_state(this->output, &this->state))
              this->output->needs_frame = false;
          }
          return true;
        }
        ura::log::error(
          "frame render failed for output {}: build_damage",
          this->output->name
        );
        return false;
      }

      wlr_output_state_set_buffer(&this->state, this->buffer);
      wlr_output_state_set_damage(&this->state, &this->damage);

      bool use_timeline = this->should_use_timeline();
      wlr_buffer_pass_options options {};
      if (use_timeline) {
        options.signal_timeline = plan.render_timeline;
        options.signal_point = plan.render_point;
      }

      this->pass =
        wlr_renderer_begin_buffer_pass(this->renderer, this->buffer, &options);
      if (!this->pass) {
        if (plan.damage_ring)
          wlr_damage_ring_add_whole(plan.damage_ring);
        ura::log::error(
          "frame render failed for output {}: begin_buffer_pass",
          this->output->name
        );
        return false;
      }

      this->render_operations();
      if (should_composite_cursor(this->output))
        wlr_output_add_software_cursors_to_render_pass(
          this->output,
          this->pass,
          &this->damage
        );

      auto* pass = this->pass;
      this->pass = nullptr;
      if (!wlr_render_pass_submit(pass)) {
        if (plan.damage_ring)
          wlr_damage_ring_add_whole(plan.damage_ring);
        ura::log::error(
          "frame render failed for output {}: render_pass_submit",
          this->output->name
        );
        return false;
      }
      if (!this->commit_output(use_timeline)) {
        ura::log::error(
          "frame render failed for output {}: commit_output",
          this->output->name
        );
        return false;
      }
      return true;
    }

  private:
    wlr_renderer* renderer;
    const FramePlan& plan;
    wlr_output* output;
    FrameTimings* timings = nullptr;
    wlr_buffer* buffer = nullptr;
    wlr_render_pass* pass = nullptr;
    pixman_region32_t damage {};
    wlr_output_state state {};
    bool damage_initialized = false;
    bool state_initialized = false;
    bool buffer_locked = false;

    bool try_direct_scanout() {
      if (!plan.allow_direct_scanout || !this->output)
        return false;
      if (!wlr_output_is_direct_scanout_allowed(this->output))
        return false;
      if (plan.surfaces.size() != 1 || !plan.rects.empty())
        return false;

      auto& item = plan.surfaces[0];
      auto* surface = item.surface;
      if (
        !surface || !surface->buffer
        || !wlr_buffer_is_opaque(&surface->buffer->base)
      )
        return false;
      if (item.opacity != 1.f)
        return false;
      if (item.rotation != 0.f)
        return false;
      if (
        surface->current.viewport.has_src || surface->current.viewport.has_dst
      )
        return false;
      if (item.transform != this->output->transform)
        return false;
      if (!same_box(item.dst_box, plan.logical_box))
        return false;
      if (has_software_cursor(this->output))
        return false;

      auto* buffer = surface->buffer->source ? surface->buffer->source
                                             : &surface->buffer->base;

      OutputStateGuard scanout;
      wlr_output_state_set_buffer(&scanout.state, buffer);
      if (item.wait_timeline) {
        wlr_output_state_set_wait_timeline(
          &scanout.state,
          item.wait_timeline,
          item.wait_point
        );
      }

      RegionGuard scanout_damage { 0, 0, buffer->width, buffer->height };
      wlr_output_state_set_damage(&scanout.state, &scanout_damage.region);

      bool ok = wlr_output_test_state(this->output, &scanout.state);
      if (ok) {
        wlr_presentation_surface_scanned_out_on_output(surface, this->output);
        ok = wlr_output_commit_state(this->output, &scanout.state);
      }
      if (ok && plan.damage_ring)
        wlr_damage_ring_add_whole(plan.damage_ring);
      return ok;
    }

    bool acquire_buffer() {
      if (!wlr_output_configure_primary_swapchain(
            this->output,
            &this->state,
            &this->output->swapchain
          ))
        return false;

      this->buffer = wlr_swapchain_acquire(this->output->swapchain);
      if (!this->buffer)
        return false;
      this->buffer_locked = true;
      return true;
    }

    bool build_damage() {
      if (plan.full_redraw) {
        pixman_region32_init_rect(
          &this->damage,
          0,
          0,
          this->buffer->width,
          this->buffer->height
        );
      } else {
        for (auto& box : plan.damage) {
          wlr_box dst = box;
          this->output_box(this->buffer->width, this->buffer->height, &dst);
          if (dst.width <= 0 || dst.height <= 0)
            continue;
          pixman_region32_union_rect(
            &this->damage,
            &this->damage,
            dst.x,
            dst.y,
            dst.width,
            dst.height
          );
        }

        RegionGuard bounds { 0, 0, this->buffer->width, this->buffer->height };
        pixman_region32_intersect(&this->damage, &this->damage, &bounds.region);
      }

      if (plan.damage_ring) {
        wlr_damage_ring_add(plan.damage_ring, &this->damage);
        RegionGuard ring_damage;
        wlr_damage_ring_rotate_buffer(
          plan.damage_ring,
          this->buffer,
          &ring_damage.region
        );
        pixman_region32_clear(&this->damage);
        pixman_region32_copy(&this->damage, &ring_damage.region);
      }

      return !pixman_region32_empty(&this->damage);
    }

    bool should_use_timeline() {
      if (!plan.render_timeline || plan.render_point == 0)
        return false;
      if (plan.timeline_supported && plan.timeline_supported->has_value())
        return **plan.timeline_supported;

      OutputStateGuard test;
      bool supported = false;
      if (wlr_output_state_copy(&test.state, &this->state)) {
        // Probe with point 1, which output creation pre-signals on the
        // render timeline. plan.render_point belongs to the frame being
        // rendered and is not signaled yet; testing with it fails inside
        // the DRM backend (drmSyncobjTransfer: Invalid argument) and
        // would permanently cache timeline_supported=false.
        wlr_output_state_set_wait_timeline(
          &test.state,
          plan.render_timeline,
          1
        );
        supported = wlr_output_test_state(this->output, &test.state);
      }
      ura::log::info(
        "output {}: explicit sync wait_timeline {}",
        this->output->name,
        supported ? "enabled" : "unsupported"
      );
      if (plan.timeline_supported)
        *plan.timeline_supported = supported;
      return supported;
    }

    void draw_logo() {
      auto* texture = logo_texture(this->renderer);
      if (!texture)
        return;

      const auto& logical = plan.logical_box;
      const int side = std::clamp(
        static_cast<int>(std::min(logical.width, logical.height) * 0.28),
        160,
        320
      );
      if (side <= 0)
        return;

      wlr_box dst {
        .x = logical.x + (logical.width - side) / 2,
        .y = logical.y + (logical.height - side) / 2,
        .width = side,
        .height = side,
      };
      this->output_box(this->buffer->width, this->buffer->height, &dst);
      if (dst.width <= 0 || dst.height <= 0)
        return;

      static constexpr float opacity = 1.f;
      auto transform = wlr_output_transform_compose(
        wlr_output_transform_invert(WL_OUTPUT_TRANSFORM_NORMAL),
        this->output->transform
      );
      wlr_render_texture_options options {
        .texture = texture,
        .src_box = { 0, 0, logo_size, logo_size },
        .dst_box = dst,
        .alpha = &opacity,
        .clip = &this->damage,
        .transform = transform,
        .filter_mode = WLR_SCALE_FILTER_BILINEAR,
        .blend_mode = WLR_RENDER_BLEND_MODE_PREMULTIPLIED,
        .transfer_function = WLR_COLOR_TRANSFER_FUNCTION_GAMMA22,
        .primaries = nullptr,
        .color_encoding = WLR_COLOR_ENCODING_NONE,
        .color_range = WLR_COLOR_RANGE_NONE,
        .luminance_multiplier = nullptr,
        .wait_timeline = nullptr,
        .wait_point = 0,
      };
      wlr_render_pass_add_texture(this->pass, &options);
    }

    void render_operations() {
      wlr_render_rect_options background {
        .box = {
          .x = 0,
          .y = 0,
          .width = this->buffer->width,
          .height = this->buffer->height,
        },
        .color = {
          .r = plan.background_color[0],
          .g = plan.background_color[1],
          .b = plan.background_color[2],
          .a = plan.background_color[3],
        },
        .clip = &this->damage,
        .blend_mode = WLR_RENDER_BLEND_MODE_NONE,
      };
      wlr_render_pass_add_rect(this->pass, &background);
      if (!plan.locked)
        this->draw_logo();

      auto* pass = render::hierro_backend::RenderPass::try_from(this->pass);
      for (auto& operation : plan.operations) {
        if (operation.kind == FrameOperationKind::Rect) {
          auto& rect = plan.rects[operation.index];
          auto options = this->make_rect_options(rect);
          const float rect_radius = rect.corner_radius * this->output->scale;
          const float rect_border = rect.border_width * this->output->scale;
          if (
            (rect.rotation != 0.f || rect_radius > 0.f || rect_border > 0.f)
            && pass
          ) {
            wlr_box center {
              .x = static_cast<int>(std::lround(rect.rotation_center_x)),
              .y = static_cast<int>(std::lround(rect.rotation_center_y)),
              .width = 1,
              .height = 1,
            };
            this
              ->output_box(this->buffer->width, this->buffer->height, &center);
            pass->add_rect_rotated(
              &options, rect.rotation, center.x, center.y, rect_radius, rect_border
            );
          } else {
            wlr_render_pass_add_rect(this->pass, &options);
          }
          continue;
        }

        auto& item = plan.surfaces[operation.index];
        auto options = this->make_texture_options(item);
        if (options) {
          const float surface_radius = item.corner_radius * this->output->scale;
          if ((item.rotation != 0.f || surface_radius > 0.f) && pass) {
            wlr_box center {
              .x = static_cast<int>(std::lround(item.rotation_center_x)),
              .y = static_cast<int>(std::lround(item.rotation_center_y)),
              .width = 1,
              .height = 1,
            };
            this
              ->output_box(this->buffer->width, this->buffer->height, &center);
            pass->add_texture_rotated(
              &*options,
              item.rotation,
              center.x,
              center.y,
              surface_radius,
              0.f
            );
          } else {
            wlr_render_pass_add_texture(this->pass, &*options);
          }
          if (item.surface)
            wlr_presentation_surface_textured_on_output(
              item.surface,
              this->output
            );
        }
      }
    }

    std::optional<wlr_render_texture_options>
    make_texture_options(const FrameSurface& item) {
      if (!item.texture)
        return {};
      // Clamp the source box to the texture bounds: fractional
      // scaling / viewporter / buffer mismatches can otherwise push
      // it epsilon-past the edge and trip wlroots' render-pass
      // assertion, aborting the compositor.
      auto src_box = clamp_texture_src_box(
        item.src_box, item.texture->width, item.texture->height
      );
      if (!src_box)
        return {};

      wlr_box dst = item.dst_box;
      this->output_box(this->buffer->width, this->buffer->height, &dst);

      wlr_box cull = dst;

      pixman_region32_t intersection;
      pixman_region32_init(&intersection);
      pixman_region32_intersect_rect(
        &intersection,
        &this->damage,
        cull.x,
        cull.y,
        cull.width,
        cull.height
      );
      if (pixman_region32_empty(&intersection)) {
        pixman_region32_fini(&intersection);
        return {};
      }
      pixman_region32_fini(&intersection);

      auto transform = wlr_output_transform_invert(item.transform);
      transform =
        wlr_output_transform_compose(transform, this->output->transform);

      return wlr_render_texture_options {
        .texture = item.texture,
        .src_box = *src_box,
        .dst_box = dst,
        .alpha = &item.opacity,
        .clip = &this->damage,
        .transform = transform,
        .filter_mode = WLR_SCALE_FILTER_BILINEAR,
        .blend_mode = WLR_RENDER_BLEND_MODE_PREMULTIPLIED,
        .transfer_function = WLR_COLOR_TRANSFER_FUNCTION_GAMMA22,
        .primaries = nullptr,
        .color_encoding = WLR_COLOR_ENCODING_NONE,
        .color_range = WLR_COLOR_RANGE_NONE,
        .luminance_multiplier = nullptr,
        .wait_timeline = item.wait_timeline,
        .wait_point = item.wait_point,
      };
    }

    wlr_render_rect_options make_rect_options(const FrameRect& rect) {
      wlr_box dst = rect.dst_box;
      this->output_box(this->buffer->width, this->buffer->height, &dst);
      return wlr_render_rect_options {
        .box = dst,
        .color = {
          .r = rect.color[0],
          .g = rect.color[1],
          .b = rect.color[2],
          .a = rect.color[3],
        },
        .clip = &this->damage,
        .blend_mode = WLR_RENDER_BLEND_MODE_PREMULTIPLIED,
      };
    }

    bool commit_output(bool use_timeline) {
      if (use_timeline) {
        wlr_output_state_set_wait_timeline(
          &this->state,
          plan.render_timeline,
          plan.render_point
        );
      }

      auto* presented = this->buffer;
      wlr_buffer_unlock(presented);
      this->buffer = nullptr;
      this->buffer_locked = false;

      const auto commit_start = std::chrono::steady_clock::now();
      bool ok = wlr_output_commit_state(this->output, &this->state);
      if (this->timings) {
        this->timings->commit_state_ms +=
          std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - commit_start
          )
            .count();
      }
      if (!ok && use_timeline && plan.timeline_supported)
        *plan.timeline_supported = false;
      if (ok && plan.retained_buffers) {
        // Keep the last two presented buffers locked. With lazy swapchain
        // allocation this forces a three-buffer rotation, giving drivers that
        // still read a released buffer (NVIDIA + DSC) enough time to finish.
        auto& retained = *plan.retained_buffers;
        if (presented != retained[0] && presented != retained[1]) {
          if (retained[1])
            wlr_buffer_unlock(retained[1]);
          retained[1] = retained[0];
          retained[0] = wlr_buffer_lock(presented);
        }
      } else if (!ok && plan.damage_ring) {
        wlr_damage_ring_add_whole(plan.damage_ring);
      }
      return ok;
    }

    void output_box(
      int resolution_width,
      int resolution_height,
      wlr_box* box
    ) const {
      int trans_width = resolution_width;
      int trans_height = resolution_height;
      wlr_output_transform_coords(
        this->output->transform,
        &trans_width,
        &trans_height
      );

      box->x -= plan.logical_box.x;
      box->y -= plan.logical_box.y;
      auto transform = wlr_output_transform_invert(this->output->transform);
      scale_box(box, this->output->scale);
      wlr_box_transform(box, box, transform, trans_width, trans_height);
    }
  };

} // namespace

void destroy_logo_texture(wlr_renderer* renderer) {
  destroy_cached_logo_texture(renderer);
}

bool render_frame(
  wlr_renderer* renderer,
  const FramePlan& plan,
  FrameTimings* timings
) {
  return FrameRenderer(renderer, plan, timings).execute();
}

} // namespace ura
