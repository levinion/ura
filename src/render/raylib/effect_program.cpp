#include "src/render/raylib/internal/renderer.hpp"
#include "ura/core/log.hpp"

#include <utility>
#include "src/internal/wlr_headers.hpp"

namespace ura::render::raylib {

namespace {

  void effect_program_delete(EffectProgram& program) {
    for (auto& pass : program.passes) {
      if (pass.shader.id)
        glDeleteProgram(pass.shader.id);
    }
    program.passes.clear();
  }

  bool effect_program_compile(
    EffectProgram& program,
    const EffectPipeline& pipeline
  ) {
    for (auto& source : pipeline.passes) {
      auto shader = shader_load_fragment(source.fragment_shader.c_str());
      if (!shader.valid)
        return false;

      EffectPassProgram pass {
        .shader = shader,
        .uniforms = {},
        .samplers = {},
        .texel_size = glGetUniformLocation(shader.id, "texelSize"),
      };
      for (auto& uniform : pipeline.uniforms) {
        pass.uniforms[uniform.name] =
          glGetUniformLocation(shader.id, uniform.name.c_str());
      }
      for (auto& uniform : source.uniforms) {
        pass.uniforms[uniform.name] =
          glGetUniformLocation(shader.id, uniform.name.c_str());
      }
      for (auto& input : source.inputs) {
        pass.samplers[input.name] =
          glGetUniformLocation(shader.id, input.name.c_str());
      }
      if (shader.texture >= 0)
        pass.samplers["texture0"] = shader.texture;
      program.passes.push_back(std::move(pass));
    }
    return !program.passes.empty();
  }

} // namespace

EffectProgram* EffectManager::get_program(
  Renderer&,
  const EffectInstance& instance
) {
  if (!instance.active())
    return nullptr;

  auto& cache = this->programs;
  auto* key = instance.pipeline.get();
  auto it = cache.find(key);
  if (it != cache.end()) {
    auto existing = it->second.pipeline.lock();
    if (existing.get() == key)
      return it->second.failed ? nullptr : &it->second;
    effect_program_delete(it->second);
    cache.erase(it);
  }

  EffectProgram program;
  program.handle = instance.pipeline->handle;
  program.pipeline = instance.pipeline;
  if (!effect_program_compile(program, *instance.pipeline)) {
    effect_program_delete(program);
    log::error(
      "EffectInstance pipeline '{}' failed to compile; effect disabled",
      instance.pipeline->name
    );
    EffectProgram failed {};
    failed.handle = instance.pipeline->handle;
    failed.pipeline = instance.pipeline;
    failed.failed = true;
    cache.emplace(key, std::move(failed));
    return nullptr;
  }

  auto [inserted, _] = cache.emplace(key, std::move(program));
  return &inserted->second;
}

void EffectManager::prune_programs() {
  auto& programs = this->programs;
  for (auto it = programs.begin(); it != programs.end();) {
    if (!it->second.pipeline.expired()) {
      ++it;
      continue;
    }
    effect_program_delete(it->second);
    it = programs.erase(it);
  }
}

void EffectManager::finish_programs() {
  for (auto& [_, program] : this->programs)
    effect_program_delete(program);
  this->programs.clear();
}

} // namespace ura::render::raylib
