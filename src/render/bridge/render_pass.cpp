#include "core/wlr.hpp"
#include "render/bridge/internal.hpp"
#include "render/plan.hpp"
#include "core/log.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <new>
#include <unistd.h>
extern "C" {
#include <wlr/util/transform.h>
}

namespace ura::render::hierro_backend {

namespace {

  void apply_transform(float& x, float& y, wl_output_transform transform) {
    switch (transform) {
      case WL_OUTPUT_TRANSFORM_NORMAL:
        break;
      case WL_OUTPUT_TRANSFORM_90: {
        float nx = -y;
        float ny = x;
        x = nx;
        y = ny;
        break;
      }
      case WL_OUTPUT_TRANSFORM_180:
        x = -x;
        y = -y;
        break;
      case WL_OUTPUT_TRANSFORM_270: {
        float nx = y;
        float ny = -x;
        x = nx;
        y = ny;
        break;
      }
      case WL_OUTPUT_TRANSFORM_FLIPPED:
        x = -x;
        break;
      case WL_OUTPUT_TRANSFORM_FLIPPED_90: {
        float nx = -y;
        float ny = -x;
        x = nx;
        y = ny;
        break;
      }
      case WL_OUTPUT_TRANSFORM_FLIPPED_180:
        y = -y;
        break;
      case WL_OUTPUT_TRANSFORM_FLIPPED_270: {
        float nx = y;
        float ny = x;
        x = nx;
        y = ny;
        break;
      }
    }
  }

  void sample_uv(
    const wlr_fbox& src,
    wl_output_transform transform,
    float u,
    float v,
    float& out_u,
    float& out_v
  ) {
    float x = (u + static_cast<float>(src.x)) * static_cast<float>(src.width);
    float y = (v + static_cast<float>(src.y)) * static_cast<float>(src.height);
    x -= 0.5f;
    y -= 0.5f;
    apply_transform(x, y, transform);
    x += 0.5f;
    y += 0.5f;
    out_u = x;
    out_v = y;
  }

  void append_scissors(
    std::vector<pixman_box32_t>& out,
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
      out.push_back({ x1, y1, x2, y2 });
    }
    pixman_region32_fini(&region);
  }

  // Union of every command's scissors, clamped to the target. An empty
  // scissor list yields an empty box, except on a fresh target where begin()
  // already queued a full-screen clear.
  pixman_box32_t dirty_bounds(
    const std::vector<pixman_box32_t>& scissors,
    int width,
    int height
  ) {
    pixman_box32_t dirty { width, height, 0, 0 };
    for (const auto& scissor : scissors) {
      dirty.x1 = std::min(dirty.x1, scissor.x1);
      dirty.y1 = std::min(dirty.y1, scissor.y1);
      dirty.x2 = std::max(dirty.x2, scissor.x2);
      dirty.y2 = std::max(dirty.y2, scissor.y2);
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

  void assign_pipelines(
    Renderer& renderer,
    vk::Format format,
    std::vector<DrawCommand>& commands
  ) {
    hierro::Pipeline* opaque = nullptr;
    hierro::Pipeline* blend = nullptr;
    for (auto& command : commands) {
      if (command.blend_none) {
        if (!opaque)
          opaque = renderer.pipeline_for(format, true);
        command.pipeline = opaque;
      } else {
        if (!blend)
          blend = renderer.pipeline_for(format, false);
        command.pipeline = blend;
      }
    }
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
  this->commands.clear();
  this->scissors.clear();
  this->waits.clear();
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

  // The render graph uses eLoad so partial-damage frames preserve the rest of
  // the target. A brand-new target needs deterministic contents before that.
  if (!pass->target->initialized) {
    DrawCommand clear;
    clear.blend_none = true;
    clear.instance.dst[0] = 0.f;
    clear.instance.dst[1] = 0.f;
    clear.instance.dst[2] = static_cast<float>(pass->width);
    clear.instance.dst[3] = static_cast<float>(pass->height);
    clear.instance.color[0] = 0.f;
    clear.instance.color[1] = 0.f;
    clear.instance.color[2] = 0.f;
    clear.instance.color[3] = 1.f;
    clear.instance.tex_index = 0;
    clear.instance.samp_index = 0;
    clear.instance.flags = QuadFlagRect;
    const auto offset = static_cast<uint32_t>(pass->scissors.size());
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
    clear.scissor_offset = offset;
    clear.scissor_count = static_cast<uint32_t>(pass->scissors.size()) - offset;
    if (clear.scissor_count > 0)
      pass->commands.push_back(std::move(clear));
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
  const auto offset = static_cast<uint32_t>(this->scissors.size());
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
  const auto count = static_cast<uint32_t>(this->scissors.size()) - offset;
  if (count == 0)
    return;

  DrawCommand command;
  command.blend_none = (options->blend_mode == WLR_RENDER_BLEND_MODE_NONE
                        || options->color.a >= 1.0f)
    && corner_radius <= 0.f && border_width <= 0.f;
  command.instance.dst[0] = static_cast<float>(box.x);
  command.instance.dst[1] = static_cast<float>(box.y);
  command.instance.dst[2] = static_cast<float>(box.width);
  command.instance.dst[3] = static_cast<float>(box.height);
  command.instance.color[0] = options->color.r;
  command.instance.color[1] = options->color.g;
  command.instance.color[2] = options->color.b;
  command.instance.color[3] = options->color.a;
  command.instance.shape[0] = corner_radius;
  command.instance.shape[1] = border_width;
  if (rotation != 0.f) {
    command.instance.transform[0] = static_cast<float>(center_x);
    command.instance.transform[1] = static_cast<float>(center_y);
    command.instance.transform[2] = std::cos(rotation);
    command.instance.transform[3] = std::sin(rotation);
  }
  command.instance.tex_index = 0;
  command.instance.samp_index = 0;
  command.instance.flags = QuadFlagRect;
  command.scissor_offset = offset;
  command.scissor_count = count;
  this->commands.push_back(std::move(command));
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
  const auto offset = static_cast<uint32_t>(this->scissors.size());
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
  const auto count = static_cast<uint32_t>(this->scissors.size()) - offset;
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
  wlr_fbox normalized {
    .x = source.x / static_cast<double>(texture->base.width),
    .y = source.y / static_cast<double>(texture->base.height),
    .width = source.width / static_cast<double>(texture->base.width),
    .height = source.height / static_cast<double>(texture->base.height),
  };

  auto transform = options->transform;
  if (transform & WL_OUTPUT_TRANSFORM_90)
    transform = wlr_output_transform_invert(transform);

  float u00 = 0.f;
  float v00 = 0.f;
  float u10 = 0.f;
  float v10 = 0.f;
  float u01 = 0.f;
  float v01 = 0.f;
  sample_uv(normalized, transform, 0.f, 0.f, u00, v00);
  sample_uv(normalized, transform, 1.f, 0.f, u10, v10);
  sample_uv(normalized, transform, 0.f, 1.f, u01, v01);

  const float alpha = wlr_render_texture_options_get_alpha(options);
  DrawCommand command;
  command.blend_none =
    options->blend_mode == WLR_RENDER_BLEND_MODE_NONE && corner_radius <= 0.f;
  command.instance.dst[0] = static_cast<float>(dst.x);
  command.instance.dst[1] = static_cast<float>(dst.y);
  command.instance.dst[2] = static_cast<float>(dst.width);
  command.instance.dst[3] = static_cast<float>(dst.height);
  command.instance.color[0] = 1.f;
  command.instance.color[1] = 1.f;
  command.instance.color[2] = 1.f;
  command.instance.color[3] = alpha;
  command.instance.shape[0] = corner_radius;
  command.instance.shape[1] = 0.f;
  if (rotation != 0.f) {
    command.instance.transform[0] = static_cast<float>(center_x);
    command.instance.transform[1] = static_cast<float>(center_y);
    command.instance.transform[2] = std::cos(rotation);
    command.instance.transform[3] = std::sin(rotation);
  }
  command.instance.uv0[0] = u00;
  command.instance.uv0[1] = v00;
  command.instance.uvx[0] = u10 - u00;
  command.instance.uvx[1] = v10 - v00;
  command.instance.uvy[0] = u01 - u00;
  command.instance.uvy[1] = v01 - v00;
  command.instance.tex_size[0] = static_cast<float>(texture->base.width);
  command.instance.tex_size[1] = static_cast<float>(texture->base.height);
  command.instance.tex_index = handles->texture;
  command.instance.samp_index = handles->sampler;
  command.instance.flags = 0;
  if (!texture->has_alpha)
    command.instance.flags |= QuadFlagOpaque;
  if (options->filter_mode == WLR_SCALE_FILTER_NEAREST)
    command.instance.flags |= QuadFlagNearest;
  command.scissor_offset = offset;
  command.scissor_count = count;

  if (
    options->wait_timeline && options->wait_point != 0
    && this->renderer->timeline_supported
  ) {
    this->waits.push_back(
      WaitPoint {
        .timeline = options->wait_timeline,
        .point = options->wait_point,
      }
    );
  }
  this->sampled_textures.push_back(texture);
  this->commands.push_back(std::move(command));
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
    && (this->commands.empty() || dirty_w == 0 || dirty_h == 0)
  )
    return this->signal_render_timeline();

  assign_pipelines(renderer, this->target->vk_format, this->commands);

  ImportedWaits waits;
  if (!import_waits(renderer, this->waits, waits))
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

  renderer.current_commands = &this->commands;
  renderer.current_scissors = &this->scissors;
  renderer.current_extent.width = static_cast<uint32_t>(this->width);
  renderer.current_extent.height = static_cast<uint32_t>(this->height);

  hierro::native::vulkan::ExternalRenderTargetDesc target;
  target.image = this->target->image;
  target.image_view = this->target->view;
  target.format = this->target->vk_format;
  target.extent = hierro::Extent2D {
    renderer.current_extent.width,
    renderer.current_extent.height,
  };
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
  uint64_t submit_serial = 0;
  sync.out_submit_serial = &submit_serial;

  auto status = hierro::native::vulkan::render_frame_to_external(
    *renderer.engine,
    target,
    sync
  );
  renderer.current_commands = nullptr;
  renderer.current_scissors = nullptr;
  renderer.current_extent.width = 0;
  renderer.current_extent.height = 0;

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

  for (auto* buffer : sampled_buffers)
    buffer->layout = vk::ImageLayout::eShaderReadOnlyOptimal;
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
      renderer.defer_release(
        submit_serial,
        [device, semaphores = std::move(cleanup)]() mutable {
          for (auto semaphore : semaphores)
            if (semaphore)
              device.destroySemaphore(semaphore);
        }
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
    && (this->commands.empty() || dirty_w == 0 || dirty_h == 0)
  )
    return this->signal_render_timeline();
  assign_pipelines(renderer, this->target->vk_format, this->commands);

  ImportedWaits waits;
  if (!import_waits(renderer, this->waits, waits))
    return false;

  renderer.collect_retired();

  std::vector<hierro::TextureHandle> external_reads;
  std::vector<Buffer*> sampled_buffers;
  collect_external_reads(
    this->sampled_textures,
    external_reads,
    sampled_buffers
  );

  renderer.current_commands = &this->commands;
  renderer.current_scissors = &this->scissors;
  renderer.current_extent.width = static_cast<uint32_t>(this->width);
  renderer.current_extent.height = static_cast<uint32_t>(this->height);

  hierro::native::vulkan::ExternalRenderTargetDesc target;
  target.image = this->target->image;
  target.image_view = this->target->view;
  target.format = this->target->vk_format;
  target.extent = hierro::Extent2D {
    renderer.current_extent.width,
    renderer.current_extent.height,
  };
  target.render_area =
    vk::Rect2D(vk::Offset2D(dirty.x1, dirty.y1), vk::Extent2D(dirty_w, dirty_h));
  target.initial_layout = this->target->layout;
  target.final_layout = vk::ImageLayout::eTransferSrcOptimal;

  hierro::native::vulkan::ExternalSyncDesc sync;
  sync.wait_semaphores = waits.infos;
  sync.wait_idle = false;
  sync.external_read_textures = external_reads;
  uint64_t submit_serial = 0;
  sync.out_submit_serial = &submit_serial;
  sync.post_render =
    [this, dirty, dirty_w,
     dirty_h](vk::CommandBuffer command) -> hierro::Status {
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
    return hierro::Ok();
  };

  auto status = hierro::native::vulkan::render_frame_to_external(
    *renderer.engine,
    target,
    sync
  );
  renderer.current_commands = nullptr;
  renderer.current_scissors = nullptr;
  renderer.current_extent.width = 0;
  renderer.current_extent.height = 0;

  if (!status) {
    ura::log::error("Failed to render SHM frame: {}", status.error().message);
    destroy_waits(renderer, waits);
    return false;
  }

  for (auto* buffer : sampled_buffers)
    buffer->layout = vk::ImageLayout::eShaderReadOnlyOptimal;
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
      auto device = renderer.device();
      renderer.defer_release(
        submit_serial,
        [device, semaphores = std::move(cleanup)]() mutable {
          for (auto semaphore : semaphores)
            if (semaphore)
              device.destroySemaphore(semaphore);
        }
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
