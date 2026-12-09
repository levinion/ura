#pragma once

#include <string>
#include <string_view>
#include <unordered_map>

#include <hierro/core/world.hpp>

#include "core/world_context.hpp"
#include "view/output.hpp"

namespace ura {

// Temporary bridge until outputs become ECS components in Phase B. It owns the
// live output map and persisted output contexts, but no scene/frame state.
class OutputRegistry {
public:
  explicit OutputRegistry(hierro::World& world);

  std::unordered_map<std::string, UraOutput*> outputs;
  std::unordered_map<std::string, UraOutputContext> output_contexts;

  void add(UraOutput* output);
  void remove(UraOutput* output);
  UraOutput* current_output();
  UraOutput* get_output_by_name(std::string_view name);
  void wake_outputs();

private:
  hierro::World* world;
};

inline OutputRegistry& output_registry() {
  return resource<OutputRegistry>();
}

} // namespace ura
