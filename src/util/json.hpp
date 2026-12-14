#pragma once

#include <string>
#include <string_view>
#include <glaze/json/generic_fwd.hpp>

namespace ura::util {

using generic = glz::generic;

bool parse_generic_json(std::string_view input, generic& value);
std::string stringify_generic_json(const generic& value);
std::string stringify_generic_json_pretty(const generic& value);
const generic* object_member(const generic& value, std::string_view key);

} // namespace ura::util
