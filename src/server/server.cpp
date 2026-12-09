#include "core/server.hpp"
#include "core/dispatcher.hpp"
#include "view/view.hpp"
#include "view/output.hpp"
#include "core/runtime.hpp"
#include "seat/keyboard.hpp"
#include "view/toplevel.hpp"
#include "internal/wlr_headers.hpp"
#include "view/layer_shell.hpp"
#include "seat/seat.hpp"
#include "core/lua.hpp"
#include "render/effect_registry.hpp"
#include "ext_workspace.hpp"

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
