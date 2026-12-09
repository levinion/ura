#pragma once

#include "core/world_context.hpp"

namespace ura {

// Owns the compositor-specific teardown order. It lives in CorePlugin, so it
// is destroyed before hierro::World (and every World resource) is released.
class Teardown {
public:
  explicit Teardown(hierro::World& world);
  ~Teardown();

  // Idempotent; can be called before the resource itself is erased.
  void shutdown();

  Teardown(const Teardown&) = delete;
  Teardown& operator=(const Teardown&) = delete;
  Teardown(Teardown&&) = delete;
  Teardown& operator=(Teardown&&) = delete;

private:
  void teardown();

  hierro::World* world;
  WorldScope scope;
  bool active = true;
};

} // namespace ura
