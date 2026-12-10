#pragma once

#include <string_view>

namespace ura::cli {

inline constexpr char init_js_data[] = {
#embed URA_INIT_JS_FILE
  ,
  '\0'
};

inline std::string_view init_js() {
  return std::string_view(init_js_data, sizeof(init_js_data) - 1);
}

} // namespace ura::cli
