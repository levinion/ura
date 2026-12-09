#include "ura/core/server.hpp"
#include "ura/core/dispatcher.hpp"
#include "ura/view/view.hpp"
#include "ura/view/output.hpp"
#include "ura/core/runtime.hpp"
#include "ura/seat/keyboard.hpp"
#include "ura/view/toplevel.hpp"
#include "src/internal/wlr_headers.hpp"
#include "ura/view/layer_shell.hpp"
#include "ura/seat/seat.hpp"
#include "ura/core/lua.hpp"
#include "ura/render/effect_registry.hpp"
#include "ura/ext_workspace.hpp"

namespace ura {

UraServer* UraServer::instance = nullptr;

UraServer* UraServer::get_instance() {
  if (UraServer::instance == nullptr)
    UraServer::instance = new UraServer {};
  return UraServer::instance;
}

void UraServer::terminate() {
  this->quit = true;
  if (this->dispatcher)
    this->dispatcher->wakeup();
}

UraServer::~UraServer() {
  this->destroy();
}

} // namespace ura
