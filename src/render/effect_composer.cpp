#include "render/internal/renderer.hpp"
#include "core/log.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <string>
#include <vector>

extern "C" {
#include <wlr/util/transform.h>
}

namespace ura::render::hierro_backend {

namespace {

  constexpr uint32_t kMaxEffectSamplers = 16;

  struct SourcePush {
    float dst[4] {};
    float uv0[2] { 0.f, 0.f };
    float uvx[2] { 1.f, 0.f };
    float uvy[2] { 0.f, 1.f };
    float pad0[2] {};
    float color[4] { 1.f, 1.f, 1.f, 1.f };
    float target[2] {};
    uint32_t flags = 0;
    uint32_t pad1 = 0;
  };

  static_assert(sizeof(SourcePush) == 80);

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
    const std::vector<pixman_box32_t>& clip,
    int target_width,
    int target_height
  ) {
    if (width <= 0 || height <= 0)
      return;
    pixman_region32_t region;
    pixman_region32_init_rect(&region, x, y, width, height);
    if (!clip.empty()) {
      pixman_region32_t clip_region;
      pixman_region32_init_rects(
        &clip_region,
        clip.data(),
        static_cast<int>(clip.size())
      );
      pixman_region32_intersect(&region, &region, &clip_region);
      pixman_region32_fini(&clip_region);
    }
    int count = 0;
    const pixman_box32_t* rectangles =
      pixman_region32_rectangles(&region, &count);
    for (int i = 0; i < count; i++) {
      int x1 = std::max(rectangles[i].x1, 0);
      int y1 = std::max(rectangles[i].y1, 0);
      int x2 = std::min(rectangles[i].x2, target_width);
      int y2 = std::min(rectangles[i].y2, target_height);
      if (x1 < x2 && y1 < y2)
        out.push_back({ x1, y1, x2, y2 });
    }
    pixman_region32_fini(&region);
  }

  wlr_box rotated_bounds(
    const wlr_box& box,
    float rotation,
    double center_x,
    double center_y
  ) {
    if (rotation == 0.f)
      return box;
    auto corner = [&](double x, double y) {
      auto c = std::cos(rotation);
      auto s = std::sin(rotation);
      auto dx = x - center_x;
      auto dy = y - center_y;
      return std::array<double, 2> {
        center_x + dx * c - dy * s,
        center_y + dx * s + dy * c,
      };
    };
    auto p0 = corner(box.x, box.y);
    auto p1 = corner(box.x + box.width, box.y);
    auto p2 = corner(box.x + box.width, box.y + box.height);
    auto p3 = corner(box.x, box.y + box.height);
    auto left = std::min({ p0[0], p1[0], p2[0], p3[0] });
    auto top = std::min({ p0[1], p1[1], p2[1], p3[1] });
    auto right = std::max({ p0[0], p1[0], p2[0], p3[0] });
    auto bottom = std::max({ p0[1], p1[1], p2[1], p3[1] });
    return {
      static_cast<int>(std::floor(left)),
      static_cast<int>(std::floor(top)),
      static_cast<int>(std::ceil(right) - std::floor(left)),
      static_cast<int>(std::ceil(bottom) - std::floor(top)),
    };
  }

  uint32_t uniform_byte_size(EffectUniformType type) {
    switch (type) {
      case EffectUniformType::Float:
      case EffectUniformType::Int:
      case EffectUniformType::Bool:
        return 4;
      case EffectUniformType::Vec2:
        return 8;
      case EffectUniformType::Vec3:
        return 12;
      case EffectUniformType::Vec4:
        return 16;
    }
    return 4;
  }

  void write_uniform(uint8_t* destination, const EffectUniform& uniform) {
    auto* values = uniform.values.data();
    switch (uniform.type) {
      case EffectUniformType::Float:
        memcpy(destination, &values[0], sizeof(float));
        break;
      case EffectUniformType::Int: {
        int32_t value = static_cast<int32_t>(values[0]);
        memcpy(destination, &value, sizeof(value));
        break;
      }
      case EffectUniformType::Bool: {
        uint32_t value = values[0] != 0.f ? 1u : 0u;
        memcpy(destination, &value, sizeof(value));
        break;
      }
      case EffectUniformType::Vec2:
        memcpy(destination, values, sizeof(float) * 2);
        break;
      case EffectUniformType::Vec3:
        memcpy(destination, values, sizeof(float) * 3);
        break;
      case EffectUniformType::Vec4:
        memcpy(destination, values, sizeof(float) * 4);
        break;
    }
  }

} // namespace

EffectManager::EffectManager(Renderer& renderer) : renderer(&renderer) {}

bool EffectManager::ensure_target(EffectTarget& target, int width, int height) {
  if (
    target.image && target.width == width && target.height == height
    && target.registered
  ) {
    return true;
  }
  if (target.image)
    this->destroy_target(target);

  auto limits = this->renderer->physical_device().getProperties().limits;
  if (
    static_cast<uint32_t>(width) > limits.maxImageDimension2D
    || static_cast<uint32_t>(height) > limits.maxImageDimension2D
  ) {
    return false;
  }

  if (!this->renderer->create_local_image(
        vk::Format::eR8G8B8A8Unorm,
        static_cast<uint32_t>(width),
        static_cast<uint32_t>(height),
        vk::ImageUsageFlagBits::eColorAttachment
          | vk::ImageUsageFlagBits::eSampled
          | vk::ImageUsageFlagBits::eTransferSrc,
        target.image,
        target.memory,
        target.view
      )) {
    return false;
  }
  target.width = width;
  target.height = height;
  if (!this->renderer->transition_image(
        target.image,
        vk::ImageLayout::eUndefined,
        vk::ImageLayout::eShaderReadOnlyOptimal,
        vk::PipelineStageFlagBits2::eTopOfPipe,
        vk::AccessFlags2 {},
        vk::PipelineStageFlagBits2::eFragmentShader,
        vk::AccessFlagBits2::eShaderRead
      )) {
    this->destroy_target(target);
    return false;
  }
  target.layout = vk::ImageLayout::eShaderReadOnlyOptimal;

  auto name =
    "ura-effect-target-" + std::to_string(this->renderer->next_texture_name++);
  hierro::native::vulkan::ExternalImageViewDesc desc;
  desc.image = target.image;
  desc.image_view = target.view;
  desc.format = vk::Format::eR8G8B8A8Unorm;
  desc.extent = {
    static_cast<uint32_t>(width),
    static_cast<uint32_t>(height),
  };
  desc.sampler = hierro::Sampler::eLinearClamp;
  auto handle = hierro::native::vulkan::import_external_image(
    *this->renderer->engine,
    this->renderer->engine->resources(),
    name,
    desc
  );
  if (!handle) {
    ura::log::error(
      "Failed to register effect target: {}",
      handle.error().message
    );
    this->destroy_target(target);
    return false;
  }
  auto* texture = this->renderer->engine->resources().get(*handle);
  if (!texture) {
    (void)this->renderer->engine->resources().destroy(*handle);
    this->destroy_target(target);
    return false;
  }
  auto bindless = texture->handles();
  if (!bindless) {
    (void)this->renderer->engine->resources().destroy(*handle);
    this->destroy_target(target);
    return false;
  }
  target.imported = *handle;
  target.bindless = *bindless;
  target.registered = true;
  return true;
}

bool EffectManager::acquire_targets(
  EffectJob& job,
  std::size_t count,
  int width,
  int height
) {
  job.targets.clear();
  job.targets.reserve(count);
  for (std::size_t i = 0; i < count; i++) {
    EffectTarget* selected = nullptr;
    for (auto& target : this->target_pool) {
      if (
        !target->in_use && target->width == width && target->height == height
        && target->registered
      ) {
        selected = target.get();
        break;
      }
    }
    if (!selected) {
      for (auto& target : this->target_pool) {
        if (!target->in_use) {
          selected = target.get();
          break;
        }
      }
    }
    if (!selected) {
      this->target_pool.push_back(std::make_unique<EffectTarget>());
      selected = this->target_pool.back().get();
    }
    if (!this->ensure_target(*selected, width, height)) {
      this->release_targets(job);
      return false;
    }
    selected->in_use = true;
    job.targets.push_back(selected);
  }
  return true;
}

void EffectManager::release_targets(EffectJob& job) {
  for (auto* target : job.targets) {
    if (target)
      target->in_use = false;
  }
  job.targets.clear();
}

void EffectManager::release(RenderPass& pass) {
  for (auto& job : pass.effect_jobs) this->release_targets(job);
}

void EffectManager::destroy_target(EffectTarget& target) {
  if (!this->renderer || !this->renderer->engine)
    return;
  auto device = this->renderer->device();
  (void)device.waitIdle();
  if (target.registered) {
    (void)hierro::native::vulkan::unregister_external_image(
      this->renderer->engine->resources(),
      target.imported
    );
    target.registered = false;
  }
  if (target.view) {
    device.destroyImageView(target.view);
    target.view = nullptr;
  }
  if (target.image) {
    device.destroyImage(target.image);
    target.image = nullptr;
  }
  if (target.memory) {
    device.freeMemory(target.memory);
    target.memory = nullptr;
  }
  target.width = 0;
  target.height = 0;
  target.layout = vk::ImageLayout::eUndefined;
}

bool EffectManager::compose(
  RenderPass& pass,
  const EffectGroupItem* items,
  std::size_t count,
  const EffectInstance& effect,
  float scale,
  float rotation,
  double rotation_center_x,
  double rotation_center_y
) {
  if (!items || count == 0)
    return false;
  if (!effect.active() && rotation == 0.f)
    return false;

  wlr_box union_box {};
  bool has_box = false;
  const pixman_region32_t* clip_region = nullptr;
  for (std::size_t i = 0; i < count; i++) {
    if (items[i].texture) {
      auto* options = items[i].texture;
      if (!options->texture)
        continue;
      if (options->texture->renderer != &pass.renderer->base)
        continue;
      wlr_box dst {};
      wlr_render_texture_options_get_dst_box(options, &dst);
      if (dst.width <= 0 || dst.height <= 0)
        continue;
      if (!clip_region)
        clip_region = options->clip;
      if (!has_box) {
        union_box = dst;
        has_box = true;
      } else {
        auto right = std::max(union_box.x + union_box.width, dst.x + dst.width);
        auto bottom =
          std::max(union_box.y + union_box.height, dst.y + dst.height);
        union_box.x = std::min(union_box.x, dst.x);
        union_box.y = std::min(union_box.y, dst.y);
        union_box.width = right - union_box.x;
        union_box.height = bottom - union_box.y;
      }
    } else if (items[i].rect) {
      wlr_box dst {};
      wlr_render_rect_options_get_box(items[i].rect, pass.buffer, &dst);
      if (dst.width <= 0 || dst.height <= 0)
        continue;
      if (!clip_region)
        clip_region = items[i].rect->clip;
      if (!has_box) {
        union_box = dst;
        has_box = true;
      } else {
        auto right = std::max(union_box.x + union_box.width, dst.x + dst.width);
        auto bottom =
          std::max(union_box.y + union_box.height, dst.y + dst.height);
        union_box.x = std::min(union_box.x, dst.x);
        union_box.y = std::min(union_box.y, dst.y);
        union_box.width = right - union_box.x;
        union_box.height = bottom - union_box.y;
      }
    }
  }
  if (!has_box)
    return false;

  auto scale_outset = [&](int value) {
    if (value <= 0)
      return 0;
    return static_cast<int>(
      std::ceil(static_cast<float>(value) * std::max(scale, 0.f))
    );
  };
  PaintOutset outset {
    .left = scale_outset(effect.outset.left),
    .top = scale_outset(effect.outset.top),
    .right = scale_outset(effect.outset.right),
    .bottom = scale_outset(effect.outset.bottom),
  };
  wlr_box target_box = outset.apply(union_box);
  if (target_box.width <= 0 || target_box.height <= 0)
    return false;

  if (effect.active() && !this->ensure_program(effect))
    return false;

  std::size_t target_count =
    effect.active() ? effect.pipeline->passes.size() + 1 : 1;
  target_count = std::max<std::size_t>(target_count, 1);
  EffectJob job;
  job.effect = effect;
  job.scale = scale;
  job.rotation = rotation;
  job.rotation_center_x = rotation_center_x;
  job.rotation_center_y = rotation_center_y;
  job.target_box = target_box;
  job.blend_none = false;
  job.alpha = 1.f;

  if (clip_region) {
    int rectangles = 0;
    const auto* boxes = pixman_region32_rectangles(clip_region, &rectangles);
    for (int i = 0; i < rectangles; i++) job.clip.push_back(boxes[i]);
  }

  for (std::size_t i = 0; i < count; i++) {
    if (items[i].texture) {
      auto* options = items[i].texture;
      if (!options->texture)
        continue;
      if (options->texture->renderer != &pass.renderer->base)
        continue;
      Texture* texture = Texture::from(options->texture);
      if (!texture)
        continue;
      vk::ImageView view = nullptr;
      if (texture->buffer) {
        if (
          !texture->buffer->ensure_sampled()
          || !texture->buffer->ensure_sampled_layout()
        )
          continue;
        view = texture->buffer->view;
      } else if (texture->is_shm) {
        if (!texture->ensure_sampled_layout())
          continue;
        view = texture->view;
      }
      if (!view)
        continue;

      wlr_box dst {};
      wlr_render_texture_options_get_dst_box(options, &dst);
      if (dst.width <= 0 || dst.height <= 0)
        continue;

      wlr_fbox source {};
      wlr_render_texture_options_get_src_box(options, &source);
      if (source.width <= 0.0 || source.height <= 0.0)
        continue;
      wlr_fbox normalized {
        .x = source.x / static_cast<double>(texture->base.width),
        .y = source.y / static_cast<double>(texture->base.height),
        .width = source.width / static_cast<double>(texture->base.width),
        .height = source.height / static_cast<double>(texture->base.height),
      };
      auto transform = options->transform;
      if (transform & WL_OUTPUT_TRANSFORM_90)
        transform = wlr_output_transform_invert(transform);

      EffectItem item;
      item.texture = texture;
      item.dst = {
        .x = dst.x - target_box.x,
        .y = dst.y - target_box.y,
        .width = dst.width,
        .height = dst.height,
      };
      sample_uv(normalized, transform, 0.f, 0.f, item.uv0[0], item.uv0[1]);
      float u10 = 0.f;
      float v10 = 0.f;
      float u01 = 0.f;
      float v01 = 0.f;
      sample_uv(normalized, transform, 1.f, 0.f, u10, v10);
      sample_uv(normalized, transform, 0.f, 1.f, u01, v01);
      item.uvx[0] = u10 - item.uv0[0];
      item.uvx[1] = v10 - item.uv0[1];
      item.uvy[0] = u01 - item.uv0[0];
      item.uvy[1] = v01 - item.uv0[1];
      item.alpha = wlr_render_texture_options_get_alpha(options);
      item.blend_none = options->blend_mode == WLR_RENDER_BLEND_MODE_NONE;
      item.opaque = !texture->has_alpha;
      if (options->wait_timeline && options->wait_point != 0) {
        item.wait = {
          .timeline = options->wait_timeline,
          .point = options->wait_point,
        };
        pass.effect_waits.push_back(item.wait);
      }
      job.items.push_back(item);
    } else if (items[i].rect) {
      auto* options = items[i].rect;
      wlr_box dst {};
      wlr_render_rect_options_get_box(options, pass.buffer, &dst);
      if (dst.width <= 0 || dst.height <= 0)
        continue;
      EffectItem item;
      item.is_rect = true;
      item.dst = {
        .x = dst.x - target_box.x,
        .y = dst.y - target_box.y,
        .width = dst.width,
        .height = dst.height,
      };
      item.rect_color = options->color;
      item.blend_none = options->blend_mode == WLR_RENDER_BLEND_MODE_NONE
        || options->color.a >= 1.f;
      job.items.push_back(item);
    }
  }

  if (job.items.empty())
    return false;
  if (!this->acquire_targets(
        job,
        target_count,
        target_box.width,
        target_box.height
      )) {
    return false;
  }

  if (effect.active()) {
    for (const auto& effect_pass : effect.pipeline->passes) {
      for (const auto& input : effect_pass.inputs) {
        if (input.texture)
          (void)this->ensure_texture(input.texture);
      }
    }
  }

  auto& target = *job.targets[target_count - 1];
  if (!target.registered) {
    this->release_targets(job);
    return false;
  }

  DrawCommand composite;
  composite.blend_none = false;
  composite.instance.dst[0] = static_cast<float>(target_box.x);
  composite.instance.dst[1] = static_cast<float>(target_box.y);
  composite.instance.dst[2] = static_cast<float>(target_box.width);
  composite.instance.dst[3] = static_cast<float>(target_box.height);
  composite.instance.color[0] = 1.f;
  composite.instance.color[1] = 1.f;
  composite.instance.color[2] = 1.f;
  composite.instance.color[3] = 1.f;
  composite.instance.uv0[0] = 0.f;
  composite.instance.uv0[1] = 0.f;
  composite.instance.uvx[0] = 1.f;
  composite.instance.uvx[1] = 0.f;
  composite.instance.uvy[0] = 0.f;
  composite.instance.uvy[1] = 1.f;
  composite.instance.tex_size[0] = static_cast<float>(target_box.width);
  composite.instance.tex_size[1] = static_cast<float>(target_box.height);
  composite.instance.tex_index = target.bindless.texture;
  composite.instance.samp_index = target.bindless.sampler;
  composite.instance.flags = 0;
  composite.instance.transform[0] = static_cast<float>(rotation_center_x);
  composite.instance.transform[1] = static_cast<float>(rotation_center_y);
  composite.instance.transform[2] = std::cos(rotation);
  composite.instance.transform[3] = std::sin(rotation);

  wlr_box bounds =
    rotated_bounds(target_box, rotation, rotation_center_x, rotation_center_y);
  append_scissors(
    composite.scissors,
    bounds.x,
    bounds.y,
    bounds.width,
    bounds.height,
    job.clip,
    pass.width,
    pass.height
  );
  if (composite.scissors.empty()) {
    this->release_targets(job);
    return false;
  }

  pass.effect_jobs.push_back(std::move(job));
  pass.commands.push_back(std::move(composite));
  return true;
}

vk::DescriptorSet EffectManager::allocate_source_set() {
  auto device = this->renderer->device();
  std::array<vk::DescriptorSetLayout, 1> layouts { this->source_set_layout };
  auto result = device.allocateDescriptorSets(
    vk::DescriptorSetAllocateInfo()
      .setDescriptorPool(this->source_pool)
      .setSetLayouts(layouts)
  );
  if (result.result != vk::Result::eSuccess)
    return nullptr;
  return result.value.front();
}

vk::DescriptorSet EffectManager::allocate_effect_set() {
  auto device = this->renderer->device();
  std::array<vk::DescriptorSetLayout, 1> layouts { this->effect_set_layout };
  auto result = device.allocateDescriptorSets(
    vk::DescriptorSetAllocateInfo()
      .setDescriptorPool(this->effect_pool)
      .setSetLayouts(layouts)
  );
  if (result.result != vk::Result::eSuccess)
    return nullptr;
  return result.value.front();
}

void EffectManager::write_source_descriptor(
  vk::DescriptorSet set,
  vk::ImageView view
) {
  vk::DescriptorImageInfo image;
  image.setSampler(this->sampler)
    .setImageView(view)
    .setImageLayout(vk::ImageLayout::eShaderReadOnlyOptimal);
  vk::WriteDescriptorSet write;
  write.setDstSet(set)
    .setDstBinding(0)
    .setDescriptorType(vk::DescriptorType::eCombinedImageSampler)
    .setDescriptorCount(1)
    .setImageInfo(image);
  this->renderer->device().updateDescriptorSets(write, {});
}

void EffectManager::write_effect_descriptor(
  vk::DescriptorSet set,
  const std::vector<vk::ImageView>& views,
  vk::Buffer uniform,
  vk::DeviceSize range
) {
  vk::DescriptorBufferInfo buffer;
  buffer.setBuffer(uniform).setOffset(0).setRange(range);
  vk::WriteDescriptorSet uniform_write;
  uniform_write.setDstSet(set)
    .setDstBinding(0)
    .setDescriptorType(vk::DescriptorType::eUniformBufferDynamic)
    .setDescriptorCount(1)
    .setBufferInfo(buffer);

  std::array<vk::DescriptorImageInfo, kMaxEffectSamplers> images {};
  for (uint32_t i = 0; i < kMaxEffectSamplers; i++) {
    auto view = i < views.size() && views[i] ? views[i] : this->white_view;
    images[i]
      .setSampler(this->sampler)
      .setImageView(view)
      .setImageLayout(vk::ImageLayout::eShaderReadOnlyOptimal);
  }
  vk::WriteDescriptorSet samplers;
  samplers.setDstSet(set)
    .setDstBinding(1)
    .setDescriptorType(vk::DescriptorType::eCombinedImageSampler)
    .setDescriptorCount(kMaxEffectSamplers)
    .setImageInfo(images);

  std::array<vk::WriteDescriptorSet, 2> writes { uniform_write, samplers };
  this->renderer->device().updateDescriptorSets(writes, {});
}

bool EffectManager::execute_job(EffectJob& job, vk::CommandBuffer command) {
  if (!job.effect.active()) {
    // no effect program; source target is final
  }
  auto device = this->renderer->device();
  auto transition = [&](
                      EffectTarget& target,
                      vk::ImageLayout layout,
                      vk::PipelineStageFlags2 src_stage,
                      vk::AccessFlags2 src_access,
                      vk::PipelineStageFlags2 dst_stage,
                      vk::AccessFlags2 dst_access
                    ) {
    if (target.layout == layout)
      return;
    vk::ImageMemoryBarrier2 barrier;
    barrier.setSrcStageMask(src_stage)
      .setSrcAccessMask(src_access)
      .setDstStageMask(dst_stage)
      .setDstAccessMask(dst_access)
      .setOldLayout(target.layout)
      .setNewLayout(layout)
      .setImage(target.image)
      .setSubresourceRange({ vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1 });
    command.pipelineBarrier2(
      vk::DependencyInfo {}.setImageMemoryBarriers(barrier)
    );
    target.layout = layout;
  };

  auto begin_target = [&](EffectTarget& target) {
    transition(
      target,
      vk::ImageLayout::eColorAttachmentOptimal,
      vk::PipelineStageFlagBits2::eAllCommands,
      vk::AccessFlagBits2::eMemoryWrite,
      vk::PipelineStageFlagBits2::eColorAttachmentOutput,
      vk::AccessFlagBits2::eColorAttachmentWrite
    );
    vk::RenderingAttachmentInfo color;
    color.setImageView(target.view)
      .setImageLayout(vk::ImageLayout::eColorAttachmentOptimal)
      .setLoadOp(vk::AttachmentLoadOp::eClear)
      .setStoreOp(vk::AttachmentStoreOp::eStore)
      .setClearValue(
        vk::ClearColorValue(std::array<float, 4> { 0.f, 0.f, 0.f, 0.f })
      );
    vk::RenderingInfo info;
    info
      .setRenderArea(
        vk::Rect2D(
          { 0, 0 },
          {
            static_cast<uint32_t>(target.width),
            static_cast<uint32_t>(target.height),
          }
        )
      )
      .setLayerCount(1)
      .setColorAttachments(color);
    command.beginRendering(info);
    command.setViewport(
      0,
      vk::Viewport(
        0.f,
        0.f,
        static_cast<float>(target.width),
        static_cast<float>(target.height),
        0.f,
        1.f
      )
    );
    command.setScissor(
      0,
      vk::Rect2D(
        { 0, 0 },
        {
          static_cast<uint32_t>(target.width),
          static_cast<uint32_t>(target.height),
        }
      )
    );
  };

  auto end_target = [&](EffectTarget& target) {
    command.endRendering();
    transition(
      target,
      vk::ImageLayout::eShaderReadOnlyOptimal,
      vk::PipelineStageFlagBits2::eColorAttachmentOutput,
      vk::AccessFlagBits2::eColorAttachmentWrite,
      vk::PipelineStageFlagBits2::eVertexShader
        | vk::PipelineStageFlagBits2::eFragmentShader,
      vk::AccessFlagBits2::eShaderRead
    );
  };

  auto* source_target = job.targets[0];
  begin_target(*source_target);
  command.bindPipeline(vk::PipelineBindPoint::eGraphics, this->source_pipeline);
  for (auto& item : job.items) {
    vk::ImageView view = this->white_view;
    if (item.texture) {
      if (item.texture->buffer)
        view = item.texture->buffer->view;
      else if (item.texture->is_shm)
        view = item.texture->view;
    }
    auto set = this->allocate_source_set();
    if (!set)
      return false;
    this->write_source_descriptor(set, view);
    command.bindDescriptorSets(
      vk::PipelineBindPoint::eGraphics,
      this->source_pipeline_layout,
      0,
      set,
      {}
    );
    SourcePush push;
    push.dst[0] = static_cast<float>(item.dst.x);
    push.dst[1] = static_cast<float>(item.dst.y);
    push.dst[2] = static_cast<float>(item.dst.width);
    push.dst[3] = static_cast<float>(item.dst.height);
    push.uv0[0] = item.uv0[0];
    push.uv0[1] = item.uv0[1];
    push.uvx[0] = item.uvx[0];
    push.uvx[1] = item.uvx[1];
    push.uvy[0] = item.uvy[0];
    push.uvy[1] = item.uvy[1];
    push.color[0] = 1.f;
    push.color[1] = 1.f;
    push.color[2] = 1.f;
    push.color[3] = item.alpha;
    if (item.is_rect) {
      push.color[0] = item.rect_color.r;
      push.color[1] = item.rect_color.g;
      push.color[2] = item.rect_color.b;
      push.color[3] = item.rect_color.a;
      push.flags |= 1u;
    } else if (item.opaque) {
      push.flags |= 2u;
    }
    push.target[0] = static_cast<float>(source_target->width);
    push.target[1] = static_cast<float>(source_target->height);
    command.pushConstants(
      this->source_pipeline_layout,
      vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment,
      0,
      sizeof(push),
      &push
    );
    command.draw(6, 1, 0, 0);
  }
  end_target(*source_target);

  vk::ImageView previous = source_target->view;
  if (job.effect.active()) {
    auto program_it = this->programs.find(job.effect.pipeline.get());
    if (program_it == this->programs.end() || program_it->second.failed)
      return false;
    auto& program = program_it->second;
    auto min_alignment = this->renderer->physical_device()
                           .getProperties()
                           .limits.minUniformBufferOffsetAlignment;
    if (min_alignment == 0)
      min_alignment = 16;
    min_alignment = std::max<vk::DeviceSize>(min_alignment, 16);

    for (std::size_t pass_index = 0;
         pass_index < job.effect.pipeline->passes.size();
         pass_index++) {
      auto& effect_pass = job.effect.pipeline->passes[pass_index];
      auto& pass_program = program.passes[pass_index];
      auto* destination = job.targets[pass_index + 1];
      begin_target(*destination);
      command.bindPipeline(
        vk::PipelineBindPoint::eGraphics,
        pass_program.pipeline
      );

      std::vector<vk::ImageView> views(kMaxEffectSamplers, this->white_view);
      vk::ImageView fallback = source_target->view;
      if (effect_pass.inputs.empty()) {
        auto found = pass_program.sampler_bindings.find("texture0");
        if (
          found != pass_program.sampler_bindings.end() && found->second >= 1
          && found->second <= kMaxEffectSamplers
        ) {
          views[found->second - 1] = previous;
        }
      } else {
        for (const auto& input : effect_pass.inputs) {
          vk::ImageView input_view = fallback;
          if (input.texture) {
            auto texture = this->textures.find(input.texture.get());
            if (texture != this->textures.end())
              input_view = texture->second.view;
          } else if (input.source == "source") {
            input_view = source_target->view;
          } else if (input.source == "previous") {
            input_view = previous;
          } else {
            for (std::size_t previous_index = 0; previous_index < pass_index;
                 previous_index++) {
              if (
                job.effect.pipeline->passes[previous_index].id == input.source
              ) {
                input_view = job.targets[previous_index + 1]->view;
                break;
              }
            }
          }
          auto binding = pass_program.sampler_bindings.find(input.name);
          if (
            binding != pass_program.sampler_bindings.end()
            && binding->second >= 1 && binding->second <= kMaxEffectSamplers
          ) {
            views[binding->second - 1] = input_view;
          }
        }
      }

      auto aligned = (this->uniform_cursor + min_alignment - 1) / min_alignment
        * min_alignment;
      auto size = static_cast<vk::DeviceSize>(pass_program.uniform_size);
      if (aligned + size > this->uniform_buffer_size)
        return false;
      auto* base = static_cast<uint8_t*>(this->uniform_mapped) + aligned;
      memset(base, 0, static_cast<size_t>(size));
      auto write_named = [&](const EffectUniform& uniform) {
        auto found = pass_program.uniform_offsets.find(uniform.name);
        if (found == pass_program.uniform_offsets.end())
          return;
        auto type = pass_program.uniform_types.find(uniform.name);
        auto declared = type == pass_program.uniform_types.end() ? uniform.type
                                                                 : type->second;
        if (found->second + uniform_byte_size(declared) > size)
          return;
        write_uniform(base + found->second, uniform);
      };
      for (const auto& uniform : job.effect.uniforms) write_named(uniform);
      for (const auto& uniform : effect_pass.uniforms) write_named(uniform);
      float texel[2] = {
        1.f / static_cast<float>(destination->width),
        1.f / static_cast<float>(destination->height),
      };
      memcpy(base, texel, sizeof(texel));
      this->uniform_cursor = aligned + size;

      auto set = this->allocate_effect_set();
      if (!set)
        return false;
      this->write_effect_descriptor(set, views, this->uniform_buffer, size);
      uint32_t dynamic_offset = static_cast<uint32_t>(aligned);
      command.bindDescriptorSets(
        vk::PipelineBindPoint::eGraphics,
        this->effect_pipeline_layout,
        0,
        set,
        dynamic_offset
      );
      command.draw(3, 1, 0, 0);
      end_target(*destination);
      previous = destination->view;
    }
  }
  (void)device;
  return true;
}

bool EffectManager::record(RenderPass& pass, vk::CommandBuffer command) {
  if (pass.effect_jobs.empty())
    return true;
  auto device = this->renderer->device();
  if (
    device.resetDescriptorPool(this->source_pool, {}) != vk::Result::eSuccess
    || device.resetDescriptorPool(this->effect_pool, {}) != vk::Result::eSuccess
  ) {
    return false;
  }
  this->uniform_cursor = 0;
  for (auto& job : pass.effect_jobs) {
    if (!this->execute_job(job, command))
      return false;
  }
  return true;
}

} // namespace ura::render::hierro_backend

namespace ura::render {

namespace {

  bool compose_effect(
    wlr_render_pass* base,
    const EffectGroupItem* items,
    std::size_t count,
    const EffectInstance& effect,
    float scale,
    float rotation,
    double rotation_center_x,
    double rotation_center_y
  ) {
    auto* pass = hierro_backend::RenderPass::try_from(base);
    if (!pass || !pass->renderer || !pass->renderer->effects)
      return false;
    return pass->renderer->effects->compose(
      *pass,
      items,
      count,
      effect,
      scale,
      rotation,
      rotation_center_x,
      rotation_center_y
    );
  }

  void draw_items(
    wlr_render_pass* pass,
    const EffectGroupItem* items,
    std::size_t count
  ) {
    for (std::size_t i = 0; i < count; i++) {
      if (items[i].texture)
        wlr_render_pass_add_texture(pass, items[i].texture);
      else if (items[i].rect)
        wlr_render_pass_add_rect(pass, items[i].rect);
    }
  }

} // namespace

bool render_pass_add_texture_effect(
  wlr_render_pass* pass,
  const wlr_render_texture_options* options,
  const EffectInstance& effect
) {
  if (!pass || !options)
    return false;
  if (!effect.active()) {
    wlr_render_pass_add_texture(pass, options);
    return true;
  }
  EffectGroupItem item { .texture = options };
  if (compose_effect(pass, &item, 1, effect, 1.f, 0.f, 0.0, 0.0))
    return true;
  wlr_render_pass_add_texture(pass, options);
  return false;
}

bool render_pass_add_texture_group_effect(
  wlr_render_pass* pass,
  const wlr_render_texture_options* options,
  std::size_t count,
  const EffectInstance& effect
) {
  if (!pass || !options)
    return false;
  std::vector<EffectGroupItem> items;
  items.reserve(count);
  for (std::size_t i = 0; i < count; i++)
    items.push_back(EffectGroupItem { .texture = &options[i] });
  if (!effect.active()) {
    draw_items(pass, items.data(), items.size());
    return true;
  }
  if (
    compose_effect(pass, items.data(), items.size(), effect, 1.f, 0.f, 0.0, 0.0)
  )
    return true;
  draw_items(pass, items.data(), items.size());
  return false;
}

bool render_pass_add_group_effect(
  wlr_render_pass* pass,
  const EffectGroupItem* items,
  std::size_t count,
  const EffectInstance& effect,
  float scale,
  float rotation,
  double rotation_center_x,
  double rotation_center_y
) {
  if (!pass || !items)
    return false;
  if (!effect.active() && rotation == 0.f) {
    draw_items(pass, items, count);
    return true;
  }
  return compose_effect(
    pass,
    items,
    count,
    effect,
    scale,
    rotation,
    rotation_center_x,
    rotation_center_y
  );
}

} // namespace ura::render
