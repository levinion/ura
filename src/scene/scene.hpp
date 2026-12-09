#pragma once

#include <cstdint>
#include <optional>
#include <vector>

#include "core/entity.hpp"
#include "scene/components.hpp"

namespace ura {

enum class SceneRole {
  Toplevel,
  LayerShell,
  Popup,
  SessionLock,
  Primitive,
};

class UraScene {
public:
  explicit UraScene(hierro::World& world);
  ~UraScene();

  void attach_toplevel(
    entt::entity entity,
    Rect<double> target,
    WindowTags tags,
    ZOrder z_order
  );

  void
  attach_layer_shell(entt::entity entity, Rect<double> target, ZOrder z_order);
  void attach_session_lock(entt::entity entity, Rect<double> bounds);

  void set_layout_target(entt::entity entity, const Rect<double>& target);
  void set_surface_content(entt::entity entity, const SurfaceContent& content);
  void set_node_bounds(entt::entity entity, const Rect<double>& bounds);
  void set_node_rotation(entt::entity entity, float radians);
  // Reset SceneNode.bounds to the resting rectangle derived from WindowLayout
  // and SurfaceContent. Use this for layer shells and snap-to-target cases.
  void sync_scene_node(entt::entity entity);
  Rect<double> window_bounds(entt::entity entity) const;
  Rect<double> node_bounds(entt::entity entity) const;
  WindowTransition& ensure_window_transition(entt::entity entity);
  WindowAnimation& ensure_window_animation(entt::entity entity);
  EffectUniformAnimation& ensure_effect_uniform_animation(entt::entity entity);
  void set_layer(entt::entity entity, int layer);
  void set_visible(entt::entity entity, bool visible);
  void set_opacity(entt::entity entity, float opacity);
  void set_effect(entt::entity entity, const EffectInstance& effect);
  void set_tags(entt::entity entity, WindowTags&& tags);
  void raise(entt::entity entity);

  void mark_dirty(entt::entity entity, DirtyFlag flag);

  template<typename T>
  T& get(entt::entity entity) {
    return this->world_.registry().get<T>(entity);
  }

  template<typename T>
  const T& get(entt::entity entity) const {
    return this->world_.registry().get<T>(entity);
  }

  template<typename T>
  T* try_get(entt::entity entity) {
    return this->world_.registry().try_get<T>(entity);
  }

  template<typename T>
  const T* try_get(entt::entity entity) const {
    return this->world_.registry().try_get<T>(entity);
  }

  // Entities that make up the composited scene, ordered by
  // (ZOrder::layer, ZOrder::order, entity id). The list is rebuilt lazily and
  // keeps its capacity across rebuilds; animation-only component changes do
  // not invalidate it.
  const std::vector<entt::entity>& ordered_entities() const;
  SceneRole role_of(entt::entity entity) const;
  void invalidate();
  void destroy(entt::entity entity);
  entt::registry& raw();
  const entt::registry& raw() const;
  hierro::World& world();
  const hierro::World& world() const;

  std::optional<uint64_t> topmost_at(int x, int y) const;

  uint64_t epoch() const {
    return this->current_epoch;
  }

private:
  hierro::World& world_;
  uint64_t current_epoch = 1;
  uint64_t next_order = 1;
  mutable std::vector<entt::entity> cached_order;
  mutable bool order_dirty = true;
  entt::connection destroy_connection;

  void on_entity_destroy(entt::registry& registry, entt::entity entity);
  void touch(entt::entity entity, DirtyFlag flag, bool notify = true);
  void notify_dirty();
  void notify_visual_dirty(
    entt::entity entity,
    const Rect<double>& previous,
    const Rect<double>& current
  );
};

inline UraScene& scene_resource() {
  return resource<UraScene>();
}

} // namespace ura
