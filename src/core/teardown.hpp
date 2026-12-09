#pragma once

#include "core/world_context.hpp"

namespace ura {

// Owns the compositor-specific teardown order. It lives in CorePlugin, so it
// is destroyed before hierro::World (and every World resource) is released.
class UraTeardown {
public:
  explicit UraTeardown(hierro::World& world);
  ~UraTeardown();

  // Idempotent; can be called before the resource itself is erased.
  void shutdown();

  UraTeardown(const UraTeardown&) = delete;
  UraTeardown& operator=(const UraTeardown&) = delete;
  UraTeardown(UraTeardown&&) = delete;
  UraTeardown& operator=(UraTeardown&&) = delete;

private:
  void teardown();

  hierro::World* world;
  WorldScope scope;
  bool active = true;
};

} // namespace ura
