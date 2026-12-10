#pragma once

#include "core/entity.hpp"
#include "core/entity.hpp"
#include "core/wlr_fwd.hpp"
#include "core/wlr.hpp"

namespace ura {

struct Tablet {
  hierro::World* world = nullptr;
  wlr::SignalGroup listeners;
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
