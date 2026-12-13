#pragma once

#include <string>
#include <string_view>
#include <glaze/json/generic_fwd.hpp>

namespace ura::util {

using json = glz::generic_u64;
using generic = glz::generic;

bool parse_json(std::string_view input, json& value);
bool parse_generic_json(std::string_view input, generic& value);
std::string stringify_json(const json& value);
std::string stringify_generic_json(const generic& value);
std::string stringify_generic_json_pretty(const generic& value);

} // namespace ura::util
