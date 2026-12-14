#pragma once

#include "core/entity.hpp"
#include "core/wlr_fwd.hpp"
#include "core/wlr.hpp"

struct libinput_device;

namespace ura {

struct InputProtocolsState;

struct Pointer {
  hierro::World* world = nullptr;
  wlr::SignalGroup listeners;
  entt::entity entity = entt::null;
  wlr_pointer* handle = nullptr;

  void init(wlr_input_device* device);
  void apply_config();
  libinput_device* device();
};

namespace pointer {
  void apply_config(hierro::World& world, entt::entity entity);
  void install_protocols(hierro::World& world, InputProtocolsState& state);
  void sync_constraint(
    hierro::World& world,
    wlr_pointer_constraint_v1* ignoring = nullptr
  );
} // namespace pointer

} // namespace ura
