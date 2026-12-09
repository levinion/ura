#include "src/render/raylib/internal/renderer.hpp"
#include "ura/core/log.hpp"

#include <raymath.h>

#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include "src/internal/wlr_headers.hpp"

namespace ura::render::raylib {

static const char* vertex_shader_source = R"(
#version 100
precision highp float;
attribute vec3 vertexPosition;
attribute vec2 vertexTexCoord;
attribute vec4 vertexColor;
varying vec2 fragTexCoord;
varying vec4 fragColor;
uniform mat4 mvp;
void main() {
    fragTexCoord = vertexTexCoord;
    fragColor = vertexColor;
    gl_Position = mvp * vec4(vertexPosition, 1.0);
}
)";

static const char* texture_vertex_source = R"(
#version 100
precision highp float;
attribute vec4 vertexPositionTexCoord;
varying vec2 fragTexCoord;
uniform mat4 mvp;
void main() {
    fragTexCoord = vertexPositionTexCoord.zw;
    gl_Position = mvp * vec4(vertexPositionTexCoord.xy, 0.0, 1.0);
}
)";

static const char* rect_fragment_source = R"(
#version 100
precision mediump float;
uniform vec4 colDiffuse;
void main() {
    gl_FragColor = colDiffuse;
}
)";

static const char* texture_fragment_source = R"(
#version 100
precision mediump float;
varying vec2 fragTexCoord;
uniform sampler2D texture0;
uniform vec4 colDiffuse;
void main() {
    gl_FragColor = texture2D(texture0, fragTexCoord) * colDiffuse;
}
)";

static const char* texture_rgbx_fragment_source = R"(
#version 100
precision mediump float;
varying vec2 fragTexCoord;
uniform sampler2D texture0;
uniform vec4 colDiffuse;
void main() {
    vec4 texel = texture2D(texture0, fragTexCoord);
    gl_FragColor = vec4(texel.rgb, 1.0) * colDiffuse;
}
)";

static const char* external_vertex_source = R"(
#version 100
precision highp float;
attribute vec4 vertexPositionTexCoord;
varying vec2 fragTexCoord;
uniform mat4 mvp;
void main() {
    fragTexCoord = vertexPositionTexCoord.zw;
    gl_Position = mvp * vec4(vertexPositionTexCoord.xy, 0.0, 1.0);
}
)";

static const char* effect_copy_fragment_source = R"(
#version 100
precision mediump float;
varying vec2 fragTexCoord;
uniform sampler2D texture0;
uniform vec4 colDiffuse;
uniform vec4 tintColor;
uniform float forceOpaque;
void main() {
    vec4 texel = texture2D(texture0, fragTexCoord);
    texel.a = mix(texel.a, 1.0, forceOpaque);
    gl_FragColor = texel * tintColor * colDiffuse;
}
)";

static const char* external_fragment_source = R"(
#version 100
#extension GL_OES_EGL_image_external : require
precision mediump float;
varying vec2 fragTexCoord;
uniform samplerExternalOES texture0;
uniform vec4 colDiffuse;
void main() {
    gl_FragColor = texture2D(texture0, fragTexCoord) * colDiffuse;
}
)";

static void init_shader_locations(Shader* shader) {
  shader->mvp = -1;
  shader->texture = -1;
  shader->color = -1;
  shader->tint = -1;
  shader->direction = -1;
  shader->opaque = -1;
  shader->pos_attrib = -1;
  shader->tex_attrib = -1;
}

static GLuint compile_shader(GLenum type, const char* source) {
  GLuint shader = glCreateShader(type);
  glShaderSource(shader, 1, &source, nullptr);
  glCompileShader(shader);
  GLint ok = GL_FALSE;
  glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    GLint length = 0;
    glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &length);
    if (length > 0) {
      auto log = static_cast<char*>(malloc(static_cast<size_t>(length)));
      if (log) {
        glGetShaderInfoLog(shader, length, nullptr, log);
        log::error("Raylib renderer shader compile failed: {}", log);
        free(log);
      }
    }
    glDeleteShader(shader);
    return 0;
  }
  return shader;
}

Shader Shader::compile(
  const char* vs,
  const char* fs,
  bool require_texture,
  bool require_color
) {
  Shader shader {};
  init_shader_locations(&shader);

  GLuint vertex = compile_shader(GL_VERTEX_SHADER, vs);
  GLuint fragment = compile_shader(GL_FRAGMENT_SHADER, fs);
  if (!vertex || !fragment) {
    if (vertex)
      glDeleteShader(vertex);
    if (fragment)
      glDeleteShader(fragment);
    return shader;
  }

  shader.id = glCreateProgram();
  glAttachShader(shader.id, vertex);
  glAttachShader(shader.id, fragment);
  glBindAttribLocation(shader.id, 0, "vertexPosition");
  glBindAttribLocation(shader.id, 0, "vertexPositionTexCoord");
  glBindAttribLocation(shader.id, 1, "vertexTexCoord");
  glBindAttribLocation(shader.id, 3, "vertexColor");
  glLinkProgram(shader.id);
  glDetachShader(shader.id, vertex);
  glDetachShader(shader.id, fragment);
  glDeleteShader(vertex);
  glDeleteShader(fragment);

  GLint linked = GL_FALSE;
  glGetProgramiv(shader.id, GL_LINK_STATUS, &linked);
  if (!linked) {
    GLint length = 0;
    glGetProgramiv(shader.id, GL_INFO_LOG_LENGTH, &length);
    if (length > 0) {
      auto log = static_cast<char*>(malloc(static_cast<size_t>(length)));
      if (log) {
        glGetProgramInfoLog(shader.id, length, nullptr, log);
        log::error("Raylib renderer shader link failed: {}", log);
        free(log);
      }
    }
    glDeleteProgram(shader.id);
    shader.id = 0;
    return shader;
  }

  shader.mvp = glGetUniformLocation(shader.id, "mvp");
  shader.texture = glGetUniformLocation(shader.id, "texture0");
  shader.color = glGetUniformLocation(shader.id, "colDiffuse");
  shader.tint = glGetUniformLocation(shader.id, "tintColor");
  shader.direction = glGetUniformLocation(shader.id, "direction");
  shader.opaque = glGetUniformLocation(shader.id, "forceOpaque");
  shader.pos_attrib = glGetAttribLocation(shader.id, "vertexPosition");
  if (shader.pos_attrib < 0)
    shader.pos_attrib =
      glGetAttribLocation(shader.id, "vertexPositionTexCoord");
  shader.tex_attrib = glGetAttribLocation(shader.id, "vertexTexCoord");

  shader.valid = shader.mvp >= 0 && shader.pos_attrib >= 0
    && (!require_texture || shader.texture >= 0)
    && (!require_color || shader.color >= 0);
  if (!shader.valid) {
    log::error("Raylib renderer shader is missing required inputs");
    glDeleteProgram(shader.id);
    shader.id = 0;
  }
  return shader;
}

bool ShaderLibrary::init(bool has_external_oes) {
  memset(&this->rect, 0, sizeof(this->rect));
  memset(&this->tex_rgba, 0, sizeof(this->tex_rgba));
  memset(&this->tex_rgbx, 0, sizeof(this->tex_rgbx));
  memset(&this->external, 0, sizeof(this->external));
  memset(&this->effect_copy, 0, sizeof(this->effect_copy));

  this->rect =
    Shader::compile(vertex_shader_source, rect_fragment_source, false);
  this->effect_copy =
    Shader::compile(texture_vertex_source, effect_copy_fragment_source, true);
  this->tex_rgba =
    Shader::compile(texture_vertex_source, texture_fragment_source, true);
  this->tex_rgbx =
    Shader::compile(texture_vertex_source, texture_rgbx_fragment_source, true);

  if (
    !this->rect.valid || !this->tex_rgba.valid || !this->tex_rgbx.valid
    || !this->effect_copy.valid || this->effect_copy.tint < 0
  ) {
    log::error("Failed to load raylib renderer shaders");
    this->finish();
    return false;
  }

  if (has_external_oes) {
    this->external =
      Shader::compile(external_vertex_source, external_fragment_source, true);
    if (!this->external.valid)
      log::info("External OES textures will not be available");
  }

  return true;
}

void Shader::destroy() {
  if (this->id) {
    glDeleteProgram(this->id);
    this->id = 0;
    this->valid = false;
  }
}

void ShaderLibrary::finish() {
  for (Shader* shader : { &this->rect,
                          &this->effect_copy,
                          &this->tex_rgba,
                          &this->tex_rgbx,
                          &this->external }) {
    shader->destroy();
  }
}

Shader Shader::load_fragment(const char* fragment_source) {
  return Shader::compile(texture_vertex_source, fragment_source, false, false);
}

void Shader::set_projection(int width, int height) const {
  Matrix matrix = MatrixOrtho(
    0.0,
    static_cast<double>(width),
    0.0,
    static_cast<double>(height),
    1.0,
    -1.0
  );
  glUniformMatrix4fv(this->mvp, 1, GL_FALSE, MatrixToFloat(matrix));
}

} // namespace ura::render::raylib
