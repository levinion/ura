#pragma once

#include "core/entity.hpp"
#include "core/world_context.hpp"
#include "wlr_fwd.hpp"

namespace ura {

struct Tablet {
  entt::entity entity = entt::null;
  wlr_tablet* handle = nullptr;
  wlr_tablet_v2_tablet* tablet_v2 = nullptr;
  bool virt = false;

  void init(wlr_input_device* device);
};

namespace tablet {
  void
  init(hierro::World& world, entt::entity entity, wlr_input_device* device);
} // namespace tablet

} // namespace ura
