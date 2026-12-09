#include "core/runtime_state.hpp"
#include "view/popup.hpp"
#include "view/frame_scheduling.hpp"
#include "view/output_registry.hpp"
#include "core/callback.hpp"
#include "core/runtime.hpp"
#include "view/client.hpp" // IWYU pragma: keep
#include "internal/wlr_headers.hpp"

namespace ura {
void on_new_popup(wl_listener* listener, void* data) {
  auto xdg_popup = static_cast<wlr_xdg_popup*>(data);
  auto popup = new UraPopup {};
  if (!popup->init(xdg_popup)) {
    delete popup;
  }
}

void on_popup_commit(wl_listener* listener, void* data) {
  auto popup = runtime_state().runtime->fetch<UraPopup*>(listener);
  popup->commit();
}

void on_popup_destroy(wl_listener* listener, void* data) {
  auto popup = runtime_state().runtime->fetch<UraPopup*>(listener);
  popup->destroy();
  delete popup;
}
} // namespace ura
