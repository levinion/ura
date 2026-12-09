#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/mman.h>
#include <unistd.h>

#include "render/backend.hpp"
#include "render/effect.hpp"
#include "render/frame_renderer.hpp"
#include "internal/wlr_headers.hpp"

extern "C" {
#include <drm_fourcc.h>
#include <gbm.h>
#include <wlr/backend/headless.h>
#include <wlr/interfaces/wlr_buffer.h>
#include <wlr/render/drm_syncobj.h>
#include <wlr/render/pass.h>
#include <wlr/render/wlr_texture.h>
#include <wlr/types/wlr_buffer.h>
}

namespace {

struct TestBuffer {
  wlr_buffer base;
  uint8_t* data;
  size_t stride;
  uint32_t format;
};

void test_buffer_destroy(wlr_buffer* buffer) {
  TestBuffer* test_buffer = wl_container_of(buffer, test_buffer, base);
  wlr_buffer_finish(buffer);
  free(test_buffer->data);
  free(test_buffer);
}

bool test_buffer_begin_data_ptr_access(
  wlr_buffer* buffer,
  uint32_t flags,
  void** data,
  uint32_t* format,
  size_t* stride
) {
  (void)flags;
  TestBuffer* test_buffer = wl_container_of(buffer, test_buffer, base);
  *data = test_buffer->data;
  *format = test_buffer->format;
  *stride = test_buffer->stride;
  return true;
}

void test_buffer_end_data_ptr_access(wlr_buffer* buffer) {
  (void)buffer;
}

const wlr_buffer_impl test_buffer_impl = {
  .destroy = test_buffer_destroy,
  .get_dmabuf = nullptr,
  .get_shm = nullptr,
  .begin_data_ptr_access = test_buffer_begin_data_ptr_access,
  .end_data_ptr_access = test_buffer_end_data_ptr_access,
};

TestBuffer* create_test_buffer(int width, int height, uint32_t color) {
  auto* buffer = static_cast<TestBuffer*>(calloc(1, sizeof(TestBuffer)));
  if (!buffer)
    return nullptr;
  buffer->stride = static_cast<size_t>(width) * 4;
  buffer->format = DRM_FORMAT_ARGB8888;
  buffer->data =
    static_cast<uint8_t*>(calloc(static_cast<size_t>(height), buffer->stride));
  if (!buffer->data) {
    free(buffer);
    return nullptr;
  }
  for (int y = 0; y < height; y++) {
    for (int x = 0; x < width; x++) {
      memcpy(
        buffer->data + static_cast<size_t>(y) * buffer->stride
          + static_cast<size_t>(x) * 4,
        &color,
        sizeof(color)
      );
    }
  }
  wlr_buffer_init(&buffer->base, &test_buffer_impl, width, height);
  return buffer;
}

uint32_t pixel_at(TestBuffer* buffer, int x, int y) {
  uint32_t value = 0;
  memcpy(
    &value,
    buffer->data + static_cast<size_t>(y) * buffer->stride
      + static_cast<size_t>(x) * 4,
    sizeof(value)
  );
  return value;
}

struct TestDmabufBuffer {
  wlr_buffer base;
  gbm_bo* bo = nullptr;
  int fd = -1;
  uint32_t format = 0;
};

void test_dmabuf_buffer_destroy(wlr_buffer* buffer) {
  TestDmabufBuffer* test_buffer = wl_container_of(buffer, test_buffer, base);
  wlr_buffer_finish(buffer);
  if (test_buffer->fd >= 0)
    close(test_buffer->fd);
  if (test_buffer->bo)
    gbm_bo_destroy(test_buffer->bo);
  free(test_buffer);
}

bool test_dmabuf_buffer_get_dmabuf(
  wlr_buffer* buffer,
  wlr_dmabuf_attributes* attributes
) {
  TestDmabufBuffer* test_buffer = wl_container_of(buffer, test_buffer, base);
  if (!test_buffer->bo || test_buffer->fd < 0)
    return false;
  *attributes = {};
  attributes->width = buffer->width;
  attributes->height = buffer->height;
  attributes->format = test_buffer->format;
  attributes->n_planes = 1;
  attributes->offset[0] = gbm_bo_get_offset(test_buffer->bo, 0);
  attributes->stride[0] = gbm_bo_get_stride(test_buffer->bo);
  attributes->modifier = gbm_bo_get_modifier(test_buffer->bo);
  attributes->fd[0] = test_buffer->fd;
  return true;
}

const wlr_buffer_impl test_dmabuf_buffer_impl = {
  .destroy = test_dmabuf_buffer_destroy,
  .get_dmabuf = test_dmabuf_buffer_get_dmabuf,
  .get_shm = nullptr,
  .begin_data_ptr_access = nullptr,
  .end_data_ptr_access = nullptr,
};

TestDmabufBuffer*
create_dmabuf_buffer(gbm_device* gbm, int width, int height, uint32_t format) {
  gbm_bo* bo = gbm_bo_create(
    gbm,
    width,
    height,
    format,
    GBM_BO_USE_LINEAR | GBM_BO_USE_RENDERING
  );
  if (!bo)
    return nullptr;
  int fd = gbm_bo_get_fd(bo);
  if (fd < 0) {
    gbm_bo_destroy(bo);
    return nullptr;
  }
  auto* buffer =
    static_cast<TestDmabufBuffer*>(calloc(1, sizeof(TestDmabufBuffer)));
  if (!buffer) {
    close(fd);
    gbm_bo_destroy(bo);
    return nullptr;
  }
  buffer->bo = bo;
  buffer->fd = fd;
  buffer->format = format;
  wlr_buffer_init(&buffer->base, &test_dmabuf_buffer_impl, width, height);
  return buffer;
}

} // namespace

int main() {
  wlr_log_init(WLR_INFO, nullptr);
  wl_display* display = wl_display_create();
  if (!display)
    return 1;

  wl_event_loop* loop = wl_display_get_event_loop(display);
  wlr_backend* backend = wlr_headless_backend_create(loop);
  if (!backend) {
    wl_display_destroy(display);
    return 77;
  }

  wlr_renderer* renderer = ura_renderer_create(backend);
  if (!renderer) {
    fprintf(stderr, "skipping: renderer could not be created\n");
    wlr_backend_destroy(backend);
    wl_display_destroy(display);
    return 77;
  }

  wlr_allocator* allocator = wlr_allocator_autocreate(backend, renderer);
  if (!allocator) {
    fprintf(stderr, "failed to create allocator\n");
    wlr_renderer_destroy(renderer);
    wlr_backend_destroy(backend);
    wl_display_destroy(display);
    return 1;
  }

  // Direct SHM target + SHM texture path.
  TestBuffer* source = create_test_buffer(32, 32, 0xFFFF0000u);
  TestBuffer* target = create_test_buffer(64, 64, 0);
  if (!source || !target) {
    fprintf(stderr, "failed to create test buffers\n");
    return 1;
  }

  wlr_texture* texture = wlr_texture_from_buffer(renderer, &source->base);
  if (!texture) {
    fprintf(stderr, "failed to create SHM texture\n");
    return 1;
  }
  uint32_t read_format = wlr_texture_preferred_read_format(texture);
  const wlr_drm_format_set* shm_formats =
    wlr_renderer_get_texture_formats(renderer, WLR_BUFFER_CAP_SHM);
  if (
    read_format == DRM_FORMAT_INVALID || !shm_formats
    || !wlr_drm_format_set_has(shm_formats, read_format, DRM_FORMAT_MOD_INVALID)
  ) {
    fprintf(stderr, "preferred read format is not available for wl_shm\n");
    return 1;
  }

  wlr_drm_syncobj_timeline* wait_timeline = nullptr;
  wlr_drm_syncobj_timeline* signal_timeline = nullptr;
  int drm_fd = wlr_renderer_get_drm_fd(renderer);
  if (drm_fd >= 0) {
    wait_timeline = wlr_drm_syncobj_timeline_create(drm_fd);
    if (wait_timeline)
      wlr_drm_syncobj_timeline_signal(wait_timeline, 1);
    signal_timeline = wlr_drm_syncobj_timeline_create(drm_fd);
  }

  wlr_buffer_pass_options pass_options {};
  if (signal_timeline) {
    pass_options.signal_timeline = signal_timeline;
    pass_options.signal_point = 1;
  }
  wlr_render_pass* pass =
    wlr_renderer_begin_buffer_pass(renderer, &target->base, &pass_options);
  if (!pass) {
    fprintf(stderr, "failed to begin SHM render pass\n");
    return 1;
  }

  wlr_render_rect_options rect_options {};
  rect_options.box = { .x = 0, .y = 0, .width = 64, .height = 64 };
  rect_options.color = { .r = 1.0f, .g = 1.0f, .b = 1.0f, .a = 1.0f };
  rect_options.blend_mode = WLR_RENDER_BLEND_MODE_NONE;
  wlr_render_pass_add_rect(pass, &rect_options);

  wlr_render_texture_options texture_options {};
  texture_options.texture = texture;
  texture_options.dst_box = { .x = 8, .y = 8, .width = 16, .height = 16 };
  texture_options.transform = WL_OUTPUT_TRANSFORM_NORMAL;
  texture_options.filter_mode = WLR_SCALE_FILTER_BILINEAR;
  texture_options.blend_mode = WLR_RENDER_BLEND_MODE_PREMULTIPLIED;
  texture_options.wait_timeline = wait_timeline;
  texture_options.wait_point = 1;
  wlr_render_pass_add_texture(pass, &texture_options);

  if (!wlr_render_pass_submit(pass)) {
    fprintf(stderr, "failed to submit SHM render pass\n");
    return 1;
  }

  if (
    pixel_at(target, 0, 0) != 0xFFFFFFFFu
    || pixel_at(target, 8, 8) != 0xFFFF0000u
  ) {
    fprintf(
      stderr,
      "unexpected SHM pixels: bg=0x%08x fg=0x%08x\n",
      pixel_at(target, 0, 0),
      pixel_at(target, 8, 8)
    );
    return 1;
  }

  if (signal_timeline) {
    bool signaled = false;
    if (
      !wlr_drm_syncobj_timeline_check(
        signal_timeline,
        1,
        DRM_SYNCOBJ_WAIT_FLAGS_WAIT_FOR_SUBMIT,
        &signaled
      )
      || !signaled
    ) {
      fprintf(stderr, "render timeline was not signaled\n");
      return 1;
    }
  }

  uint32_t readback[4][4] {};
  wlr_texture_read_pixels_options read_options {
    .data = readback,
    .format = DRM_FORMAT_ARGB8888,
    .stride = 4 * 4,
    .dst_x = 0,
    .dst_y = 0,
    .src_box = { .x = 0, .y = 0, .width = 4, .height = 4 },
  };
  if (!wlr_texture_read_pixels(texture, &read_options)) {
    fprintf(stderr, "failed to read SHM texture pixels\n");
    return 1;
  }
  if (readback[0][0] != 0xFFFF0000u) {
    fprintf(stderr, "unexpected texture readback: 0x%08x\n", readback[0][0]);
    return 1;
  }

  // Partial damage updates refresh the SHM texture in place.
  {
    const uint32_t green = 0xFF00FF00u;
    for (int y = 0; y < 32; y++) {
      for (int x = 0; x < 32; x++)
        memcpy(
          source->data + static_cast<size_t>(y) * source->stride
            + static_cast<size_t>(x) * 4,
          &green,
          4
        );
    }
    pixman_region32_t update_damage;
    pixman_region32_init_rect(&update_damage, 0, 0, 32, 32);
    bool updated =
      wlr_texture_update_from_buffer(texture, &source->base, &update_damage);
    pixman_region32_fini(&update_damage);
    if (!updated) {
      fprintf(stderr, "failed to update SHM texture\n");
      return 1;
    }
    wlr_render_pass* update_pass =
      wlr_renderer_begin_buffer_pass(renderer, &target->base, nullptr);
    if (!update_pass) {
      fprintf(stderr, "failed to begin update render pass\n");
      return 1;
    }
    wlr_render_texture_options update_options {};
    update_options.texture = texture;
    update_options.dst_box = { .x = 24, .y = 8, .width = 16, .height = 16 };
    update_options.transform = WL_OUTPUT_TRANSFORM_NORMAL;
    update_options.filter_mode = WLR_SCALE_FILTER_BILINEAR;
    update_options.blend_mode = WLR_RENDER_BLEND_MODE_PREMULTIPLIED;
    wlr_render_pass_add_texture(update_pass, &update_options);
    if (!wlr_render_pass_submit(update_pass)) {
      fprintf(stderr, "failed to submit update render pass\n");
      return 1;
    }
    if (pixel_at(target, 24, 8) != 0xFF00FF00u) {
      fprintf(
        stderr,
        "unexpected updated texture pixel: 0x%08x\n",
        pixel_at(target, 24, 8)
      );
      return 1;
    }
  }

  // wlr_texture_from_pixels owns a temporary wlr_buffer. The texture must
  // survive that buffer and keep sampling its own GPU copy.
  uint32_t green[4] = { 0xFF00FF00u, 0xFF00FF00u, 0xFF00FF00u, 0xFF00FF00u };
  wlr_texture* frozen =
    wlr_texture_from_pixels(renderer, DRM_FORMAT_ARGB8888, 2 * 4, 2, 2, green);
  if (!frozen) {
    fprintf(stderr, "failed to create frozen texture\n");
    return 1;
  }
  wlr_render_pass* frozen_pass =
    wlr_renderer_begin_buffer_pass(renderer, &target->base, nullptr);
  if (!frozen_pass) {
    fprintf(stderr, "failed to begin frozen render pass\n");
    return 1;
  }
  wlr_render_texture_options frozen_options {};
  frozen_options.texture = frozen;
  frozen_options.dst_box = { .x = 32, .y = 32, .width = 16, .height = 16 };
  frozen_options.transform = WL_OUTPUT_TRANSFORM_NORMAL;
  frozen_options.filter_mode = WLR_SCALE_FILTER_NEAREST;
  frozen_options.blend_mode = WLR_RENDER_BLEND_MODE_PREMULTIPLIED;
  wlr_render_pass_add_texture(frozen_pass, &frozen_options);
  if (!wlr_render_pass_submit(frozen_pass)) {
    fprintf(stderr, "failed to submit frozen render pass\n");
    return 1;
  }
  if (pixel_at(target, 32, 32) != 0xFF00FF00u) {
    fprintf(
      stderr,
      "unexpected frozen texture pixel: 0x%08x\n",
      pixel_at(target, 32, 32)
    );
    return 1;
  }
  wlr_texture_destroy(frozen);

  // Phase 1 effect dispatch is a pass-through in the hierro backend.
  {
    wlr_render_pass* effect_pass =
      wlr_renderer_begin_buffer_pass(renderer, &target->base, nullptr);
    if (!effect_pass) {
      fprintf(stderr, "failed to begin effect pass\n");
      return 1;
    }
    wlr_render_texture_options effect_options {};
    effect_options.texture = texture;
    effect_options.dst_box = { .x = 48, .y = 8, .width = 8, .height = 8 };
    effect_options.transform = WL_OUTPUT_TRANSFORM_NORMAL;
    effect_options.filter_mode = WLR_SCALE_FILTER_BILINEAR;
    effect_options.blend_mode = WLR_RENDER_BLEND_MODE_PREMULTIPLIED;
    ura::EffectInstance effect;
    if (!ura::render::render_pass_add_texture_effect(
          effect_pass,
          &effect_options,
          effect
        )) {
      fprintf(stderr, "effect pass-through failed\n");
      return 1;
    }
    if (!wlr_render_pass_submit(effect_pass)) {
      fprintf(stderr, "failed to submit effect pass\n");
      return 1;
    }
    if (pixel_at(target, 48, 8) != 0xFF00FF00u) {
      fprintf(
        stderr,
        "unexpected effect pass-through pixel: 0x%08x\n",
        pixel_at(target, 48, 8)
      );
      return 1;
    }
  }

  // Active effect: single pass with a uniform-colour fragment shader.
  {
    auto pipeline = std::make_shared<ura::EffectPipeline>();
    pipeline->handle = ura::EffectHandle { .id = 100, .generation = 1 };
    pipeline->name = "test-solid";
    pipeline->passes.push_back(
      ura::EffectPass {
        .id = {},
        .fragment_shader = R"(
#version 100
precision mediump float;
varying vec2 fragTexCoord;
uniform vec4 effectColor;
void main() {
  gl_FragColor = effectColor;
}
)",
        .inputs = {},
        .uniforms = {},
      }
    );
    pipeline->uniforms = {
      ura::EffectUniformDef {
        .name = "effectColor",
        .type = ura::EffectUniformType::Vec4,
      },
    };
    ura::EffectInstance instance;
    instance.pipeline = pipeline;
    instance.uniforms = {
      ura::EffectUniform {
        .name = "effectColor",
        .type = ura::EffectUniformType::Vec4,
        .values = { { 1.f, 0.f, 0.f, 1.f } },
      },
    };

    wlr_render_pass* effect_pass =
      wlr_renderer_begin_buffer_pass(renderer, &target->base, nullptr);
    if (!effect_pass) {
      fprintf(stderr, "failed to begin active effect pass\n");
      return 1;
    }
    wlr_render_texture_options effect_options {};
    effect_options.texture = texture;
    effect_options.dst_box = { .x = 40, .y = 40, .width = 16, .height = 16 };
    effect_options.transform = WL_OUTPUT_TRANSFORM_NORMAL;
    effect_options.filter_mode = WLR_SCALE_FILTER_BILINEAR;
    effect_options.blend_mode = WLR_RENDER_BLEND_MODE_PREMULTIPLIED;
    if (!ura::render::render_pass_add_texture_effect(
          effect_pass,
          &effect_options,
          instance
        )) {
      fprintf(stderr, "active single-pass effect failed\n");
      return 1;
    }
    if (!wlr_render_pass_submit(effect_pass)) {
      fprintf(stderr, "failed to submit active effect pass\n");
      return 1;
    }
    if (pixel_at(target, 40, 40) != 0xFFFF0000u) {
      fprintf(
        stderr,
        "unexpected active effect pixel: 0x%08x\n",
        pixel_at(target, 40, 40)
      );
      return 1;
    }
  }

  // Multi-pass effect: named copy -> previous chain, uniform additions.
  {
    auto pipeline = std::make_shared<ura::EffectPipeline>();
    pipeline->handle = ura::EffectHandle { .id = 101, .generation = 1 };
    pipeline->name = "test-multipass";
    pipeline->passes = {
      ura::EffectPass {
        .id = "copy",
        .fragment_shader = R"(
#version 100
precision mediump float;
varying vec2 fragTexCoord;
void main() { gl_FragColor = vec4(1.0, 0.0, 0.0, 1.0); }
)",
        .inputs = {},
        .uniforms = {},
      },
      ura::EffectPass {
        .id = "green",
        .fragment_shader = R"(
#version 100
precision mediump float;
varying vec2 fragTexCoord;
uniform sampler2D input0;
void main() {
  gl_FragColor = texture2D(input0, fragTexCoord) + vec4(0.0, 1.0, 0.0, 0.0);
}
)",
        .inputs = {
          ura::EffectPassInput {
            .name = "input0",
            .source = "copy",
            .texture = {},
          },
        },
        .uniforms = {},
      },
      ura::EffectPass {
        .id = {},
        .fragment_shader = R"(
#version 100
precision mediump float;
varying vec2 fragTexCoord;
uniform sampler2D texture0;
void main() { gl_FragColor = texture2D(texture0, fragTexCoord); }
)",
        .inputs = {
          ura::EffectPassInput {
            .name = "texture0",
            .source = "previous",
            .texture = {},
          },
        },
        .uniforms = {},
      },
    };

    ura::EffectInstance instance;
    instance.pipeline = pipeline;
    wlr_render_pass* effect_pass =
      wlr_renderer_begin_buffer_pass(renderer, &target->base, nullptr);
    if (!effect_pass) {
      fprintf(stderr, "failed to begin multipass effect\n");
      return 1;
    }
    wlr_render_texture_options effect_options {};
    effect_options.texture = texture;
    effect_options.dst_box = { .x = 8, .y = 40, .width = 16, .height = 16 };
    effect_options.transform = WL_OUTPUT_TRANSFORM_NORMAL;
    effect_options.blend_mode = WLR_RENDER_BLEND_MODE_PREMULTIPLIED;
    if (!ura::render::render_pass_add_texture_effect(
          effect_pass,
          &effect_options,
          instance
        )) {
      fprintf(stderr, "multipass effect failed\n");
      return 1;
    }
    if (!wlr_render_pass_submit(effect_pass)) {
      fprintf(stderr, "failed to submit multipass effect\n");
      return 1;
    }
    if (pixel_at(target, 8, 40) != 0xFFFFFF00u) {
      fprintf(
        stderr,
        "unexpected multipass pixel: 0x%08x\n",
        pixel_at(target, 8, 40)
      );
      return 1;
    }
  }

  // EffectTexture plugin image input.
  {
    auto image_texture = std::make_shared<ura::EffectTexture>();
    image_texture->width = 1;
    image_texture->height = 1;
    image_texture->pixels = { 0, 0, 255, 255 };
    auto pipeline = std::make_shared<ura::EffectPipeline>();
    pipeline->handle = ura::EffectHandle { .id = 102, .generation = 1 };
    pipeline->name = "test-effect-texture";
    pipeline->passes.push_back(
      ura::EffectPass {
        .id = {},
        .fragment_shader = R"(
#version 100
precision mediump float;
varying vec2 fragTexCoord;
uniform sampler2D noise;
void main() { gl_FragColor = texture2D(noise, fragTexCoord); }
)",
        .inputs = {
          ura::EffectPassInput {
            .name = "noise",
            .source = "texture",
            .texture = image_texture,
          },
        },
        .uniforms = {},
      }
    );
    ura::EffectInstance instance;
    instance.pipeline = pipeline;
    wlr_render_pass* effect_pass =
      wlr_renderer_begin_buffer_pass(renderer, &target->base, nullptr);
    if (!effect_pass) {
      fprintf(stderr, "failed to begin effect texture pass\n");
      return 1;
    }
    wlr_render_texture_options effect_options {};
    effect_options.texture = texture;
    effect_options.dst_box = { .x = 40, .y = 24, .width = 8, .height = 8 };
    effect_options.transform = WL_OUTPUT_TRANSFORM_NORMAL;
    effect_options.blend_mode = WLR_RENDER_BLEND_MODE_PREMULTIPLIED;
    if (!ura::render::render_pass_add_texture_effect(
          effect_pass,
          &effect_options,
          instance
        )) {
      fprintf(stderr, "effect texture pass failed\n");
      return 1;
    }
    if (!wlr_render_pass_submit(effect_pass)) {
      fprintf(stderr, "failed to submit effect texture pass\n");
      return 1;
    }
    if (pixel_at(target, 40, 24) != 0xFF0000FFu) {
      fprintf(
        stderr,
        "unexpected effect texture pixel: 0x%08x\n",
        pixel_at(target, 40, 24)
      );
      return 1;
    }
  }

  // Paint outset expands the offscreen target beyond the source box.
  {
    auto pipeline = std::make_shared<ura::EffectPipeline>();
    pipeline->handle = ura::EffectHandle { .id = 103, .generation = 1 };
    pipeline->name = "test-outset";
    pipeline->passes.push_back(
      ura::EffectPass {
        .id = {},
        .fragment_shader = R"(
#version 100
precision mediump float;
varying vec2 fragTexCoord;
void main() { gl_FragColor = vec4(1.0, 0.0, 0.0, 1.0); }
)",
        .inputs = {},
        .uniforms = {},
      }
    );
    ura::EffectInstance instance;
    instance.pipeline = pipeline;
    instance.outset = { .left = 8, .top = 8, .right = 8, .bottom = 8 };
    wlr_render_pass* effect_pass =
      wlr_renderer_begin_buffer_pass(renderer, &target->base, nullptr);
    if (!effect_pass) {
      fprintf(stderr, "failed to begin outset effect\n");
      return 1;
    }
    wlr_render_texture_options effect_options {};
    effect_options.texture = texture;
    effect_options.dst_box = { .x = 12, .y = 12, .width = 8, .height = 8 };
    effect_options.transform = WL_OUTPUT_TRANSFORM_NORMAL;
    effect_options.blend_mode = WLR_RENDER_BLEND_MODE_PREMULTIPLIED;
    if (!ura::render::render_pass_add_texture_effect(
          effect_pass,
          &effect_options,
          instance
        )) {
      fprintf(stderr, "outset effect failed\n");
      return 1;
    }
    if (!wlr_render_pass_submit(effect_pass)) {
      fprintf(stderr, "failed to submit outset effect\n");
      return 1;
    }
    if (pixel_at(target, 5, 5) != 0xFFFF0000u) {
      fprintf(
        stderr,
        "unexpected outset pixel: 0x%08x\n",
        pixel_at(target, 5, 5)
      );
      return 1;
    }
  }

  // Group rotation without an effect still uses the offscreen composer.
  {
    TestBuffer* stripes = create_test_buffer(16, 16, 0xFFFF0000u);
    if (!stripes) {
      fprintf(stderr, "failed to create stripes buffer\n");
      return 1;
    }
    for (int y = 0; y < 16; y++) {
      for (int x = 8; x < 16; x++) {
        uint32_t blue = 0xFF0000FFu;
        memcpy(
          stripes->data + static_cast<size_t>(y) * stripes->stride
            + static_cast<size_t>(x) * 4,
          &blue,
          4
        );
      }
    }
    wlr_texture* stripes_texture =
      wlr_texture_from_buffer(renderer, &stripes->base);
    if (!stripes_texture) {
      fprintf(stderr, "failed to create stripes texture\n");
      return 1;
    }
    wlr_render_texture_options options {};
    options.texture = stripes_texture;
    options.dst_box = { .x = 40, .y = 40, .width = 16, .height = 16 };
    options.transform = WL_OUTPUT_TRANSFORM_NORMAL;
    options.blend_mode = WLR_RENDER_BLEND_MODE_PREMULTIPLIED;
    ura::render::EffectGroupItem item { .texture = &options };
    ura::EffectInstance empty;
    wlr_render_pass* rotation_pass =
      wlr_renderer_begin_buffer_pass(renderer, &target->base, nullptr);
    if (
      !rotation_pass
      || !ura::render::render_pass_add_group_effect(
        rotation_pass,
        &item,
        1,
        empty,
        1.f,
        1.57079632679f,
        48.0,
        48.0
      )
    ) {
      fprintf(stderr, "rotation effect failed\n");
      return 1;
    }
    if (!wlr_render_pass_submit(rotation_pass)) {
      fprintf(stderr, "failed to submit rotation effect\n");
      return 1;
    }
    if (
      pixel_at(target, 48, 44) != 0xFFFF0000u
      || pixel_at(target, 48, 52) != 0xFF0000FFu
    ) {
      fprintf(
        stderr,
        "unexpected rotation pixels: 0x%08x 0x%08x\n",
        pixel_at(target, 48, 44),
        pixel_at(target, 48, 52)
      );
      return 1;
    }
    wlr_texture_destroy(stripes_texture);
    wlr_buffer_drop(&stripes->base);
  }

  // Two effect groups in one pass must keep their offscreen targets isolated.
  {
    auto pipeline = std::make_shared<ura::EffectPipeline>();
    pipeline->handle = ura::EffectHandle { .id = 104, .generation = 1 };
    pipeline->name = "test-multi-group";
    pipeline->passes.push_back(
      ura::EffectPass {
        .id = {},
        .fragment_shader = R"(
#version 100
precision mediump float;
varying vec2 fragTexCoord;
uniform vec4 color;
void main() { gl_FragColor = color; }
)",
        .inputs = {},
        .uniforms = {},
      }
    );
    pipeline->uniforms = {
      ura::EffectUniformDef {
        .name = "color",
        .type = ura::EffectUniformType::Vec4,
      },
    };
    auto make_instance = [&](std::array<float, 4> color) {
      ura::EffectInstance instance;
      instance.pipeline = pipeline;
      instance.uniforms = {
        ura::EffectUniform {
          .name = "color",
          .type = ura::EffectUniformType::Vec4,
          .values = color,
        },
      };
      return instance;
    };
    auto red = make_instance({ 1.f, 0.f, 0.f, 1.f });
    auto blue = make_instance({ 0.f, 0.f, 1.f, 1.f });

    wlr_render_pass* effect_pass =
      wlr_renderer_begin_buffer_pass(renderer, &target->base, nullptr);
    if (!effect_pass) {
      fprintf(stderr, "failed to begin multi-group pass\n");
      return 1;
    }
    wlr_render_texture_options red_options {};
    red_options.texture = texture;
    red_options.dst_box = { .x = 0, .y = 48, .width = 8, .height = 8 };
    red_options.transform = WL_OUTPUT_TRANSFORM_NORMAL;
    red_options.blend_mode = WLR_RENDER_BLEND_MODE_PREMULTIPLIED;
    wlr_render_texture_options blue_options = red_options;
    blue_options.dst_box = { .x = 56, .y = 48, .width = 4, .height = 4 };
    if (
      !ura::render::render_pass_add_texture_effect(
        effect_pass,
        &red_options,
        red
      )
      || !ura::render::render_pass_add_texture_effect(
        effect_pass,
        &blue_options,
        blue
      )
      || !wlr_render_pass_submit(effect_pass)
    ) {
      fprintf(stderr, "multi-group effect failed\n");
      return 1;
    }
    if (
      pixel_at(target, 0, 48) != 0xFFFF0000u
      || pixel_at(target, 56, 48) != 0xFF0000FFu
    ) {
      fprintf(
        stderr,
        "unexpected multi-group pixels: 0x%08x 0x%08x\n",
        pixel_at(target, 0, 48),
        pixel_at(target, 56, 48)
      );
      return 1;
    }
  }

  // texelSize must be rewritten exactly once into the uniform block.
  {
    auto pipeline = std::make_shared<ura::EffectPipeline>();
    pipeline->handle = ura::EffectHandle { .id = 105, .generation = 1 };
    pipeline->name = "test-texel-size";
    pipeline->passes.push_back(
      ura::EffectPass {
        .id = {},
        .fragment_shader = R"(
#version 100
precision mediump float;
varying vec2 fragTexCoord;
uniform vec2 texelSize;
void main() {
  gl_FragColor = vec4(texelSize, 0.0, 1.0);
}
)",
        .inputs = {},
        .uniforms = {},
      }
    );
    ura::EffectInstance instance;
    instance.pipeline = pipeline;
    wlr_render_pass* effect_pass =
      wlr_renderer_begin_buffer_pass(renderer, &target->base, nullptr);
    if (!effect_pass) {
      fprintf(stderr, "failed to begin texelSize pass\n");
      return 1;
    }
    wlr_render_texture_options effect_options {};
    effect_options.texture = texture;
    effect_options.dst_box = { .x = 48, .y = 48, .width = 8, .height = 8 };
    effect_options.transform = WL_OUTPUT_TRANSFORM_NORMAL;
    effect_options.blend_mode = WLR_RENDER_BLEND_MODE_PREMULTIPLIED;
    if (!ura::render::render_pass_add_texture_effect(
          effect_pass,
          &effect_options,
          instance
        )) {
      fprintf(stderr, "texelSize effect failed\n");
      return 1;
    }
    if (!wlr_render_pass_submit(effect_pass)) {
      fprintf(stderr, "failed to submit texelSize effect\n");
      return 1;
    }
    if (pixel_at(target, 48, 48) != 0xFF202000u) {
      fprintf(
        stderr,
        "unexpected texelSize pixel: 0x%08x\n",
        pixel_at(target, 48, 48)
      );
      return 1;
    }
  }

  // DMA-BUF texture import. The buffer comes from GBM on the render node
  // exposed by the renderer, exactly like a client's linux-dmabuf buffer.
  if (drm_fd >= 0) {
    gbm_device* gbm = gbm_create_device(drm_fd);
    if (gbm) {
      TestDmabufBuffer* dmabuf_source =
        create_dmabuf_buffer(gbm, 8, 8, GBM_FORMAT_ARGB8888);
      if (dmabuf_source) {
        uint32_t map_stride = 0;
        void* map_data = nullptr;
        void* map = gbm_bo_map(
          dmabuf_source->bo,
          0,
          0,
          8,
          8,
          GBM_BO_TRANSFER_WRITE,
          &map_stride,
          &map_data
        );
        const bool source_mapped = map != MAP_FAILED && map;
        if (source_mapped) {
          const uint32_t red = 0xFFFF0000u;
          for (int y = 0; y < 8; y++) {
            auto* row = static_cast<uint8_t*>(map) + y * map_stride;
            for (int x = 0; x < 8; x++) memcpy(row + x * 4, &red, 4);
          }
          gbm_bo_unmap(dmabuf_source->bo, map_data);
        }
        wlr_texture* dmabuf_texture =
          wlr_texture_from_buffer(renderer, &dmabuf_source->base);
        if (dmabuf_texture) {
          wlr_render_pass* dmabuf_pass =
            wlr_renderer_begin_buffer_pass(renderer, &target->base, nullptr);
          if (!dmabuf_pass) {
            fprintf(stderr, "failed to begin DMA-BUF render pass\n");
            return 1;
          }
          wlr_render_texture_options dmabuf_options {};
          dmabuf_options.texture = dmabuf_texture;
          dmabuf_options.dst_box = { .x = 40,
                                     .y = 40,
                                     .width = 16,
                                     .height = 16 };
          dmabuf_options.transform = WL_OUTPUT_TRANSFORM_NORMAL;
          dmabuf_options.filter_mode = WLR_SCALE_FILTER_BILINEAR;
          dmabuf_options.blend_mode = WLR_RENDER_BLEND_MODE_PREMULTIPLIED;
          wlr_render_pass_add_texture(dmabuf_pass, &dmabuf_options);
          if (!wlr_render_pass_submit(dmabuf_pass)) {
            fprintf(stderr, "failed to submit DMA-BUF render pass\n");
            return 1;
          }
          if (source_mapped) {
            if (pixel_at(target, 40, 40) != 0xFFFF0000u) {
              fprintf(
                stderr,
                "unexpected DMA-BUF texture pixel: 0x%08x\n",
                pixel_at(target, 40, 40)
              );
              return 1;
            }
            uint32_t dmabuf_readback[4][4] {};
            wlr_texture_read_pixels_options dmabuf_read_options {
              .data = dmabuf_readback,
              .format = DRM_FORMAT_ARGB8888,
              .stride = 4 * 4,
              .dst_x = 0,
              .dst_y = 0,
              .src_box = { .x = 0, .y = 0, .width = 4, .height = 4 },
            };
            if (
              !wlr_texture_read_pixels(dmabuf_texture, &dmabuf_read_options)
              || dmabuf_readback[0][0] != 0xFFFF0000u
            ) {
              fprintf(
                stderr,
                "unexpected DMA-BUF readback: 0x%08x\n",
                dmabuf_readback[0][0]
              );
              return 1;
            }
          }
          wlr_texture_destroy(dmabuf_texture);
        } else {
          fprintf(stderr, "skipping: DMA-BUF texture import failed\n");
        }
        wlr_buffer_drop(&dmabuf_source->base);
      }
      gbm_device_destroy(gbm);
    }
  }

  if (drm_fd >= 0) {
    gbm_device* gbm = gbm_create_device(drm_fd);
    if (gbm) {
      TestDmabufBuffer* dmabuf_target =
        create_dmabuf_buffer(gbm, 32, 32, GBM_FORMAT_ARGB8888);
      if (dmabuf_target) {
        wlr_buffer_pass_options dmabuf_pass_options {};
        if (signal_timeline) {
          dmabuf_pass_options.signal_timeline = signal_timeline;
          dmabuf_pass_options.signal_point = 3;
        }
        wlr_render_pass* dmabuf_pass = wlr_renderer_begin_buffer_pass(
          renderer,
          &dmabuf_target->base,
          &dmabuf_pass_options
        );
        if (!dmabuf_pass) {
          fprintf(stderr, "failed to begin DMA-BUF target pass\n");
          return 1;
        }
        wlr_render_rect_options dmabuf_rect {};
        dmabuf_rect.box = { .x = 0, .y = 0, .width = 32, .height = 32 };
        dmabuf_rect.color = { .r = 0.f, .g = 1.f, .b = 0.f, .a = 1.f };
        dmabuf_rect.blend_mode = WLR_RENDER_BLEND_MODE_NONE;
        wlr_render_pass_add_rect(dmabuf_pass, &dmabuf_rect);
        if (!wlr_render_pass_submit(dmabuf_pass)) {
          fprintf(stderr, "failed to submit DMA-BUF target pass\n");
          return 1;
        }
        if (signal_timeline) {
          bool signaled = false;
          if (
            !wlr_drm_syncobj_timeline_check(
              signal_timeline,
              3,
              DRM_SYNCOBJ_WAIT_FLAGS_WAIT_FOR_SUBMIT,
              &signaled
            )
            || !signaled
          ) {
            fprintf(stderr, "DMA-BUF render timeline was not signaled\n");
            return 1;
          }
        }
        uint32_t map_stride = 0;
        void* map_data = nullptr;
        void* map = gbm_bo_map(
          dmabuf_target->bo,
          0,
          0,
          1,
          1,
          GBM_BO_TRANSFER_READ,
          &map_stride,
          &map_data
        );
        if (map == MAP_FAILED || !map) {
          fprintf(stderr, "skipping: DMA-BUF target is not CPU-mappable\n");
        } else {
          uint32_t pixel = 0;
          memcpy(&pixel, map, sizeof(pixel));
          gbm_bo_unmap(dmabuf_target->bo, map_data);
          if (pixel != 0xFF00FF00u) {
            fprintf(stderr, "unexpected DMA-BUF target pixel: 0x%08x\n", pixel);
            return 1;
          }
        }
        wlr_buffer_drop(&dmabuf_target->base);
      }
      gbm_device_destroy(gbm);
    }
  }

  wlr_texture_destroy(texture);
  wlr_buffer_drop(&source->base);
  wlr_buffer_drop(&target->base);

  // Full output path (swapchain allocation + frame renderer).
  wlr_output* output = wlr_headless_add_output(backend, 320, 200);
  if (!output || !wlr_output_init_render(output, allocator, renderer)) {
    fprintf(stderr, "failed to create headless output\n");
    return 1;
  }
  wlr_output_state state {};
  wlr_output_state_set_enabled(&state, true);
  wlr_output_state_set_custom_mode(&state, 320, 200, 0);
  if (!wlr_output_commit_state(output, &state)) {
    fprintf(stderr, "failed to enable headless output\n");
    return 1;
  }
  wlr_output_state_finish(&state);

  ura::FramePlan plan;
  plan.output = output;
  plan.logical_box = { 0, 0, 320, 200 };
  plan.background_color = { 0.1f, 0.2f, 0.3f, 1.f };
  plan.full_redraw = true;
  plan.render_timeline = signal_timeline;
  plan.render_point = signal_timeline ? 2 : 0;
  if (!ura::render_frame(renderer, plan)) {
    fprintf(stderr, "failed to render headless output frame\n");
    return 1;
  }

  if (signal_timeline) {
    wlr_drm_syncobj_timeline_signal(signal_timeline, UINT64_MAX);
    wlr_drm_syncobj_timeline_unref(signal_timeline);
  }
  if (wait_timeline) {
    wlr_drm_syncobj_timeline_signal(wait_timeline, UINT64_MAX);
    wlr_drm_syncobj_timeline_unref(wait_timeline);
  }

  wlr_allocator_destroy(allocator);
  wlr_renderer_destroy(renderer);
  wlr_backend_destroy(backend);
  wl_display_destroy(display);
  return 0;
}
