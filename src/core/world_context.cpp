#include "core/world_context.hpp"

#include <cstdio>
#include <cstdlib>

namespace ura {

hierro::World* WorldContext::active = nullptr;

void WorldContext::bind(hierro::World& world) noexcept {
  WorldContext::active = &world;
}

void WorldContext::unbind(const hierro::World& world) noexcept {
  if (WorldContext::active == &world)
    WorldContext::active = nullptr;
}

bool WorldContext::bound() noexcept {
  return WorldContext::active != nullptr;
}

hierro::World& WorldContext::current() {
  if (!WorldContext::active) {
    std::fputs("ura: WorldContext is not bound\n", stderr);
    std::abort();
  }
  return *WorldContext::active;
}

WorldScope::WorldScope(hierro::World& world) : world(&world) {
  WorldContext::bind(world);
}

WorldScope::~WorldScope() {
  if (this->world)
    WorldContext::unbind(*this->world);
}

hierro::World& world() {
  return WorldContext::current();
}

} // namespace ura
