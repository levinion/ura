#include "script/engine_modules.hpp"

#include <filesystem>
#include <string>
#include <utility>
#include <quickjs.h>
#include "script/js_value.hpp"
#include "script/module_loader.hpp"
#include "script/runtime.hpp"

namespace ura::script {

namespace {

// Single-definition embeds for the internal layout/animation modules.
// Keeping these out of runtime.hpp avoids weak-symbol copies in other
// translation units shadowing the fresh embed at link time.
inline constexpr char layout_js_data[] = {
#embed URA_LAYOUT_JS_FILE
  ,
  '\0'
};

inline constexpr char animation_js_data[] = {
#embed URA_ANIMATION_JS_FILE
  ,
  '\0'
};

std::string_view builtin_layout_js() {
  return std::string_view(layout_js_data, sizeof(layout_js_data) - 1);
}

std::string_view builtin_animation_js() {
  return std::string_view(animation_js_data, sizeof(animation_js_data) - 1);
}

} // namespace

char* normalize_module(
  JSContext* ctx,
  const char* base_name,
  const char* module_name,
  void* opaque
) {
  auto* host = static_cast<ModuleHost*>(opaque);
  std::string name = module_name ? module_name : "";
  if (name == "ura" || name.starts_with("ura/internal/"))
    return js_strdup(ctx, name.c_str());

  std::string resolved;
  if (!name.empty() && (name[0] == '.' || name[0] == '/')) {
    std::filesystem::path base = base_name ? base_name : "";
    std::filesystem::path path = name[0] == '/'
      ? std::filesystem::path(name)
      : (base.has_parent_path() ? base.parent_path()
                                : std::filesystem::path("."))
        / name;
    if (path.extension().empty())
      path += ".js";
    resolved = normalize_path(path);
  } else {
    resolved = resolve_package(
      name,
      host->options->config_dir,
      host->options->packages_dir,
      host->options->package_dirs
    );
    if (resolved.empty()) {
      std::error_code ec;
      auto path = std::filesystem::path(name);
      if (path.extension().empty())
        path += ".js";
      if (std::filesystem::exists(path, ec))
        resolved = normalize_path(path);
    }
  }
  if (resolved.empty())
    return js_strdup(ctx, name.c_str());
  return js_strdup(ctx, resolved.c_str());
}

JSModuleDef*
load_module(JSContext* ctx, const char* module_name, void* opaque) {
  (void)opaque;
  std::string name = module_name ? module_name : "";
  std::string source;
  std::string filename = name;
  if (name == "ura") {
    source = std::string(builtin_runtime_js());
    filename = "ura";
  } else if (name == "ura/internal/layout") {
    source = std::string(builtin_layout_js());
    filename = name;
  } else if (name == "ura/internal/animation") {
    source = std::string(builtin_animation_js());
    filename = name;
  } else if (!read_file(name, source)) {
    JS_ThrowReferenceError(ctx, "could not load module '%s'", name.c_str());
    return nullptr;
  }
  auto value = JS_Eval(
    ctx,
    source.data(),
    source.size(),
    filename.c_str(),
    JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY
  );
  if (JS_IsException(value))
    return nullptr;
  auto* module = static_cast<JSModuleDef*>(JS_VALUE_GET_PTR(value));
  JS_FreeValue(ctx, value);
  return module;
}

} // namespace ura::script
