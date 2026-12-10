#pragma once

#include <cstddef>
#include <string_view>

namespace ura::script {

inline constexpr char runtime_js_data[] = {
#embed URA_RUNTIME_JS_FILE
  ,
  '\0'
};

inline constexpr char animations_js_data[] = {
#embed URA_ANIMATIONS_JS_FILE
  ,
  '\0'
};

inline constexpr char layouts_js_data[] = {
#embed URA_LAYOUTS_JS_FILE
  ,
  '\0'
};

inline constexpr char ura_dts_data[] = {
#embed URA_URA_DTS_FILE
  ,
  '\0'
};

inline std::string_view builtin_runtime_js() {
  return std::string_view(runtime_js_data, sizeof(runtime_js_data) - 1);
}

inline std::string_view builtin_animations_js() {
  return std::string_view(animations_js_data, sizeof(animations_js_data) - 1);
}

inline std::string_view builtin_layouts_js() {
  return std::string_view(layouts_js_data, sizeof(layouts_js_data) - 1);
}

inline std::string_view builtin_ura_dts() {
  return std::string_view(ura_dts_data, sizeof(ura_dts_data) - 1);
}

} // namespace ura::script

namespace ura {

inline std::string_view builtin_runtime_js() {
  return script::builtin_runtime_js();
}

inline std::string_view builtin_animations_js() {
  return script::builtin_animations_js();
}

inline std::string_view builtin_layouts_js() {
  return script::builtin_layouts_js();
}

inline std::string_view builtin_ura_dts() {
  return script::builtin_ura_dts();
}

} // namespace ura
