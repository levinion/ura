#pragma once

#pragma push_macro("RETURN_IF_ERROR")
#pragma push_macro("ASSIGN_OR_RETURN")
#pragma push_macro("EXIT_IF_ERROR")
#undef RETURN_IF_ERROR
#undef ASSIGN_OR_RETURN
#undef EXIT_IF_ERROR
#include <hierro/core/world.hpp>
#pragma pop_macro("RETURN_IF_ERROR")
#pragma pop_macro("ASSIGN_OR_RETURN")
#pragma pop_macro("EXIT_IF_ERROR")

namespace ura {

// Process-wide access point for wlroots and Lua callbacks, which only receive
// raw C pointers. The binding is owned by UraTeardown and is active for the
// lifetime of one App; it is not a component registry and owns no resources.
class WorldContext {
public:
  static void bind(hierro::World& world) noexcept;
  static void unbind(const hierro::World& world) noexcept;
  static bool bound() noexcept;
  static hierro::World& current();

private:
  static hierro::World* active;
};

class WorldScope {
public:
  explicit WorldScope(hierro::World& world);
  ~WorldScope();

  WorldScope(const WorldScope&) = delete;
  WorldScope& operator=(const WorldScope&) = delete;
  WorldScope(WorldScope&&) = delete;
  WorldScope& operator=(WorldScope&&) = delete;

private:
  hierro::World* world;
};

hierro::World& world();

template<typename T>
T& resource() {
  return world().resource<T>();
}

template<typename T>
T* try_resource() {
  return world().try_resource<T>();
}

} // namespace ura
