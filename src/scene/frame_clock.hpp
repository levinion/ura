#pragma once

#include <chrono>
#include <cstdint>

#include "scene/animation.hpp"

namespace ura {

struct FrameEpoch {
  uint64_t value = 0;
};

// Collapses output frame callbacks that belong to the same scheduler pass into
// one animation sample. The caller advances the epoch once per event-loop
// dispatch. The small time window also merges frame events that arrive in
// adjacent dispatches for the same vblank.
class UraFrameClock {
public:
  bool begin_frame(AnimationTimePoint now, uint64_t epoch);
  void reset();

  uint64_t sample_count() const noexcept {
    return this->samples;
  }

  uint64_t last_sample_epoch() const noexcept {
    return this->last_epoch;
  }

  AnimationTimePoint last_sample_time() const noexcept {
    return this->last_time;
  }

private:
  static constexpr auto merge_window = std::chrono::milliseconds(1);

  bool started = false;
  AnimationTimePoint last_time {};
  uint64_t last_epoch = 0;
  uint64_t samples = 0;
};

} // namespace ura
