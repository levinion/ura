#pragma once

#include <optional>
#include <string>

struct libinput_device;

#include "core/entity.hpp"
#include "core/entity.hpp"
#include "core/wlr_fwd.hpp"
#include "core/wlr.hpp"

namespace ura {

struct Pointer {
  hierro::World* world = nullptr;
  wlr::SignalGroup listeners;
  entt::entity entity = entt::null;
  wlr_pointer* handle = nullptr;
  bool virt = false;

  void init(wlr_input_device* device);
  std::optional<std::string> name();
  libinput_device* device();
};

namespace pointer {
  void
  init(hierro::World& world, entt::entity entity, wlr_input_device* device);
  std::optional<std::string> name(hierro::World& world, entt::entity entity);
} // namespace pointer

} // namespace ura
