#pragma once

#include "core/wlr.hpp"
#include <drm_fourcc.h>
#include <pixman.h>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
#include <hierro/hierro.hpp>
#include <hierro/native/vulkan.hpp>
#include <vulkan/vulkan.hpp>
#include "render/renderer.hpp"
#include "core/wlr_headers.hpp"

namespace ura::render::hierro_backend {

struct Renderer;
struct RenderPass;
struct Texture;
struct Buffer;
struct RenderTimer;

// Describes one sampled or renderable DRM fourcc in Vulkan terms.
struct DrmFormat {
  uint32_t drm_format = 0;
  vk::Format vk_format = vk::Format::eUndefined;
  hierro::Format hierro_format = hierro::Format::eUndefined;
  bool alpha = false;

  [[nodiscard]] bool has_alpha() const noexcept {
    return this->alpha;
  }

  [[nodiscard]] bool renderable() const noexcept {
    return this->hierro_format != hierro::Format::eUndefined;
  }

  static const DrmFormat* from_drm(uint32_t format);
  static const DrmFormat* from_vk(vk::Format format);
  static std::span<const DrmFormat> all();
};

// SHM conversion helpers. The CPU path always normalizes to tightly packed
// RGBA8 for upload and converts back for screencopy/read_pixels consumers.
bool drm_convert_to_rgba(
  const uint8_t* source,
  size_t stride,
  int width,
  int height,
  uint32_t format,
  std::vector<uint8_t>& rgba
);
bool rgba_convert_to_drm(
  const uint8_t* rgba,
  size_t rgba_stride,
  uint8_t* destination,
  size_t destination_stride,
  int width,
  int height,
  uint32_t format
);

// Validates whether an external DMA-BUF image with this DRM modifier can be
// created for the requested usage on the selected physical device.
bool query_external_image_support(
  vk::PhysicalDevice physical,
  vk::Format format,
  uint64_t modifier,
  vk::ImageUsageFlags usage
);

// Slang flags stored in QuadInstance::flags.
enum QuadFlags : uint32_t {
  QuadFlagRect = 1u << 0,
  QuadFlagOpaque = 1u << 1,
  QuadFlagNearest = 1u << 2,
};

// Must stay in sync with src/render/bridge/shaders/ura_quad.slang.
// Field order keeps every vector naturally aligned under the standard
// (std430) layout Slang emits for the physical-storage-buffer access:
// a float4 must start at a 16-byte offset, so `shape` sits before the
// trailing scalars instead of straddling at offset 92 (VUID-
// VkShaderModuleCreateInfo-pCode-08737 without scalarBlockLayout).
struct QuadInstance {
  float dst[4] = {};
  float color[4] = {};
  float transform[4] = { 0.f, 0.f, 1.f, 0.f }; // center x/y, cos, sin
  float uv0[2] = {};
  float uvx[2] = {};
  float uvy[2] = {};
  float tex_size[2] = {};
  // Rounded-shape parameters in physical pixels: xy = corner_radius,
  // border_width.
  float shape[4] = {};
  uint32_t tex_index = UINT32_MAX;
  uint32_t samp_index = UINT32_MAX;
  uint32_t flags = 0;
};

// Must stay in sync with the Push struct in ura_quad.slang.
struct QuadPush {
  uint64_t instances = 0;
  uint32_t width = 0;
  uint32_t height = 0;
  uint32_t first = 0;
};

static_assert(sizeof(QuadInstance) == 108);
static_assert(offsetof(QuadInstance, shape) == 80);
static_assert(offsetof(QuadInstance, transform) == 32);
static_assert(offsetof(QuadInstance, uv0) == 48);
static_assert(offsetof(QuadInstance, tex_index) == 96);
static_assert(offsetof(QuadInstance, samp_index) == 100);
static_assert(offsetof(QuadInstance, flags) == 104);
static_assert(sizeof(QuadPush) == 24);
static_assert(offsetof(QuadPush, first) == 16);

struct WaitPoint {
  wlr_drm_syncobj_timeline* timeline = nullptr;
  uint64_t point = 0;
};

struct DrawCommand {
  QuadInstance instance {};
  bool blend_none = true;
  hierro::Pipeline* pipeline = nullptr;
  uint32_t scissor_offset = 0;
  uint32_t scissor_count = 0;
};

struct Buffer {
  Renderer* renderer = nullptr;
  wlr_buffer* buffer = nullptr;
  int width = 0;
  int height = 0;
  uint32_t drm_format = DRM_FORMAT_INVALID;

  // DMA-BUF image. For SHM buffers this holds the local render target.
  vk::Image image = nullptr;
  vk::DeviceMemory memory = nullptr;
  vk::ImageView view = nullptr;
  vk::Format vk_format = vk::Format::eUndefined;
  vk::ImageLayout layout = vk::ImageLayout::eUndefined;
  vk::ImageUsageFlags usage {};
  bool imported_dmabuf = false;
  bool supports_sampled = false;
  bool supports_color = false;
  bool initialized = false;
  uint64_t modifier = DRM_FORMAT_MOD_INVALID;

  // Sampled view of a DMA-BUF buffer, registered with hierro.
  bool sampled = false;
  hierro::TextureHandle sampled_handle {};
  hierro::TextureHandles bindless {};

  // Host-visible readback target for rendering into SHM output buffers.
  vk::Buffer readback = nullptr;
  vk::DeviceMemory readback_memory = nullptr;
  void* readback_mapped = nullptr;

  wlr_addon addon {};
  wl_list link {}; // Renderer::buffers
  bool addon_registered = false;
  bool linked = false;

  Buffer();
  ~Buffer();
  Buffer(const Buffer&) = delete;
  Buffer& operator=(const Buffer&) = delete;

  bool ensure_dmabuf(
    wlr_buffer* wlr_buffer,
    const wlr_dmabuf_attributes* pre_fetched = nullptr
  );
  bool ensure_sampled();
  bool ensure_shm_target(uint32_t format);
  bool ensure_readback();
};

struct Texture {
  wlr_texture base {};
  Renderer* owner = nullptr;
  Buffer* buffer = nullptr;
  uint32_t drm_format = DRM_FORMAT_INVALID;
  bool has_alpha = true;
  bool linked = false;
  bool locked = false;
  wl_list link {}; // Renderer::textures

  // Native-format SHM texture owned by this wrapper. SHM textures do not
  // depend on the lifetime of the source wlr_buffer (wlr_texture_from_pixels
  // may release its temporary buffer immediately). Pixels live only in the
  // Vulkan image (uploaded in the buffer's native format); there is no CPU
  // copy kept around.
  bool is_shm = false;
  vk::Image image = nullptr;
  vk::DeviceMemory memory = nullptr;
  vk::ImageView view = nullptr;
  vk::ImageLayout layout = vk::ImageLayout::eUndefined;
  // Retire timeline value of the most recent frame that sampled this texture.
  // Zero means the GPU never sampled it, so a DMA-BUF wlr_buffer lock can be
  // dropped immediately on destruction instead of waiting for unrelated work.
  uint64_t last_used_serial = 0;
  // Retire timeline value of the most recent asynchronous SHM upload into
  // `image`. CPU readbacks must wait on it before reading the image, since
  // the upload (including its layout transitions) is still in flight.
  uint64_t pending_upload_serial = 0;
  hierro::TextureHandle shm_handle {};
  hierro::TextureHandles shm_bindless {};

  Texture();
  ~Texture();
  Texture(const Texture&) = delete;
  Texture& operator=(const Texture&) = delete;

  static Texture* from_buffer(Renderer& renderer, wlr_buffer* buffer);
  bool ensure_shm_image(uint32_t format, size_t stride, const void* data);
  // Upload the given damage rects (buffer coordinates) from `data`.
  bool upload_shm_pixels(
    const uint8_t* data,
    size_t stride,
    std::span<const pixman_box32_t> rects
  );

  static Texture* from(wlr_texture* texture) {
    return URA_WL_CONTAINER_OF(texture, Texture, base);
  }
};

struct RenderTimer {
  wlr_render_timer base {};
  timespec start {};
  timespec end {};
  bool started = false;
};

struct RenderPass {
  wlr_render_pass base {};
  Renderer* renderer = nullptr;
  Buffer* target = nullptr;
  wlr::BufferRef buffer_ref;
  bool pooled = false;
  bool shm_access = false;
  void* shm_data = nullptr;
  size_t shm_stride = 0;
  int width = 0;
  int height = 0;
  std::vector<DrawCommand> commands;
  std::vector<pixman_box32_t> scissors;
  std::vector<WaitPoint> waits;
  // Textures referenced by `commands`; stamped with the submitted frame's
  // retire serial once queued on the GPU.
  std::vector<Texture*> sampled_textures;
  // Sampled DMA-BUFs that still sit in an unfinalised layout. Their
  // eShaderReadOnlyOptimal transition is recorded into the frame's own
  // command buffer (pre_render) instead of blocking on Renderer::immediate().
  std::vector<Buffer*> pending_layout_transitions;

  wlr_drm_syncobj_timeline* signal_timeline = nullptr;
  uint64_t signal_point = 0;
  RenderTimer* timer = nullptr;

  RenderPass() = default;
  ~RenderPass();
  RenderPass(const RenderPass&) = delete;
  RenderPass& operator=(const RenderPass&) = delete;

  static RenderPass* from(wlr_render_pass* pass) {
    return reinterpret_cast<RenderPass*>(pass);
  }

  static RenderPass* try_from(wlr_render_pass* base);
  static wlr_render_pass* begin(
    Renderer& renderer,
    wlr_buffer* buffer,
    const wlr_buffer_pass_options* options
  );

  void add_texture(const wlr_render_texture_options* options);
  void add_rect(const wlr_render_rect_options* options);
  void add_texture_rotated(
    const wlr_render_texture_options* options,
    float rotation,
    double center_x,
    double center_y,
    float corner_radius = 0.f
  );
  void add_rect_rotated(
    const wlr_render_rect_options* options,
    float rotation,
    double center_x,
    double center_y,
    float corner_radius = 0.f,
    float border_width = 0.f
  );
  bool submit();
  void reset();

private:
  void queue_layout_transition(Buffer* buffer);
  hierro::Status record_layout_transitions(vk::CommandBuffer command);
  void finish_layout_transitions();
  bool signal_render_timeline();
  bool render_dmabuf();
  bool render_shm();
};

// One reusable staging slot for asynchronous SHM texture uploads. Each slot
// owns its command pool/buffer and host-visible staging buffer, so uploads
// no longer serialise on a single shared staging allocation or on a blocking
// vkWaitForFences. `pending_serial` is the retire timeline value that must be
// completed before the slot may be reused.
struct UploadSlot {
  vk::CommandPool pool = nullptr;
  vk::CommandBuffer cmd = nullptr;
  vk::Buffer staging = nullptr;
  vk::DeviceMemory memory = nullptr;
  void* mapped = nullptr;
  vk::DeviceSize capacity = 0;
  uint64_t pending_serial = 0;
  // Set when the submission's retire-timeline signal failed. The copy may
  // still be in flight, so the slot is never reused or waited on again.
  bool poisoned = false;
};

// Vulkan handles whose GPU work may still be in flight, destroyed once
// the retire timeline semaphore passes `serial` (or at renderer drain).
struct RetiredEntry {
  uint64_t serial = 0;
  std::vector<vk::Semaphore> semaphores;
  vk::ImageView view = nullptr;
  vk::Image image = nullptr;
  vk::DeviceMemory memory = nullptr;
  vk::Buffer buffer = nullptr;
  vk::DeviceMemory buffer_memory = nullptr;
  wlr_buffer* wlr_buf = nullptr;
};

struct Renderer {
  wlr_renderer base {};
  std::unique_ptr<hierro::Renderer> engine;
  int drm_fd = -1;
  bool owns_drm_fd = false;
  bool dmabuf_supported = false;
  bool foreign_queue_supported = false;
  bool sync_file_supported = false;
  bool timeline_supported = false;

  wlr_drm_format_set texture_formats {};
  wlr_drm_format_set render_formats {};
  wlr_drm_format_set shm_formats {};
  wl_list buffers {}; // Buffer::link
  wl_list textures {}; // Texture::link
  uint64_t next_texture_name = 1;

  hierro::Pass* graph_pass = nullptr;
  std::unordered_map<uint64_t, hierro::Pipeline*> pipelines;

  // Cached once in init() to avoid repeated driver queries on allocation/import.
  vk::PhysicalDeviceMemoryProperties memory_properties {};
  struct DmabufUsageCacheEntry {
    vk::Format format = vk::Format::eUndefined;
    uint64_t modifier = 0;
    bool want_sampled = false;
    bool want_color = false;
    vk::ImageUsageFlags usage {};
  };
  std::vector<DmabufUsageCacheEntry> dmabuf_usage_cache;

  // Valid only while RenderPass::submit() is executing.
  const std::vector<DrawCommand>* current_commands = nullptr;
  const std::vector<pixman_box32_t>* current_scissors = nullptr;
  vk::Extent2D current_extent {};

  // Timeline semaphore tracking submitted frame serials for deferred
  // retirement of semaphores/handles/wlr_buffer locks (fully async).
  vk::Semaphore retire_timeline = nullptr;
  uint64_t retire_serial = 0;
  std::vector<RetiredEntry> retired;
  std::vector<RetiredEntry> retired_ready;

  // Polls the retire timeline while `retired` is non-empty. Without it a
  // completed-but-uncollected entry (an unlocked wlr_buffer) would wait for
  // the next frame that happens to render, which may never come: DMA-BUF
  // clients then block on release_timeline forever.
  wlr::Timer retire_timer;
  // True while the poller is armed; re-arming an armed 2 ms timer every
  // retire() would only repeat timerfd_settime().
  bool retire_timer_armed = false;
  wl_event_loop* retire_loop = nullptr;

  // Pool of asynchronous SHM upload slots, each retired through the
  // shared retire timeline. Capped so a stalled GPU cannot grow it
  // without bound; beyond the cap the oldest slot waits (backpressure).
  static constexpr size_t kMaxUploadSlots = 8;
  std::vector<UploadSlot> upload_slots;

  // Cached once in init(): vkGetDeviceProcAddr per frame is measurable on
  // the explicit-sync path.
  PFN_vkImportSemaphoreFdKHR import_semaphore_fd = nullptr;
  PFN_vkGetSemaphoreFdKHR get_semaphore_fd = nullptr;

  // Reused per-frame instance staging for record_quads() and SHM uploads.
  std::vector<QuadInstance> quad_instances;
  std::vector<pixman_box32_t> upload_clamped;
  std::vector<vk::BufferImageCopy> upload_regions;

  // Reusable RenderPass to avoid per-frame allocation and keep command/scissor
  // vector capacities warm across frames.
  std::unique_ptr<RenderPass> cached_pass;
  bool pass_in_use = false;

  Renderer();
  ~Renderer();
  Renderer(const Renderer&) = delete;
  Renderer& operator=(const Renderer&) = delete;

  bool init(wlr_backend* backend);
  wlr_render_pass*
  begin_buffer_pass(wlr_buffer* buffer, const wlr_buffer_pass_options* options);
  Texture* create_texture_from_buffer(wlr_buffer* buffer);
  Buffer* get_or_create_buffer(
    wlr_buffer* buffer,
    const wlr_dmabuf_attributes* dmabuf_attrs = nullptr
  );

  [[nodiscard]] vk::Device device() const {
    return hierro::native::vulkan::device(*this->engine);
  }

  [[nodiscard]] vk::PhysicalDevice physical_device() const {
    return hierro::native::vulkan::physical_device(*this->engine);
  }

  [[nodiscard]] vk::Queue queue() const {
    return hierro::native::vulkan::queue(*this->engine);
  }

  uint32_t
  find_memory_type(uint32_t type_bits, vk::MemoryPropertyFlags required) const;
  bool immediate(const std::function<void(vk::CommandBuffer)>& record);
  bool register_sampled_image(
    std::string_view prefix,
    vk::Image image,
    vk::ImageView view,
    vk::Format format,
    uint32_t width,
    uint32_t height,
    hierro::TextureHandle& out_handle,
    hierro::TextureHandles& out_bindless
  );
  bool create_local_image(
    vk::Format format,
    uint32_t width,
    uint32_t height,
    vk::ImageUsageFlags usage,
    vk::Image& image,
    vk::DeviceMemory& memory,
    vk::ImageView& view
  );
  bool create_host_buffer(
    vk::DeviceSize size,
    vk::Buffer& buffer,
    vk::DeviceMemory& memory,
    void** mapped,
    vk::BufferUsageFlags usage = vk::BufferUsageFlagBits::eTransferDst
  ) const;
  bool copy_image_to_host(
    vk::Image image,
    vk::ImageLayout current_layout,
    vk::ImageLayout final_layout,
    vk::Buffer destination,
    int32_t x,
    int32_t y,
    uint32_t width,
    uint32_t height
  );
  UploadSlot* acquire_upload_slot(vk::DeviceSize bytes);
  bool create_upload_slot(UploadSlot& slot);
  void destroy_upload_slot(UploadSlot& slot);
  void destroy_upload_slots();
  void retire(RetiredEntry entry);
  // Defers `buffer`'s unlock until the current retire serial completes.
  void retire_buffer(wlr_buffer* buffer);
  void set_event_loop(wl_event_loop* loop);
  void arm_retire_timer();
  bool collect_retired();
  [[nodiscard]] bool has_retired() const {
    return !this->retired.empty();
  }
  bool wait_retire_serial(uint64_t serial);
  // Allocates the retire timeline value for the submission about to be
  // queued. Call it immediately before signal_retire_timeline(): the counter
  // only advances on a successful signal, so a failed submit never leaves the
  // timeline below a value a waiter is blocked on. Numbering at submission
  // time (instead of reserving a serial early and signalling it much later)
  // also keeps two submissions on this queue -- e.g. an SHM texture upload
  // racing a frame -- from sharing one timeline value.
  uint64_t next_retire_serial() const {
    return this->retire_serial + 1;
  }
  bool signal_retire_timeline(uint64_t serial);
  void drain_retired();
  void destroy_retired(RetiredEntry& entry);
  hierro::Pipeline* pipeline_for(vk::Format format, bool blend_none);
  hierro::Status record_quads(hierro::RenderContext& context);

  static Renderer* from(wlr_renderer* renderer) {
    return URA_WL_CONTAINER_OF(renderer, Renderer, base);
  }
};

} // namespace ura::render::hierro_backend
