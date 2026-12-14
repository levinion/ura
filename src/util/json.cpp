#include "util/json.hpp"
#include <glaze/json/generic.hpp>

namespace ura::util {

namespace {
  struct strict_json_opts: glz::opts {
    bool validate_trailing_whitespace = true;
  };

  struct pretty_json_opts: glz::opts {
    bool prettify = true;
    std::size_t indentation_width = 2;
  };
} // namespace

bool parse_generic_json(std::string_view input, generic& value) {
  return !glz::read<strict_json_opts {}>(value, input);
}

std::string stringify_generic_json(const generic& value) {
  std::string result;
  if (glz::write_json(value, result))
    return {};
  return result;
}

std::string stringify_generic_json_pretty(const generic& value) {
  std::string result;
  if (glz::write<pretty_json_opts {}>(value, result))
    return {};
  return result;
}

const generic* object_member(const generic& value, std::string_view key) {
  const auto* object = value.get_if<generic::object_t>();
  if (!object)
    return nullptr;
  auto it = object->find(key);
  return it == object->end() ? nullptr : &it->second;
}

} // namespace ura::util
