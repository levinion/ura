#pragma once

#include <memory>

#include "core/world_context.hpp"
#include "view/view.hpp"

namespace ura {

struct SceneState {
  std::unique_ptr<UraView> view;
};

inline SceneState& scene_state() {
  return resource<SceneState>();
}

} // namespace ura
