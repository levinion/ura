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
    for (const auto& entry : renderer.dmabuf_usage_cache) {
      if (
        entry.format == format && entry.modifier == modifier
        && entry.want_sampled == want_sampled && entry.want_color == want_color
      ) {
        return entry.usage;
      }
    }

    auto physical = renderer.physical_device();
    auto supports = [&](vk::ImageUsageFlags usage) {
      return query_external_image_support(physical, format, modifier, usage);
    };

    vk::ImageUsageFlags result = {};
    vk::ImageUsageFlags usage = {};
    if (want_sampled && supports(vk::ImageUsageFlagBits::eSampled))
      usage |= vk::ImageUsageFlagBits::eSampled;
    if (want_color && supports(vk::ImageUsageFlagBits::eColorAttachment))
      usage |= vk::ImageUsageFlagBits::eColorAttachment;
    if (supports(vk::ImageUsageFlagBits::eTransferSrc))
      usage |= vk::ImageUsageFlagBits::eTransferSrc;
    if (usage != vk::ImageUsageFlags {} && supports(usage)) {
      result = usage;
    } else if (want_color && supports(vk::ImageUsageFlagBits::eColorAttachment)) {
      // Some devices accept the individual usages but reject the combination on
      // the same image. Prefer the usage required by the current call site.
      result = vk::ImageUsageFlagBits::eColorAttachment;
    } else if (want_sampled && supports(vk::ImageUsageFlagBits::eSampled)) {
      result = vk::ImageUsageFlagBits::eSampled;
    }

    renderer.dmabuf_usage_cache.push_back(
      Renderer::DmabufUsageCacheEntry {
        .format = format,
        .modifier = modifier,
        .want_sampled = want_sampled,
        .want_color = want_color,
        .usage = result,
      }
    );
    return result;
  }

} // namespace

Buffer::Buffer() {
  wl_list_init(&this->link);
}

Buffer::~Buffer() {
  if (this->renderer && this->renderer->engine) {
    auto device = this->renderer->device();
    auto* engine = this->renderer->engine.get();
    const uint64_t serial = engine->last_submitted_serial();
    const bool sampled = this->sampled;
    const auto sampled_handle = this->sampled_handle;
    const bool mapped = this->readback_mapped != nullptr;
    auto view = this->view;
    auto image = this->image;
    auto memory = this->memory;
    auto readback = this->readback;
    auto readback_memory = this->readback_memory;
    this->sampled = false;
    this->sampled_handle = {};
    this->view = nullptr;
    this->image = nullptr;
    this->memory = nullptr;
    this->readback = nullptr;
    this->readback_memory = nullptr;
    this->readback_mapped = nullptr;
    this->renderer->defer_release(
      serial,
      [
        device,
        engine,
        sampled,
        sampled_handle,
        mapped,
        view,
        image,
        memory,
        readback,
        readback_memory
      ]() mutable {
        if (sampled) {
          (void)hierro::native::vulkan::unregister_external_image(
            engine->resources(),
            sampled_handle
          );
        }
        if (mapped && readback_memory)
          device.unmapMemory(readback_memory);
        if (view)
          device.destroyImageView(view);
        if (image)
          device.destroyImage(image);
        if (memory)
          device.freeMemory(memory);
        if (readback)
          device.destroyBuffer(readback);
        if (readback_memory)
          device.freeMemory(readback_memory);
      }
    );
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

bool Buffer::ensure_dmabuf(
  wlr_buffer* wlr_buffer,
  const wlr_dmabuf_attributes* pre_fetched
) {
  if (this->image)
    return true;
  if (!this->renderer || !this->renderer->engine)
    return false;
  if (!this->renderer->dmabuf_supported)
    return false;

  wlr_dmabuf_attributes fetched {};
  const wlr_dmabuf_attributes* attrs = pre_fetched;
  if (!attrs) {
    if (!wlr_buffer_get_dmabuf(wlr_buffer, &fetched))
      return false;
    attrs = &fetched;
  }
  const auto& attributes = *attrs;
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
  // initial_layout, sampled textures by hierro's external_read_textures path.
  // Transitioning here would need Renderer::immediate(), which blocks the
  // main thread on a synchronous fence wait for every new DMA-BUF (window
  // open, resize, popup, swapchain buffer allocation).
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

  // An imported DMA-BUF already holds client-written pixels. Treat its
  // external contents as being in eGeneral instead of eUndefined:
  // transitioning from eUndefined could discard the image or its compressed
  // metadata. hierro emits the eGeneral -> eShaderReadOnlyOptimal barrier
  // from external_read_textures without a synchronous wait here.
  auto initial_layout = this->layout;
  if (this->imported_dmabuf && initial_layout == vk::ImageLayout::eUndefined)
    initial_layout = vk::ImageLayout::eGeneral;

  if (!this->renderer->register_sampled_image(
        "ura-hierro-dmabuf-",
        this->image,
        this->view,
        this->vk_format,
        static_cast<uint32_t>(this->width),
        static_cast<uint32_t>(this->height),
        initial_layout,
        this->sampled_handle,
        this->bindless
      ))
    return false;

  this->layout = initial_layout;
  this->sampled = true;
  return true;
}

bool Buffer::ensure_shm_target(uint32_t format) {
  if (this->imported_dmabuf)
    return false;
  if (this->image)
    return this->supports_color && this->ensure_readback();
  if (!this->renderer || !this->renderer->engine)
    return false;

  const auto* info = DrmFormat::from_drm(format);
  if (!info || !info->renderable())
    return false;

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

  // Leave the newly created image in eUndefined; RenderPass::render_shm()
  // transitions it during render_frame_to_external() without blocking the
  // compositor main thread on a synchronous fence wait.
  this->drm_format = format;
  this->vk_format = info->vk_format;
  this->layout = vk::ImageLayout::eUndefined;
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
  const auto size = static_cast<vk::DeviceSize>(this->width)
    * static_cast<vk::DeviceSize>(this->height) * 4;
  return this->renderer->create_host_buffer(
    size,
    this->readback,
    this->readback_memory,
    &this->readback_mapped
  );
}

Buffer* Renderer::get_or_create_buffer(
  wlr_buffer* buffer,
  const wlr_dmabuf_attributes* dmabuf_attrs
) {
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

  wlr_dmabuf_attributes fetched {};
  const wlr_dmabuf_attributes* attrs = dmabuf_attrs;
  if (this->dmabuf_supported && !attrs && wlr_buffer_get_dmabuf(buffer, &fetched))
    attrs = &fetched;
  if (this->dmabuf_supported && attrs) {
    if (!created->ensure_dmabuf(buffer, attrs)) {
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
