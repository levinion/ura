#include "core/wlr.hpp"
#include "render/frame_renderer.hpp"
#include "render/renderer.hpp"

#include <cmath>
#include <cstdlib>
#include <optional>
#include <vector>

#include "core/wlr_headers.hpp"

extern "C" {
#include <wlr/render/swapchain.h>
#include <wlr/util/region.h>
#include <wlr/util/transform.h>
}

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

  class FrameRenderer {
  public:
    FrameRenderer(wlr_renderer* renderer, const FramePlan& plan) :
      renderer(renderer),
      plan(plan),
      output(plan.output) {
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
      if (!this->acquire_buffer())
        return false;
      if (!this->build_damage())
        return false;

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
        return false;
      }
      return this->commit_output(use_timeline);
    }

  private:
    wlr_renderer* renderer;
    const FramePlan& plan;
    wlr_output* output;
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
      if (item.effect.active() || item.rotation != 0.f)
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
      if (getenv("URA_RAYLIB_EFFECT_TINT"))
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

      OutputStateGuard test;
      if (!wlr_output_state_copy(&test.state, &this->state))
        return false;
      wlr_output_state_set_wait_timeline(
        &test.state,
        plan.render_timeline,
        plan.render_point
      );
      return wlr_output_test_state(this->output, &test.state);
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

      for (std::size_t i = 0; i < plan.operations.size();) {
        auto& operation = plan.operations[i];
        if (operation.kind == FrameOperationKind::Rect) {
          auto options = this->make_rect_options(plan.rects[operation.index]);
          wlr_render_pass_add_rect(this->pass, &options);
          ++i;
          continue;
        }

        auto& first = plan.surfaces[operation.index];
        if (!first.effect.active() && first.rotation == 0.f) {
          auto options = this->make_texture_options(first);
          if (options) {
            wlr_render_pass_add_texture(this->pass, &*options);
            if (first.surface)
              wlr_presentation_surface_textured_on_output(
                first.surface,
                this->output
              );
          }
          ++i;
          continue;
        }

        i = this->render_effect_group(i);
      }
    }

    std::size_t render_effect_group(std::size_t start_index) {
      auto& first = plan.surfaces[plan.operations[start_index].index];
      auto capacity = plan.operations.size() - start_index;
      std::vector<wlr_render_texture_options> group_textures;
      std::vector<wlr_render_rect_options> group_rects;
      std::vector<render::EffectGroupItem> group_items;
      std::vector<const FrameSurface*> group_surfaces;
      group_textures.reserve(capacity);
      group_rects.reserve(capacity);
      group_items.reserve(capacity);
      group_surfaces.reserve(capacity);

      std::size_t j = start_index;
      while (j < plan.operations.size()) {
        auto& next_operation = plan.operations[j];
        if (next_operation.kind == FrameOperationKind::Rect) {
          auto& rect = plan.rects[next_operation.index];
          if (rect.owner != first.owner)
            break;
          group_rects.push_back(this->make_rect_options(rect));
          group_items.push_back(
            render::EffectGroupItem { .rect = &group_rects.back() }
          );
          ++j;
          continue;
        }

        auto& item = plan.surfaces[next_operation.index];
        if (item.owner != first.owner || item.effect != first.effect)
          break;
        auto options = this->make_texture_options(item);
        if (options) {
          group_textures.push_back(*options);
          group_items.push_back(
            render::EffectGroupItem { .texture = &group_textures.back() }
          );
          group_surfaces.push_back(&item);
        }
        ++j;
      }

      if (!group_items.empty()) {
        wlr_box rotation_center {
          .x = static_cast<int>(std::lround(first.rotation_center_x)),
          .y = static_cast<int>(std::lround(first.rotation_center_y)),
          .width = 1,
          .height = 1,
        };
        this->output_box(
          this->buffer->width,
          this->buffer->height,
          &rotation_center
        );
        bool rendered = render::render_pass_add_group_effect(
          this->pass,
          group_items.data(),
          group_items.size(),
          first.effect,
          this->output->scale,
          first.rotation,
          static_cast<double>(rotation_center.x),
          static_cast<double>(rotation_center.y)
        );
        if (!rendered) {
          for (auto& item : group_items) {
            if (item.texture)
              wlr_render_pass_add_texture(this->pass, item.texture);
            else if (item.rect)
              wlr_render_pass_add_rect(this->pass, item.rect);
          }
        }
        for (auto* item : group_surfaces) {
          if (item->surface)
            wlr_presentation_surface_textured_on_output(
              item->surface,
              this->output
            );
        }
      }
      return j;
    }

    std::optional<wlr_render_texture_options>
    make_texture_options(const FrameSurface& item) {
      wlr_box dst = item.dst_box;
      this->output_box(this->buffer->width, this->buffer->height, &dst);

      wlr_box cull = dst;
      if (item.rotation == 0.f && item.effect.active()) {
        auto outset = item.effect.outset;
        auto scaled = [&](int value) {
          return static_cast<int>(
            std::ceil(static_cast<float>(value) * this->output->scale)
          );
        };
        auto left = scaled(outset.left);
        auto top = scaled(outset.top);
        auto right = scaled(outset.right);
        auto bottom = scaled(outset.bottom);
        cull.x -= left;
        cull.y -= top;
        cull.width += left + right;
        cull.height += top + bottom;
      }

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
        .src_box = item.src_box,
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

      bool ok = wlr_output_commit_state(this->output, &this->state);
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

bool render_frame(wlr_renderer* renderer, const FramePlan& plan) {
  return FrameRenderer(renderer, plan).execute();
}

} // namespace ura
