#pragma once

#include <optional>
#include <string>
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
  bool virt = false;

  void init(wlr_input_device* device);
  void apply_config();
  std::optional<std::string> name();
  libinput_device* device();
};

namespace pointer {
  void
  init(hierro::World& world, entt::entity entity, wlr_input_device* device);
  void apply_config(hierro::World& world, entt::entity entity);
  std::optional<std::string> name(hierro::World& world, entt::entity entity);
  void install_protocols(hierro::World& world, InputProtocolsState& state);
  void sync_constraint(hierro::World& world);
} // namespace pointer

} // namespace ura
