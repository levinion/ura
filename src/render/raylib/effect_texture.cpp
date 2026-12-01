#include "src/render/raylib/internal/renderer.hpp"

#include <memory>
#include <unordered_map>
#include <utility>
#include "src/internal/wlr_headers.hpp"

namespace ura::render::raylib {

static void effect_texture_destroy(EffectTextureProgram& program) {
  if (program.id)
    glDeleteTextures(1, &program.id);
  program.id = 0;
  program.width = 0;
  program.height = 0;
}

GLuint EffectManager::get_texture(
  Renderer&,
  const EffectTexture& texture
) {
  if (texture.width <= 0 || texture.height <= 0)
    return 0;
  if (
    texture.pixels.size()
    < static_cast<std::size_t>(texture.width * texture.height * 4)
  )
    return 0;
  GLint max_texture_size = 0;
  glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_texture_size);
  if (
    max_texture_size > 0
    && (texture.width > max_texture_size || texture.height > max_texture_size)
  )
    return 0;

  auto* key = &texture; // Lifetime is anchored by the pipeline shared_ptr.
  auto& cache = this->textures;
  auto it = cache.find(key);
  if (it != cache.end()) {
    auto existing = it->second.texture.lock();
    if (existing.get() == key)
      return it->second.id;
    effect_texture_destroy(it->second);
    cache.erase(it);
  }

  EffectTextureProgram program;
  glGenTextures(1, &program.id);
  glBindTexture(GL_TEXTURE_2D, program.id);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexImage2D(
    GL_TEXTURE_2D,
    0,
    GL_RGBA,
    texture.width,
    texture.height,
    0,
    GL_RGBA,
    GL_UNSIGNED_BYTE,
    texture.pixels.data()
  );
  glBindTexture(GL_TEXTURE_2D, 0);
  if (!program.id)
    return 0;

  program.width = texture.width;
  program.height = texture.height;
  auto [inserted, _] = cache.emplace(key, std::move(program));
  return inserted->second.id;
}

void EffectManager::prune_textures() {
  auto& textures = this->textures;
  for (auto it = textures.begin(); it != textures.end();) {
    if (!it->second.texture.expired()) {
      ++it;
      continue;
    }
    effect_texture_destroy(it->second);
    it = textures.erase(it);
  }
}

void EffectManager::finish_textures() {
  for (auto& [_, texture] : this->textures)
    effect_texture_destroy(texture);
  this->textures.clear();
}

} // namespace ura::render::raylib
