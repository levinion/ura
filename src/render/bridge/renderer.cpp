#include "core/wlr.hpp"
#include "render/bridge/internal.hpp"
#include "core/log.hpp"
#include "render/bridge/shaders.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <new>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>
#include <xf86drm.h>

namespace ura::render::hierro_backend {

namespace {

  constexpr const char* kShaderPath = "shaders/ura_quad.spv";
  constexpr const char* kBindlessShaderPath = "shaders/ura_quad.bindless.spv";

  void add_format(wlr_drm_format_set* set, uint32_t format, uint64_t modifier) {
    if (format == DRM_FORMAT_INVALID || modifier == DRM_FORMAT_MOD_INVALID)
      return;
    wlr_drm_format_set_add(set, format, modifier);
  }

  bool device_has_extension(vk::PhysicalDevice device, const char* name) {
    auto extensions = device.enumerateDeviceExtensionProperties().value;
    for (const auto& extension : extensions) {
      if (strcmp(extension.extensionName, name) == 0)
        return true;
    }
    return false;
  }

} // namespace

bool query_external_image_support(
  vk::PhysicalDevice physical,
  vk::Format format,
  uint64_t modifier,
  vk::ImageUsageFlags usage
) {
  vk::PhysicalDeviceExternalImageFormatInfo external;
  external.setHandleType(vk::ExternalMemoryHandleTypeFlagBits::eDmaBufEXT);

  vk::PhysicalDeviceImageDrmFormatModifierInfoEXT modifier_info;
  modifier_info.setDrmFormatModifier(modifier)
    .setSharingMode(vk::SharingMode::eExclusive)
    .setPNext(&external);

  vk::PhysicalDeviceImageFormatInfo2 info;
  info.setFormat(format)
    .setType(vk::ImageType::e2D)
    .setTiling(vk::ImageTiling::eDrmFormatModifierEXT)
    .setUsage(usage)
    .setPNext(&modifier_info);

  vk::ExternalImageFormatProperties external_properties;
  vk::ImageFormatProperties2 properties;
  properties.pNext = &external_properties;

  auto result = physical.getImageFormatProperties2(&info, &properties);
  if (result != vk::Result::eSuccess)
    return false;
  return bool(
    external_properties.externalMemoryProperties.externalMemoryFeatures
    & vk::ExternalMemoryFeatureFlagBits::eImportable
  );
}

namespace {

  struct ModifierInfo {
    uint64_t modifier = 0;
    vk::FormatFeatureFlags features {};
  };

  std::vector<ModifierInfo>
  query_modifiers(vk::PhysicalDevice physical, vk::Format format) {
    std::vector<ModifierInfo> result;
    uint32_t count = 0;
    vk::DrmFormatModifierPropertiesListEXT list;
    list.drmFormatModifierCount = 0;
    list.pDrmFormatModifierProperties = nullptr;
    vk::FormatProperties2 properties;
    properties.pNext = &list;
    physical.getFormatProperties2(format, &properties);
    count = list.drmFormatModifierCount;
    if (count == 0)
      return result;

    std::vector<vk::DrmFormatModifierPropertiesEXT> modifiers(count);
    list.drmFormatModifierCount = count;
    list.pDrmFormatModifierProperties = modifiers.data();
    properties.pNext = &list;
    physical.getFormatProperties2(format, &properties);

    result.reserve(count);
    for (const auto& modifier : modifiers) {
      if (modifier.drmFormatModifier == DRM_FORMAT_MOD_INVALID)
        continue;
      if (modifier.drmFormatModifierPlaneCount != 1)
        continue;
      result.push_back(
        ModifierInfo {
          .modifier = modifier.drmFormatModifier,
          .features = modifier.drmFormatModifierTilingFeatures,
        }
      );
    }
    return result;
  }

  bool supports_sync_file(vk::PhysicalDevice physical) {
    vk::PhysicalDeviceExternalSemaphoreInfo info;
    info.setHandleType(vk::ExternalSemaphoreHandleTypeFlagBits::eSyncFd);
    vk::ExternalSemaphoreProperties properties;
    physical.getExternalSemaphoreProperties(&info, &properties);
    const auto features = properties.externalSemaphoreFeatures;
    return bool(features & vk::ExternalSemaphoreFeatureFlagBits::eExportable)
      && bool(features & vk::ExternalSemaphoreFeatureFlagBits::eImportable);
  }

  int open_render_node() {
    int count = drmGetDevices2(0, nullptr, 0);
    if (count < 0)
      return -1;
    auto devices = static_cast<drmDevice**>(calloc(count, sizeof(drmDevice*)));
    if (!devices)
      return -1;
    count = drmGetDevices2(0, devices, count);
    int fd = -1;
    if (count < 0) {
      free(devices);
      return -1;
    }
    for (int i = 0; i < count; i++) {
      auto* device = devices[i];
      if ((device->available_nodes & (1 << DRM_NODE_RENDER)) == 0)
        continue;
      const char* path = device->nodes[DRM_NODE_RENDER];
      if (!path)
        continue;
      fd = open(path, O_RDWR | O_CLOEXEC);
      if (fd >= 0) {
        ura::log::info("Using DRM render node {} for hierro renderer", path);
        break;
      }
    }
    for (int i = 0; i < count; i++) drmFreeDevice(&devices[i]);
    free(devices);
    return fd;
  }

  void resolve_drm_fd(Renderer& renderer, wlr_backend* backend) {
    int backend_fd = wlr_backend_get_drm_fd(backend);
    if (backend_fd >= 0) {
      renderer.drm_fd = backend_fd;
      return;
    }

    const char* device = getenv("WLR_RENDER_DRM_DEVICE");
    if (device && *device) {
      int fd = open(device, O_RDWR | O_CLOEXEC);
      if (fd >= 0) {
        renderer.drm_fd = fd;
        renderer.owns_drm_fd = true;
        return;
      }
      ura::log::error("Failed to open {}: {}", device, strerror(errno));
    }

    if ((backend->buffer_caps & WLR_BUFFER_CAP_DMABUF) == 0)
      return;
    int fd = open_render_node();
    if (fd >= 0) {
      renderer.drm_fd = fd;
      renderer.owns_drm_fd = true;
    }
  }

  int timer_get_duration_ns(wlr_render_timer* timer) {
    auto* render_timer = URA_WL_CONTAINER_OF(timer, RenderTimer, base);
    if (render_timer->end.tv_sec == 0 && render_timer->end.tv_nsec == 0)
      return -1;
    time_t sec = render_timer->end.tv_sec - render_timer->start.tv_sec;
    long nsec = render_timer->end.tv_nsec - render_timer->start.tv_nsec;
    return static_cast<int>(sec * 1000000000L + nsec);
  }

  void timer_destroy(wlr_render_timer* timer) {
    auto* render_timer = URA_WL_CONTAINER_OF(timer, RenderTimer, base);
    delete render_timer;
  }

  const wlr_render_timer_impl timer_impl = {
    .get_duration_ns = timer_get_duration_ns,
    .destroy = timer_destroy,
  };

  wlr_render_timer* timer_create(wlr_renderer* renderer) {
    (void)renderer;
    auto* timer = new (std::nothrow) RenderTimer();
    if (!timer)
      return nullptr;
    timer->base.impl = &timer_impl;
    return &timer->base;
  }

  const wlr_drm_format_set*
  get_texture_formats(wlr_renderer* renderer, uint32_t buffer_caps) {
    auto* self = Renderer::from(renderer);
    if (buffer_caps & WLR_BUFFER_CAP_DMABUF)
      return self->texture_formats.len > 0 ? &self->texture_formats : nullptr;
    if (buffer_caps & (WLR_BUFFER_CAP_DATA_PTR | WLR_BUFFER_CAP_SHM))
      return &self->shm_formats;
    return nullptr;
  }

  const wlr_drm_format_set* get_render_formats(wlr_renderer* renderer) {
    auto* self = Renderer::from(renderer);
    if (self->render_formats.len > 0)
      return &self->render_formats;
    return &self->shm_formats;
  }

  int get_drm_fd(wlr_renderer* renderer) {
    return Renderer::from(renderer)->drm_fd;
  }

  wlr_texture* texture_from_buffer(wlr_renderer* renderer, wlr_buffer* buffer) {
    auto* self = Renderer::from(renderer);
    auto* texture = self->create_texture_from_buffer(buffer);
    return texture ? &texture->base : nullptr;
  }

  wlr_render_pass* begin_buffer_pass(
    wlr_renderer* renderer,
    wlr_buffer* buffer,
    const wlr_buffer_pass_options* options
  ) {
    auto* self = Renderer::from(renderer);
    return self->begin_buffer_pass(buffer, options);
  }

  void destroy(wlr_renderer* renderer) {
    delete Renderer::from(renderer);
  }

  const wlr_renderer_impl renderer_impl = {
    .get_texture_formats = get_texture_formats,
    .get_render_formats = get_render_formats,
    .destroy = destroy,
    .get_drm_fd = get_drm_fd,
    .texture_from_buffer = texture_from_buffer,
    .begin_buffer_pass = begin_buffer_pass,
    .render_timer_create = timer_create,
  };

} // namespace

Renderer::Renderer() {
  wl_list_init(&this->buffers);
  wl_list_init(&this->textures);
}

Renderer::~Renderer() {
  // The retire poller must never fire while the device is being torn down.
  this->retire_timer.reset();
  this->cached_pass.reset();
  this->pass_in_use = false;

  wlr::for_each_safe<Texture>(
    &this->textures,
    &Texture::link,
    [](Texture& texture) { delete &texture; }
  );

  this->drain_retired();

  wlr::for_each_safe<Buffer>(&this->buffers, &Buffer::link, [](Buffer& buffer) {
    delete &buffer;
  });

  this->drain_retired();

  // Slots must be destroyed after drain_retired() above, which waits for
  // every submitted upload to complete before their resources go away.
  this->destroy_upload_slots();

  if (this->engine && this->retire_timeline) {
    this->device().destroySemaphore(this->retire_timeline);
    this->retire_timeline = nullptr;
  }

  this->engine.reset();

  wlr_drm_format_set_finish(&this->texture_formats);
  wlr_drm_format_set_finish(&this->render_formats);
  wlr_drm_format_set_finish(&this->shm_formats);

  if (this->drm_fd >= 0 && this->owns_drm_fd)
    close(this->drm_fd);
  this->drm_fd = -1;
}

bool Renderer::init(wlr_backend* backend) {
  if (!backend)
    return false;

  resolve_drm_fd(*this, backend);

  bool has_drm_dev = false;
  uint32_t drm_major = 0;
  uint32_t drm_minor = 0;
  if (this->drm_fd >= 0) {
    struct stat st {};
    if (fstat(this->drm_fd, &st) == 0) {
      has_drm_dev = true;
      drm_major = major(st.st_rdev);
      drm_minor = minor(st.st_rdev);
    }
  }

  hierro::native::vulkan::NativeHeadlessDesc desc;
  desc.extent = { 1, 1 };
  desc.format = hierro::Format::eB8G8R8A8Unorm;
  desc.optional_device_extensions = {
    vk::KHRExternalMemoryFdExtensionName,
    vk::EXTExternalMemoryDmaBufExtensionName,
    vk::EXTImageDrmFormatModifierExtensionName,
    vk::KHRExternalSemaphoreFdExtensionName,
    vk::EXTQueueFamilyForeignExtensionName,
    vk::KHRImageFormatListExtensionName,
    vk::EXTPhysicalDeviceDrmExtensionName,
  };
  if (has_drm_dev) {
    desc.physical_device_selector = [drm_major,
                                     drm_minor](vk::PhysicalDevice physical) {
      if (!device_has_extension(
            physical,
            vk::EXTPhysicalDeviceDrmExtensionName
          ))
        return false;
      auto properties = physical.getProperties2<
        vk::PhysicalDeviceProperties2,
        vk::PhysicalDeviceDrmPropertiesEXT>();
      const auto& drm = properties.get<vk::PhysicalDeviceDrmPropertiesEXT>();
      const bool render_match = drm.hasRender
        && static_cast<uint32_t>(drm.renderMajor) == drm_major
        && static_cast<uint32_t>(drm.renderMinor) == drm_minor;
      const bool primary_match = drm.hasPrimary
        && static_cast<uint32_t>(drm.primaryMajor) == drm_major
        && static_cast<uint32_t>(drm.primaryMinor) == drm_minor;
      return render_match || primary_match;
    };
  }

  auto result = hierro::native::vulkan::init_headless(desc);
  if (!result && desc.physical_device_selector) {
    ura::log::warn(
      "No Vulkan device matched DRM node {}:{}, falling back to default: {}",
      drm_major,
      drm_minor,
      result.error().message
    );
    desc.physical_device_selector = {};
    result = hierro::native::vulkan::init_headless(desc);
  }
  if (!result) {
    ura::log::error(
      "Failed to initialize hierro Vulkan renderer: {}",
      result.error().message
    );
    return false;
  }
  this->engine = std::move(*result);

  auto device = this->device();
  auto physical = this->physical_device();
  this->memory_properties = physical.getMemoryProperties();
  auto has_extension = [this](const char* name) {
    return hierro::native::vulkan::has_device_extension(*this->engine, name);
  };

  this->dmabuf_supported = has_extension(vk::KHRExternalMemoryFdExtensionName)
    && has_extension(vk::EXTExternalMemoryDmaBufExtensionName)
    && has_extension(vk::EXTImageDrmFormatModifierExtensionName);
  this->foreign_queue_supported =
    has_extension(vk::EXTQueueFamilyForeignExtensionName);
  this->sync_file_supported =
    has_extension(vk::KHRExternalSemaphoreFdExtensionName)
    && supports_sync_file(physical);
  this->timeline_supported =
    this->dmabuf_supported && this->sync_file_supported;

  if (this->sync_file_supported) {
    this->import_semaphore_fd =
      reinterpret_cast<PFN_vkImportSemaphoreFdKHR>(vkGetDeviceProcAddr(
        static_cast<VkDevice>(device),
        "vkImportSemaphoreFdKHR"
      ));
    this->get_semaphore_fd = reinterpret_cast<PFN_vkGetSemaphoreFdKHR>(
      vkGetDeviceProcAddr(static_cast<VkDevice>(device), "vkGetSemaphoreFdKHR")
    );
  }

  // SHM is always available: it is the fallback for headless and nested
  // backends and the readback path for screencopy.
  for (uint32_t format : {
         DRM_FORMAT_ARGB8888,
         DRM_FORMAT_XRGB8888,
         DRM_FORMAT_ABGR8888,
         DRM_FORMAT_XBGR8888,
       }) {
    if (!DrmFormat::from_drm(format))
      continue;
    wlr_drm_format_set_add(&this->shm_formats, format, DRM_FORMAT_MOD_INVALID);
  }

  if (!this->dmabuf_supported) {
    // The DRM output still needs a primary swapchain even when the renderer
    // cannot import DMA-BUFs. Linear buffers are mmap-able (dumb buffers) and
    // are rendered through the SHM path, so advertise them as renderable:
    // wlroots recreates the swapchain from this set when an output is enabled
    // again after it had been disabled.
    for (uint32_t format : {
           DRM_FORMAT_ARGB8888,
           DRM_FORMAT_XRGB8888,
           DRM_FORMAT_ABGR8888,
           DRM_FORMAT_XBGR8888,
         }) {
      if (!DrmFormat::from_drm(format))
        continue;
      wlr_drm_format_set_add(
        &this->render_formats,
        format,
        DRM_FORMAT_MOD_LINEAR
      );
      wlr_drm_format_set_add(
        &this->render_formats,
        format,
        DRM_FORMAT_MOD_INVALID
      );
    }
  }

  if (this->dmabuf_supported) {
    for (const auto& info : DrmFormat::all()) {
      bool sampled = query_external_image_support(
        physical,
        info.vk_format,
        DRM_FORMAT_MOD_LINEAR,
        vk::ImageUsageFlagBits::eSampled
      );
      bool render = query_external_image_support(
        physical,
        info.vk_format,
        DRM_FORMAT_MOD_LINEAR,
        vk::ImageUsageFlagBits::eColorAttachment
      );
      bool added_any = false;
      if (sampled) {
        add_format(
          &this->texture_formats,
          info.drm_format,
          DRM_FORMAT_MOD_LINEAR
        );
        added_any = true;
      }
      if (render && info.renderable()) {
        add_format(
          &this->render_formats,
          info.drm_format,
          DRM_FORMAT_MOD_LINEAR
        );
        added_any = true;
      }

      // 10-bit DRM formats stay in texture_formats so clients can submit
      // them, but render_formats is limited to the 8-bit UNORM targets the
      // public hierro PipelineDesc format set can build today.
      auto modifiers = query_modifiers(physical, info.vk_format);
      for (const auto& modifier : modifiers) {
        const auto features = modifier.features;
        const bool mod_sampled =
          bool(features & vk::FormatFeatureFlagBits::eSampledImage);
        const bool mod_render =
          bool(features & vk::FormatFeatureFlagBits::eColorAttachment)
          && bool(features & vk::FormatFeatureFlagBits::eColorAttachmentBlend);
        if (mod_sampled && sampled) {
          add_format(
            &this->texture_formats,
            info.drm_format,
            modifier.modifier
          );
          added_any = true;
        }
        if (mod_render && render && info.renderable()) {
          add_format(&this->render_formats, info.drm_format, modifier.modifier);
        }
      }
      if (!added_any)
        ura::log::debug(
          "No usable DMA-BUF modifiers for DRM format 0x{:x}",
          info.drm_format
        );
    }
  }

  ura::log::info(
    "Initialized hierro Vulkan renderer (drm_fd={}, dmabuf={}, "
    "foreign_queue={}, timeline={}, texture_formats={}, render_formats={})",
    this->drm_fd,
    this->dmabuf_supported ? "yes" : "no",
    this->foreign_queue_supported ? "yes" : "no",
    this->timeline_supported ? "yes" : "no",
    this->texture_formats.len,
    this->render_formats.len
  );

  hierro::register_embedded_shader(
    kShaderPath,
    std::span<const std::uint8_t>(ura_quad_spv)
  );
  hierro::register_embedded_shader(
    kBindlessShaderPath,
    std::span<const std::uint8_t>(ura_quad_bindless_spv)
  );

  this->graph_pass = &this->engine->graph().add_pass("ura-quads");
  this->graph_pass->write_color(
    hierro::ColorAttachment {
      hierro::SWAPCHAIN_ID,
      hierro::LoadOp::eLoad,
      { 0.f, 0.f, 0.f, 0.f },
    }
  );
  this->graph_pass->on_execute([this](hierro::RenderContext& context) {
    return this->record_quads(context);
  });

  uint32_t caps = WLR_BUFFER_CAP_DATA_PTR | WLR_BUFFER_CAP_SHM;
  if (this->dmabuf_supported)
    caps |= WLR_BUFFER_CAP_DMABUF;

  {
    vk::SemaphoreTypeCreateInfo type_info(vk::SemaphoreType::eTimeline, 0);
    vk::SemaphoreCreateInfo create_info;
    create_info.setPNext(&type_info);
    auto semaphore_result = this->device().createSemaphore(create_info);
    if (semaphore_result.result != vk::Result::eSuccess) {
      ura::log::error("Failed to create retire timeline semaphore");
      return false;
    }
    this->retire_timeline = semaphore_result.value;
  }

  wlr_renderer_init(&this->base, &renderer_impl, caps);
  this->base.features.input_color_transform = false;
  this->base.features.output_color_transform = false;
  this->base.features.timeline = this->timeline_supported;

  return true;
}

wlr_render_pass* Renderer::begin_buffer_pass(
  wlr_buffer* buffer,
  const wlr_buffer_pass_options* options
) {
  return RenderPass::begin(*this, buffer, options);
}

Texture* Renderer::create_texture_from_buffer(wlr_buffer* buffer) {
  return Texture::from_buffer(*this, buffer);
}

uint32_t Renderer::find_memory_type(
  uint32_t type_bits,
  vk::MemoryPropertyFlags required
) const {
  const auto& properties = this->memory_properties;
  for (uint32_t i = 0; i < properties.memoryTypeCount; i++) {
    if (
      (type_bits & (1u << i)) != 0
      && (properties.memoryTypes[i].propertyFlags & required) == required
    )
      return i;
  }
  return UINT32_MAX;
}

bool Renderer::immediate(const std::function<void(vk::CommandBuffer)>& record) {
  if (!this->engine || !record)
    return false;
  auto status = hierro::native::vulkan::immediate_submit(
    *this->engine,
    [&](vk::CommandBuffer command) -> hierro::Status {
      record(command);
      return hierro::Ok();
    }
  );
  return status.has_value();
}

bool Renderer::register_sampled_image(
  std::string_view prefix,
  vk::Image image,
  vk::ImageView view,
  vk::Format format,
  uint32_t width,
  uint32_t height,
  hierro::TextureHandle& out_handle,
  hierro::TextureHandles& out_bindless
) {
  if (!this->engine)
    return false;
  auto name = std::string(prefix) + std::to_string(this->next_texture_name++);
  hierro::native::vulkan::ExternalImageViewDesc desc;
  desc.image = image;
  desc.image_view = view;
  desc.format = format;
  desc.extent = { width, height };
  desc.sampler = hierro::Sampler::eLinearClamp;

  auto& engine = *this->engine;
  auto handle = hierro::native::vulkan::import_external_image(
    engine, engine.resources(), name, desc
  );
  if (!handle) {
    ura::log::error(
      "Failed to register {} texture: {}",
      prefix,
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
      "Failed to allocate {} bindless handles: {}",
      prefix,
      bindless.error().message
    );
    (void)engine.resources().destroy(*handle);
    return false;
  }
  out_handle = *handle;
  out_bindless = *bindless;
  return true;
}

bool Renderer::create_local_image(
  vk::Format format,
  uint32_t width,
  uint32_t height,
  vk::ImageUsageFlags usage,
  vk::Image& image,
  vk::DeviceMemory& memory,
  vk::ImageView& view
) {
  auto device = this->device();
  vk::ImageCreateInfo info;
  info.setImageType(vk::ImageType::e2D)
    .setFormat(format)
    .setExtent({ width, height, 1 })
    .setMipLevels(1)
    .setArrayLayers(1)
    .setSamples(vk::SampleCountFlagBits::e1)
    .setTiling(vk::ImageTiling::eOptimal)
    .setUsage(usage)
    .setSharingMode(vk::SharingMode::eExclusive)
    .setInitialLayout(vk::ImageLayout::eUndefined);
  auto image_result = device.createImage(info);
  if (image_result.result != vk::Result::eSuccess)
    return false;
  image = image_result.value;

  auto requirements = device.getImageMemoryRequirements(image);
  uint32_t type = this->find_memory_type(
    requirements.memoryTypeBits,
    vk::MemoryPropertyFlagBits::eDeviceLocal
  );
  if (type == UINT32_MAX)
    type = this->find_memory_type(requirements.memoryTypeBits, {});
  if (type == UINT32_MAX) {
    device.destroyImage(image);
    image = nullptr;
    return false;
  }

  vk::MemoryAllocateInfo allocation;
  allocation.setAllocationSize(requirements.size).setMemoryTypeIndex(type);
  auto memory_result = device.allocateMemory(allocation);
  if (memory_result.result != vk::Result::eSuccess) {
    device.destroyImage(image);
    image = nullptr;
    return false;
  }
  memory = memory_result.value;
  if (device.bindImageMemory(image, memory, 0) != vk::Result::eSuccess) {
    device.freeMemory(memory);
    device.destroyImage(image);
    image = nullptr;
    memory = nullptr;
    return false;
  }

  vk::ImageViewCreateInfo view_info;
  view_info.setImage(image)
    .setViewType(vk::ImageViewType::e2D)
    .setFormat(format)
    .setSubresourceRange({ vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1 });
  auto view_result = device.createImageView(view_info);
  if (view_result.result != vk::Result::eSuccess) {
    device.freeMemory(memory);
    device.destroyImage(image);
    image = nullptr;
    memory = nullptr;
    return false;
  }
  view = view_result.value;
  return true;
}

bool Renderer::create_host_buffer(
  vk::DeviceSize size,
  vk::Buffer& buffer,
  vk::DeviceMemory& memory,
  void** mapped,
  vk::BufferUsageFlags usage
) const {
  auto device = this->device();
  vk::BufferCreateInfo info;
  info.setSize(size).setUsage(usage).setSharingMode(
    vk::SharingMode::eExclusive
  );
  auto buffer_result = device.createBuffer(info);
  if (buffer_result.result != vk::Result::eSuccess)
    return false;
  buffer = buffer_result.value;

  auto requirements = device.getBufferMemoryRequirements(buffer);
  uint32_t type = this->find_memory_type(
    requirements.memoryTypeBits,
    vk::MemoryPropertyFlagBits::eHostVisible
      | vk::MemoryPropertyFlagBits::eHostCoherent
  );
  if (type == UINT32_MAX) {
    device.destroyBuffer(buffer);
    buffer = nullptr;
    return false;
  }
  vk::MemoryAllocateInfo allocation;
  allocation.setAllocationSize(requirements.size).setMemoryTypeIndex(type);
  auto memory_result = device.allocateMemory(allocation);
  if (memory_result.result != vk::Result::eSuccess) {
    device.destroyBuffer(buffer);
    buffer = nullptr;
    return false;
  }
  memory = memory_result.value;
  if (device.bindBufferMemory(buffer, memory, 0) != vk::Result::eSuccess) {
    device.freeMemory(memory);
    device.destroyBuffer(buffer);
    buffer = nullptr;
    memory = nullptr;
    return false;
  }
  if (mapped) {
    auto map_result = device.mapMemory(memory, 0, size);
    if (map_result.result != vk::Result::eSuccess) {
      device.freeMemory(memory);
      device.destroyBuffer(buffer);
      buffer = nullptr;
      memory = nullptr;
      return false;
    }
    *mapped = map_result.value;
  }
  return true;
}

void Renderer::destroy_retired(RetiredEntry& entry) {
  if (!this->engine) {
    if (entry.wlr_buf) {
      wlr_buffer_unlock(entry.wlr_buf);
      entry.wlr_buf = nullptr;
    }
    return;
  }
  auto device = this->device();
  for (auto semaphore : entry.semaphores)
    if (semaphore)
      device.destroySemaphore(semaphore);
  entry.semaphores.clear();
  if (entry.view) {
    device.destroyImageView(entry.view);
    entry.view = nullptr;
  }
  if (entry.image) {
    device.destroyImage(entry.image);
    entry.image = nullptr;
  }
  if (entry.memory) {
    device.freeMemory(entry.memory);
    entry.memory = nullptr;
  }
  if (entry.buffer) {
    device.destroyBuffer(entry.buffer);
    entry.buffer = nullptr;
  }
  if (entry.buffer_memory) {
    device.freeMemory(entry.buffer_memory);
    entry.buffer_memory = nullptr;
  }
  if (entry.wlr_buf) {
    wlr_buffer_unlock(entry.wlr_buf);
    entry.wlr_buf = nullptr;
  }
}

void Renderer::retire(RetiredEntry entry) {
  const bool empty = entry.semaphores.empty() && !entry.view && !entry.image
    && !entry.memory && !entry.buffer && !entry.buffer_memory && !entry.wlr_buf;
  if (empty)
    return;
  if (!this->engine || !this->retire_timeline || entry.serial == 0) {
    this->destroy_retired(entry);
    return;
  }
  // Retirement is deferred by definition: queue it and let the poller, the
  // next frame or the event-loop flush collect it. Collecting here would also
  // make "is it still pending" depend on how fast the GPU happens to be.
  this->retired.push_back(std::move(entry));
  this->arm_retire_timer();
}

void Renderer::retire_buffer(wlr_buffer* buffer) {
  if (!buffer)
    return;
  // Consumes the caller's lock (destroy_retired() unlocks it), exactly like a
  // Texture deferral.
  RetiredEntry entry;
  entry.serial = this->retire_serial;
  entry.wlr_buf = buffer;
  this->retire(std::move(entry));
}

void Renderer::set_event_loop(wl_event_loop* loop) {
  this->retire_loop = loop;
  if (this->has_retired())
    this->arm_retire_timer();
}

void Renderer::arm_retire_timer() {
  if (!this->retire_loop || this->retired.empty())
    return;
  if (!this->retire_timer) {
    if (!this->retire_timer.create(this->retire_loop, [this] {
          // One-shot: the source is no longer pending once it fires.
          this->retire_timer_armed = false;
          (void)this->collect_retired();
          // Entries may still be in flight; keep polling until the deque
          // drains. collect_retired() disarms once it is empty.
          if (!this->retired.empty())
            this->arm_retire_timer();
        })) {
      return;
    }
  }
  // Already armed: the pending 2 ms tick collects the new entry as well.
  if (this->retire_timer_armed)
    return;
  // 2 ms: short enough that wl_buffer.release reaches a client on the next
  // event-loop iteration, long enough not to spin on an idle desktop.
  if (this->retire_timer.arm(std::chrono::milliseconds(2)))
    this->retire_timer_armed = true;
}

bool Renderer::collect_retired() {
  if (!this->engine || !this->retire_timeline || this->retired.empty())
    return false;
  auto result = this->device().getSemaphoreCounterValue(this->retire_timeline);
  if (result.result != vk::Result::eSuccess)
    return false;

  // Fast path: avoid any moves or allocations when nothing has retired yet.
  bool any_ready = false;
  for (const auto& entry : this->retired) {
    if (entry.serial <= result.value) {
      any_ready = true;
      break;
    }
  }
  if (!any_ready)
    return false;

  // Partition in place so a higher serial at the front never starves completed
  // entries behind it, and destroy completed entries outside the live vector
  // so wlr_buffer_unlock() re-entering Buffer destruction can push safely.
  this->retired_ready.clear();
  std::size_t write = 0;
  for (std::size_t read = 0; read < this->retired.size(); ++read) {
    if (this->retired[read].serial <= result.value) {
      this->retired_ready.push_back(std::move(this->retired[read]));
    } else {
      if (write != read)
        this->retired[write] = std::move(this->retired[read]);
      ++write;
    }
  }
  this->retired.resize(write);

  // Move to a local vector in case destroy_retired() re-enters collect_retired.
  auto ready = std::move(this->retired_ready);
  this->retired_ready.clear();
  for (auto& entry : ready) this->destroy_retired(entry);
  ready.clear();
  if (this->retired_ready.capacity() < ready.capacity())
    this->retired_ready = std::move(ready);

  if (this->retired.empty()) {
    this->retire_timer.disarm();
    this->retire_timer_armed = false;
  }
  return true;
}

bool Renderer::wait_retire_serial(uint64_t serial) {
  if (!this->engine || !this->retire_timeline || serial == 0)
    return true;
  vk::SemaphoreWaitInfo info;
  info.setSemaphores(this->retire_timeline).setValues(serial);
  auto result = this->device().waitSemaphores(
    info,
    ura::kRetireWaitTimeoutNs
  );
  if (result == vk::Result::eTimeout) {
    ura::log::error(
      "Timed out waiting for GPU work (retire serial {}, {} ms)",
      serial,
      ura::kRetireWaitTimeoutNs / 1'000'000ULL
    );
    return false;
  }
  return result == vk::Result::eSuccess;
}

bool Renderer::signal_retire_timeline(uint64_t serial) {
  if (!this->engine || !this->retire_timeline)
    return false;
  vk::SemaphoreSubmitInfo info;
  info.setSemaphore(this->retire_timeline)
    .setValue(serial)
    .setStageMask(vk::PipelineStageFlagBits2::eAllCommands);
  vk::SubmitInfo2 submit;
  submit.setSignalSemaphoreInfoCount(1).setPSignalSemaphoreInfos(&info);
  if (this->queue().submit2(submit, nullptr) != vk::Result::eSuccess)
    return false;
  this->retire_serial = serial;
  return true;
}

void Renderer::drain_retired() {
  if (this->retire_serial > 0)
    (void)this->wait_retire_serial(this->retire_serial);
  while (!this->retired.empty()) {
    auto batch = std::move(this->retired);
    this->retired.clear();
    for (auto& entry : batch) this->destroy_retired(entry);
  }
}

bool Renderer::create_upload_slot(UploadSlot& slot) {
  if (!this->engine || !this->retire_timeline)
    return false;
  auto device = this->device();

  vk::CommandPoolCreateInfo pool_info;
  pool_info
    .setFlags(
      vk::CommandPoolCreateFlagBits::eTransient
      | vk::CommandPoolCreateFlagBits::eResetCommandBuffer
    )
    .setQueueFamilyIndex(
      hierro::native::vulkan::queue_family_index(*this->engine)
    );
  auto pool_result = device.createCommandPool(pool_info);
  if (pool_result.result != vk::Result::eSuccess)
    return false;
  slot.pool = pool_result.value;

  vk::CommandBufferAllocateInfo allocate;
  allocate.setCommandPool(slot.pool)
    .setLevel(vk::CommandBufferLevel::ePrimary)
    .setCommandBufferCount(1);
  auto buffer_result = device.allocateCommandBuffers(allocate);
  if (
    buffer_result.result != vk::Result::eSuccess || buffer_result.value.empty()
  ) {
    device.destroyCommandPool(slot.pool);
    slot.pool = nullptr;
    return false;
  }
  slot.cmd = buffer_result.value.front();
  slot.pending_serial = 0;
  return true;
}

void Renderer::destroy_upload_slot(UploadSlot& slot) {
  if (!this->engine)
    return;
  auto device = this->device();
  if (slot.mapped && slot.memory) {
    device.unmapMemory(slot.memory);
    slot.mapped = nullptr;
  }
  if (slot.staging) {
    device.destroyBuffer(slot.staging);
    slot.staging = nullptr;
  }
  if (slot.memory) {
    device.freeMemory(slot.memory);
    slot.memory = nullptr;
  }
  if (slot.pool) {
    device.destroyCommandPool(slot.pool);
    slot.pool = nullptr;
  }
  slot.cmd = nullptr;
  slot.capacity = 0;
  slot.pending_serial = 0;
}

void Renderer::destroy_upload_slots() {
  for (auto& slot : this->upload_slots) this->destroy_upload_slot(slot);
  this->upload_slots.clear();
}

UploadSlot* Renderer::acquire_upload_slot(vk::DeviceSize bytes) {
  if (!this->engine || !this->retire_timeline)
    return nullptr;
  auto device = this->device();

  uint64_t completed = 0;
  auto counter = device.getSemaphoreCounterValue(this->retire_timeline);
  if (counter.result == vk::Result::eSuccess)
    completed = counter.value;

  UploadSlot* slot = nullptr;
  for (auto& candidate : this->upload_slots) {
    if (!candidate.poisoned && candidate.pending_serial <= completed) {
      slot = &candidate;
      break;
    }
  }

  // No idle slot: grow the pool while under the cap, otherwise apply
  // bounded backpressure by waiting for the least recently submitted
  // slot. Only a fully saturated pool can block the caller.
  if (!slot && this->upload_slots.size() < Renderer::kMaxUploadSlots) {
    UploadSlot fresh;
    if (this->create_upload_slot(fresh)) {
      this->upload_slots.push_back(std::move(fresh));
      slot = &this->upload_slots.back();
    }
  }
  if (!slot) {
    for (auto& candidate : this->upload_slots) {
      if (candidate.poisoned)
        continue;
      if (!slot || candidate.pending_serial < slot->pending_serial)
        slot = &candidate;
    }
    if (slot && slot->pending_serial > completed) {
      // Waiting can only fail on device loss/timeout. Do not hand the slot
      // out in that case: its staging buffer may still be read by the GPU.
      if (!this->wait_retire_serial(slot->pending_serial))
        return nullptr;
    }
  }
  if (!slot)
    return nullptr;

  // The slot is idle on the GPU (pending_serial <= completed), so the old
  // staging buffer can be destroyed immediately when it must grow.
  if (!slot->staging || slot->capacity < bytes) {
    const auto grow = std::max<vk::DeviceSize>(bytes, slot->capacity * 2);
    if (slot->mapped && slot->memory) {
      device.unmapMemory(slot->memory);
      slot->mapped = nullptr;
    }
    if (slot->staging) {
      device.destroyBuffer(slot->staging);
      slot->staging = nullptr;
    }
    if (slot->memory) {
      device.freeMemory(slot->memory);
      slot->memory = nullptr;
    }
    slot->capacity = 0;
    if (!this->create_host_buffer(
          grow,
          slot->staging,
          slot->memory,
          &slot->mapped,
          vk::BufferUsageFlagBits::eTransferSrc
        )) {
      return nullptr;
    }
    slot->capacity = grow;
  }

  if (device.resetCommandPool(slot->pool) != vk::Result::eSuccess)
    return nullptr;
  return slot;
}

bool Renderer::copy_image_to_host(
  vk::Image image,
  vk::ImageLayout current_layout,
  vk::ImageLayout final_layout,
  vk::Buffer destination,
  int32_t x,
  int32_t y,
  uint32_t width,
  uint32_t height
) {
  return this->immediate([&](vk::CommandBuffer command) {
    // Always emit this dependency, even when the image already sits in
    // eTransferSrcOptimal: the frame that produced it (or an asynchronous
    // SHM upload) may still be in flight on this queue, and its writes --
    // including the final layout transition -- must be made available to
    // the transfer read below. With oldLayout == newLayout this is a pure
    // memory dependency and performs no transition.
    vk::ImageMemoryBarrier2 to_transfer;
    to_transfer.setSrcStageMask(vk::PipelineStageFlagBits2::eAllCommands)
      .setSrcAccessMask(vk::AccessFlagBits2::eMemoryWrite)
      .setDstStageMask(vk::PipelineStageFlagBits2::eTransfer)
      .setDstAccessMask(vk::AccessFlagBits2::eTransferRead)
      .setOldLayout(current_layout)
      .setNewLayout(vk::ImageLayout::eTransferSrcOptimal)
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
      .setImageOffset({ x, y, 0 })
      .setImageExtent({ width, height, 1 });
    command.copyImageToBuffer(
      image,
      vk::ImageLayout::eTransferSrcOptimal,
      destination,
      region
    );

    if (final_layout != vk::ImageLayout::eTransferSrcOptimal) {
      vk::ImageMemoryBarrier2 to_final;
      to_final.setSrcStageMask(vk::PipelineStageFlagBits2::eTransfer)
        .setSrcAccessMask(vk::AccessFlagBits2::eTransferRead)
        .setDstStageMask(vk::PipelineStageFlagBits2::eAllCommands)
        .setDstAccessMask(vk::AccessFlagBits2::eMemoryRead)
        .setOldLayout(vk::ImageLayout::eTransferSrcOptimal)
        .setNewLayout(final_layout)
        .setImage(image)
        .setSubresourceRange({ vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1 });
      command.pipelineBarrier2(
        vk::DependencyInfo {}.setImageMemoryBarriers(to_final)
      );
    }

    vk::BufferMemoryBarrier2 host_barrier;
    host_barrier.setSrcStageMask(vk::PipelineStageFlagBits2::eTransfer)
      .setSrcAccessMask(vk::AccessFlagBits2::eTransferWrite)
      .setDstStageMask(vk::PipelineStageFlagBits2::eHost)
      .setDstAccessMask(vk::AccessFlagBits2::eHostRead)
      .setBuffer(destination)
      .setOffset(0)
      .setSize(VK_WHOLE_SIZE);
    command.pipelineBarrier2(
      vk::DependencyInfo {}.setBufferMemoryBarriers(host_barrier)
    );
  });
}

hierro::Pipeline* Renderer::pipeline_for(vk::Format format, bool blend_none) {
  const auto* info = DrmFormat::from_vk(format);
  if (!info || !info->renderable()) {
    ura::log::error(
      "No hierro pipeline format for Vulkan format {}",
      static_cast<int>(format)
    );
    return nullptr;
  }
  uint64_t key =
    (static_cast<uint64_t>(format) << 1) | (blend_none ? 1ull : 0ull);
  auto found = this->pipelines.find(key);
  if (found != this->pipelines.end())
    return found->second;

  hierro::GraphicsPipelineState state;
  state.cull_mode = hierro::CullMode::eNone;
  state.topology = hierro::PrimitiveTopology::eTriangleList;
  state.depth_compare = hierro::CompareOp::eAlways;
  state.depth_test = false;
  state.depth_write = false;
  state.blend = blend_none ? hierro::BlendMode::eNone
                           : hierro::BlendMode::ePremultipliedAlpha;

  hierro::PipelineDesc desc;
  desc.shader = kShaderPath;
  desc.color_formats = { info->hierro_format };
  desc.graphics = state;
  auto result = this->engine->create_pipeline(desc);
  if (!result) {
    ura::log::error(
      "Failed to create hierro quad pipeline: {}",
      result.error().message
    );
    this->pipelines.emplace(key, nullptr);
    return nullptr;
  }
  this->pipelines.emplace(key, *result);
  return *result;
}

hierro::Status Renderer::record_quads(hierro::RenderContext& context) {
  if (!this->current_commands || this->current_commands->empty())
    return hierro::Ok();

  std::vector<QuadInstance>& instances = this->quad_instances;
  instances.clear();
  instances.reserve(this->current_commands->size());
  for (const auto& command : *this->current_commands)
    instances.push_back(command.instance);

  auto address = context.upload_transient(
    instances.data(),
    instances.size() * sizeof(QuadInstance),
    alignof(QuadInstance)
  );
  if (!address)
    return std::unexpected(address.error());

  QuadPush push;
  push.instances = *address;
  push.width = this->current_extent.width;
  push.height = this->current_extent.height;

  hierro::Pipeline* bound = nullptr;
  for (std::size_t i = 0; i < this->current_commands->size(); i++) {
    const auto& command = (*this->current_commands)[i];
    if (
      !command.pipeline || command.scissor_count == 0
      || !this->current_scissors
    )
      continue;
    if (bound != command.pipeline) {
      auto status = context.bind_pipeline(command.pipeline);
      if (!status)
        return status;
      bound = command.pipeline;
    }
    push.first = static_cast<uint32_t>(i);
    context.push_data(push);
    const auto begin = command.scissor_offset;
    const auto end = begin + command.scissor_count;
    for (uint32_t s = begin; s < end; ++s) {
      const auto& scissor = (*this->current_scissors)[s];
      context.set_scissor(
        scissor.x1,
        scissor.y1,
        static_cast<uint32_t>(scissor.x2 - scissor.x1),
        static_cast<uint32_t>(scissor.y2 - scissor.y1)
      );
      context.draw(6, 1, 0, 0);
    }
  }
  return hierro::Ok();
}

} // namespace ura::render::hierro_backend

extern "C" struct wlr_renderer*
ura_renderer_create(struct wlr_backend* backend) {
  using namespace ura::render::hierro_backend;

  if (!backend)
    return nullptr;
  auto* renderer = new (std::nothrow) Renderer();
  if (!renderer)
    return nullptr;
  if (!renderer->init(backend)) {
    delete renderer;
    return nullptr;
  }
  return &renderer->base;
}

namespace ura {

void bind_render_event_loop(RenderState& state, wl_event_loop* loop) {
  if (!state.renderer)
    return;
  auto* renderer = render::hierro_backend::Renderer::from(state.renderer);
  renderer->set_event_loop(loop);
}

bool has_retired(RenderState& state) {
  if (!state.renderer)
    return false;
  return render::hierro_backend::Renderer::from(state.renderer)->has_retired();
}

void retire_buffer(RenderState& state, wlr_buffer* buffer) {
  if (!state.renderer || !buffer)
    return;
  render::hierro_backend::Renderer::from(state.renderer)
    ->retire_buffer(buffer);
}

bool collect_retired(RenderState& state) {
  if (!state.renderer)
    return false;
  return render::hierro_backend::Renderer::from(state.renderer)
    ->collect_retired();
}

} // namespace ura
