#include "core/callback.hpp"
#include "core/entity.hpp"
#include "core/runtime.hpp"
#include "core/runtime_state.hpp"
#include "internal/wlr_headers.hpp"
#include "view/popup.hpp"

namespace ura {
namespace {

  entt::entity entity_from_listener(wl_listener* listener) {
    return entity_from_userdata(
      runtime_state().runtime->fetch<void*>(listener)
    );
  }

} // namespace

void on_new_popup(wl_listener* listener, void* data) {
  (void)listener;
  popup::spawn(world(), static_cast<wlr_xdg_popup*>(data));
}

void on_popup_commit(wl_listener* listener, void* data) {
  (void)data;
  popup::commit(world(), entity_from_listener(listener));
}

void on_popup_destroy(wl_listener* listener, void* data) {
  (void)data;
  popup::destroy(world(), entity_from_listener(listener));
}

} // namespace ura
