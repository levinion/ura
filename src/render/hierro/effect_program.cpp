#include "render/hierro/internal/renderer.hpp"
#include "core/log.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include <shaderc/shaderc.h>

namespace ura::render::hierro_backend {

namespace {

  constexpr uint32_t kMaxEffectSamplers = 16;
  constexpr uint32_t kSourcePushSize = 80;

  struct TranslatedShader {
    std::string source;
    std::unordered_map<std::string, uint32_t> uniforms;
    std::unordered_map<std::string, EffectUniformType> uniform_types;
    std::unordered_map<std::string, uint32_t> samplers;
    uint32_t uniform_size = 16;
  };

  std::string trim(std::string_view value) {
    std::size_t begin = 0;
    std::size_t end = value.size();
    while (begin < end
           && std::isspace(static_cast<unsigned char>(value[begin])))
      begin++;
    while (end > begin
           && std::isspace(static_cast<unsigned char>(value[end - 1])))
      end--;
    return std::string(value.substr(begin, end - begin));
  }

  std::string strip_comment(std::string_view line) {
    bool in_string = false;
    bool in_block = false;
    std::string output;
    for (std::size_t i = 0; i < line.size(); i++) {
      char c = line[i];
      if (in_block) {
        if (c == '*' && i + 1 < line.size() && line[i + 1] == '/') {
          in_block = false;
          i++;
        }
        continue;
      }
      if (c == '"') {
        in_string = !in_string;
      }
      if (!in_string && c == '/' && i + 1 < line.size()) {
        if (line[i + 1] == '/')
          break;
        if (line[i + 1] == '*') {
          in_block = true;
          i++;
          continue;
        }
      }
      output.push_back(c);
    }
    return output;
  }

  std::string
  replace_all(std::string value, std::string_view from, std::string_view to) {
    std::size_t offset = 0;
    while ((offset = value.find(from, offset)) != std::string::npos) {
      value.replace(offset, from.size(), to);
      offset += to.size();
    }
    return value;
  }

  std::string replace_identifier(
    std::string value,
    std::string_view name,
    std::string_view replacement
  ) {
    std::size_t offset = 0;
    while ((offset = value.find(name, offset)) != std::string::npos) {
      const bool left_ok = offset == 0
        || (value[offset - 1] != '.'
            && !(
              std::isalnum(static_cast<unsigned char>(value[offset - 1]))
              || value[offset - 1] == '_'
            ));
      const std::size_t end = offset + name.size();
      const bool right_ok = end >= value.size()
        || !(std::isalnum(static_cast<unsigned char>(value[end]))
             || value[end] == '_');
      if (left_ok && right_ok) {
        value.replace(offset, name.size(), replacement);
        offset += replacement.size();
      } else {
        offset += name.size();
      }
    }
    return value;
  }

  uint32_t align_up(uint32_t value, uint32_t alignment) {
    return (value + alignment - 1) / alignment * alignment;
  }

  struct UniformField {
    std::string type;
    std::string name;
  };

  std::optional<TranslatedShader> translate_fragment(std::string source) {
    std::istringstream version_input(source);
    std::string version_line;
    while (std::getline(version_input, version_line)) {
      auto version_trimmed = trim(strip_comment(version_line));
      if (version_trimmed.rfind("#version", 0) != 0)
        continue;
      if (version_trimmed.find("450") == std::string::npos)
        break;
      // Already authored for Vulkan: leave uniforms, layouts and entry-point
      // IO untouched. Still expose explicit sampler bindings to the composer.
      TranslatedShader shader;
      shader.source = source;
      std::istringstream binding_input(source);
      std::string binding_line;
      while (std::getline(binding_input, binding_line)) {
        auto trimmed = trim(strip_comment(binding_line));
        auto binding_pos = trimmed.find("binding");
        auto sampler_pos = trimmed.find("sampler2D");
        if (
          binding_pos == std::string::npos || sampler_pos == std::string::npos
          || sampler_pos < binding_pos
        ) {
          continue;
        }
        auto equals = trimmed.find('=', binding_pos);
        if (equals == std::string::npos)
          continue;
        auto end = trimmed.find_first_not_of("0123456789 ", equals + 1);
        auto number = trim(trimmed.substr(
          equals + 1,
          end == std::string::npos ? std::string::npos : end - equals - 1
        ));
        std::istringstream number_stream(number);
        uint32_t binding = 0;
        if (!(number_stream >> binding))
          continue;
        std::istringstream sampler_stream(trimmed.substr(sampler_pos + 9));
        std::string name;
        sampler_stream >> name;
        while (!name.empty() && (name.back() == ';' || name.back() == ' '))
          name.pop_back();
        if (!name.empty()) {
          shader.samplers.emplace(name, binding);
          shader.uniform_size = 4096;
        }
      }
      return shader;
    }

    std::istringstream input(source);
    std::string line;
    std::string body;
    std::vector<UniformField> fields;
    std::vector<std::string> sampler_names;

    while (std::getline(input, line)) {
      auto stripped = strip_comment(line);
      auto trimmed = trim(stripped);
      if (trimmed.empty()) {
        body += "\n";
        continue;
      }
      if (trimmed.rfind("#version", 0) == 0)
        continue;
      if (trimmed.rfind("precision", 0) == 0)
        continue;
      if (
        trimmed.rfind("varying", 0) == 0
        && trimmed.find("fragTexCoord") != std::string::npos
      ) {
        body += "layout(location = 0) in vec2 fragTexCoord;\n";
        continue;
      }
      if (trimmed.rfind("varying", 0) == 0) {
        ura::log::error("Unsupported effect varying declaration: {}", trimmed);
        return std::nullopt;
      }
      if (trimmed.rfind("uniform", 0) == 0) {
        std::istringstream declaration(trimmed);
        std::string keyword;
        std::string type;
        std::string name;
        declaration >> keyword >> type >> name;
        while (!name.empty() && (name.back() == ';' || name.back() == ' '))
          name.pop_back();
        if (type == "sampler2D") {
          if (name.empty() || name.find('[') != std::string::npos)
            return std::nullopt;
          if (std::ranges::find(sampler_names, name) == sampler_names.end()) {
            sampler_names.push_back(name);
          }
          continue;
        }
        if (
          type == "float" || type == "int" || type == "bool" || type == "vec2"
          || type == "vec3" || type == "vec4"
        ) {
          if (name.empty() || name.find('[') != std::string::npos)
            return std::nullopt;
          fields.push_back(UniformField { .type = type, .name = name });
          continue;
        }
        ura::log::error("Unsupported effect uniform: {}", trimmed);
        return std::nullopt;
      }
      auto code = replace_all(stripped, "gl_FragColor", "ura_frag_color");
      code = replace_all(std::move(code), "texture2D(", "texture(");
      body += code;
      body += "\n";
    }

    // texture0 is always binding 1 when present; other declared samplers follow
    // in source order.
    std::unordered_map<std::string, uint32_t> sampler_bindings;
    uint32_t next_binding = 1;
    const auto texture0 =
      std::ranges::find(sampler_names, std::string("texture0"));
    if (texture0 != sampler_names.end())
      sampler_bindings.emplace("texture0", next_binding++);
    for (const auto& name : sampler_names) {
      if (sampler_bindings.contains(name))
        continue;
      if (next_binding > kMaxEffectSamplers)
        return std::nullopt;
      sampler_bindings.emplace(name, next_binding++);
    }

    uint32_t offset = 0;
    std::string block =
      "layout(std140, set = 0, binding = 0) uniform "
      "UraEffectUniforms {\n";
    block += "  vec2 texelSize;\n";
    offset = 8;
    std::unordered_map<std::string, uint32_t> uniform_offsets;
    std::unordered_map<std::string, EffectUniformType> uniform_types;
    uniform_offsets.emplace("texelSize", 0);
    uniform_types.emplace("texelSize", EffectUniformType::Vec2);
    for (const auto& field : fields) {
      if (field.name == "texelSize")
        continue;
      uint32_t size = 4;
      uint32_t alignment = 4;
      if (field.type == "vec2") {
        size = 8;
        alignment = 8;
      } else if (field.type == "vec3" || field.type == "vec4") {
        size = field.type == "vec3" ? 12 : 16;
        alignment = 16;
      }
      offset = align_up(offset, alignment);
      uniform_offsets.emplace(field.name, offset);
      if (field.type == "float")
        uniform_types.emplace(field.name, EffectUniformType::Float);
      else if (field.type == "int")
        uniform_types.emplace(field.name, EffectUniformType::Int);
      else if (field.type == "bool")
        uniform_types.emplace(field.name, EffectUniformType::Bool);
      else if (field.type == "vec2")
        uniform_types.emplace(field.name, EffectUniformType::Vec2);
      else if (field.type == "vec3")
        uniform_types.emplace(field.name, EffectUniformType::Vec3);
      else
        uniform_types.emplace(field.name, EffectUniformType::Vec4);
      block += "  " + field.type + " " + field.name + ";\n";
      offset += size;
    }
    block += "} ura_uniforms;\n";

    for (const auto& field : fields) {
      if (field.name == "texelSize")
        continue;
      body = replace_identifier(
        std::move(body),
        field.name,
        "ura_uniforms." + field.name
      );
    }
    body = replace_identifier(
      std::move(body),
      "texelSize",
      "ura_uniforms.texelSize"
    );

    std::string output;
    output += "#version 450\n";
    output += "layout(location = 0) out vec4 ura_frag_color;\n";
    output += block;
    for (const auto& [name, binding] : sampler_bindings) {
      output += "layout(set = 0, binding = " + std::to_string(binding)
        + ") uniform sampler2D " + name + ";\n";
    }
    output += body;

    TranslatedShader shader;
    shader.source = std::move(output);
    shader.uniforms = std::move(uniform_offsets);
    shader.uniform_types = std::move(uniform_types);
    shader.samplers = std::move(sampler_bindings);
    shader.uniform_size = std::max<uint32_t>(align_up(offset, 16), 16);
    return shader;
  }

  std::optional<std::vector<uint32_t>> compile_glsl(
    std::string_view source,
    shaderc_shader_kind kind,
    const char* name
  ) {
    shaderc_compiler_t compiler = shaderc_compiler_initialize();
    if (!compiler)
      return std::nullopt;
    shaderc_compile_options_t options = shaderc_compile_options_initialize();
    if (!options) {
      shaderc_compiler_release(compiler);
      return std::nullopt;
    }
    shaderc_compile_options_set_target_env(
      options,
      shaderc_target_env_vulkan,
      shaderc_env_version_vulkan_1_3
    );
    shaderc_compile_options_set_source_language(
      options,
      shaderc_source_language_glsl
    );
    shaderc_compile_options_set_optimization_level(
      options,
      shaderc_optimization_level_performance
    );

    shaderc_compilation_result_t result = shaderc_compile_into_spv(
      compiler,
      source.data(),
      source.size(),
      kind,
      name,
      "main",
      options
    );
    if (
      !result
      || shaderc_result_get_compilation_status(result)
        != shaderc_compilation_status_success
    ) {
      if (result) {
        ura::log::error(
          "Effect shader '{}' failed to compile: {}",
          name,
          shaderc_result_get_error_message(result)
        );
        shaderc_result_release(result);
      } else {
        ura::log::error("Effect shader '{}' failed to compile", name);
      }
      shaderc_compile_options_release(options);
      shaderc_compiler_release(compiler);
      return std::nullopt;
    }

    const auto* bytes = shaderc_result_get_bytes(result);
    const auto length = shaderc_result_get_length(result);
    std::vector<uint32_t> words(length / sizeof(uint32_t));
    if (!words.empty() && bytes)
      memcpy(words.data(), bytes, words.size() * sizeof(uint32_t));
    shaderc_result_release(result);
    shaderc_compile_options_release(options);
    shaderc_compiler_release(compiler);
    if (words.empty())
      return std::nullopt;
    return words;
  }

  bool create_graphics_pipeline(
    Renderer& renderer,
    vk::PipelineLayout layout,
    vk::ShaderModule vertex,
    const char* vertex_entry,
    vk::ShaderModule fragment,
    const char* fragment_entry,
    bool blend,
    bool use_push_constants,
    vk::Pipeline& out
  ) {
    auto device = renderer.device();
    std::array<vk::PipelineShaderStageCreateInfo, 2> stages {
      vk::PipelineShaderStageCreateInfo()
        .setStage(vk::ShaderStageFlagBits::eVertex)
        .setModule(vertex)
        .setPName(vertex_entry),
      vk::PipelineShaderStageCreateInfo()
        .setStage(vk::ShaderStageFlagBits::eFragment)
        .setModule(fragment)
        .setPName(fragment_entry),
    };
    vk::PipelineVertexInputStateCreateInfo vertex_input;
    vk::PipelineInputAssemblyStateCreateInfo assembly;
    assembly.setTopology(vk::PrimitiveTopology::eTriangleList);
    vk::PipelineViewportStateCreateInfo viewport;
    viewport.setViewportCount(1).setScissorCount(1);
    vk::PipelineRasterizationStateCreateInfo rasterizer;
    rasterizer.setCullMode(vk::CullModeFlagBits::eNone)
      .setFrontFace(vk::FrontFace::eCounterClockwise)
      .setPolygonMode(vk::PolygonMode::eFill)
      .setLineWidth(1.f);
    vk::PipelineMultisampleStateCreateInfo multisample;
    multisample.setRasterizationSamples(vk::SampleCountFlagBits::e1);
    vk::PipelineDepthStencilStateCreateInfo depth;
    depth.setDepthTestEnable(false).setDepthWriteEnable(false);
    vk::PipelineColorBlendAttachmentState attachment;
    attachment.setColorWriteMask(
      vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG
      | vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA
    );
    if (blend) {
      attachment.setBlendEnable(true)
        .setSrcColorBlendFactor(vk::BlendFactor::eOne)
        .setDstColorBlendFactor(vk::BlendFactor::eOneMinusSrcAlpha)
        .setColorBlendOp(vk::BlendOp::eAdd)
        .setSrcAlphaBlendFactor(vk::BlendFactor::eOne)
        .setDstAlphaBlendFactor(vk::BlendFactor::eOneMinusSrcAlpha)
        .setAlphaBlendOp(vk::BlendOp::eAdd);
    } else {
      attachment.setBlendEnable(false);
    }
    vk::PipelineColorBlendStateCreateInfo blending;
    blending.setAttachmentCount(1).setPAttachments(&attachment);
    std::array<vk::DynamicState, 2> dynamic {
      vk::DynamicState::eViewport,
      vk::DynamicState::eScissor,
    };
    vk::PipelineDynamicStateCreateInfo dynamic_state;
    dynamic_state.setDynamicStates(dynamic);

    const vk::Format color_format = vk::Format::eR8G8B8A8Unorm;
    vk::PipelineRenderingCreateInfo rendering;
    rendering.setColorAttachmentCount(1).setPColorAttachmentFormats(
      &color_format
    );
    vk::GraphicsPipelineCreateInfo info;
    info.setStages(stages)
      .setPVertexInputState(&vertex_input)
      .setPInputAssemblyState(&assembly)
      .setPViewportState(&viewport)
      .setPRasterizationState(&rasterizer)
      .setPMultisampleState(&multisample)
      .setPDepthStencilState(&depth)
      .setPColorBlendState(&blending)
      .setPDynamicState(&dynamic_state)
      .setLayout(layout)
      .setPNext(&rendering);
    if (use_push_constants) {
      // Pipeline layout owns the push range; no state is needed here.
    }
    vk::Pipeline pipeline = nullptr;
    auto result =
      device.createGraphicsPipelines(nullptr, 1, &info, nullptr, &pipeline);
    if (result != vk::Result::eSuccess) {
      out = nullptr;
      return false;
    }
    out = pipeline;
    return true;
  }

} // namespace

bool EffectManager::init() {
  auto device = this->renderer->device();
  auto physical = this->renderer->physical_device();

  vk::SamplerCreateInfo sampler_info;
  sampler_info.setMagFilter(vk::Filter::eLinear)
    .setMinFilter(vk::Filter::eLinear)
    .setMipmapMode(vk::SamplerMipmapMode::eNearest)
    .setAddressModeU(vk::SamplerAddressMode::eClampToEdge)
    .setAddressModeV(vk::SamplerAddressMode::eClampToEdge)
    .setAddressModeW(vk::SamplerAddressMode::eClampToEdge)
    .setMaxLod(0.f);
  auto sampler_result = device.createSampler(sampler_info);
  if (sampler_result.result != vk::Result::eSuccess)
    return false;
  this->sampler = sampler_result.value;

  std::array<vk::DescriptorSetLayoutBinding, 2> source_bindings {
    vk::DescriptorSetLayoutBinding()
      .setBinding(0)
      .setDescriptorType(vk::DescriptorType::eCombinedImageSampler)
      .setDescriptorCount(1)
      .setStageFlags(vk::ShaderStageFlagBits::eFragment),
    {},
  };
  auto source_layout_result = device.createDescriptorSetLayout(
    vk::DescriptorSetLayoutCreateInfo().setBindings(source_bindings[0])
  );
  if (source_layout_result.result != vk::Result::eSuccess)
    return false;
  this->source_set_layout = source_layout_result.value;

  std::array<vk::DescriptorSetLayoutBinding, 1 + kMaxEffectSamplers>
    effect_bindings {};
  effect_bindings[0]
    .setBinding(0)
    .setDescriptorType(vk::DescriptorType::eUniformBufferDynamic)
    .setDescriptorCount(1)
    .setStageFlags(vk::ShaderStageFlagBits::eFragment);
  for (uint32_t i = 0; i < kMaxEffectSamplers; i++) {
    effect_bindings[1 + i]
      .setBinding(1 + i)
      .setDescriptorType(vk::DescriptorType::eCombinedImageSampler)
      .setDescriptorCount(1)
      .setStageFlags(vk::ShaderStageFlagBits::eFragment);
  }
  auto effect_layout_result = device.createDescriptorSetLayout(
    vk::DescriptorSetLayoutCreateInfo().setBindings(effect_bindings)
  );
  if (effect_layout_result.result != vk::Result::eSuccess)
    return false;
  this->effect_set_layout = effect_layout_result.value;

  vk::PushConstantRange source_push;
  source_push
    .setStageFlags(
      vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment
    )
    .setOffset(0)
    .setSize(kSourcePushSize);
  auto source_pipeline_layout_result = device.createPipelineLayout(
    vk::PipelineLayoutCreateInfo()
      .setSetLayouts(this->source_set_layout)
      .setPushConstantRanges(source_push)
  );
  if (source_pipeline_layout_result.result != vk::Result::eSuccess)
    return false;
  this->source_pipeline_layout = source_pipeline_layout_result.value;

  auto effect_pipeline_layout_result = device.createPipelineLayout(
    vk::PipelineLayoutCreateInfo().setSetLayouts(this->effect_set_layout)
  );
  if (effect_pipeline_layout_result.result != vk::Result::eSuccess)
    return false;
  this->effect_pipeline_layout = effect_pipeline_layout_result.value;

  const char* vertex_source = R"(#version 450
layout(location = 0) out vec2 fragTexCoord;
void main() {
  vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
  fragTexCoord = p;
})";
  auto vertex_spv =
    compile_glsl(vertex_source, shaderc_vertex_shader, "ura_effect_vertex");
  if (!vertex_spv)
    return false;
  auto vertex_module_result = device.createShaderModule(
    vk::ShaderModuleCreateInfo().setCode(*vertex_spv)
  );
  if (vertex_module_result.result != vk::Result::eSuccess)
    return false;
  this->vertex_module = vertex_module_result.value;

  const char* source_vertex = R"(#version 450
layout(location = 0) out vec2 fragTexCoord;
layout(push_constant) uniform SourcePush {
  vec4 dst;
  vec2 uv0;
  vec2 uvx;
  vec2 uvy;
  vec2 pad0;
  vec4 color;
  vec2 target;
  uint flags;
  uint pad1;
} source_push;
void main() {
  vec2 local = vec2(0.0);
  if (gl_VertexIndex == 1 || gl_VertexIndex == 2) local = vec2(1.0, 0.0);
  if (gl_VertexIndex == 2 || gl_VertexIndex == 4) local = vec2(1.0, 1.0);
  if (gl_VertexIndex == 5) local = vec2(0.0, 1.0);
  vec2 pixel = source_push.dst.xy + local * source_push.dst.zw;
  gl_Position = vec4(pixel / source_push.target * 2.0 - 1.0, 0.0, 1.0);
  fragTexCoord = source_push.uv0 + local.x * source_push.uvx
    + local.y * source_push.uvy;
})";
  const char* source_fragment = R"(#version 450
layout(location = 0) in vec2 fragTexCoord;
layout(location = 0) out vec4 ura_frag_color;
layout(set = 0, binding = 0) uniform sampler2D source_texture;
layout(push_constant) uniform SourcePush {
  vec4 dst;
  vec2 uv0;
  vec2 uvx;
  vec2 uvy;
  vec2 pad0;
  vec4 color;
  vec2 target;
  uint flags;
  uint pad1;
} source_push;
void main() {
  if ((source_push.flags & 1u) != 0u) {
    ura_frag_color = source_push.color;
    return;
  }
  vec4 texel = texture(source_texture, fragTexCoord);
  if ((source_push.flags & 2u) != 0u) {
    texel.a = 1.0;
  }
  ura_frag_color = vec4(
    texel.rgb * source_push.color.a,
    texel.a * source_push.color.a
  );
})";
  auto source_vertex_spv =
    compile_glsl(source_vertex, shaderc_vertex_shader, "ura_source_vertex");
  auto source_fragment_spv = compile_glsl(
    source_fragment,
    shaderc_fragment_shader,
    "ura_source_fragment"
  );
  if (!source_vertex_spv || !source_fragment_spv)
    return false;
  auto source_vertex_module_result = device.createShaderModule(
    vk::ShaderModuleCreateInfo().setCode(*source_vertex_spv)
  );
  auto source_fragment_module_result = device.createShaderModule(
    vk::ShaderModuleCreateInfo().setCode(*source_fragment_spv)
  );
  if (
    source_vertex_module_result.result != vk::Result::eSuccess
    || source_fragment_module_result.result != vk::Result::eSuccess
  ) {
    return false;
  }
  bool source_ok = create_graphics_pipeline(
    *this->renderer,
    this->source_pipeline_layout,
    source_vertex_module_result.value,
    "main",
    source_fragment_module_result.value,
    "main",
    true,
    true,
    this->source_pipeline
  );
  device.destroyShaderModule(source_vertex_module_result.value);
  device.destroyShaderModule(source_fragment_module_result.value);
  if (!source_ok)
    return false;

  std::array<vk::DescriptorPoolSize, 2> source_pool_sizes {
    vk::DescriptorPoolSize()
      .setType(vk::DescriptorType::eCombinedImageSampler)
      .setDescriptorCount(4096),
    {},
  };
  auto source_pool_result = device.createDescriptorPool(
    vk::DescriptorPoolCreateInfo().setMaxSets(4096).setPoolSizes(
      source_pool_sizes[0]
    )
  );
  if (source_pool_result.result != vk::Result::eSuccess)
    return false;
  this->source_pool = source_pool_result.value;

  std::array<vk::DescriptorPoolSize, 2> effect_pool_sizes {
    vk::DescriptorPoolSize()
      .setType(vk::DescriptorType::eUniformBufferDynamic)
      .setDescriptorCount(4096),
    vk::DescriptorPoolSize()
      .setType(vk::DescriptorType::eCombinedImageSampler)
      .setDescriptorCount(4096 * kMaxEffectSamplers),
  };
  auto effect_pool_result = device.createDescriptorPool(
    vk::DescriptorPoolCreateInfo().setMaxSets(4096).setPoolSizes(
      effect_pool_sizes
    )
  );
  if (effect_pool_result.result != vk::Result::eSuccess)
    return false;
  this->effect_pool = effect_pool_result.value;

  this->uniform_buffer_size = 4 * 1024 * 1024;
  if (!this->renderer->create_host_buffer(
        this->uniform_buffer_size,
        this->uniform_buffer,
        this->uniform_memory,
        &this->uniform_mapped,
        vk::BufferUsageFlagBits::eUniformBuffer
      )) {
    return false;
  }

  (void)physical;
  return this->create_white_texture();
}

bool EffectManager::create_effect_pipeline(
  const std::string& fragment_source,
  PassProgram& out
) {
  auto translated = translate_fragment(fragment_source);
  if (!translated) {
    ura::log::error("Failed to translate effect fragment shader");
    return false;
  }
  auto spv = compile_glsl(
    translated->source,
    shaderc_fragment_shader,
    "ura_effect_fragment"
  );
  if (!spv)
    return false;
  auto device = this->renderer->device();
  auto module_result =
    device.createShaderModule(vk::ShaderModuleCreateInfo().setCode(*spv));
  if (module_result.result != vk::Result::eSuccess)
    return false;
  bool ok = create_graphics_pipeline(
    *this->renderer,
    this->effect_pipeline_layout,
    this->vertex_module,
    "main",
    module_result.value,
    "main",
    false,
    false,
    out.pipeline
  );
  device.destroyShaderModule(module_result.value);
  if (!ok)
    return false;
  out.uniform_size = translated->uniform_size;
  out.uniform_offsets = std::move(translated->uniforms);
  out.uniform_types = std::move(translated->uniform_types);
  out.sampler_bindings = std::move(translated->samplers);
  return true;
}

bool EffectManager::ensure_program(const EffectInstance& effect) {
  if (!effect.active())
    return true;
  const auto* key = effect.pipeline.get();
  auto found = this->programs.find(key);
  if (found != this->programs.end()) {
    auto existing = found->second.pipeline.lock();
    if (existing.get() == key)
      return !found->second.failed;
    this->destroy_program(found->second);
    this->programs.erase(found);
  }

  Program program;
  program.pipeline = effect.pipeline;
  for (const auto& pass : effect.pipeline->passes) {
    PassProgram compiled;
    if (!this->create_effect_pipeline(pass.fragment_shader, compiled)) {
      for (auto& entry : program.passes)
        this->renderer->device().destroyPipeline(entry.pipeline);
      program.failed = true;
      program.pipeline = effect.pipeline;
      this->programs.emplace(key, std::move(program));
      ura::log::error(
        "Effect pipeline '{}' failed to compile; effect disabled",
        effect.pipeline->name
      );
      return false;
    }
    program.passes.push_back(std::move(compiled));
  }
  this->programs.emplace(key, std::move(program));
  return true;
}

void EffectManager::destroy_program(Program& program) {
  if (!this->renderer || !this->renderer->engine)
    return;
  for (auto& pass : program.passes) {
    if (pass.pipeline)
      this->renderer->device().destroyPipeline(pass.pipeline);
    pass.pipeline = nullptr;
  }
  program.passes.clear();
}

void EffectManager::prune() {
  for (auto it = this->programs.begin(); it != this->programs.end();) {
    if (!it->second.pipeline.expired()) {
      ++it;
      continue;
    }
    this->destroy_program(it->second);
    it = this->programs.erase(it);
  }
  for (auto it = this->textures.begin(); it != this->textures.end();) {
    if (!it->second.source.expired()) {
      ++it;
      continue;
    }
    this->destroy_texture(it->second);
    it = this->textures.erase(it);
  }
}

EffectManager::~EffectManager() {
  if (!this->renderer || !this->renderer->engine)
    return;
  auto device = this->renderer->device();
  (void)device.waitIdle();

  for (auto& [_, program] : this->programs) this->destroy_program(program);
  this->programs.clear();
  for (auto& [_, texture] : this->textures) this->destroy_texture(texture);
  this->textures.clear();
  for (auto& target : this->target_pool) {
    if (target)
      this->destroy_target(*target);
  }
  this->target_pool.clear();

  if (this->white_view) {
    device.destroyImageView(this->white_view);
    this->white_view = nullptr;
  }
  if (this->white_image) {
    device.destroyImage(this->white_image);
    this->white_image = nullptr;
  }
  if (this->white_memory) {
    device.freeMemory(this->white_memory);
    this->white_memory = nullptr;
  }
  if (this->source_pipeline) {
    device.destroyPipeline(this->source_pipeline);
    this->source_pipeline = nullptr;
  }
  if (this->vertex_module) {
    device.destroyShaderModule(this->vertex_module);
    this->vertex_module = nullptr;
  }
  if (this->sampler) {
    device.destroySampler(this->sampler);
    this->sampler = nullptr;
  }
  if (this->source_pool) {
    device.destroyDescriptorPool(this->source_pool);
    this->source_pool = nullptr;
  }
  if (this->effect_pool) {
    device.destroyDescriptorPool(this->effect_pool);
    this->effect_pool = nullptr;
  }
  if (this->uniform_mapped) {
    device.unmapMemory(this->uniform_memory);
    this->uniform_mapped = nullptr;
  }
  if (this->uniform_buffer) {
    device.destroyBuffer(this->uniform_buffer);
    this->uniform_buffer = nullptr;
  }
  if (this->uniform_memory) {
    device.freeMemory(this->uniform_memory);
    this->uniform_memory = nullptr;
  }
  if (this->source_set_layout) {
    device.destroyDescriptorSetLayout(this->source_set_layout);
    this->source_set_layout = nullptr;
  }
  if (this->effect_set_layout) {
    device.destroyDescriptorSetLayout(this->effect_set_layout);
    this->effect_set_layout = nullptr;
  }
  if (this->source_pipeline_layout) {
    device.destroyPipelineLayout(this->source_pipeline_layout);
    this->source_pipeline_layout = nullptr;
  }
  if (this->effect_pipeline_layout) {
    device.destroyPipelineLayout(this->effect_pipeline_layout);
    this->effect_pipeline_layout = nullptr;
  }
}

} // namespace ura::render::hierro_backend
