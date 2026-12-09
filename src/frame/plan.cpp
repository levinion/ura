#include "frame/plan.hpp"

#include "internal/wlr_headers.hpp"

namespace ura {

OutputCompositorState::~OutputCompositorState() {
  if (this->retry_source) {
    wl_event_source_remove(this->retry_source);
    this->retry_source = nullptr;
  }
  this->retry_failures = 0;
  this->retry_entity = entt::null;
}

} // namespace ura
