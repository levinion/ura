#include "core/wlr.hpp"
#include "render/bridge/internal.hpp"
#include "render/plan.hpp"
#include "core/log.hpp"
#include <algorithm>
#include <cerrno>
#include <cstring>
#include <linux/dma-buf.h>
#include <new>
#include <poll.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <glm/glm.hpp>

namespace ura::render::hierro_backend {

namespace {

  // wlroots applies the inverse of 90-degree output transforms when sampling
  // textures. Its enum values line up with hierro's dihedral orientation after
  // that inversion: odd transforms swap their 90/270 labels, while flipped
  // variants are self-inverse.
  hierro::ImageTransform image_transform_for(wl_output_transform transform) {
    switch (transform) {
      case WL_OUTPUT_TRANSFORM_NORMAL:
        return hierro::ImageTransform::eNormal;
      case WL_OUTPUT_TRANSFORM_90:
        return hierro::ImageTransform::eRot90;
      case WL_OUTPUT_TRANSFORM_180:
        return hierro::ImageTransform::eRot180;
      case WL_OUTPUT_TRANSFORM_270:
        return hierro::ImageTransform::eRot270;
      case WL_OUTPUT_TRANSFORM_FLIPPED:
        return hierro::ImageTransform::eFlip;
      case WL_OUTPUT_TRANSFORM_FLIPPED_90:
        return hierro::ImageTransform::eFlipRot90;
      case WL_OUTPUT_TRANSFORM_FLIPPED_180:
        return hierro::ImageTransform::eFlipRot180;
      case WL_OUTPUT_TRANSFORM_FLIPPED_270:
        return hierro::ImageTransform::eFlipRot270;
    }
    return hierro::ImageTransform::eNormal;
  }

  glm::vec4 straight_color(const wlr_render_color& color) {
    if (color.a <= 0.f)
      return glm::vec4 { 0.f, 0.f, 0.f, 0.f };
    return glm::vec4 {
      color.r / color.a,
      color.g / color.a,
      color.b / color.a,
      color.a,
    };
  }

  void append_scissors(
    std::vector<hierro::Rect2D>& out,
    int x,
    int y,
    int width,
    int height,
    const pixman_region32_t* clip,
    int target_width,
    int target_height
  ) {
    if (width <= 0 || height <= 0 || target_width <= 0 || target_height <= 0)
      return;

    pixman_region32_t region;
    pixman_region32_init_rect(&region, x, y, width, height);
    if (clip)
      pixman_region32_intersect(&region, &region, clip);

    int count = 0;
    const pixman_box32_t* rectangles =
      pixman_region32_rectangles(&region, &count);
    for (int i = 0; i < count; i++) {
      int x1 = std::max(rectangles[i].x1, 0);
      int y1 = std::max(rectangles[i].y1, 0);
      int x2 = std::min(rectangles[i].x2, target_width);
      int y2 = std::min(rectangles[i].y2, target_height);
      if (x1 >= x2 || y1 >= y2)
        continue;
      out.push_back(
        hierro::Rect2D {
          x1,
          y1,
          static_cast<uint32_t>(x2 - x1),
          static_cast<uint32_t>(y2 - y1),
        }
      );
    }
    pixman_region32_fini(&region);
  }

  void apply_canvas_scissors(
    Renderer& renderer,
    const std::vector<hierro::Rect2D>& scissors,
    std::size_t offset,
    std::size_t count
  ) {
    renderer.canvas->set_scissors(
      std::span<const hierro::Rect2D>(scissors.data() + offset, count)
    );
  }

  // Union of every command's scissors, clamped to the target. An empty
  // scissor list yields an empty box, except on a fresh target where begin()
  // already queued a full-screen clear.
  pixman_box32_t dirty_bounds(
    const std::vector<hierro::Rect2D>& scissors,
    int width,
    int height
  ) {
    pixman_box32_t dirty { width, height, 0, 0 };
    for (const auto& scissor : scissors) {
      dirty.x1 = std::min(dirty.x1, scissor.x);
      dirty.y1 = std::min(dirty.y1, scissor.y);
      dirty.x2 = std::max(
        dirty.x2,
        scissor.x + static_cast<int32_t>(scissor.width)
      );
      dirty.y2 = std::max(
        dirty.y2,
        scissor.y + static_cast<int32_t>(scissor.height)
      );
    }
    dirty.x1 = std::clamp(dirty.x1, 0, width);
    dirty.y1 = std::clamp(dirty.y1, 0, height);
    dirty.x2 = std::clamp(dirty.x2, 0, width);
    dirty.y2 = std::clamp(dirty.y2, 0, height);
    // Normalize the empty case so callers can never derive a wrapping
    // unsigned extent from x2 < x1 or y2 < y1.
    if (dirty.x2 <= dirty.x1 || dirty.y2 <= dirty.y1)
      return pixman_box32_t { 0, 0, 0, 0 };
    return dirty;
  }

  struct ImportedWaits {
    std::vector<vk::Semaphore> semaphores;
    std::vector<vk::SemaphoreSubmitInfo> infos;
  };

  void destroy_waits(Renderer& renderer, ImportedWaits& waits) {
    if (!renderer.engine)
      return;
    auto device = renderer.device();
    for (auto semaphore : waits.semaphores) device.destroySemaphore(semaphore);
    waits.semaphores.clear();
    waits.infos.clear();
  }

  void collect_external_reads(
    const std::vector<Texture*>& sampled_textures,
    std::vector<hierro::TextureHandle>& handles,
    std::vector<Buffer*>& buffers
  ) {
    handles.clear();
    buffers.clear();
    for (auto* texture : sampled_textures) {
      auto* buffer = texture ? texture->buffer : nullptr;
      if (!buffer || !buffer->sampled || !buffer->sampled_handle.valid())
        continue;
      if (std::find(buffers.begin(), buffers.end(), buffer) != buffers.end())
        continue;
      buffers.push_back(buffer);
      handles.push_back(buffer->sampled_handle);
    }
  }

  bool import_waits(
    Renderer& renderer,
    const std::vector<WaitPoint>& source,
    ImportedWaits& output
  ) {
    if (!renderer.engine || source.empty())
      return true;
    auto device = renderer.device();
    std::vector<std::pair<wlr_drm_syncobj_timeline*, uint64_t>> seen;

    for (const auto& wait : source) {
      if (!wait.timeline || wait.point == 0)
        continue;
      bool duplicate = false;
      for (const auto& entry : seen) {
        if (entry.first == wait.timeline && entry.second == wait.point) {
          duplicate = true;
          break;
        }
      }
      if (duplicate)
        continue;
      seen.emplace_back(wait.timeline, wait.point);

      // Static explicit-sync windows keep their last acquire point across
      // subsequent frames. Skip the sync_file export and Vulkan semaphore
      // churn when the producer's GPU work has already signaled.
      bool already_signaled = false;
      if (
        wlr_drm_syncobj_timeline_check(
          wait.timeline,
          wait.point,
          0,
          &already_signaled
        )
        && already_signaled
      ) {
        continue;
      }

      int fd =
        wlr_drm_syncobj_timeline_export_sync_file(wait.timeline, wait.point);
      if (fd < 0) {
        ura::log::error("Failed to export texture wait timeline");
        destroy_waits(renderer, output);
        return false;
      }

      auto semaphore_result = device.createSemaphore({});
      if (semaphore_result.result != vk::Result::eSuccess) {
        close(fd);
        destroy_waits(renderer, output);
        return false;
      }
      auto semaphore = semaphore_result.value;

      auto import_function = renderer.import_semaphore_fd;
      if (!import_function) {
        close(fd);
        ura::log::error("VK_KHR_external_semaphore_fd is not available");
        device.destroySemaphore(semaphore);
        destroy_waits(renderer, output);
        return false;
      }
      VkImportSemaphoreFdInfoKHR import {};
      import.sType = VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_FD_INFO_KHR;
      import.semaphore = static_cast<VkSemaphore>(semaphore);
      import.handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT;
      import.flags = VK_SEMAPHORE_IMPORT_TEMPORARY_BIT;
      import.fd = fd;
      auto result = import_function(static_cast<VkDevice>(device), &import);
      if (result != VK_SUCCESS) {
        close(fd);
        ura::log::error("Failed to import texture wait sync file");
        device.destroySemaphore(semaphore);
        destroy_waits(renderer, output);
        return false;
      }
      vk::SemaphoreSubmitInfo info;
      info.setSemaphore(semaphore).setValue(0).setStageMask(
        vk::PipelineStageFlagBits2::eAllCommands
      );
      output.semaphores.push_back(semaphore);
      output.infos.push_back(info);
    }
    return true;
  }

  bool import_implicit_waits(
    Renderer& renderer,
    const std::vector<Buffer*>& buffers,
    ImportedWaits& output
  ) {
    if (
      !renderer.engine || buffers.empty() || renderer.implicit_sync_unavailable
    )
      return true;
    auto import_function = renderer.import_semaphore_fd;
    if (!import_function) {
      renderer.implicit_sync_unavailable = true;
      ura::log::debug(
        "VK_KHR_external_semaphore_fd is unavailable; skipping DMA-BUF "
        "implicit synchronization"
      );
      return true;
    }
    auto device = renderer.device();

    for (auto* buffer : buffers) {
      if (!buffer || !buffer->buffer || !buffer->imported_dmabuf)
        continue;
      wlr_dmabuf_attributes attrs {};
      if (
        !wlr_buffer_get_dmabuf(buffer->buffer, &attrs) || attrs.n_planes <= 0
        || attrs.fd[0] < 0
      )
        continue;

      dma_buf_export_sync_file exported {
        .flags = DMA_BUF_SYNC_READ,
        .fd = -1,
      };
      if (ioctl(attrs.fd[0], DMA_BUF_IOCTL_EXPORT_SYNC_FILE, &exported) < 0) {
        const int error = errno;
        if (error == ENOTTY || error == EINVAL || error == ENOSYS) {
          renderer.implicit_sync_unavailable = true;
          ura::log::debug(
            "DMA-BUF sync_file export is not supported ({}); skipping "
            "implicit synchronization",
            strerror(error)
          );
          return true;
        }
        ura::log::debug(
          "Failed to export DMA-BUF sync_file ({}); skipping implicit "
          "synchronization",
          strerror(error)
        );
        continue;
      }
      const int fd = exported.fd;
      if (fd < 0)
        continue;

      // A short-lived implicit-sync fence is usually already signaled on
      // reuse. Skip the Vulkan semaphore churn in that case.
      pollfd pfd {};
      pfd.fd = fd;
      pfd.events = POLLIN;
      if (poll(&pfd, 1, 0) > 0 && (pfd.revents & POLLIN)) {
        close(fd);
        continue;
      }

      auto semaphore_result = device.createSemaphore({});
      if (semaphore_result.result != vk::Result::eSuccess) {
        close(fd);
        destroy_waits(renderer, output);
        return false;
      }
      auto semaphore = semaphore_result.value;

      VkImportSemaphoreFdInfoKHR import {};
      import.sType = VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_FD_INFO_KHR;
      import.semaphore = static_cast<VkSemaphore>(semaphore);
      import.handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT;
      import.flags = VK_SEMAPHORE_IMPORT_TEMPORARY_BIT;
      import.fd = fd;
      auto result = import_function(static_cast<VkDevice>(device), &import);
      if (result != VK_SUCCESS) {
        close(fd);
        ura::log::error("Failed to import DMA-BUF wait sync file");
        device.destroySemaphore(semaphore);
        destroy_waits(renderer, output);
        return false;
      }
      vk::SemaphoreSubmitInfo info;
      info.setSemaphore(semaphore).setValue(0).setStageMask(
        vk::PipelineStageFlagBits2::eAllCommands
      );
      output.semaphores.push_back(semaphore);
      output.infos.push_back(info);
    }
    return true;
  }

  void release_foreign_reads(
    Renderer& renderer,
    Buffer* target,
    const std::vector<Buffer*>& buffers,
    vk::CommandBuffer command
  ) {
    if (!renderer.foreign_queue_supported || !renderer.engine)
      return;
    const uint32_t queue_family =
      hierro::native::vulkan::queue_family_index(*renderer.engine);
    std::vector<vk::ImageMemoryBarrier2> barriers;
    barriers.reserve(buffers.size());
    for (auto* buffer : buffers) {
      if (
        !buffer || buffer == target || !buffer->image
        || !buffer->imported_dmabuf
      )
        continue;
      vk::ImageMemoryBarrier2 barrier;
      barrier.setSrcStageMask(vk::PipelineStageFlagBits2::eAllCommands)
        .setSrcAccessMask(vk::AccessFlagBits2::eShaderRead)
        .setDstStageMask(vk::PipelineStageFlagBits2::eBottomOfPipe)
        .setDstAccessMask(vk::AccessFlags2 {})
        .setOldLayout(vk::ImageLayout::eShaderReadOnlyOptimal)
        .setNewLayout(vk::ImageLayout::eGeneral)
        .setSrcQueueFamilyIndex(queue_family)
        .setDstQueueFamilyIndex(VK_QUEUE_FAMILY_FOREIGN_EXT)
        .setImage(buffer->image)
        .setSubresourceRange(
          { vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1 }
        );
      barriers.push_back(barrier);
    }
    if (barriers.empty())
      return;
    command.pipelineBarrier2(
      vk::DependencyInfo {}.setImageMemoryBarriers(barriers)
    );
  }

  void finish_sampled_buffers(
    Renderer& renderer,
    Buffer* target,
    const std::vector<Buffer*>& buffers
  ) {
    const bool foreign_owned = renderer.foreign_queue_supported;
    for (auto* buffer : buffers) {
      if (!buffer || buffer == target)
        continue;
      if (foreign_owned) {
        buffer->layout = vk::ImageLayout::eGeneral;
        if (buffer->sampled_handle.valid()) {
          auto layout_status =
            hierro::native::vulkan::set_external_image_layout(
              renderer.engine->resources(),
              buffer->sampled_handle,
              vk::ImageLayout::eGeneral
            );
          if (!layout_status) {
            ura::log::error(
              "Failed to sync DMA-BUF read layout: {}",
              layout_status.error().message
            );
          }
        }
      } else {
        buffer->layout = vk::ImageLayout::eShaderReadOnlyOptimal;
      }
    }
  }

  bool export_signal_semaphore(
    Renderer& renderer,
    vk::Semaphore semaphore,
    wlr_drm_syncobj_timeline* timeline,
    uint64_t point
  ) {
    if (!renderer.engine || !timeline || point == 0)
      return false;
    auto device = renderer.device();
    auto export_function = renderer.get_semaphore_fd;
    if (!export_function) {
      ura::log::error("VK_KHR_external_semaphore_fd is not available");
      return false;
    }
    VkSemaphoreGetFdInfoKHR info {};
    info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR;
    info.semaphore = static_cast<VkSemaphore>(semaphore);
    info.handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT;
    int fd = -1;
    auto fd_result = export_function(static_cast<VkDevice>(device), &info, &fd);
    if (fd_result != VK_SUCCESS) {
      ura::log::error("Failed to export render signal semaphore");
      return false;
    }
    // Per VK_KHR_external_semaphore_fd, a SYNC_FD export may return
    // VK_SUCCESS with fd == -1 when the semaphore is already signaled:
    // there is no sync file to import, so signal the timeline directly.
    if (fd < 0)
      return wlr_drm_syncobj_timeline_signal(timeline, point);
    bool ok = wlr_drm_syncobj_timeline_import_sync_file(timeline, point, fd);
    close(fd);
    return ok;
  }

  bool submit_cb(wlr_render_pass* pass) {
    return RenderPass::from(pass)->submit();
  }

  void add_texture_cb(
    wlr_render_pass* pass,
    const wlr_render_texture_options* options
  ) {
    RenderPass::from(pass)->add_texture(options);
  }

  void
  add_rect_cb(wlr_render_pass* pass, const wlr_render_rect_options* options) {
    RenderPass::from(pass)->add_rect(options);
  }

  const wlr_render_pass_impl render_pass_impl = {
    .submit = submit_cb,
    .add_texture = add_texture_cb,
    .add_rect = add_rect_cb,
  };

} // namespace

RenderPass* RenderPass::try_from(wlr_render_pass* base) {
  if (!base || base->impl != &render_pass_impl)
    return nullptr;
  return RenderPass::from(base);
}

RenderPass::~RenderPass() {
  this->reset();
}

void RenderPass::reset() {
  if (this->shm_access && this->buffer_ref.get())
    wlr_buffer_end_data_ptr_access(this->buffer_ref.get());
  this->shm_access = false;
  this->shm_data = nullptr;
  this->shm_stride = 0;
  this->buffer_ref = {};
  if (this->signal_timeline) {
    wlr_drm_syncobj_timeline_unref(this->signal_timeline);
    this->signal_timeline = nullptr;
  }
  this->signal_point = 0;
  this->timer = nullptr;
  this->renderer = nullptr;
  this->target = nullptr;
  this->width = 0;
  this->height = 0;
  this->scissors.clear();
  this->has_draws = false;
  this->waits.clear();
  this->implicit_sync_buffers.clear();
  this->sampled_textures.clear();
}

wlr_render_pass* RenderPass::begin(
  Renderer& renderer,
  wlr_buffer* buffer,
  const wlr_buffer_pass_options* options
) {
  if (!buffer)
    return nullptr;

  RenderPass* pass = nullptr;
  if (!renderer.pass_in_use) {
    if (!renderer.cached_pass) {
      renderer.cached_pass.reset(new (std::nothrow) RenderPass());
      if (!renderer.cached_pass)
        return nullptr;
    }
    pass = renderer.cached_pass.get();
    pass->reset();
    pass->pooled = true;
    renderer.pass_in_use = true;
  } else {
    pass = new (std::nothrow) RenderPass();
    if (!pass)
      return nullptr;
    pass->pooled = false;
  }

  auto abort = [&]() -> wlr_render_pass* {
    if (pass->pooled) {
      pass->reset();
      renderer.pass_in_use = false;
    } else {
      delete pass;
    }
    return nullptr;
  };

  wlr_render_pass_init(&pass->base, &render_pass_impl);
  pass->renderer = &renderer;
  pass->buffer_ref = wlr::BufferRef(buffer);
  pass->width = buffer->width;
  pass->height = buffer->height;
  if (pass->width <= 0 || pass->height <= 0)
    return abort();

  if (options) {
    pass->signal_timeline = options->signal_timeline
      ? wlr_drm_syncobj_timeline_ref(options->signal_timeline)
      : nullptr;
    pass->signal_point = options->signal_point;
    if (options->timer)
      pass->timer = URA_WL_CONTAINER_OF(options->timer, RenderTimer, base);
  }

  pass->target = renderer.get_or_create_buffer(buffer);
  if (!pass->target)
    return abort();

  if (pass->target->imported_dmabuf) {
    if (!pass->target->supports_color)
      return abort();
  } else {
    void* data = nullptr;
    uint32_t format = DRM_FORMAT_INVALID;
    size_t stride = 0;
    if (!wlr_buffer_begin_data_ptr_access(
          buffer,
          WLR_BUFFER_DATA_PTR_ACCESS_READ | WLR_BUFFER_DATA_PTR_ACCESS_WRITE,
          &data,
          &format,
          &stride
        )) {
      ura::log::error("SHM render target is not writable");
      return abort();
    }
    if (!data)
      return abort();
    pass->shm_access = true;
    pass->shm_data = data;
    pass->shm_stride = stride;
    if (!pass->target->ensure_shm_target(format))
      return abort();
  }

  if (!renderer.canvas)
    return abort();
  renderer.canvas->begin(
    hierro::Extent2D {
      static_cast<uint32_t>(pass->width),
      static_cast<uint32_t>(pass->height),
    }
  );

  // The render graph uses eLoad so partial-damage frames preserve the rest of
  // the target. A brand-new target needs deterministic contents before that.
  if (!pass->target->initialized) {
    const auto offset = pass->scissors.size();
    append_scissors(
      pass->scissors,
      0,
      0,
      pass->width,
      pass->height,
      nullptr,
      pass->width,
      pass->height
    );
    const auto count = pass->scissors.size() - offset;
    if (count > 0) {
      apply_canvas_scissors(renderer, pass->scissors, offset, count);
      hierro::Draw2DOptions clear_options;
      clear_options.blend = hierro::BlendMode::eNone;
      renderer.canvas->draw_rect(
        hierro::Rect2DF {
          0.f,
          0.f,
          static_cast<float>(pass->width),
          static_cast<float>(pass->height),
        },
        glm::vec4 { 0.f, 0.f, 0.f, 1.f },
        clear_options
      );
      pass->has_draws = true;
    }
  }

  if (pass->timer) {
    clock_gettime(CLOCK_MONOTONIC, &pass->timer->start);
    pass->timer->started = true;
  }
  return &pass->base;
}

void RenderPass::add_rect(const wlr_render_rect_options* options) {
  this->add_rect_rotated(options, 0.f, 0.0, 0.0, 0.f, 0.f);
}

void RenderPass::add_rect_rotated(
  const wlr_render_rect_options* options,
  float rotation,
  double center_x,
  double center_y,
  float corner_radius,
  float border_width
) {
  if (!options)
    return;
  wlr_box box {};
  wlr_render_rect_options_get_box(options, this->buffer_ref.get(), &box);
  if (box.width <= 0 || box.height <= 0)
    return;

  const wlr_box clip_box = rotation != 0.f
    ? ura::rotated_box(box, rotation, center_x, center_y)
    : box;
  const auto offset = this->scissors.size();
  append_scissors(
    this->scissors,
    clip_box.x,
    clip_box.y,
    clip_box.width,
    clip_box.height,
    options->clip,
    this->width,
    this->height
  );
  const auto count = this->scissors.size() - offset;
  if (count == 0)
    return;

  const bool blend_none =
    (options->blend_mode == WLR_RENDER_BLEND_MODE_NONE
     || options->color.a >= 1.0f)
    && corner_radius <= 0.f && border_width <= 0.f;
  hierro::Draw2DOptions draw_options;
  draw_options.rotation = rotation;
  if (rotation != 0.f)
    draw_options.pivot = glm::vec2(
      static_cast<float>(center_x),
      static_cast<float>(center_y)
    );
  draw_options.blend = blend_none ? hierro::BlendMode::eNone
                                  : hierro::BlendMode::ePremultipliedAlpha;

  apply_canvas_scissors(*this->renderer, this->scissors, offset, count);
  const hierro::Rect2DF dst {
    static_cast<float>(box.x),
    static_cast<float>(box.y),
    static_cast<float>(box.width),
    static_cast<float>(box.height),
  };
  const auto color = straight_color(options->color);
  if (border_width > 0.f) {
    this->renderer->canvas->draw_rect_border(
      dst,
      corner_radius,
      border_width,
      color,
      draw_options
    );
  } else if (corner_radius > 0.f) {
    this->renderer->canvas->draw_rect_rounded(
      dst,
      corner_radius,
      color,
      draw_options
    );
  } else {
    this->renderer->canvas->draw_rect(dst, color, draw_options);
  }
  this->has_draws = true;
}

void RenderPass::add_texture(const wlr_render_texture_options* options) {
  this->add_texture_rotated(options, 0.f, 0.0, 0.0, 0.f);
}

void RenderPass::add_texture_rotated(
  const wlr_render_texture_options* options,
  float rotation,
  double center_x,
  double center_y,
  float corner_radius
) {
  if (!options || !options->texture)
    return;
  if (options->texture->renderer != &this->renderer->base)
    return;

  Texture* texture = Texture::from(options->texture);
  if (!texture || (!texture->buffer && !texture->is_shm))
    return;

  hierro::TextureHandles* handles = nullptr;
  wlr_box dst {};
  wlr_render_texture_options_get_dst_box(options, &dst);
  if (dst.width <= 0 || dst.height <= 0)
    return;

  const wlr_box clip_box = rotation != 0.f
    ? ura::rotated_box(dst, rotation, center_x, center_y)
    : dst;
  const auto offset = this->scissors.size();
  append_scissors(
    this->scissors,
    clip_box.x,
    clip_box.y,
    clip_box.width,
    clip_box.height,
    options->clip,
    this->width,
    this->height
  );
  const auto count = this->scissors.size() - offset;
  if (count == 0)
    return;

  Buffer* buffer = texture->buffer;
  if (buffer) {
    if (!buffer->ensure_sampled()) {
      this->scissors.resize(offset);
      return;
    }
    handles = &buffer->bindless;
  } else if (texture->is_shm) {
    if (!texture->shm_handle.valid()) {
      this->scissors.resize(offset);
      return;
    }
    handles = &texture->shm_bindless;
  }
  if (!handles || handles->texture == UINT32_MAX) {
    this->scissors.resize(offset);
    return;
  }

  wlr_fbox source {};
  wlr_render_texture_options_get_src_box(options, &source);
  if (source.width <= 0.0 || source.height <= 0.0) {
    this->scissors.resize(offset);
    return;
  }

  const float alpha = wlr_render_texture_options_get_alpha(options);
  const bool blend_none =
    options->blend_mode == WLR_RENDER_BLEND_MODE_NONE && corner_radius <= 0.f;
  hierro::TextureDrawOptions draw_options;
  draw_options.src = hierro::Rect2DF {
    static_cast<float>(source.x),
    static_cast<float>(source.y),
    static_cast<float>(source.width),
    static_cast<float>(source.height),
  };
  draw_options.transform = image_transform_for(options->transform);
  draw_options.tint = glm::vec4 { 1.f, 1.f, 1.f, alpha };
  draw_options.corner_radius = corner_radius;
  draw_options.rotation = rotation;
  if (rotation != 0.f)
    draw_options.pivot = glm::vec2(
      static_cast<float>(center_x),
      static_cast<float>(center_y)
    );
  draw_options.nearest = options->filter_mode == WLR_SCALE_FILTER_NEAREST;
  draw_options.opaque_alpha = !texture->has_alpha;
  draw_options.premultiplied_source = true;
  draw_options.blend = blend_none ? hierro::BlendMode::eNone
                                  : hierro::BlendMode::ePremultipliedAlpha;

  apply_canvas_scissors(*this->renderer, this->scissors, offset, count);
  this->renderer->canvas->draw_texture(
    *handles,
    hierro::Extent2D {
      static_cast<uint32_t>(texture->base.width),
      static_cast<uint32_t>(texture->base.height),
    },
    hierro::Rect2DF {
      static_cast<float>(dst.x),
      static_cast<float>(dst.y),
      static_cast<float>(dst.width),
      static_cast<float>(dst.height),
    },
    draw_options
  );
  this->has_draws = true;

  const bool uses_explicit_wait = options->wait_timeline
    && options->wait_point != 0 && this->renderer->timeline_supported;
  if (uses_explicit_wait) {
    this->waits.push_back(
      WaitPoint {
        .timeline = options->wait_timeline,
        .point = options->wait_point,
      }
    );
  } else if (buffer && buffer->imported_dmabuf) {
    if (
      std::find(
        this->implicit_sync_buffers.begin(),
        this->implicit_sync_buffers.end(),
        buffer
      ) == this->implicit_sync_buffers.end()
    )
      this->implicit_sync_buffers.push_back(buffer);
  }
  this->sampled_textures.push_back(texture);
}

bool RenderPass::signal_render_timeline() {
  if (!this->signal_timeline || this->signal_point == 0)
    return true;
  return wlr_drm_syncobj_timeline_signal(
    this->signal_timeline,
    this->signal_point
  );
}

bool RenderPass::submit() {
  Renderer* owner = this->renderer;
  const bool is_pooled = this->pooled;
  auto finish = [&]() {
    if (is_pooled) {
      this->reset();
      if (owner)
        owner->pass_in_use = false;
    } else {
      delete this;
    }
  };

  if (!owner || !this->target) {
    finish();
    return false;
  }

  bool ok = this->target->imported_dmabuf ? this->render_dmabuf()
                                          : this->render_shm();

  if (this->timer && this->timer->started) {
    clock_gettime(CLOCK_MONOTONIC, &this->timer->end);
    this->timer->started = false;
  }

  finish();
  return ok;
}

bool RenderPass::render_dmabuf() {
  Renderer& renderer = *this->renderer;
  if (!renderer.engine || !renderer.graph_pass)
    return false;
  if (!this->target->image || !this->target->view)
    return false;

  const auto dirty = dirty_bounds(this->scissors, this->width, this->height);
  const auto dirty_w =
    static_cast<uint32_t>(std::max(0, dirty.x2 - dirty.x1));
  const auto dirty_h =
    static_cast<uint32_t>(std::max(0, dirty.y2 - dirty.y1));
  if (
    this->target->initialized
    && (!this->has_draws || dirty_w == 0 || dirty_h == 0)
  )
    return this->signal_render_timeline();

  ImportedWaits waits;
  if (!import_waits(renderer, this->waits, waits))
    return false;
  if (!import_implicit_waits(renderer, this->implicit_sync_buffers, waits))
    return false;

  renderer.collect_retired();

  std::vector<hierro::TextureHandle> external_reads;
  std::vector<Buffer*> sampled_buffers;
  collect_external_reads(
    this->sampled_textures,
    external_reads,
    sampled_buffers
  );

  auto device = renderer.device();
  vk::Semaphore signal_semaphore = nullptr;
  std::vector<vk::SemaphoreSubmitInfo> signal_infos;
  if (
    renderer.sync_file_supported && this->signal_timeline
    && this->signal_point != 0
  ) {
    vk::ExportSemaphoreCreateInfo export_info;
    export_info.setHandleTypes(
      vk::ExternalSemaphoreHandleTypeFlagBits::eSyncFd
    );
    vk::SemaphoreCreateInfo semaphore_info;
    semaphore_info.setPNext(&export_info);
    auto semaphore_result = device.createSemaphore(semaphore_info);
    if (semaphore_result.result != vk::Result::eSuccess) {
      destroy_waits(renderer, waits);
      return false;
    }
    signal_semaphore = semaphore_result.value;
    vk::SemaphoreSubmitInfo info;
    info.setSemaphore(signal_semaphore)
      .setValue(0)
      .setStageMask(vk::PipelineStageFlagBits2::eAllCommands);
    signal_infos.push_back(info);
  }

  const hierro::Extent2D extent {
    static_cast<uint32_t>(this->width),
    static_cast<uint32_t>(this->height),
  };

  hierro::native::vulkan::ExternalRenderTargetDesc target;
  target.image = this->target->image;
  target.image_view = this->target->view;
  target.format = this->target->vk_format;
  target.extent = extent;
  target.render_area =
    vk::Rect2D(vk::Offset2D(dirty.x1, dirty.y1), vk::Extent2D(dirty_w, dirty_h));
  target.initial_layout = this->target->layout;
  target.final_layout = vk::ImageLayout::eGeneral;
  target.foreign_queue_family = renderer.foreign_queue_supported
    ? VK_QUEUE_FAMILY_FOREIGN_EXT
    : VK_QUEUE_FAMILY_IGNORED;

  hierro::native::vulkan::ExternalSyncDesc sync;
  sync.wait_semaphores = waits.infos;
  sync.signal_semaphores = signal_infos;
  sync.wait_idle = false;
  sync.external_read_textures = external_reads;
  sync.external_read_src_queue_family = renderer.foreign_queue_supported
    ? VK_QUEUE_FAMILY_FOREIGN_EXT
    : VK_QUEUE_FAMILY_IGNORED;
  if (renderer.foreign_queue_supported && !sampled_buffers.empty()) {
    sync.post_render = [this, &sampled_buffers](
                         vk::CommandBuffer command
                       ) -> hierro::Status {
      release_foreign_reads(
        *this->renderer,
        this->target,
        sampled_buffers,
        command
      );
      return hierro::Ok();
    };
  }
  uint64_t submit_serial = 0;
  sync.out_submit_serial = &submit_serial;

  auto status = hierro::native::vulkan::render_frame_to_external(
    *renderer.engine,
    target,
    sync
  );

  if (!status) {
    // With wait_idle=false a failed render_frame_to_external submitted
    // nothing to the GPU, so the semaphores are safe to destroy now.
    ura::log::error(
      "Failed to render DMA-BUF frame: {}",
      status.error().message
    );
    if (signal_semaphore)
      device.destroySemaphore(signal_semaphore);
    destroy_waits(renderer, waits);
    return false;
  }

  finish_sampled_buffers(renderer, this->target, sampled_buffers);
  for (auto* texture : this->sampled_textures)
    texture->last_used_serial = submit_serial;
  this->target->layout = vk::ImageLayout::eGeneral;
  if (this->target->sampled_handle.valid()) {
    auto layout_status = hierro::native::vulkan::set_external_image_layout(
      renderer.engine->resources(),
      this->target->sampled_handle,
      vk::ImageLayout::eGeneral
    );
    if (!layout_status) {
      ura::log::error(
        "Failed to sync DMA-BUF target layout: {}",
        layout_status.error().message
      );
    }
  }

  bool signaled = false;
  if (signal_semaphore) {
    signaled = export_signal_semaphore(
      renderer,
      signal_semaphore,
      this->signal_timeline,
      this->signal_point
    );
  }

  {
    std::vector<vk::Semaphore> cleanup = std::move(waits.semaphores);
    waits.semaphores.clear();
    waits.infos.clear();
    if (signal_semaphore)
      cleanup.push_back(signal_semaphore);
    if (!cleanup.empty()) {
      hierro::native::vulkan::defer_destroy_semaphores(
        *renderer.engine,
        submit_serial,
        std::move(cleanup)
      );
    }
  }

  if (!signaled) {
    // No explicit syncobj timeline was exported for KMS to wait on
    // (common without an output wait timeline), so the DMA-BUF could
    // be scanned out before this frame's GPU work finished. Wait for
    // the frame serial on the CPU before returning; the caller commits
    // the output immediately after.
    (void)renderer.wait_serial(submit_serial);
    signaled = this->signal_render_timeline();
  }

  this->target->initialized = true;
  return signaled;
}

bool RenderPass::render_shm() {
  Renderer& renderer = *this->renderer;
  if (!renderer.engine || !renderer.graph_pass || !this->target->image)
    return false;
  if (!this->target->readback || !this->target->readback_mapped)
    return false;

  const auto dirty = dirty_bounds(this->scissors, this->width, this->height);
  const auto dirty_w =
    static_cast<uint32_t>(std::max(0, dirty.x2 - dirty.x1));
  const auto dirty_h =
    static_cast<uint32_t>(std::max(0, dirty.y2 - dirty.y1));
  if (
    this->target->initialized
    && (!this->has_draws || dirty_w == 0 || dirty_h == 0)
  )
    return this->signal_render_timeline();

  ImportedWaits waits;
  if (!import_waits(renderer, this->waits, waits))
    return false;
  if (!import_implicit_waits(renderer, this->implicit_sync_buffers, waits))
    return false;

  renderer.collect_retired();

  std::vector<hierro::TextureHandle> external_reads;
  std::vector<Buffer*> sampled_buffers;
  collect_external_reads(
    this->sampled_textures,
    external_reads,
    sampled_buffers
  );

  const hierro::Extent2D extent {
    static_cast<uint32_t>(this->width),
    static_cast<uint32_t>(this->height),
  };

  hierro::native::vulkan::ExternalRenderTargetDesc target;
  target.image = this->target->image;
  target.image_view = this->target->view;
  target.format = this->target->vk_format;
  target.extent = extent;
  target.render_area =
    vk::Rect2D(vk::Offset2D(dirty.x1, dirty.y1), vk::Extent2D(dirty_w, dirty_h));
  target.initial_layout = this->target->layout;
  target.final_layout = vk::ImageLayout::eTransferSrcOptimal;

  hierro::native::vulkan::ExternalSyncDesc sync;
  sync.wait_semaphores = waits.infos;
  sync.wait_idle = false;
  sync.external_read_textures = external_reads;
  sync.external_read_src_queue_family = renderer.foreign_queue_supported
    ? VK_QUEUE_FAMILY_FOREIGN_EXT
    : VK_QUEUE_FAMILY_IGNORED;
  uint64_t submit_serial = 0;
  sync.out_submit_serial = &submit_serial;
  sync.post_render =
    [this, dirty, dirty_w, dirty_h, &sampled_buffers](
      vk::CommandBuffer command
    ) -> hierro::Status {
    vk::ImageMemoryBarrier2 to_transfer;
    to_transfer.setSrcStageMask(vk::PipelineStageFlagBits2::eAllCommands)
      .setSrcAccessMask(vk::AccessFlagBits2::eMemoryWrite)
      .setDstStageMask(vk::PipelineStageFlagBits2::eTransfer)
      .setDstAccessMask(vk::AccessFlagBits2::eTransferRead)
      .setOldLayout(vk::ImageLayout::eTransferSrcOptimal)
      .setNewLayout(vk::ImageLayout::eTransferSrcOptimal)
      .setImage(this->target->image)
      .setSubresourceRange({ vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1 });
    command.pipelineBarrier2(
      vk::DependencyInfo {}.setImageMemoryBarriers(to_transfer)
    );

    vk::BufferImageCopy region;
    region.setBufferOffset(0)
      .setBufferRowLength(0)
      .setBufferImageHeight(0)
      .setImageSubresource({ vk::ImageAspectFlagBits::eColor, 0, 0, 1 })
      .setImageOffset({ dirty.x1, dirty.y1, 0 })
      .setImageExtent({ dirty_w, dirty_h, 1 });
    command.copyImageToBuffer(
      this->target->image,
      vk::ImageLayout::eTransferSrcOptimal,
      this->target->readback,
      region
    );

    vk::ImageMemoryBarrier2 to_general;
    to_general.setSrcStageMask(vk::PipelineStageFlagBits2::eTransfer)
      .setSrcAccessMask(vk::AccessFlagBits2::eTransferRead)
      .setDstStageMask(vk::PipelineStageFlagBits2::eAllCommands)
      .setDstAccessMask(vk::AccessFlagBits2::eMemoryRead)
      .setOldLayout(vk::ImageLayout::eTransferSrcOptimal)
      .setNewLayout(vk::ImageLayout::eGeneral)
      .setImage(this->target->image)
      .setSubresourceRange({ vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1 });
    command.pipelineBarrier2(
      vk::DependencyInfo {}.setImageMemoryBarriers(to_general)
    );

    vk::BufferMemoryBarrier2 to_host;
    to_host.setSrcStageMask(vk::PipelineStageFlagBits2::eTransfer)
      .setSrcAccessMask(vk::AccessFlagBits2::eTransferWrite)
      .setDstStageMask(vk::PipelineStageFlagBits2::eHost)
      .setDstAccessMask(vk::AccessFlagBits2::eHostRead)
      .setBuffer(this->target->readback)
      .setOffset(0)
      .setSize(VK_WHOLE_SIZE);
    command.pipelineBarrier2(
      vk::DependencyInfo {}.setBufferMemoryBarriers(to_host)
    );
    release_foreign_reads(
      *this->renderer,
      this->target,
      sampled_buffers,
      command
    );
    return hierro::Ok();
  };

  auto status = hierro::native::vulkan::render_frame_to_external(
    *renderer.engine,
    target,
    sync
  );

  if (!status) {
    ura::log::error("Failed to render SHM frame: {}", status.error().message);
    destroy_waits(renderer, waits);
    return false;
  }

  finish_sampled_buffers(renderer, this->target, sampled_buffers);
  for (auto* texture : this->sampled_textures)
    texture->last_used_serial = submit_serial;
  this->target->layout = vk::ImageLayout::eGeneral;
  if (this->target->sampled_handle.valid()) {
    auto layout_status = hierro::native::vulkan::set_external_image_layout(
      renderer.engine->resources(),
      this->target->sampled_handle,
      vk::ImageLayout::eGeneral
    );
    if (!layout_status) {
      ura::log::error(
        "Failed to sync DMA-BUF target layout: {}",
        layout_status.error().message
      );
    }
  }

  {
    std::vector<vk::Semaphore> cleanup = std::move(waits.semaphores);
    waits.semaphores.clear();
    waits.infos.clear();
    if (!cleanup.empty()) {
      hierro::native::vulkan::defer_destroy_semaphores(
        *renderer.engine,
        submit_serial,
        std::move(cleanup)
      );
    }
  }

  if (!renderer.wait_serial(submit_serial))
    return false;

  // The local image was created with the VkFormat whose memory order matches
  // the target DRM fourcc, so the readback rows are already in the output
  // layout (for example B8G8R8A8 for DRM_FORMAT_ARGB8888 on little-endian).
  const size_t row_bytes = static_cast<size_t>(this->width) * 4;
  if (this->shm_stride < row_bytes) {
    ura::log::error("SHM render target stride is too small");
    return false;
  }
  const size_t copy_bytes = static_cast<size_t>(dirty_w) * 4;
  const size_t x_bytes = static_cast<size_t>(dirty.x1) * 4;
  const auto* source =
    static_cast<const uint8_t*>(this->target->readback_mapped);
  auto* destination = static_cast<uint8_t*>(this->shm_data);
  for (int32_t y = 0; y < static_cast<int32_t>(dirty_h); y++) {
    memcpy(
      destination
        + static_cast<size_t>(dirty.y1 + y) * this->shm_stride + x_bytes,
      source + static_cast<size_t>(y) * copy_bytes,
      copy_bytes
    );
  }

  this->target->initialized = true;
  return this->signal_render_timeline();
}

} // namespace ura::render::hierro_backend
