#pragma once

#include <string>
#include <vector>
#include <quickjs.h>
#include <hierro/core/status.hpp>
#include "script/engine.hpp"

namespace ura::script {

// Module resolution host for QuickJS. The engine passes a pointer to this
// struct as the module-loader opaque value so resolution can read the current
// options without exposing ScriptEngine::Impl.
struct ModuleHost {
  const ScriptOptions* options = nullptr;
};

char* normalize_module(
  JSContext* ctx,
  const char* base_name,
  const char* module_name,
  void* opaque
);

JSModuleDef*
load_module(JSContext* ctx, const char* module_name, void* opaque);

// Compile every path and resolve its import graph in a throwaway realm.
// No module code runs, so a broken file leaves the live realm untouched.
hierro::Status validate_module_files(
  const std::vector<std::string>& paths,
  const ScriptOptions& options
);

} // namespace ura::script
