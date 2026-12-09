#include "lua/api.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "lua/api_detail.hpp"
#include "core/log.hpp"
#include "lua/lua.hpp"
#include "core/world_context.hpp"
#include "render/effect_registry.hpp"
#include "scene/animation_system.hpp"
#include "scene/scene.hpp"
#include "util/flexible.hpp"
#include "util/image.hpp"
#include "view/toplevel.hpp"

namespace ura::api::core {

using namespace detail;

namespace {

  std::optional<EffectUniformType> effect_uniform_type(std::string_view name) {
    if (name == "float")
      return EffectUniformType::Float;
    if (name == "int")
      return EffectUniformType::Int;
    if (name == "bool")
      return EffectUniformType::Bool;
    if (name == "vec2")
      return EffectUniformType::Vec2;
    if (name == "vec3")
      return EffectUniformType::Vec3;
    if (name == "vec4")
      return EffectUniformType::Vec4;
    return {};
  }

  PaintOutset effect_outset(const sol::object& value) {
    PaintOutset outset;
    if (!value.valid() || value.get_type() == sol::type::nil)
      return outset;

    if (value.is<sol::table>()) {
      auto table = value.as<sol::table>();
      if (auto padding = table.get<std::optional<double>>("padding")) {
        auto value = std::max(0, static_cast<int>(std::lround(*padding)));
        outset.left = outset.top = outset.right = outset.bottom = value;
        return outset;
      }
      outset.left =
        std::max(0, table.get<std::optional<int>>("left").value_or(0));
      outset.top =
        std::max(0, table.get<std::optional<int>>("top").value_or(0));
      outset.right =
        std::max(0, table.get<std::optional<int>>("right").value_or(0));
      outset.bottom =
        std::max(0, table.get<std::optional<int>>("bottom").value_or(0));
      return outset;
    }

    if (value.is<int>() || value.is<double>() || value.is<float>()) {
      auto padding =
        std::max(0, static_cast<int>(std::lround(value.as<double>())));
      outset.left = outset.top = outset.right = outset.bottom = padding;
    }
    return outset;
  }

  std::optional<std::string> effect_shader_source(const std::string& spec) {
    if (spec.find('\n') != std::string::npos)
      return spec;

    auto path = api::core::expand(spec);
    std::ifstream file(path);
    if (!file) {
      log::error("EffectInstance shader file cannot be opened: {}", path);
      return {};
    }
    std::ostringstream source;
    source << file.rdbuf();
    if (source.str().empty()) {
      log::error("EffectInstance shader file is empty: {}", path);
      return {};
    }
    return source.str();
  }

  std::optional<std::string> effect_shader_spec(const sol::table& table) {
    if (auto shader = table.get<std::optional<std::string>>("shader"))
      return shader;
    return table.get<std::optional<std::string>>("fragment");
  }

  bool effect_uniform_value(
    const sol::object& value,
    EffectUniformType type,
    EffectUniform& uniform
  ) {
    if (!value.valid() || value.get_type() == sol::type::nil)
      return true;

    switch (type) {
      case EffectUniformType::Float:
        if (!value.is<double>() && !value.is<int>() && !value.is<float>())
          return false;
        uniform.values[0] = static_cast<float>(value.as<double>());
        return true;
      case EffectUniformType::Int:
        if (!value.is<int>() && !value.is<double>() && !value.is<float>())
          return false;
        uniform.values[0] = static_cast<float>(value.as<double>());
        return true;
      case EffectUniformType::Bool:
        if (!value.is<bool>())
          return false;
        uniform.values[0] = value.as<bool>() ? 1.f : 0.f;
        return true;
      case EffectUniformType::Vec2:
      case EffectUniformType::Vec3:
      case EffectUniformType::Vec4: {
        if (!value.is<sol::table>())
          return false;
        auto table = value.as<sol::table>();
        int count = type == EffectUniformType::Vec2 ? 2
          : type == EffectUniformType::Vec3         ? 3
                                                    : 4;
        for (int i = 0; i < count; ++i) {
          auto component = table.get<std::optional<float>>(i + 1);
          if (!component)
            return false;
          uniform.values[i] = *component;
        }
        return true;
      }
    }
    return false;
  }

  std::optional<EffectUniform>
  effect_static_uniform(const std::string& name, const sol::object& value) {
    EffectUniform uniform { .name = name };
    if (value.is<double>() || value.is<int>() || value.is<float>()) {
      uniform.type = EffectUniformType::Float;
      uniform.values[0] = static_cast<float>(value.as<double>());
      return uniform;
    }
    if (value.is<bool>()) {
      uniform.type = EffectUniformType::Bool;
      uniform.values[0] = value.as<bool>() ? 1.f : 0.f;
      return uniform;
    }
    if (!value.is<sol::table>())
      return {};

    auto table = value.as<sol::table>();
    if (auto type = table.get<std::optional<std::string>>("type")) {
      auto parsed_type = effect_uniform_type(*type);
      auto raw = table.get<sol::object>("value");
      if (!parsed_type || !raw.valid())
        return {};
      uniform.type = *parsed_type;
      if (!effect_uniform_value(raw, uniform.type, uniform))
        return {};
      return uniform;
    }

    auto size = table.size();
    if (size < 2 || size > 4)
      return {};
    uniform.type = size == 2 ? EffectUniformType::Vec2
      : size == 3            ? EffectUniformType::Vec3
                             : EffectUniformType::Vec4;
    for (std::size_t i = 0; i < size; ++i) {
      auto component = table.get<std::optional<float>>(i + 1);
      if (!component)
        return {};
      uniform.values[i] = *component;
    }
    return uniform;
  }

} // namespace

bool undefine_texture(uint64_t id, uint32_t generation) {
  return effect_registry().remove_texture(
    EffectTextureHandle { .id = id, .generation = generation }
  );
}

void migrate_effects() {
  auto& registry = scene_resource().raw();
  auto effects = registry.view<ShaderEffect>();

  struct Update {
    entt::entity entity;
    EffectInstance effect;
  };

  std::vector<Update> updates;

  for (auto [entity, shader_effect] : effects.each()) {
    auto& current = shader_effect.effect;
    if (!current.active())
      continue;
    auto replacement = effect_registry().find(current.pipeline->name);
    if (!replacement || replacement.get() == current.pipeline.get())
      continue;

    EffectInstance next;
    next.pipeline = replacement;
    next.version = effect_registry().next_instance_version();
    next.outset = replacement->max_outset;
    for (auto& definition : replacement->uniforms) {
      EffectUniform uniform {
        .name = definition.name,
        .type = definition.type,
      };
      auto old = std::ranges::find_if(
        current.uniforms,
        [&](const EffectUniform& candidate) {
          return candidate.name == definition.name
            && candidate.type == definition.type;
        }
      );
      if (old != current.uniforms.end())
        uniform.values = old->values;
      next.uniforms.push_back(std::move(uniform));
    }
    updates.push_back(Update { .entity = entity, .effect = std::move(next) });
  }

  for (auto& update : updates) {
    if (auto* animations = &animation_system())
      animations->cancel_effect_uniforms(update.entity);
    scene_resource().set_effect(update.entity, update.effect);
  }
}

bool set_window_effect_instance(
  uint64_t id,
  uint64_t effect_id,
  uint32_t generation,
  flexible::object uniforms,
  flexible::object options
) {
  auto toplevel = toplevel::from_id(world(), id);
  if (!toplevel)
    return false;

  auto pipeline = effect_registry().get(
    EffectHandle { .id = effect_id, .generation = generation }
  );
  if (!pipeline)
    return false;

  EffectInstance instance;
  instance.pipeline = pipeline;
  instance.version = effect_registry().next_instance_version();
  instance.outset = pipeline->max_outset;

  if (options.valid() && options.is<sol::table>()) {
    auto table = options.as<sol::table>();
    auto outset = table.get<sol::object>("outset");
    if (outset.valid() && outset.get_type() != sol::type::nil)
      instance.outset = effect_outset(outset);
  }

  auto values = uniforms.valid() && uniforms.is<sol::table>()
    ? uniforms.as<sol::table>()
    : sol::table {};
  for (auto& definition : pipeline->uniforms) {
    EffectUniform uniform {
      .name = definition.name,
      .type = definition.type,
    };
    if (values.valid()) {
      auto value = values.get<sol::object>(definition.name);
      if (!effect_uniform_value(value, definition.type, uniform)) {
        log::error("Invalid value for effect uniform {}", definition.name);
        return false;
      }
    }
    instance.uniforms.push_back(std::move(uniform));
  }

  if (auto* animations = &animation_system())
    animations->cancel_effect_uniforms(toplevel->entity);
  toplevel->set_effect(std::move(instance));
  return true;
}

void animate_window_effect_uniform(
  uint64_t id,
  std::string name,
  flexible::object from,
  flexible::object to,
  double duration,
  flexible::object easing
) {
  auto toplevel = toplevel::from_id(world(), id);
  if (!toplevel)
    return;

  auto effect = toplevel->effect();
  if (!effect.active())
    return;

  auto definition = std::ranges::find_if(
    effect.pipeline->uniforms,
    [&](const EffectUniformDef& candidate) { return candidate.name == name; }
  );
  if (definition == effect.pipeline->uniforms.end())
    return;
  if (
    definition->type == EffectUniformType::Int
    || definition->type == EffectUniformType::Bool
  )
    return;

  EffectUniform from_value {
    .name = name,
    .type = definition->type,
  };
  EffectUniform to_value {
    .name = name,
    .type = definition->type,
  };
  if (
    !effect_uniform_value(from, definition->type, from_value)
    || !effect_uniform_value(to, definition->type, to_value)
  )
    return;

  auto instance_uniform =
    std::ranges::find_if(effect.uniforms, [&](const EffectUniform& candidate) {
      return candidate.name == name;
    });
  if (instance_uniform == effect.uniforms.end())
    return;

  EffectUniformTrack track {
    .name = name,
    .slot = static_cast<std::size_t>(
      std::distance(effect.uniforms.begin(), instance_uniform)
    ),
    .type = definition->type,
    .from = from_value.values,
    .to = to_value.values,
    .start = {},
    .options = animation_options(duration, easing),
    .running = true,
  };
  animation_system().animate_effect_uniform(toplevel->entity, track);
}

void clear_effects() {
  effect_registry().clear();
}

flexible::object find_effect(std::string name) {
  auto pipeline = effect_registry().find(name);
  if (!pipeline)
    return {};
  auto result = flexible::create_table();
  result.set("id", pipeline->handle.id);
  result.set("generation", pipeline->handle.generation);
  result.set("name", pipeline->name);
  return result;
}

bool undefine_effect(uint64_t id, uint32_t generation) {
  return effect_registry().remove(
    EffectHandle { .id = id, .generation = generation }
  );
}

flexible::object define_texture(std::string path) {
  auto expanded = expand(path);
  auto image = load_image_rgba(expanded);
  if (!image) {
    log::error("Effect texture cannot be loaded: {}", expanded);
    return {};
  }

  EffectTexture texture;
  texture.name = path;
  texture.width = image->width;
  texture.height = image->height;
  texture.pixels = std::move(image->pixels);

  auto handle = effect_registry().define_texture(std::move(texture));
  auto result = flexible::create_table();
  result.set("id", handle.id);
  result.set("generation", handle.generation);
  result.set("name", path);
  return result;
}

void clear_window_effect(uint64_t id) {
  auto toplevel = toplevel::from_id(world(), id);
  if (!toplevel)
    return;
  if (auto* animations = &animation_system())
    animations->cancel_effect_uniforms(toplevel->entity);
  toplevel->set_effect(EffectInstance {});
}

flexible::object find_texture(std::string name) {
  auto texture = effect_registry().find_texture(name);
  if (!texture)
    return {};
  auto result = flexible::create_table();
  result.set("id", texture->handle.id);
  result.set("generation", texture->handle.generation);
  result.set("name", texture->name);
  return result;
}

flexible::object define_effect(flexible::object spec) {
  if (!spec.valid() || !spec.is<sol::table>())
    return {};

  auto table = spec.as<sol::table>();
  EffectPipeline pipeline;
  pipeline.name =
    table.get<std::optional<std::string>>("name").value_or("effect");

  std::vector<sol::table> pass_tables;
  bool has_passes = false;
  if (auto passes = table.get<std::optional<sol::table>>("passes")) {
    has_passes = true;
    for (std::size_t i = 1; i <= passes->size(); ++i) {
      if (auto pass = passes->get<std::optional<sol::table>>(i))
        pass_tables.push_back(*pass);
    }
  } else {
    pass_tables.push_back(table);
  }
  if (pass_tables.empty()) {
    log::error("EffectInstance definition is missing a shader pass");
    return {};
  }
  if (pass_tables.size() > 8) {
    log::error("EffectInstance '{}' exceeds the 8-pass limit", pipeline.name);
    return {};
  }

  std::vector<std::string> available_sources { "source", "previous" };
  for (auto& pass_table : pass_tables) {
    auto shader_spec = effect_shader_spec(pass_table);
    if (!shader_spec) {
      log::error("EffectInstance pass is missing a shader");
      return {};
    }
    auto source = effect_shader_source(*shader_spec);
    if (!source)
      return {};

    EffectPass pass;
    pass.id = pass_table.get<std::optional<std::string>>("id").value_or("");
    if (
      !pass.id.empty()
      && (pass.id == "source" || pass.id == "previous"
          || std::ranges::find(available_sources, pass.id)
            != available_sources.end())
    ) {
      log::error(
        "EffectInstance pass id '{}' is reserved or duplicated",
        pass.id
      );
      return {};
    }

    if (auto inputs = pass_table.get<std::optional<sol::table>>("inputs")) {
      for (auto&& [key, value] : *inputs) {
        if (!key.is<std::string>()) {
          log::error("Effect pass input names must be strings");
          return {};
        }
        auto sampler = key.as<std::string>();

        if (value.is<sol::table>()) {
          auto texture = value.as<sol::table>();
          auto id = texture.get<std::optional<uint64_t>>("id");
          auto generation =
            texture.get<std::optional<uint32_t>>("generation").value_or(1);
          auto image = id ? effect_registry().get_texture(
                              EffectTextureHandle {
                                .id = *id,
                                .generation = generation,
                              }
                            )
                          : std::shared_ptr<const EffectTexture> {};
          if (!image) {
            log::error("Effect pass references an invalid texture handle");
            return {};
          }
          pass.inputs.push_back(
            EffectPassInput {
              .name = std::move(sampler),
              .source = "texture",
              .texture = std::move(image),
            }
          );
          continue;
        }

        if (!value.is<std::string>()) {
          log::error("Effect pass inputs must map sampler names to sources");
          return {};
        }
        auto source_name = value.as<std::string>();
        if (
          std::ranges::find(available_sources, source_name)
          == available_sources.end()
        ) {
          log::error(
            "Effect pass '{}' references unavailable input '{}'",
            pass.id,
            source_name
          );
          return {};
        }
        pass.inputs.push_back(
          EffectPassInput {
            .name = std::move(sampler),
            .source = std::move(source_name),
            .texture = {},
          }
        );
      }
      std::ranges::sort(pass.inputs, {}, [](const EffectPassInput& input) {
        return input.name;
      });
    }

    pass.fragment_shader = std::move(*source);
    auto uniform_key = has_passes ? "uniforms" : "pass_uniforms";
    if (
      auto uniforms = pass_table.get<std::optional<sol::table>>(uniform_key)
    ) {
      for (auto&& [key, value] : *uniforms) {
        if (!key.is<std::string>())
          continue;
        auto uniform = effect_static_uniform(key.as<std::string>(), value);
        if (!uniform) {
          log::error("Invalid static uniform on effect pass");
          return {};
        }
        pass.uniforms.push_back(std::move(*uniform));
      }
      std::ranges::sort(pass.uniforms, {}, &EffectUniform::name);
    }
    if (!pass.id.empty())
      available_sources.push_back(pass.id);
    pipeline.passes.push_back(std::move(pass));
  }

  auto outset_value = table.get<sol::object>("max_outset");
  if (!outset_value.valid() || outset_value.get_type() == sol::type::nil)
    outset_value = table.get<sol::object>("outset");
  if (!outset_value.valid() || outset_value.get_type() == sol::type::nil)
    outset_value = table.get<sol::object>("padding");
  pipeline.max_outset = effect_outset(outset_value);

  if (auto uniforms = table.get<std::optional<sol::table>>("uniforms")) {
    for (auto&& [key, value] : *uniforms) {
      if (!key.is<std::string>())
        continue;
      std::optional<std::string> type_name;
      if (value.is<std::string>())
        type_name = value.as<std::string>();
      else if (value.is<sol::table>())
        type_name =
          value.as<sol::table>().get<std::optional<std::string>>("type");
      if (!type_name)
        continue;
      auto type = effect_uniform_type(*type_name);
      if (!type) {
        log::error("Unknown effect uniform type: {}", *type_name);
        return {};
      }
      pipeline.uniforms.push_back(
        EffectUniformDef {
          .name = key.as<std::string>(),
          .type = *type,
        }
      );
    }
  }
  std::ranges::sort(pipeline.uniforms, {}, &EffectUniformDef::name);

  auto name = pipeline.name;
  auto handle = effect_registry().define(std::move(pipeline));
  auto result = flexible::create_table();
  result.set("id", handle.id);
  result.set("generation", handle.generation);
  result.set("name", name);
  return result;
}

} // namespace ura::api::core
