#pragma once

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

#include "ura/render/backend.hpp"
#include "ura/render/effect.hpp"

extern "C" {
#include <wayland-server-core.h>
}

#define static
#define class class_
#define namespace namespace_
#define delete delete_
extern "C" {
#include <wlr/backend.h>
#include <wlr/render/dmabuf.h>
#include <wlr/render/drm_format_set.h>
#include <wlr/render/drm_syncobj.h>
#include <wlr/render/interface.h>
#include <wlr/render/pass.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/render/wlr_texture.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/util/addon.h>
#include <wlr/util/region.h>
}
#undef static
#undef class
#undef namespace
#undef delete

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
  uint32_t bytes_per_pixel = 4;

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

// Must stay in sync with src/render/hierro/shaders/ura_quad.slang.
struct alignas(16) QuadInstance {
  float dst[4] = {};
  float color[4] = {};
  float transform[4] = { 0.f, 0.f, 1.f, 0.f }; // center x/y, cos, sin
  float uv0[2] = {};
  float uvx[2] = {};
  float uvy[2] = {};
  float tex_size[2] = {};
  uint32_t tex_index = UINT32_MAX;
  uint32_t samp_index = UINT32_MAX;
  uint32_t flags = 0;
  uint32_t pad = 0;
};

// Must stay in sync with the Push struct in ura_quad.slang.
struct QuadPush {
  uint64_t instances = 0;
  uint32_t width = 0;
  uint32_t height = 0;
  uint32_t first = 0;
};

static_assert(sizeof(QuadInstance) == 96);
static_assert(offsetof(QuadInstance, transform) == 32);
static_assert(offsetof(QuadInstance, uv0) == 48);
static_assert(offsetof(QuadInstance, tex_index) == 80);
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
  std::vector<pixman_box32_t> scissors;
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
  vk::DeviceSize readback_size = 0;

  wlr_addon addon {};
  wl_list link {}; // Renderer::buffers
  bool addon_registered = false;
  bool linked = false;

  Buffer();
  ~Buffer();
  Buffer(const Buffer&) = delete;
  Buffer& operator=(const Buffer&) = delete;

  bool ensure_dmabuf(wlr_buffer* wlr_buffer);
  bool ensure_sampled();
  bool ensure_sampled_layout();
  bool ensure_shm_target(uint32_t format, size_t stride, const void* data);
  bool ensure_readback();
};

struct Texture {
  wlr_texture base {};
  Renderer* owner = nullptr;
  Buffer* buffer = nullptr;
  uint32_t drm_format = DRM_FORMAT_INVALID;
  bool has_alpha = true;
  bool mutable_texture = false;
  bool linked = false;
  bool locked = false;
  wl_list link {}; // Renderer::textures

  // CPU-backed SHM texture owned by this wrapper. SHM textures do not depend
  // on the lifetime of the source wlr_buffer (wlr_texture_from_pixels may
  // release its temporary buffer immediately).
  bool is_shm = false;
  vk::Image image = nullptr;
  vk::DeviceMemory memory = nullptr;
  vk::ImageView view = nullptr;
  vk::ImageLayout layout = vk::ImageLayout::eUndefined;
  hierro::TextureHandle shm_handle {};
  hierro::TextureHandles shm_bindless {};
  std::vector<uint8_t> shm_rgba;

  Texture();
  ~Texture();
  Texture(const Texture&) = delete;
  Texture& operator=(const Texture&) = delete;

  static Texture* from_buffer(Renderer& renderer, wlr_buffer* buffer);
  bool ensure_shm_image(
    uint32_t format,
    size_t stride,
    const void* data,
    bool update
  );
  bool ensure_sampled_layout();
  bool upload_shm_pixels();

  static Texture* from(wlr_texture* texture) {
    Texture* sample = nullptr;
    return wl_container_of(texture, sample, base);
  }
};

struct EffectItem {
  bool is_rect = false;
  Texture* texture = nullptr;
  wlr_box dst {};
  float uv0[2] = { 0.f, 0.f };
  float uvx[2] = { 1.f, 0.f };
  float uvy[2] = { 0.f, 1.f };
  float alpha = 1.f;
  bool blend_none = false;
  bool opaque = false;
  wlr_render_color rect_color {};
  WaitPoint wait {};
};

struct EffectTarget {
  int width = 0;
  int height = 0;
  vk::Image image = nullptr;
  vk::DeviceMemory memory = nullptr;
  vk::ImageView view = nullptr;
  vk::ImageLayout layout = vk::ImageLayout::eUndefined;
  hierro::TextureHandle imported {};
  hierro::TextureHandles bindless {};
  bool registered = false;
  bool in_use = false;
};

struct EffectJob {
  std::vector<EffectItem> items;
  EffectInstance effect;
  float scale = 1.f;
  float rotation = 0.f;
  double rotation_center_x = 0.0;
  double rotation_center_y = 0.0;
  wlr_box target_box {};
  std::vector<pixman_box32_t> clip;
  std::vector<EffectTarget*> targets;
  bool blend_none = false;
  float alpha = 1.f;
};

class EffectManager {
public:
  explicit EffectManager(Renderer& renderer);
  ~EffectManager();
  EffectManager(const EffectManager&) = delete;
  EffectManager& operator=(const EffectManager&) = delete;

  bool init();
  bool compose(
    RenderPass& pass,
    const EffectGroupItem* items,
    std::size_t count,
    const EffectInstance& effect,
    float scale,
    float rotation,
    double rotation_center_x,
    double rotation_center_y
  );
  bool
  execute(RenderPass& pass, std::span<const vk::SemaphoreSubmitInfo> waits);
  void prune();
  void release(RenderPass& pass);

private:
  struct GpuTexture;
  struct PassProgram;
  struct Program;

  Renderer* renderer;
  vk::DescriptorSetLayout source_set_layout = nullptr;
  vk::DescriptorSetLayout effect_set_layout = nullptr;
  vk::PipelineLayout source_pipeline_layout = nullptr;
  vk::PipelineLayout effect_pipeline_layout = nullptr;
  vk::Pipeline source_pipeline = nullptr;
  vk::ShaderModule vertex_module = nullptr;
  vk::Sampler sampler = nullptr;
  vk::DescriptorPool source_pool = nullptr;
  vk::DescriptorPool effect_pool = nullptr;
  vk::Buffer uniform_buffer = nullptr;
  vk::DeviceMemory uniform_memory = nullptr;
  void* uniform_mapped = nullptr;
  vk::DeviceSize uniform_buffer_size = 0;
  vk::DeviceSize uniform_cursor = 0;
  std::vector<std::unique_ptr<EffectTarget>> target_pool;
  std::unordered_map<const EffectPipeline*, Program> programs;
  std::unordered_map<const EffectTexture*, GpuTexture> textures;
  vk::Image white_image = nullptr;
  vk::DeviceMemory white_memory = nullptr;
  vk::ImageView white_view = nullptr;
  vk::ImageLayout white_layout = vk::ImageLayout::eUndefined;

  bool create_white_texture();
  bool
  acquire_targets(EffectJob& job, std::size_t count, int width, int height);
  bool ensure_target(EffectTarget& target, int width, int height);
  void release_targets(EffectJob& job);
  bool ensure_program(const EffectInstance& effect);
  bool ensure_texture(const std::shared_ptr<const EffectTexture>& texture);
  void destroy_target(EffectTarget& target);
  void destroy_texture(GpuTexture& texture);
  void destroy_program(Program& program);
  bool upload_image(
    vk::Image image,
    vk::ImageLayout& layout,
    const std::vector<uint8_t>& rgba,
    uint32_t width,
    uint32_t height
  );
  bool
  create_effect_pipeline(const std::string& fragment_source, PassProgram& out);
  vk::DescriptorSet allocate_source_set();
  vk::DescriptorSet allocate_effect_set();
  void write_source_descriptor(vk::DescriptorSet set, vk::ImageView view);
  void write_effect_descriptor(
    vk::DescriptorSet set,
    const std::vector<vk::ImageView>& views,
    vk::Buffer uniform,
    vk::DeviceSize range
  );
  bool execute_job(
    EffectJob& job,
    vk::CommandBuffer command,
    vk::DescriptorSet source_set_default
  );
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
  wlr_buffer* buffer = nullptr;
  Buffer* target = nullptr;
  bool buffer_locked = false;
  bool target_is_dmabuf = false;
  bool target_is_shm = false;
  bool shm_access = false;
  void* shm_data = nullptr;
  uint32_t shm_format = DRM_FORMAT_INVALID;
  size_t shm_stride = 0;
  int width = 0;
  int height = 0;
  std::vector<DrawCommand> commands;
  std::vector<WaitPoint> waits;
  std::vector<EffectJob> effect_jobs;
  std::vector<WaitPoint> effect_waits;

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
  static RenderPass* begin(
    Renderer& renderer,
    wlr_buffer* buffer,
    const wlr_buffer_pass_options* options
  );

  void add_texture(const wlr_render_texture_options* options);
  void add_rect(const wlr_render_rect_options* options);
  bool submit();

private:
  bool execute_effects();
  bool signal_render_timeline();
  bool readback_shm();
  bool render_dmabuf();
  bool render_shm();
};

struct EffectManager::GpuTexture {
  std::weak_ptr<const EffectTexture> source;
  vk::Image image = nullptr;
  vk::DeviceMemory memory = nullptr;
  vk::ImageView view = nullptr;
  vk::ImageLayout layout = vk::ImageLayout::eUndefined;
};

struct EffectManager::PassProgram {
  vk::Pipeline pipeline = nullptr;
  uint32_t uniform_size = 16;
  std::unordered_map<std::string, uint32_t> uniform_offsets;
  std::unordered_map<std::string, EffectUniformType> uniform_types;
  std::unordered_map<std::string, uint32_t> sampler_bindings;
};

struct EffectManager::Program {
  std::weak_ptr<const EffectPipeline> pipeline;
  std::vector<PassProgram> passes;
  bool failed = false;
};

struct Renderer {
  wlr_renderer base {};
  std::unique_ptr<hierro::Renderer> engine;
  std::unique_ptr<EffectManager> effects;
  int drm_fd = -1;
  bool owns_drm_fd = false;
  bool dmabuf_supported = false;
  bool foreign_queue_supported = false;
  bool timeline_supported = false;

  wlr_drm_format_set texture_formats {};
  wlr_drm_format_set render_formats {};
  wlr_drm_format_set shm_formats {};
  wl_list buffers {}; // Buffer::link
  wl_list textures {}; // Texture::link
  uint64_t next_texture_name = 1;

  vk::CommandPool immediate_pool = nullptr;

  // Fallback 1x1 white texture used by solid rectangles.
  hierro::TextureHandle white_texture {};
  hierro::TextureHandles white_handles {};

  hierro::Pass* graph_pass = nullptr;
  std::unordered_map<uint64_t, hierro::Pipeline*> pipelines;

  // Valid only while RenderPass::submit() is executing.
  const std::vector<DrawCommand>* current_commands = nullptr;
  vk::Extent2D current_extent {};

  Renderer();
  ~Renderer();
  Renderer(const Renderer&) = delete;
  Renderer& operator=(const Renderer&) = delete;

  bool init(wlr_backend* backend);
  RenderPass*
  begin_buffer_pass(wlr_buffer* buffer, const wlr_buffer_pass_options* options);
  Texture* create_texture_from_buffer(wlr_buffer* buffer);
  Buffer* get_or_create_buffer(wlr_buffer* buffer);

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
  bool immediate(
    const std::function<void(vk::CommandBuffer)>& record,
    std::span<const vk::SemaphoreSubmitInfo> waits = {}
  );
  bool transition_image(
    vk::Image image,
    vk::ImageLayout old_layout,
    vk::ImageLayout new_layout,
    vk::PipelineStageFlags2 src_stage,
    vk::AccessFlags2 src_access,
    vk::PipelineStageFlags2 dst_stage,
    vk::AccessFlags2 dst_access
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
    uint32_t width,
    uint32_t height
  );
  hierro::Pipeline* pipeline_for(vk::Format format, bool blend_none);
  hierro::Status record_quads(hierro::RenderContext& context);
  bool import_white_texture();

  static Renderer* from(wlr_renderer* renderer) {
    Renderer* sample = nullptr;
    return wl_container_of(renderer, sample, base);
  }
};

} // namespace ura::render::hierro_backend
