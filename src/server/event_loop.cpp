#include "ura/core/dispatcher.hpp"
#include "ura/core/lua.hpp"
#include "ura/core/runtime.hpp"
#include "ura/ext_workspace.hpp"
#include "ura/core/server.hpp"
#include "ura/render/effect_registry.hpp"
#include "ura/seat/cursor.hpp"
#include "ura/seat/seat.hpp"
#include "ura/view/view.hpp"
#include "src/internal/wlr_headers.hpp"

namespace ura {

void UraServer::destroy() {
  if (this->destroyed)
    return;
  this->destroyed = true;
  this->quit = false;

  if (this->view && this->view->frame_scheduler)
    this->view->frame_scheduler->shutdown();

  if (this->display)
    wl_display_destroy_clients(this->display);

  if (this->view) {
    this->view->clear_render_targets();
    while (!this->view->outputs.empty()) {
      auto* output = this->view->outputs.begin()->second;
      output->destroy();
      delete output;
    }
  }

  this->ext_workspace.reset();

  if (this->seat && this->seat->cursor)
    this->seat->cursor->destroy();

  if (this->runtime)
    this->runtime->remove(nullptr);

  if (this->allocator) {
    wlr_allocator_destroy(this->allocator);
    this->allocator = nullptr;
  }
  if (this->renderer) {
    wlr_renderer_destroy(this->renderer);
    this->renderer = nullptr;
  }
  if (this->backend) {
    wlr_backend_destroy(this->backend);
    this->backend = nullptr;
  }

  this->view.reset();
  this->seat.reset();
  this->effects.reset();
  this->entities.reset();
  this->lua.reset();

  if (this->display) {
    wl_display_destroy(this->display);
    this->display = nullptr;
  }

  this->dispatcher.reset();
  this->runtime.reset();
  this->logger.reset();
}

} // namespace ura
