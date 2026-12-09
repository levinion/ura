#include "core/entity.hpp"

#include <cstdio>
#include <cstdlib>

namespace ura {

hierro::World*& active_world_slot() {
  static hierro::World* active = nullptr;
  return active;
}

void bind_world(hierro::World& world) {
  active_world_slot() = &world;
}

void unbind_world(const hierro::World& world) {
  if (active_world_slot() == &world)
    active_world_slot() = nullptr;
}

bool world_bound() {
  return active_world_slot() != nullptr;
}

hierro::World& application_world() {
  if (!active_world_slot()) {
    std::fputs("ura: application world is not bound\n", stderr);
    std::abort();
  }
  return *active_world_slot();
}

} // namespace ura
