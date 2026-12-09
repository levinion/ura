#include "core/entity.hpp"
#include "scene/layer.hpp"
#include "scene/scene.hpp"
#include "view/layer_shell.hpp"
#include "view/output.hpp"
#include "view/popup.hpp"
#include "view/session_lock.hpp"
#include "view/toplevel.hpp"

#include <iostream>
#include <string_view>
#include <vector>
#include <hierro/core/world.hpp>

#include "internal/wlr_headers.hpp"

namespace {

ura::Tag tag(std::string_view value) {
  return *ura::Tag::parse_or_default(value);
}

bool test_snapshot_order() {
  hierro::World world;
  ura::UraEntityRegistry entities(world.registry());
  ura::UraScene scene(world);

  auto first = entities.create_entity();
  world.registry().emplace<ura::Toplevel>(first);
  auto second = entities.create_entity();
  world.registry().emplace<ura::Toplevel>(second);

  scene.attach_toplevel(
    first,
    ura::Rect<double> { .x = 0, .y = 0, .width = 100, .height = 100 },
    ura::WindowTags { { tag("1") } },
    ura::ZOrder { ura::UraSceneLayer::Normal, 0 }
  );
  scene.attach_toplevel(
    second,
    ura::Rect<double> { .x = 10, .y = 10, .width = 50, .height = 50 },
    ura::WindowTags { { tag("1") } },
    ura::ZOrder { ura::UraSceneLayer::Floating, 0 }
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
  return overlapping && *overlapping == ura::UraEntityRegistry::to_id(second)
    && normal_only && *normal_only == ura::UraEntityRegistry::to_id(first);
}

bool test_epoch_and_stale_handle() {
  hierro::World world;
  ura::UraEntityRegistry entities(world.registry());
  ura::UraScene scene(world);
  auto entity = entities.create_entity();
  world.registry().emplace<ura::Toplevel>(entity);

  scene.attach_toplevel(
    entity,
    ura::Rect<double> { .width = 320, .height = 200 },
    ura::WindowTags {},
    ura::ZOrder { ura::UraSceneLayer::Normal, 0 }
  );
  auto initial_epoch = scene.epoch();
  scene.set_visible(entity, true);
  auto visible_epoch = scene.epoch();
  scene.set_layout_target(
    entity,
    ura::Rect<double> { .width = 400, .height = 300 }
  );

  auto& order = scene.ordered_entities();
  auto updated = order.size() == 1 && order[0] == entity
    && scene.get<ura::WindowLayout>(entity).target.width == 400
    && scene.get<ura::Visibility>(entity).visible
    && scene.epoch() > visible_epoch && visible_epoch > initial_epoch;

  scene.destroy(entity);
  return updated && scene.ordered_entities().empty() && !scene.topmost_at(0, 0);
}

bool test_layer_shell_order() {
  hierro::World world;
  ura::UraEntityRegistry entities(world.registry());
  ura::UraScene scene(world);

  auto toplevel = entities.create_entity();
  auto layer_shell = entities.create_entity();
  world.registry().emplace<ura::Toplevel>(toplevel);
  world.registry().emplace<ura::LayerShell>(layer_shell);

  scene.attach_toplevel(
    toplevel,
    ura::Rect<double> { .x = 0, .y = 0, .width = 100, .height = 100 },
    ura::WindowTags { { tag("1") } },
    ura::ZOrder { ura::UraSceneLayer::Normal, 0 }
  );
  scene.attach_layer_shell(
    layer_shell,
    ura::Rect<double> { .x = 0, .y = 0, .width = 100, .height = 50 },
    ura::ZOrder { ura::UraSceneLayer::Top, 0 }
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
  return layer_hit && *layer_hit == ura::UraEntityRegistry::to_id(layer_shell)
    && toplevel_hit && *toplevel_hit == ura::UraEntityRegistry::to_id(toplevel);
}

bool test_snapshot_cache() {
  hierro::World world;
  ura::UraEntityRegistry entities(world.registry());
  ura::UraScene scene(world);
  auto first = entities.create_entity();
  world.registry().emplace<ura::Toplevel>(first);
  auto second = entities.create_entity();
  world.registry().emplace<ura::Toplevel>(second);

  scene.attach_toplevel(
    first,
    ura::Rect<double> { .x = 0, .y = 0, .width = 100, .height = 100 },
    ura::WindowTags { { tag("1") } },
    ura::ZOrder { ura::UraSceneLayer::Normal, 0 }
  );
  scene.attach_toplevel(
    second,
    ura::Rect<double> { .x = 10, .y = 10, .width = 50, .height = 50 },
    ura::WindowTags { { tag("1") } },
    ura::ZOrder { ura::UraSceneLayer::Normal, 0 }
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
  ura::UraEntityRegistry entities(world.registry());
  ura::UraScene scene(world);
  auto entity = entities.create_entity();
  world.registry().emplace<ura::Toplevel>(entity);

  scene.attach_toplevel(
    entity,
    ura::Rect<double> { .width = 10, .height = 10 },
    ura::WindowTags { { tag("alpha"), tag("beta") } },
    ura::ZOrder { ura::UraSceneLayer::Normal, 0 }
  );

  auto& dirty = scene.get<ura::DirtyState>(entity);
  dirty.flags = 0;
  scene.set_opacity(entity, 1.5f);
  scene.set_tags(entity, ura::WindowTags { { tag("gamma") } });
  scene.set_layout_target(
    entity,
    ura::Rect<double> { .width = 20, .height = 30 }
  );
  scene.set_layer(entity, ura::UraSceneLayer::Top);
  auto pipeline = std::make_shared<ura::EffectPipeline>();
  pipeline->handle = ura::EffectHandle { .id = 300, .generation = 1 };
  pipeline->max_outset = { .left = 4, .top = 4, .right = 4, .bottom = 4 };
  scene.set_effect(
    entity,
    ura::EffectInstance {
      .pipeline = pipeline,
      .version = 1,
      .outset = pipeline->max_outset,
      .uniforms = {},
    }
  );

  auto& opacity = scene.get<ura::Opacity>(entity);
  auto& tags = scene.get<ura::WindowTags>(entity);
  auto& z_order = scene.get<ura::ZOrder>(entity);

  auto layout_flag =
    dirty.flags & static_cast<uint32_t>(ura::DirtyFlag::Layout);
  auto effect_flag =
    dirty.flags & static_cast<uint32_t>(ura::DirtyFlag::Effect);
  auto& snapshot = scene.get<ura::ShaderEffect>(entity).effect;
  auto& order = scene.ordered_entities();
  return opacity.value == 1.f && tags.contains(tag("gamma"))
    && !tags.contains(tag("alpha")) && z_order.layer == ura::UraSceneLayer::Top
    && dirty.epoch > 0 && layout_flag != 0 && effect_flag != 0
    && order.size() == 1 && order[0] == entity && snapshot.active()
    && snapshot.pipeline == pipeline;
}

bool test_rotation_hit_test() {
  hierro::World world;
  ura::UraEntityRegistry entities(world.registry());
  ura::UraScene scene(world);
  auto entity = entities.create_entity();
  world.registry().emplace<ura::Toplevel>(entity);

  scene.attach_toplevel(
    entity,
    ura::Rect<double> { .x = 0, .y = 0, .width = 100, .height = 100 },
    ura::WindowTags {},
    ura::ZOrder { ura::UraSceneLayer::Normal, 0 }
  );
  scene.set_visible(entity, true);
  scene.set_node_rotation(entity, 0.78539816339f);

  auto center = scene.topmost_at(50, 50);
  auto inside = scene.topmost_at(50, 10);
  auto rotated_outside = scene.topmost_at(5, 5);
  return center && *center == ura::UraEntityRegistry::to_id(entity) && inside
    && *inside == ura::UraEntityRegistry::to_id(entity) && !rotated_outside;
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
  auto converted = ura::Rect<double>::from(box);
  auto round_trip = converted.to_wlr_box();
  return round_trip.x == box.x && round_trip.y == box.y
    && round_trip.width == box.width && round_trip.height == box.height;
}

bool test_session_lock_role() {
  hierro::World world;
  ura::UraEntityRegistry entities(world.registry());
  ura::UraScene scene(world);
  auto entity = entities.create_entity();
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
    || scene.get<ura::ZOrder>(entity).layer != ura::UraSceneLayer::LockScreen
    || scene.get<ura::SceneNode>(entity).bounds.width != 640
    || scene.get<ura::SceneNode>(entity).bounds.height != 480
  )
    return false;

  auto hit = scene.topmost_at(10, 10);
  if (!hit || *hit != ura::UraEntityRegistry::to_id(entity))
    return false;

  entities.destroy(entity);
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
