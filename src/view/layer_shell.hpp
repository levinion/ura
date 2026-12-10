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
  hierro::World* world = nullptr;
  wlr::SignalGroup listeners;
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

} // namespace layer_shell

class LayerShellView: public EntityView {
public:
  using EntityView::EntityView;

  static std::vector<entt::entity> all(Context& world) {
    std::vector<entt::entity> result;
    for (auto entity : world.registry().view<LayerShell>())
      result.push_back(entity);
    return result;
  }

  static int z_index(LayerShellLayer type) {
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

  static LayerShellView
  spawn(hierro::World& world, wlr_layer_surface_v1* surface) {
    return LayerShellView(world, layer_shell::spawn(world, surface));
  }

  static LayerShellView
  from_surface(hierro::World& world, wlr_surface* surface) {
    return LayerShellView(world, layer_shell::from_surface(world, surface));
  }

  static LayerShellView from_id(Context& world, uint64_t id) {
    return LayerShellView(world, layer_shell::from_id(world, id));
  }

  void focus() const {
    layer_shell::focus(this->world(), this->entity());
  }

  void unfocus() const {
    layer_shell::unfocus(this->world(), this->entity());
  }

  void map() const {
    layer_shell::map(this->world(), this->entity());
  }

  void unmap() const {
    layer_shell::unmap(this->world(), this->entity());
  }

  void commit() const {
    layer_shell::commit(this->world(), this->entity());
  }

  void configure(wlr_box* full_area, wlr_box* usable_area) const {
    layer_shell::configure(
      this->world(),
      this->entity(),
      full_area,
      usable_area
    );
  }

  void refresh_visibility(bool output_enabled) const {
    layer_shell::refresh_visibility(
      this->world(),
      this->entity(),
      output_enabled
    );
  }

  void destroy() const {
    layer_shell::destroy(this->world(), this->entity());
  }
};
} // namespace ura
