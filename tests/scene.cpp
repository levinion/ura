#include "core/entity.hpp"
#include "scene/components.hpp"
#include "scene/scene.hpp"
#include "view/layer_shell.hpp"
#include "view/output.hpp"
#include "view/popup.hpp"
#include "view/session_lock.hpp"
#include "view/toplevel.hpp"

#include <array>
#include <iostream>
#include <string_view>
#include <vector>
#include <hierro/core/world.hpp>

#include "core/wlr_headers.hpp"

namespace {

ura::Tag tag(std::string_view value) {
  return *ura::Tag::parse_or_default(value);
}

bool test_snapshot_order() {
  hierro::World world;
  ura::Scene scene(world);

  auto first = ura::spawn_entity(world);
  world.registry().emplace<ura::Toplevel>(first);
  auto second = ura::spawn_entity(world);
  world.registry().emplace<ura::Toplevel>(second);

  scene.attach_toplevel(
    first,
    ura::Rect<double> { .x = 0, .y = 0, .width = 100, .height = 100 },
    ura::WindowTags { { tag("1") } },
    ura::ZOrder { ura::SceneLayer::Normal, 0 }
  );
  scene.attach_toplevel(
    second,
    ura::Rect<double> { .x = 10, .y = 10, .width = 50, .height = 50 },
    ura::WindowTags { { tag("1") } },
    ura::ZOrder { ura::SceneLayer::Floating, 0 }
  );
  scene.set_visible(first, true);
  scene.set_visible(second, true);

  auto& order = scene.ordered_entities();
  if (order.size() != 2)
    return false;
  if (order[0] != first || order[1] != second)
    return false;
  if (scene.role_of(order[0]) != ura::SceneRole::Toplevel)
    return false;

  // The floating window is above the normal window and wins the rectangle
  // query where they overlap.
  auto overlapping = scene.topmost_at(20, 20);
  auto normal_only = scene.topmost_at(90, 90);
  return overlapping && *overlapping == ura::to_id(second) && normal_only
    && *normal_only == ura::to_id(first);
}

bool test_epoch_and_stale_handle() {
  hierro::World world;
  ura::Scene scene(world);
  auto entity = ura::spawn_entity(world);
  world.registry().emplace<ura::Toplevel>(entity);

  scene.attach_toplevel(
    entity,
    ura::Rect<double> { .width = 320, .height = 200 },
    ura::WindowTags {},
    ura::ZOrder { ura::SceneLayer::Normal, 0 }
  );
  scene.set_visible(entity, true);
  scene.set_layout_target(
    entity,
    ura::Rect<double> { .width = 400, .height = 300 }
  );

  auto& order = scene.ordered_entities();
  auto updated = order.size() == 1 && order[0] == entity
    && scene.get<ura::WindowLayout>(entity).target.width == 400
    && scene.get<ura::Visibility>(entity).visible;

  scene.destroy(entity);
  return updated && scene.ordered_entities().empty() && !scene.topmost_at(0, 0);
}

bool test_layer_shell_order() {
  hierro::World world;
  ura::Scene scene(world);

  auto toplevel = ura::spawn_entity(world);
  auto layer_shell = ura::spawn_entity(world);
  world.registry().emplace<ura::Toplevel>(toplevel);
  world.registry().emplace<ura::LayerShell>(layer_shell);

  scene.attach_toplevel(
    toplevel,
    ura::Rect<double> { .x = 0, .y = 0, .width = 100, .height = 100 },
    ura::WindowTags { { tag("1") } },
    ura::ZOrder { ura::SceneLayer::Normal, 0 }
  );
  scene.attach_layer_shell(
    layer_shell,
    ura::Rect<double> { .x = 0, .y = 0, .width = 100, .height = 50 },
    ura::ZOrder { ura::SceneLayer::Top, 0 }
  );
  scene.set_visible(toplevel, true);
  scene.set_visible(layer_shell, true);

  auto& order = scene.ordered_entities();
  if (order.size() != 2)
    return false;
  if (scene.role_of(order[0]) != ura::SceneRole::Toplevel)
    return false;
  if (scene.role_of(order[1]) != ura::SceneRole::LayerShell)
    return false;

  auto layer_hit = scene.topmost_at(25, 25);
  auto toplevel_hit = scene.topmost_at(25, 75);
  return layer_hit && *layer_hit == ura::to_id(layer_shell) && toplevel_hit
    && *toplevel_hit == ura::to_id(toplevel);
}

bool test_layout_order() {
  hierro::World world;
  ura::Scene scene(world);
  std::array<entt::entity, 3> entities {
    ura::spawn_entity(world),
    ura::spawn_entity(world),
    ura::spawn_entity(world),
  };
  for (auto entity : entities)
    world.registry().emplace<ura::Toplevel>(entity);
  for (auto entity : entities)
    scene.attach_toplevel(
      entity,
      ura::Rect<double> { .width = 100, .height = 100 },
      ura::WindowTags { { tag("1") } },
      ura::ZOrder { ura::SceneLayer::Normal, 0 }
    );
  // Re-attaching an existing toplevel must not duplicate or reorder it.
  scene.attach_toplevel(
    entities[1],
    ura::Rect<double> { .width = 100, .height = 100 },
    ura::WindowTags { { tag("1") } },
    ura::ZOrder { ura::SceneLayer::Normal, 0 }
  );
  if (scene.layout_order() != std::vector<entt::entity> {
        entities[0], entities[1], entities[2] }) {
    return false;
  }
  // Temporary floating/fullscreen/tag state keeps the slot.
  scene.set_layer(entities[1], ura::SceneLayer::Floating);
  scene.set_tags(entities[1], ura::WindowTags { { tag("2") } });
  scene.set_layer(entities[1], ura::SceneLayer::Normal);
  if (scene.layout_order() != std::vector<entt::entity> {
        entities[0], entities[1], entities[2] }) {
    return false;
  }
  if (!scene.swap_layout_order(entities[0], entities[2]))
    return false;
  if (scene.swap_layout_order(entities[0], entities[0]))
    return false;
  auto missing = ura::spawn_entity(world);
  if (scene.swap_layout_order(entities[0], missing))
    return false;
  if (scene.layout_order() != std::vector<entt::entity> {
        entities[2], entities[1], entities[0] }) {
    return false;
  }
  if (!scene.move_layout_before(entities[0], entities[2]))
    return false;
  if (scene.layout_order() != std::vector<entt::entity> {
        entities[0], entities[2], entities[1] }) {
    return false;
  }
  if (scene.move_layout_before(entities[0], missing))
    return false;
  scene.destroy(entities[2]);
  return scene.layout_order()
    == std::vector<entt::entity> { entities[0], entities[1] };
}

bool test_snapshot_cache() {
  hierro::World world;
  ura::Scene scene(world);
  auto first = ura::spawn_entity(world);
  world.registry().emplace<ura::Toplevel>(first);
  auto second = ura::spawn_entity(world);
  world.registry().emplace<ura::Toplevel>(second);

  scene.attach_toplevel(
    first,
    ura::Rect<double> { .x = 0, .y = 0, .width = 100, .height = 100 },
    ura::WindowTags { { tag("1") } },
    ura::ZOrder { ura::SceneLayer::Normal, 0 }
  );
  scene.attach_toplevel(
    second,
    ura::Rect<double> { .x = 10, .y = 10, .width = 50, .height = 50 },
    ura::WindowTags { { tag("1") } },
    ura::ZOrder { ura::SceneLayer::Normal, 0 }
  );
  scene.set_visible(first, true);
  scene.set_visible(second, true);

  auto& cached = scene.ordered_entities();
  if (cached.size() != 2 || cached[0] != first || cached[1] != second)
    return false;

  // Animation hot paths must keep the cached order list: they neither change
  // the sort keys nor invalidate the cache.
  scene.set_node_bounds(
    first,
    ura::Rect<double> { .x = 20, .y = 30, .width = 100, .height = 100 }
  );
  scene.set_node_rotation(first, 0.25f);
  scene.set_opacity(first, 0.5f);
  if (&scene.ordered_entities() != &cached)
    return false;
  if (cached[0] != first || cached[1] != second)
    return false;

  // Mutating ZOrder behind the scene's back only becomes visible after an
  // explicit reorder. The stale list proves the hot paths above did not
  // re-sort the cache.
  scene.get<ura::ZOrder>(second).order = 0;
  if (scene.ordered_entities()[0] != first)
    return false;

  // raise() is a ZOrder change and must rebuild the cache.
  scene.raise(first);
  auto& reordered = scene.ordered_entities();
  if (reordered.size() != 2 || reordered[0] != second || reordered[1] != first)
    return false;

  // Entity destruction also invalidates it.
  scene.destroy(second);
  auto& after_destroy = scene.ordered_entities();
  return after_destroy.size() == 1 && after_destroy[0] == first;
}

bool test_components_and_dirty_state() {
  hierro::World world;
  ura::Scene scene(world);
  auto entity = ura::spawn_entity(world);
  world.registry().emplace<ura::Toplevel>(entity);

  scene.attach_toplevel(
    entity,
    ura::Rect<double> { .width = 10, .height = 10 },
    ura::WindowTags { { tag("alpha"), tag("beta") } },
    ura::ZOrder { ura::SceneLayer::Normal, 0 }
  );

  bool dirty_notified = false;
  world.observe<ura::SceneDirtyEvent>(
    [&](hierro::World&, const ura::SceneDirtyEvent&) { dirty_notified = true; }
  );
  scene.set_opacity(entity, 1.5f);
  scene.set_tags(entity, ura::WindowTags { { tag("gamma") } });
  scene.set_layout_target(
    entity,
    ura::Rect<double> { .width = 20, .height = 30 }
  );
  scene.set_layer(entity, ura::SceneLayer::Top);
  auto& opacity = scene.get<ura::Opacity>(entity);
  auto& tags = scene.get<ura::WindowTags>(entity);
  auto& z_order = scene.get<ura::ZOrder>(entity);
  auto& layout = scene.get<ura::WindowLayout>(entity);

  auto& order = scene.ordered_entities();
  return opacity.value == 1.f && tags.contains(tag("gamma"))
    && !tags.contains(tag("alpha")) && z_order.layer == ura::SceneLayer::Top
    && layout.target.width == 20.0 && layout.target.height == 30.0
    && dirty_notified && order.size() == 1 && order[0] == entity;
}

bool test_rotation_hit_test() {
  hierro::World world;
  ura::Scene scene(world);
  auto entity = ura::spawn_entity(world);
  world.registry().emplace<ura::Toplevel>(entity);

  scene.attach_toplevel(
    entity,
    ura::Rect<double> { .x = 0, .y = 0, .width = 100, .height = 100 },
    ura::WindowTags {},
    ura::ZOrder { ura::SceneLayer::Normal, 0 }
  );
  scene.set_visible(entity, true);
  scene.set_node_rotation(entity, 0.78539816339f);

  auto center = scene.topmost_at(50, 50);
  auto inside = scene.topmost_at(50, 10);
  auto rotated_outside = scene.topmost_at(5, 5);
  return center && *center == ura::to_id(entity) && inside
    && *inside == ura::to_id(entity) && !rotated_outside;
}

bool test_rect_intersection() {
  ura::Rect<double> area { .x = 0, .y = 0, .width = 10, .height = 10 };
  auto overlap = area.intersection(
    ura::Rect<double> { .x = 5, .y = 5, .width = 10, .height = 10 }
  );
  if (overlap != ura::Rect<double> { .x = 5, .y = 5, .width = 5, .height = 5 })
    return false;
  if (!area.intersects(
        ura::Rect<double> { .x = 5, .y = 5, .width = 1, .height = 1 }
      ))
    return false;
  if (
    area.intersects(
      ura::Rect<double> { .x = 10, .y = 0, .width = 5, .height = 5 }
    )
  )
    return false;
  if (
    area.intersects(
      ura::Rect<double> { .x = 20, .y = 20, .width = 5, .height = 5 }
    )
  )
    return false;
  if (ura::Rect<double> {}.intersects(area))
    return false;

  // Cross-scalar queries are used by output scheduling (double visual bounds
  // against integer output geometry).
  auto cross = area.intersection(
    ura::Rect<int> { .x = 5, .y = 5, .width = 20, .height = 20 }
  );
  if (cross != ura::Rect<double> { .x = 5, .y = 5, .width = 5, .height = 5 })
    return false;

  wlr_box box { .x = 1, .y = 2, .width = 3, .height = 4 };
  auto converted = ura::wlr::from_wlr_box<double>(box);
  auto round_trip = ura::wlr::to_wlr_box(converted);
  return round_trip.x == box.x && round_trip.y == box.y
    && round_trip.width == box.width && round_trip.height == box.height;
}

bool test_session_lock_role() {
  hierro::World world;
  ura::Scene scene(world);
  auto entity = ura::spawn_entity(world);
  world.registry().emplace<ura::SessionLockSurface>(entity);

  scene.attach_session_lock(
    entity,
    ura::Rect<double> { .x = 0, .y = 0, .width = 640, .height = 480 }
  );
  scene.set_visible(entity, true);

  auto& order = scene.ordered_entities();
  if (order.size() != 1 || order[0] != entity)
    return false;
  if (
    scene.role_of(entity) != ura::SceneRole::SessionLock
    || scene.get<ura::ZOrder>(entity).layer != ura::SceneLayer::LockScreen
    || scene.get<ura::SceneNode>(entity).bounds.width != 640
    || scene.get<ura::SceneNode>(entity).bounds.height != 480
  )
    return false;

  auto hit = scene.topmost_at(10, 10);
  if (!hit || *hit != ura::to_id(entity))
    return false;

  ura::destroy_entity(world, entity);
  return scene.ordered_entities().empty();
}

} // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::cerr << "Expected one test case name\n";
    return 2;
  }

  const std::string_view name { argv[1] };
  bool passed = false;
  if (name == "snapshot-order")
    passed = test_snapshot_order();
  else if (name == "stale-handle")
    passed = test_epoch_and_stale_handle();
  else if (name == "components")
    passed = test_components_and_dirty_state();
  else if (name == "layer-shell")
    passed = test_layer_shell_order();
  else if (name == "snapshot-cache")
    passed = test_snapshot_cache();
  else if (name == "layout-order")
    passed = test_layout_order();
  else if (name == "session-lock")
    passed = test_session_lock_role();
  else if (name == "rect")
    passed = test_rect_intersection();
  else if (name == "rotation")
    passed = test_rotation_hit_test();
  else {
    std::cerr << "Unknown test case: " << name << '\n';
    return 2;
  }

  if (!passed) {
    std::cerr << "Test failed: " << name << '\n';
    return 1;
  }
  return 0;
}
