#include "core/entity.hpp"
#include <iostream>
#include <string_view>
#include <sol/sol.hpp>
#include <hierro/core/world.hpp>

#include "internal/wlr_headers.hpp"
#include "view/layer_shell.hpp"
#include "view/output.hpp"
#include "view/popup.hpp"
#include "view/session_lock.hpp"
#include "view/toplevel.hpp"
#include "seat/keyboard.hpp"
#include "seat/pointer.hpp"
#include "seat/tablet.hpp"

namespace {

bool test_identity() {
  hierro::World world;
  ura::UraEntityRegistry registry(world.registry());
  auto toplevel_entity = registry.create_entity();
  world.registry().emplace<ura::Toplevel>(toplevel_entity);
  auto toplevel_id = ura::UraEntityRegistry::to_id(toplevel_entity);

  auto output_entity = registry.create_entity();
  ura::Output output_component;
  output_component.name = "output-1";
  world.registry().emplace<ura::Output>(
    output_entity,
    std::move(output_component)
  );
  auto output_id = ura::UraEntityRegistry::to_id(output_entity);

  auto layer_entity = registry.create_entity();
  world.registry().emplace<ura::LayerShell>(layer_entity);
  auto popup_entity = registry.create_entity();
  world.registry().emplace<ura::Popup>(popup_entity);
  auto lock_entity = registry.create_entity();
  world.registry().emplace<ura::SessionLockSurface>(lock_entity);

  return toplevel_entity != entt::null && output_entity != entt::null
    && toplevel_id != 0 && output_id != 0 && toplevel_id != output_id
    && registry.contains(toplevel_entity) && registry.contains(toplevel_id)
    && world.registry().all_of<ura::Toplevel>(toplevel_entity)
    && world.registry().all_of<ura::Toplevel>(
      ura::UraEntityRegistry::from_id(toplevel_id)
    )
    && world.registry().all_of<ura::Output>(output_entity)
    && world.registry().all_of<ura::LayerShell>(layer_entity)
    && world.registry().all_of<ura::Popup>(popup_entity)
    && world.registry().all_of<ura::SessionLockSurface>(lock_entity)
    && ura::UraEntityRegistry::from_id(0) == entt::null
    && ura::UraEntityRegistry::from_id(1ull << 40) == entt::null;
}

bool test_stale_handle() {
  hierro::World world;
  ura::UraEntityRegistry registry(world.registry());
  auto first_entity = registry.create_entity();
  world.registry().emplace<ura::Toplevel>(first_entity);
  auto first_id = ura::UraEntityRegistry::to_id(first_entity);

  registry.destroy(first_entity);
  auto invalidated = !registry.contains(first_entity)
    && !registry.contains(first_id)
    && !world.registry().valid(ura::UraEntityRegistry::from_id(first_id));

  auto second_entity = registry.create_entity();
  world.registry().emplace<ura::Toplevel>(second_entity);
  auto second_id = ura::UraEntityRegistry::to_id(second_entity);

  return invalidated && second_id != first_id
    && world.registry().all_of<ura::Toplevel>(
      ura::UraEntityRegistry::from_id(second_id)
    );
}

bool test_userdata() {
  sol::state lua;
  lua.open_libraries(sol::lib::base);

  hierro::World world;
  ura::UraEntityRegistry registry(world.registry());
  auto entity = registry.create_entity();
  auto id = ura::UraEntityRegistry::to_id(entity);

  auto table = lua.create_table();
  table["border_width"] = 4u;
  registry.set_userdata(id, table);

  auto border_width = registry.get_userdata<unsigned int>(id, "border_width");
  auto missing = registry.get_userdata<unsigned int>(id, "missing");
  auto stored = registry.userdata(id);

  if (
    !border_width || *border_width != 4 || missing || !stored.is<sol::table>()
  )
    return false;

  registry.destroy(entity);
  auto destroyed = registry.userdata(id);
  return !registry.contains(id) && !destroyed.valid();
}

bool test_entity_userdata_bridge() {
  auto zero = static_cast<entt::entity>(0);
  auto one = static_cast<entt::entity>(1);
  auto large = static_cast<entt::entity>(0x123456u);

  auto zero_data = ura::entity_to_userdata(zero);
  auto one_data = ura::entity_to_userdata(one);
  auto large_data = ura::entity_to_userdata(large);

  return zero_data != nullptr && one_data != nullptr && large_data != nullptr
    && zero_data != one_data && one_data != large_data
    && ura::entity_from_userdata(zero_data) == zero
    && ura::entity_from_userdata(one_data) == one
    && ura::entity_from_userdata(large_data) == large
    && ura::entity_to_userdata(entt::null) == nullptr
    && ura::entity_from_userdata(nullptr) == entt::null;
}

bool test_role_components() {
  hierro::World world;
  ura::Output output_component;
  output_component.name = "DP-1";
  auto output = world.spawn(output_component);
  world.registry().emplace<ura::OutputTags>(output);
  auto layer = world.spawn(ura::LayerShell {});
  auto popup = world.spawn(ura::Popup {});
  auto lock = world.spawn(ura::SessionLockSurface {});
  auto keyboard = world.spawn(ura::Keyboard {});
  auto pointer = world.spawn(ura::Pointer {});
  auto tablet = world.spawn(ura::Tablet {});

  auto& registry = world.registry();
  return registry.all_of<ura::Output, ura::OutputTags>(output)
    && registry.all_of<ura::LayerShell>(layer)
    && registry.all_of<ura::Popup>(popup)
    && registry.all_of<ura::SessionLockSurface>(lock)
    && registry.all_of<ura::Keyboard>(keyboard)
    && registry.all_of<ura::Pointer>(pointer)
    && registry.all_of<ura::Tablet>(tablet);
}

} // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::cerr << "Expected one test case name\n";
    return 2;
  }

  const std::string_view name { argv[1] };
  bool passed = false;
  if (name == "identity")
    passed = test_identity();
  else if (name == "stale-handle")
    passed = test_stale_handle();
  else if (name == "userdata")
    passed = test_userdata();
  else if (name == "userdata-bridge")
    passed = test_entity_userdata_bridge();
  else if (name == "role-components")
    passed = test_role_components();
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
