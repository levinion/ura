#include "core/wlr.hpp"
#include "render/bridge/internal.hpp"
#include "core/log.hpp"
#include <cstring>
#include <fcntl.h>
#include <new>
#include <unistd.h>

namespace ura::render::hierro_backend {

namespace {

  void destroy_buffer(wlr_addon* addon) {
    auto* buffer = URA_WL_CONTAINER_OF(addon, Buffer, addon);
    delete buffer;
  }

  const wlr_addon_interface buffer_addon_impl = {
    .name = "ura_hierro_buffer",
    .destroy = destroy_buffer,
  };

  vk::ImageUsageFlags usable_usage(
    Renderer& renderer,
    vk::Format format,
    uint64_t modifier,
    bool want_sampled,
    bool want_color
  ) {
    auto physical = renderer.physical_device();
    auto supports = [&](vk::ImageUsageFlags usage) {
      return query_external_image_support(physical, format, modifier, usage);
    };

    vk::ImageUsageFlags usage = {};
    if (want_sampled && supports(vk::ImageUsageFlagBits::eSampled))
      usage |= vk::ImageUsageFlagBits::eSampled;
    if (want_color && supports(vk::ImageUsageFlagBits::eColorAttachment))
      usage |= vk::ImageUsageFlagBits::eColorAttachment;
    if (supports(vk::ImageUsageFlagBits::eTransferSrc))
      usage |= vk::ImageUsageFlagBits::eTransferSrc;
    if (usage != vk::ImageUsageFlags {} && supports(usage)) {
      return usage;
    }

    // Some devices accept the individual usages but reject the combination on
    // the same image. Prefer the usage required by the current call site.
    if (want_color) {
      auto color = vk::ImageUsageFlagBits::eColorAttachment;
      if (supports(color))
        return color;
    }
    if (want_sampled) {
      auto sampled = vk::ImageUsageFlagBits::eSampled;
      if (supports(sampled))
        return sampled;
    }
    return {};
  }

} // namespace

Buffer::Buffer() {
  wl_list_init(&this->link);
}

Buffer::~Buffer() {
  if (this->renderer && this->renderer->engine) {
    auto device = this->renderer->device();
    auto& resources = this->renderer->engine->resources();

    if (this->sampled) {
      // Descriptor slot reuse is deferred by hierro.
      (void)hierro::native::vulkan::unregister_external_image(
        resources,
        this->sampled_handle
      );
      this->sampled = false;
    }
    if (this->readback_mapped) {
      device.unmapMemory(this->readback_memory);
      this->readback_mapped = nullptr;
    }
    RetiredEntry entry;
    entry.serial = this->renderer->retire_serial;
    entry.view = this->view;
    this->view = nullptr;
    entry.image = this->image;
    this->image = nullptr;
    entry.memory = this->memory;
    this->memory = nullptr;
    entry.buffer = this->readback;
    this->readback = nullptr;
    entry.buffer_memory = this->readback_memory;
    this->readback_memory = nullptr;
    this->renderer->retire(std::move(entry));
  }

  if (this->linked) {
    wl_list_remove(&this->link);
    this->linked = false;
  }
  if (this->addon_registered) {
    wlr_addon_finish(&this->addon);
    this->addon_registered = false;
  }
}

bool Buffer::ensure_dmabuf(wlr_buffer* wlr_buffer) {
  if (this->image)
    return true;
  if (!this->renderer || !this->renderer->engine)
    return false;
  if (!this->renderer->dmabuf_supported)
    return false;

  wlr_dmabuf_attributes attributes {};
  if (!wlr_buffer_get_dmabuf(wlr_buffer, &attributes))
    return false;
  if (
    attributes.n_planes != 1 || attributes.fd[0] < 0 || attributes.width <= 0
    || attributes.height <= 0
  )
    return false;

  const auto* info = DrmFormat::from_drm(attributes.format);
  if (!info) {
    ura::log::debug("Unsupported DMA-BUF DRM format 0x{:x}", attributes.format);
    return false;
  }

  uint64_t modifier = attributes.modifier;
  if (modifier == DRM_FORMAT_MOD_INVALID)
    modifier = DRM_FORMAT_MOD_LINEAR;
  if (modifier == DRM_FORMAT_MOD_INVALID)
    return false;

  const bool supports_sampled = wlr_drm_format_set_has(
    &this->renderer->texture_formats,
    attributes.format,
    modifier
  );
  const bool supports_color = wlr_drm_format_set_has(
    &this->renderer->render_formats,
    attributes.format,
    modifier
  );
  if (!supports_sampled && !supports_color)
    return false;

  vk::ImageUsageFlags usage = usable_usage(
    *this->renderer,
    info->vk_format,
    modifier,
    supports_sampled,
    supports_color
  );
  if (usage == vk::ImageUsageFlags {})
    return false;

  auto device = this->renderer->device();

  vk::SubresourceLayout plane_layout;
  plane_layout.setOffset(attributes.offset[0])
    .setRowPitch(attributes.stride[0])
    .setArrayPitch(0)
    .setDepthPitch(0);

  vk::ExternalMemoryImageCreateInfo external;
  external.setHandleTypes(vk::ExternalMemoryHandleTypeFlagBits::eDmaBufEXT);

  vk::ImageDrmFormatModifierExplicitCreateInfoEXT modifier_info;
  modifier_info.setDrmFormatModifier(modifier)
    .setDrmFormatModifierPlaneCount(1)
    .setPPlaneLayouts(&plane_layout)
    .setPNext(&external);

  vk::ImageCreateInfo create;
  create.setImageType(vk::ImageType::e2D)
    .setFormat(info->vk_format)
    .setExtent(
      {
        static_cast<uint32_t>(attributes.width),
        static_cast<uint32_t>(attributes.height),
        1,
      }
    )
    .setMipLevels(1)
    .setArrayLayers(1)
    .setSamples(vk::SampleCountFlagBits::e1)
    .setTiling(vk::ImageTiling::eDrmFormatModifierEXT)
    .setUsage(usage)
    .setSharingMode(vk::SharingMode::eExclusive)
    .setInitialLayout(vk::ImageLayout::eUndefined)
    .setPNext(&modifier_info);

  auto image_result = device.createImage(create);
  if (image_result.result != vk::Result::eSuccess) {
    ura::log::error(
      "Failed to create DMA-BUF image (format 0x{:x}, modifier 0x{:x})",
      attributes.format,
      static_cast<unsigned long long>(modifier)
    );
    return false;
  }
  this->image = image_result.value;

  vk::MemoryDedicatedRequirements dedicated_requirements;
  vk::MemoryRequirements2 requirements;
  requirements.pNext = &dedicated_requirements;
  vk::ImageMemoryRequirementsInfo2 requirements_info;
  requirements_info.setImage(this->image);
  device.getImageMemoryRequirements2(&requirements_info, &requirements);
  auto memory_requirements = requirements.memoryRequirements;

  uint32_t memory_type = this->renderer->find_memory_type(
    memory_requirements.memoryTypeBits,
    vk::MemoryPropertyFlagBits::eDeviceLocal
  );
  if (memory_type == UINT32_MAX)
    memory_type =
      this->renderer->find_memory_type(memory_requirements.memoryTypeBits, {});
  if (memory_type == UINT32_MAX) {
    device.destroyImage(this->image);
    this->image = nullptr;
    return false;
  }

  // VK_KHR_external_memory_fd transfers ownership of the imported fd to Vulkan
  // on success (the driver closes it immediately or on vkFreeMemory), while
  // wlr_buffer_get_dmabuf() returns a borrowed fd still owned by wlr_buffer.
  // Passing attributes.fd[0] directly caused a double-close that later closed
  // unrelated live fds (Wayland client sockets, sync files, timerfds).
  int import_fd = fcntl(attributes.fd[0], F_DUPFD_CLOEXEC, 0);
  if (import_fd < 0) {
    ura::log::error("Failed to duplicate DMA-BUF fd for Vulkan import");
    device.destroyImage(this->image);
    this->image = nullptr;
    return false;
  }

  vk::ImportMemoryFdInfoKHR import;
  import.setHandleType(vk::ExternalMemoryHandleTypeFlagBits::eDmaBufEXT)
    .setFd(import_fd);

  vk::MemoryDedicatedAllocateInfo dedicated;
  dedicated.setImage(this->image);
  if (
    dedicated_requirements.requiresDedicatedAllocation
    || dedicated_requirements.prefersDedicatedAllocation
  ) {
    import.setPNext(&dedicated);
  }

  vk::MemoryAllocateInfo allocation;
  allocation.setAllocationSize(memory_requirements.size)
    .setMemoryTypeIndex(memory_type)
    .setPNext(&import);
  auto memory_result = device.allocateMemory(allocation);
  if (memory_result.result != vk::Result::eSuccess) {
    close(import_fd);
    ura::log::error("Failed to import DMA-BUF memory");
    device.destroyImage(this->image);
    this->image = nullptr;
    return false;
  }
  this->memory = memory_result.value;

  if (
    device.bindImageMemory(this->image, this->memory, 0) != vk::Result::eSuccess
  ) {
    ura::log::error("Failed to bind imported DMA-BUF memory");
    device.freeMemory(this->memory);
    device.destroyImage(this->image);
    this->memory = nullptr;
    this->image = nullptr;
    return false;
  }

  vk::ImageViewCreateInfo view_info;
  view_info.setImage(this->image)
    .setViewType(vk::ImageViewType::e2D)
    .setFormat(info->vk_format)
    .setSubresourceRange({ vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1 });
  auto view_result = device.createImageView(view_info);
  if (view_result.result != vk::Result::eSuccess) {
    ura::log::error("Failed to create DMA-BUF image view");
    device.freeMemory(this->memory);
    device.destroyImage(this->image);
    this->memory = nullptr;
    this->image = nullptr;
    return false;
  }
  this->view = view_result.value;

  this->width = attributes.width;
  this->height = attributes.height;
  this->drm_format = attributes.format;
  this->vk_format = info->vk_format;
  this->modifier = modifier;
  this->usage = usage;
  this->imported_dmabuf = true;
  this->supports_sampled =
    supports_sampled && bool(usage & vk::ImageUsageFlagBits::eSampled);
  this->supports_color =
    supports_color && bool(usage & vk::ImageUsageFlagBits::eColorAttachment);
  // The image stays in VK_IMAGE_LAYOUT_UNDEFINED until the frame that first
  // consumes it: render targets are transitioned by the frame's own
  // initial_layout, sampled textures by RenderPass::pre_render. Transitioning
  // here would need Renderer::immediate(), which blocks the main thread on
  // vkWaitForFences for every new DMA-BUF (window open, resize, popup,
  // swapchain buffer allocation).
  this->layout = vk::ImageLayout::eUndefined;
  this->initialized = false;

  ura::log::debug(
    "Imported DMA-BUF {}x{} (format 0x{:x}, modifier 0x{:x}, "
    "sampled={}, render={})",
    this->width,
    this->height,
    this->drm_format,
    static_cast<unsigned long long>(this->modifier),
    this->supports_sampled ? "yes" : "no",
    this->supports_color ? "yes" : "no"
  );
  return true;
}

bool Buffer::ensure_sampled() {
  if (this->sampled)
    return true;
  if (!this->renderer || !this->renderer->engine || !this->supports_sampled)
    return false;

  auto name =
    "ura-hierro-dmabuf-" + std::to_string(this->renderer->next_texture_name++);
  hierro::native::vulkan::ExternalImageViewDesc desc;
  desc.image = this->image;
  desc.image_view = this->view;
  desc.format = this->vk_format;
  desc.extent = {
    static_cast<uint32_t>(this->width),
    static_cast<uint32_t>(this->height),
  };
  desc.sampler = hierro::Sampler::eLinearClamp;

  auto& engine = *this->renderer->engine;
  auto handle = hierro::native::vulkan::import_external_image(
    engine,
    engine.resources(),
    name,
    desc
  );
  if (!handle) {
    ura::log::error(
      "Failed to register DMA-BUF texture: {}",
      handle.error().message
    );
    return false;
  }
  auto* texture = engine.resources().get(*handle);
  if (!texture) {
    (void)engine.resources().destroy(*handle);
    return false;
  }
  auto bindless = texture->handles();
  if (!bindless) {
    ura::log::error(
      "Failed to allocate DMA-BUF bindless handles: {}",
      bindless.error().message
    );
    (void)engine.resources().destroy(*handle);
    return false;
  }

  this->sampled_handle = *handle;
  this->bindless = *bindless;
  this->sampled = true;
  return true;
}

// Only for CPU readbacks (wlr_texture_read_pixels). The render path records
// its transitions inside the frame command buffer instead of blocking here.
bool Buffer::ensure_sampled_layout() {
  if (!this->renderer || !this->image)
    return false;
  if (this->layout == vk::ImageLayout::eShaderReadOnlyOptimal)
    return true;
  if (!this->renderer->transition_image(
        this->image,
        this->layout,
        vk::ImageLayout::eShaderReadOnlyOptimal,
        vk::PipelineStageFlagBits2::eAllCommands,
        vk::AccessFlagBits2::eMemoryWrite,
        vk::PipelineStageFlagBits2::eVertexShader
          | vk::PipelineStageFlagBits2::eFragmentShader,
        vk::AccessFlagBits2::eShaderRead
      )) {
    return false;
  }
  this->layout = vk::ImageLayout::eShaderReadOnlyOptimal;
  return true;
}

bool Buffer::ensure_shm_target(
  uint32_t format,
  size_t stride,
  const void* data
) {
  (void)stride;
  (void)data;
  if (this->imported_dmabuf)
    return false;
  if (this->image)
    return this->supports_color && this->ensure_readback();
  if (!this->renderer || !this->renderer->engine)
    return false;

  const auto* info = DrmFormat::from_drm(format);
  if (!info || !info->renderable())
    return false;

  auto device = this->renderer->device();
  if (!this->renderer->create_local_image(
        info->vk_format,
        static_cast<uint32_t>(this->width),
        static_cast<uint32_t>(this->height),
        vk::ImageUsageFlagBits::eColorAttachment
          | vk::ImageUsageFlagBits::eTransferSrc,
        this->image,
        this->memory,
        this->view
      )) {
    return false;
  }

  if (!this->renderer->transition_image(
        this->image,
        vk::ImageLayout::eUndefined,
        vk::ImageLayout::eGeneral,
        vk::PipelineStageFlagBits2::eTopOfPipe,
        vk::AccessFlags2 {},
        vk::PipelineStageFlagBits2::eAllCommands,
        vk::AccessFlagBits2::eMemoryWrite
      )) {
    device.destroyImageView(this->view);
    device.freeMemory(this->memory);
    device.destroyImage(this->image);
    this->view = nullptr;
    this->memory = nullptr;
    this->image = nullptr;
    return false;
  }

  this->drm_format = format;
  this->vk_format = info->vk_format;
  this->layout = vk::ImageLayout::eGeneral;
  this->usage = vk::ImageUsageFlagBits::eColorAttachment
    | vk::ImageUsageFlagBits::eTransferSrc;
  this->supports_color = true;
  this->supports_sampled = false;
  this->imported_dmabuf = false;
  this->initialized = false;
  return this->ensure_readback();
}

bool Buffer::ensure_readback() {
  if (this->readback)
    return true;
  if (this->width <= 0 || this->height <= 0)
    return false;
  this->readback_size = static_cast<vk::DeviceSize>(this->width)
    * static_cast<vk::DeviceSize>(this->height) * 4;
  return this->renderer->create_host_buffer(
    this->readback_size,
    this->readback,
    this->readback_memory,
    &this->readback_mapped
  );
}

Buffer* Renderer::get_or_create_buffer(wlr_buffer* buffer) {
  if (!buffer)
    return nullptr;

  wlr_addon* addon = wlr_addon_find(&buffer->addons, this, &buffer_addon_impl);
  if (addon) {
    auto* existing = URA_WL_CONTAINER_OF(addon, Buffer, addon);
    return existing;
  }

  auto* created = new (std::nothrow) Buffer();
  if (!created)
    return nullptr;
  created->renderer = this;
  created->buffer = buffer;
  created->width = buffer->width;
  created->height = buffer->height;

  wlr_dmabuf_attributes attributes {};
  if (this->dmabuf_supported && wlr_buffer_get_dmabuf(buffer, &attributes)) {
    if (!created->ensure_dmabuf(buffer)) {
      delete created;
      return nullptr;
    }
  }

  wlr_addon_init(&created->addon, &buffer->addons, this, &buffer_addon_impl);
  created->addon_registered = true;
  wl_list_insert(&this->buffers, &created->link);
  created->linked = true;
  return created;
}

} // namespace ura::render::hierro_backend
