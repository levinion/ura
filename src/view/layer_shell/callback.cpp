#include "core/callback.hpp"
#include "core/entity.hpp"
#include "core/runtime.hpp"
#include "core/runtime_state.hpp"
#include "internal/wlr_headers.hpp"
#include "view/layer_shell.hpp"
#include "view/output.hpp"

namespace ura {
namespace {

  entt::entity entity_from_listener(wl_listener* listener) {
    return entity_from_userdata(
      runtime_state().runtime->fetch<void*>(listener)
    );
  }

} // namespace

void on_layer_shell_new_surface(wl_listener* listener, void* data) {
  (void)listener;
  layer_shell::spawn(world(), static_cast<wlr_layer_surface_v1*>(data));
}

void on_layer_shell_surface_commit(wl_listener* listener, void* data) {
  (void)data;
  layer_shell::commit(world(), entity_from_listener(listener));
}

void on_layer_shell_surface_destroy(wl_listener* listener, void* data) {
  (void)data;
  layer_shell::destroy(world(), entity_from_listener(listener));
}

void on_layer_shell_surface_map(wl_listener* listener, void* data) {
  (void)data;
  layer_shell::map(world(), entity_from_listener(listener));
}

void on_layer_shell_surface_unmap(wl_listener* listener, void* data) {
  (void)data;
  layer_shell::unmap(world(), entity_from_listener(listener));
}

} // namespace ura
