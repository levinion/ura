#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <entt/entt.hpp>
#include <hierro/core/world.hpp>
#include "util/rect.hpp"
#include "scene/components.hpp"
#include "core/wlr_fwd.hpp"
#include "core/entity.hpp"
#include "core/wlr.hpp"

namespace ura {

struct LayerShellProtocolState;

struct LayerShell {
  wlr::SignalGroup listeners {};
  wlr_layer_surface_v1* surface = nullptr;
  std::string output_name;
  entt::entity output = entt::null;
  LayerShellLayer layer = LayerShellLayer::Top;
  uint64_t lru = 0;
};

namespace layer_shell {

  entt::entity spawn(hierro::World& world, wlr_layer_surface_v1* surface);
  entt::entity from_surface(hierro::World& world, wlr_surface* surface);
  entt::entity from_id(hierro::World& world, uint64_t id);
  entt::entity
  from_layer_surface(hierro::World& world, wlr_layer_surface_v1* surface);
  void focus(hierro::World& world, entt::entity entity);
  void unfocus(hierro::World& world, entt::entity entity);
  void map(hierro::World& world, entt::entity entity);
  void unmap(hierro::World& world, entt::entity entity);
  void commit(hierro::World& world, entt::entity entity);
  void configure(
    hierro::World& world,
    entt::entity entity,
    wlr_box* full_area,
    wlr_box* usable_area
  );
  void refresh_visibility(
    hierro::World& world,
    entt::entity entity,
    bool output_enabled
  );
  void set_scene_layer(hierro::World& world, entt::entity entity, int z);
  void destroy(hierro::World& world, entt::entity entity);
  void install_protocols(hierro::World& world, LayerShellProtocolState& state);
  uint64_t id(hierro::World& world, entt::entity entity);
  bool focusable(hierro::World& world, entt::entity entity);
  std::vector<entt::entity> all(hierro::World& world);

  inline int z_index(LayerShellLayer type) {
    switch (type) {
      case LayerShellLayer::Background:
        return SceneLayer::Background;
      case LayerShellLayer::Bottom:
        return SceneLayer::Bottom;
      case LayerShellLayer::Overlay:
        return SceneLayer::Overlay;
      case LayerShellLayer::Top:
        return SceneLayer::Top;
    }
    return SceneLayer::Normal;
  }

} // namespace layer_shell

} // namespace ura
