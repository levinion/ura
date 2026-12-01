#include "ura/scene/frame_clock.hpp"
#include "src/internal/wlr_headers.hpp"

namespace ura {

bool UraFrameClock::begin_frame(AnimationTimePoint now, uint64_t epoch) {
  if (this->started) {
    // Every output frame callback in one event-loop dispatch shares an epoch.
    // Do not sample twice even if rendering the first output took a while.
    if (epoch == this->last_epoch)
      return false;
    // Different dispatches can still belong to the same vblank. Avoid a second
    // sample that would move SceneNode bounds again and rebuild the world.
    if (now - this->last_time < merge_window)
      return false;
  }

  this->started = true;
  this->last_time = now;
  this->last_epoch = epoch;
  ++this->samples;
  return true;
}

void UraFrameClock::reset() {
  this->started = false;
  this->last_time = {};
  this->last_epoch = 0;
  this->samples = 0;
}

} // namespace ura
