#include "src/render/hierro/internal/renderer.hpp"
#include "ura/core/log.hpp"

#include <cstring>

namespace ura::render::hierro_backend {

bool EffectManager::upload_image(
  vk::Image image,
  vk::ImageLayout& layout,
  const std::vector<uint8_t>& rgba,
  uint32_t width,
  uint32_t height
) {
  if (!this->renderer || !this->renderer->engine || !image)
    return false;
  const auto size = static_cast<vk::DeviceSize>(width)
    * static_cast<vk::DeviceSize>(height) * 4;
  if (rgba.size() < static_cast<size_t>(size))
    return false;

  vk::Buffer staging = nullptr;
  vk::DeviceMemory staging_memory = nullptr;
  void* mapped = nullptr;
  if (!this->renderer->create_host_buffer(
        size,
        staging,
        staging_memory,
        &mapped,
        vk::BufferUsageFlagBits::eTransferSrc
      )) {
    return false;
  }
  memcpy(mapped, rgba.data(), static_cast<size_t>(size));

  auto old_layout = layout;
  bool ok = this->renderer->immediate([&](vk::CommandBuffer command) {
    vk::ImageMemoryBarrier2 to_transfer;
    to_transfer
      .setSrcStageMask(
        old_layout == vk::ImageLayout::eUndefined
          ? vk::PipelineStageFlagBits2::eTopOfPipe
          : vk::PipelineStageFlagBits2::eAllCommands
      )
      .setSrcAccessMask(
        old_layout == vk::ImageLayout::eUndefined
          ? vk::AccessFlags2 {}
          : vk::AccessFlagBits2::eMemoryWrite
      )
      .setDstStageMask(vk::PipelineStageFlagBits2::eTransfer)
      .setDstAccessMask(vk::AccessFlagBits2::eTransferWrite)
      .setOldLayout(old_layout)
      .setNewLayout(vk::ImageLayout::eTransferDstOptimal)
      .setImage(image)
      .setSubresourceRange({ vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1 });
    command.pipelineBarrier2(
      vk::DependencyInfo {}.setImageMemoryBarriers(to_transfer)
    );

    vk::BufferImageCopy region;
    region.setBufferOffset(0)
      .setBufferRowLength(0)
      .setBufferImageHeight(0)
      .setImageSubresource({ vk::ImageAspectFlagBits::eColor, 0, 0, 1 })
      .setImageOffset({ 0, 0, 0 })
      .setImageExtent({ width, height, 1 });
    command.copyBufferToImage(
      staging,
      image,
      vk::ImageLayout::eTransferDstOptimal,
      region
    );

    vk::ImageMemoryBarrier2 to_sampled;
    to_sampled
      .setSrcStageMask(vk::PipelineStageFlagBits2::eTransfer)
      .setSrcAccessMask(vk::AccessFlagBits2::eTransferWrite)
      .setDstStageMask(vk::PipelineStageFlagBits2::eFragmentShader)
      .setDstAccessMask(vk::AccessFlagBits2::eShaderRead)
      .setOldLayout(vk::ImageLayout::eTransferDstOptimal)
      .setNewLayout(vk::ImageLayout::eShaderReadOnlyOptimal)
      .setImage(image)
      .setSubresourceRange({ vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1 });
    command.pipelineBarrier2(
      vk::DependencyInfo {}.setImageMemoryBarriers(to_sampled)
    );
  });

  auto device = this->renderer->device();
  device.unmapMemory(staging_memory);
  device.destroyBuffer(staging);
  device.freeMemory(staging_memory);
  if (ok)
    layout = vk::ImageLayout::eShaderReadOnlyOptimal;
  return ok;
}

bool EffectManager::create_white_texture() {
  std::vector<uint8_t> white { 255, 255, 255, 255 };
  if (!this->renderer->create_local_image(
        vk::Format::eR8G8B8A8Unorm,
        1,
        1,
        vk::ImageUsageFlagBits::eSampled
          | vk::ImageUsageFlagBits::eTransferDst,
        this->white_image,
        this->white_memory,
        this->white_view
      )) {
    return false;
  }
  if (!this->upload_image(
        this->white_image,
        this->white_layout,
        white,
        1,
        1
      )) {
    return false;
  }
  return true;
}

bool EffectManager::ensure_texture(
  const std::shared_ptr<const EffectTexture>& shared
) {
  if (!shared)
    return false;
  const auto* key = shared.get();
  auto found = this->textures.find(key);
  if (found != this->textures.end()) {
    if (found->second.source.lock().get() == key)
      return true;
    this->destroy_texture(found->second);
    this->textures.erase(found);
  }
  if (
    shared->width <= 0 || shared->height <= 0
    || shared->pixels.size()
      < static_cast<size_t>(shared->width) * static_cast<size_t>(shared->height)
        * 4
  ) {
    return false;
  }

  GpuTexture texture;
  texture.source = shared;
  if (!this->renderer->create_local_image(
        vk::Format::eR8G8B8A8Unorm,
        static_cast<uint32_t>(shared->width),
        static_cast<uint32_t>(shared->height),
        vk::ImageUsageFlagBits::eSampled
          | vk::ImageUsageFlagBits::eTransferDst,
        texture.image,
        texture.memory,
        texture.view
      )) {
    return false;
  }
  if (!this->upload_image(
        texture.image,
        texture.layout,
        shared->pixels,
        static_cast<uint32_t>(shared->width),
        static_cast<uint32_t>(shared->height)
      )) {
    this->destroy_texture(texture);
    return false;
  }
  this->textures.emplace(key, std::move(texture));
  return true;
}

void EffectManager::destroy_texture(GpuTexture& texture) {
  if (!this->renderer || !this->renderer->engine)
    return;
  auto device = this->renderer->device();
  if (texture.view) {
    device.destroyImageView(texture.view);
    texture.view = nullptr;
  }
  if (texture.image) {
    device.destroyImage(texture.image);
    texture.image = nullptr;
  }
  if (texture.memory) {
    device.freeMemory(texture.memory);
    texture.memory = nullptr;
  }
  texture.source.reset();
}

} // namespace ura::render::hierro_backend
