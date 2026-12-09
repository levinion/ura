#include "scene/scene.hpp"

#include <algorithm>

#include "scene/events.hpp"
#include "scene/layer.hpp"
#include "view/layer_shell.hpp"
#include "view/popup.hpp"
#include "view/session_lock.hpp"
#include "view/toplevel.hpp"
#include "internal/wlr_headers.hpp"

namespace ura {

UraScene::UraScene(hierro::World& world) : world_(world) {
  this->destroy_connection = world_.registry()
                               .on_destroy<entt::entity>()
                               .connect<&UraScene::on_entity_destroy>(this);
}

UraScene::~UraScene() = default;

void UraScene::on_entity_destroy(
  entt::registry& registry,
  entt::entity entity
) {
  (void)registry;
  (void)entity;
  this->invalidate();
}

void UraScene::attach_toplevel(
  entt::entity entity,
  Rect<double> target,
  WindowTags tags,
  ZOrder z_order
) {
  auto& registry = this->world_.registry();
  if (!registry.valid(entity))
    return;

  if (z_order.order == 0)
    z_order.order = this->next_order++;

  WindowLayout layout { .target = target };
  SurfaceContent content {
    .geometry =
      Rect<int> {
        .width = static_cast<int>(target.width),
        .height = static_cast<int>(target.height),
      },
  };
  SceneNode node { .bounds = layout.resolve(content) };

  registry.emplace_or_replace<WindowLayout>(entity, layout);
  registry.emplace_or_replace<SurfaceContent>(entity, content);
  registry.emplace_or_replace<SceneNode>(entity, node);
  registry.emplace_or_replace<Visibility>(entity, Visibility {});
  registry.emplace_or_replace<ZOrder>(entity, z_order);
  registry.emplace_or_replace<Opacity>(entity, Opacity {});
  registry.emplace_or_replace<WindowTags>(entity, std::move(tags));
  registry.emplace_or_replace<WindowTransition>(entity, WindowTransition {});
  registry.emplace_or_replace<WindowAnimation>(entity, WindowAnimation {});
  registry.emplace_or_replace<ShaderEffect>(entity, ShaderEffect {});
  registry.emplace_or_replace<DirtyState>(
    entity,
    DirtyState {
      .epoch = this->current_epoch + 1,
      .flags = static_cast<uint32_t>(DirtyFlag::All),
    }
  );
  ++this->current_epoch;
  this->order_dirty = true;
  this->notify_dirty();
}

void UraScene::attach_layer_shell(
  entt::entity entity,
  Rect<double> target,
  ZOrder z_order
) {
  auto& registry = this->world_.registry();
  if (!registry.valid(entity))
    return;

  if (z_order.order == 0)
    z_order.order = this->next_order++;

  WindowLayout layout { .target = target };
  SurfaceContent content {
    .geometry =
      Rect<int> {
        .width = static_cast<int>(target.width),
        .height = static_cast<int>(target.height),
      },
  };
  SceneNode node { .bounds = layout.resolve(content) };

  registry.emplace_or_replace<WindowLayout>(entity, layout);
  registry.emplace_or_replace<SurfaceContent>(entity, content);
  registry.emplace_or_replace<SceneNode>(entity, node);
  registry.emplace_or_replace<Visibility>(entity, Visibility {});
  registry.emplace_or_replace<ZOrder>(entity, z_order);
  registry.emplace_or_replace<Opacity>(entity, Opacity {});
  registry.emplace_or_replace<WindowTransition>(entity, WindowTransition {});
  registry.emplace_or_replace<WindowAnimation>(entity, WindowAnimation {});
  registry.emplace_or_replace<ShaderEffect>(entity, ShaderEffect {});
  registry.emplace_or_replace<DirtyState>(
    entity,
    DirtyState {
      .epoch = this->current_epoch + 1,
      .flags = static_cast<uint32_t>(DirtyFlag::All),
    }
  );
  ++this->current_epoch;
  this->order_dirty = true;
  this->notify_dirty();
}

void UraScene::attach_session_lock(entt::entity entity, Rect<double> bounds) {
  auto& registry = this->world_.registry();
  if (!registry.valid(entity))
    return;

  registry.emplace_or_replace<WindowLayout>(
    entity,
    WindowLayout { .target = bounds }
  );
  registry.emplace_or_replace<SurfaceContent>(entity, SurfaceContent {});
  registry.emplace_or_replace<SceneNode>(
    entity,
    SceneNode { .bounds = bounds }
  );
  registry.emplace_or_replace<Visibility>(entity, Visibility {});
  registry.emplace_or_replace<ZOrder>(
    entity,
    ZOrder { UraSceneLayer::LockScreen, this->next_order++ }
  );
  registry.emplace_or_replace<Opacity>(entity, Opacity {});
  registry.emplace_or_replace<DirtyState>(
    entity,
    DirtyState {
      .epoch = this->current_epoch + 1,
      .flags = static_cast<uint32_t>(DirtyFlag::All),
    }
  );
  ++this->current_epoch;
  this->order_dirty = true;
  this->notify_dirty();
}

void UraScene::set_layout_target(
  entt::entity entity,
  const Rect<double>& target
) {
  auto* current = this->try_get<WindowLayout>(entity);
  if (!current || current->target == target)
    return;
  current->target = target;
  this->touch(entity, DirtyFlag::Layout);
}

void UraScene::set_surface_content(
  entt::entity entity,
  const SurfaceContent& content
) {
  auto* current = this->try_get<SurfaceContent>(entity);
  if (!current || *current == content)
    return;
  *current = content;
  this->touch(entity, DirtyFlag::Content);
}

void UraScene::set_node_bounds(
  entt::entity entity,
  const Rect<double>& bounds
) {
  auto* current = this->try_get<SceneNode>(entity);
  if (!current || current->bounds == bounds)
    return;
  auto previous = rotated_bounds(current->bounds, current->rotation);
  current->bounds = bounds;
  auto next = rotated_bounds(bounds, current->rotation);
  this->touch(entity, DirtyFlag::Visual, false);
  this->notify_visual_dirty(entity, previous, next);
}

void UraScene::set_node_rotation(entt::entity entity, float radians) {
  auto* current = this->try_get<SceneNode>(entity);
  if (!current || current->rotation == radians)
    return;
  auto previous = rotated_bounds(current->bounds, current->rotation);
  current->rotation = radians;
  auto next = rotated_bounds(current->bounds, current->rotation);
  this->touch(entity, DirtyFlag::Visual, false);
  this->notify_visual_dirty(entity, previous, next);
}

void UraScene::sync_scene_node(entt::entity entity) {
  auto* layout = this->try_get<WindowLayout>(entity);
  auto* content = this->try_get<SurfaceContent>(entity);
  if (!layout || !content)
    return;
  this->set_node_bounds(entity, layout->resolve(*content));
}

Rect<double> UraScene::window_bounds(entt::entity entity) const {
  auto* layout = this->try_get<WindowLayout>(entity);
  auto* content = this->try_get<SurfaceContent>(entity);
  if (!layout || !content)
    return {};
  return layout->resolve(*content);
}

Rect<double> UraScene::node_bounds(entt::entity entity) const {
  auto* node = this->try_get<SceneNode>(entity);
  return node ? node->bounds : Rect<double> {};
}

WindowTransition& UraScene::ensure_window_transition(entt::entity entity) {
  if (auto* transition = this->try_get<WindowTransition>(entity))
    return *transition;
  return this->world_.registry().emplace<WindowTransition>(entity);
}

WindowAnimation& UraScene::ensure_window_animation(entt::entity entity) {
  if (auto* animation = this->try_get<WindowAnimation>(entity))
    return *animation;
  return this->world_.registry().emplace<WindowAnimation>(entity);
}

EffectUniformAnimation&
UraScene::ensure_effect_uniform_animation(entt::entity entity) {
  if (auto* animation = this->try_get<EffectUniformAnimation>(entity))
    return *animation;
  return this->world_.registry().emplace<EffectUniformAnimation>(entity);
}

void UraScene::set_layer(entt::entity entity, int layer) {
  auto* current = this->try_get<ZOrder>(entity);
  if (!current || current->layer == layer)
    return;
  current->layer = layer;
  this->order_dirty = true;
  this->touch(entity, DirtyFlag::ZOrder);
}

void UraScene::set_visible(entt::entity entity, bool visible) {
  auto* current = this->try_get<Visibility>(entity);
  if (!current || current->visible == visible)
    return;
  current->visible = visible;
  this->touch(entity, DirtyFlag::Visibility);
}

void UraScene::set_opacity(entt::entity entity, float opacity) {
  auto* current = this->try_get<Opacity>(entity);
  if (!current)
    return;
  auto next = std::clamp(opacity, 0.f, 1.f);
  if (current->value == next)
    return;
  auto* node = this->try_get<SceneNode>(entity);
  auto bounds = node ? node->bounds : Rect<double> {};
  current->value = next;
  if (!node) {
    this->touch(entity, DirtyFlag::Opacity);
    return;
  }
  // Opacity only affects the node's own rectangle. Treat it like a visual
  // change so animation ticks damage the relevant outputs instead of all
  // outputs.
  this->touch(entity, DirtyFlag::Opacity, false);
  this->notify_visual_dirty(entity, bounds, bounds);
}

void UraScene::set_effect(entt::entity entity, const EffectInstance& effect) {
  auto* current = this->try_get<ShaderEffect>(entity);
  if (!current)
    return;
  if (current->effect == effect)
    return;
  auto* node = this->try_get<SceneNode>(entity);
  auto bounds = node ? node->bounds : Rect<double> {};
  auto expand = [&](const PaintOutset& outset) {
    return Rect<double> {
      .x = bounds.x - outset.left,
      .y = bounds.y - outset.top,
      .width = bounds.width + outset.left + outset.right,
      .height = bounds.height + outset.top + outset.bottom,
    };
  };
  auto previous_bounds = expand(current->effect.outset);
  current->effect = effect;
  auto current_bounds = expand(effect.outset);
  this->touch(entity, DirtyFlag::Effect, false);
  if (node)
    this->notify_visual_dirty(entity, previous_bounds, current_bounds);
  else
    this->notify_dirty();
}

void UraScene::set_tags(entt::entity entity, WindowTags&& tags) {
  auto* current = this->try_get<WindowTags>(entity);
  if (!current)
    return;
  *current = std::move(tags);
  this->touch(entity, DirtyFlag::Tags);
}

void UraScene::raise(entt::entity entity) {
  auto* current = this->try_get<ZOrder>(entity);
  if (!current)
    return;
  current->order = this->next_order++;
  this->order_dirty = true;
  this->touch(entity, DirtyFlag::ZOrder);
}

void UraScene::mark_dirty(entt::entity entity, DirtyFlag flag) {
  this->touch(entity, flag);
}

const std::vector<entt::entity>& UraScene::ordered_entities() const {
  if (!this->order_dirty)
    return this->cached_order;

  auto& registry = this->world_.registry();
  auto& order = this->cached_order;
  order.clear();
  auto view = registry.view<
    WindowLayout,
    SurfaceContent,
    SceneNode,
    Visibility,
    ZOrder,
    Opacity>();
  order.reserve(order.size() + view.size_hint());
  for (auto entity : view) order.push_back(entity);

  std::sort(
    order.begin(),
    order.end(),
    [&](entt::entity lhs, entt::entity rhs) {
      auto& left = registry.get<ZOrder>(lhs);
      auto& right = registry.get<ZOrder>(rhs);
      if (left.layer != right.layer)
        return left.layer < right.layer;
      if (left.order != right.order)
        return left.order < right.order;
      return UraEntityRegistry::to_id(lhs) < UraEntityRegistry::to_id(rhs);
    }
  );
  this->order_dirty = false;
  return order;
}

SceneRole UraScene::role_of(entt::entity entity) const {
  auto& registry = this->world_.registry();
  if (registry.all_of<Toplevel>(entity))
    return SceneRole::Toplevel;
  if (registry.all_of<LayerShell>(entity))
    return SceneRole::LayerShell;
  if (registry.all_of<Popup>(entity))
    return SceneRole::Popup;
  if (registry.all_of<SessionLockSurface>(entity))
    return SceneRole::SessionLock;
  return SceneRole::Primitive;
}

std::optional<uint64_t> UraScene::topmost_at(int x, int y) const {
  auto& registry = this->world_.registry();
  auto& order = this->ordered_entities();
  for (auto entity = order.rbegin(); entity != order.rend(); ++entity) {
    auto* visibility = registry.try_get<Visibility>(*entity);
    auto* node = registry.try_get<SceneNode>(*entity);
    if (!visibility || !node || !visibility->visible || visibility->occluded)
      continue;

    auto& bounds = node->bounds;
    auto px = static_cast<double>(x);
    auto py = static_cast<double>(y);
    if (node->rotation != 0.f) {
      auto cx = bounds.x + bounds.width / 2.0;
      auto cy = bounds.y + bounds.height / 2.0;
      auto c = std::cos(node->rotation);
      auto s = std::sin(node->rotation);
      auto dx = px - cx;
      auto dy = py - cy;
      px = cx + dx * c + dy * s;
      py = cy - dx * s + dy * c;
    }
    auto right = bounds.x + bounds.width;
    auto bottom = bounds.y + bounds.height;
    if (px >= bounds.x && px < right && py >= bounds.y && py < bottom)
      return UraEntityRegistry::to_id(*entity);
  }
  return {};
}

void UraScene::touch(entt::entity entity, DirtyFlag flag, bool notify) {
  auto& registry = this->world_.registry();
  if (!registry.valid(entity))
    return;

  auto* dirty = registry.try_get<DirtyState>(entity);
  if (!dirty) {
    dirty = &registry.emplace<DirtyState>(entity);
  }
  dirty->epoch = this->current_epoch + 1;
  dirty->flags |= static_cast<uint32_t>(flag);
  ++this->current_epoch;
  if (notify)
    this->notify_dirty();
}

void UraScene::destroy(entt::entity entity) {
  this->order_dirty = true;
  this->world_.registry().destroy(entity);
}

void UraScene::invalidate() {
  // Structural changes (entity destruction, explicit invalidation) must move
  // the snapshot version even though no component was touched.
  ++this->current_epoch;
  this->order_dirty = true;
  this->notify_dirty();
}

void UraScene::notify_dirty() {
  this->world_.trigger(SceneDirtyEvent {});
}

void UraScene::notify_visual_dirty(
  entt::entity entity,
  const Rect<double>& previous,
  const Rect<double>& current
) {
  this->world_.trigger(
    entity,
    VisualBoundsChangedEvent {
      .entity = entity,
      .previous = previous,
      .current = current,
    }
  );
}

entt::registry& UraScene::raw() {
  return this->world_.registry();
}

const entt::registry& UraScene::raw() const {
  return this->world_.registry();
}

hierro::World& UraScene::world() {
  return this->world_;
}

const hierro::World& UraScene::world() const {
  return this->world_;
}

} // namespace ura
