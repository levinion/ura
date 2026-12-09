#include "core/server.hpp"
#include "view/popup.hpp"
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
  auto server = UraServer::get_instance();
  auto popup = server->runtime->fetch<UraPopup*>(listener);
  popup->commit();
}

void on_popup_destroy(wl_listener* listener, void* data) {
  auto server = UraServer::get_instance();
  auto popup = server->runtime->fetch<UraPopup*>(listener);
  popup->destroy();
  delete popup;
}
} // namespace ura
