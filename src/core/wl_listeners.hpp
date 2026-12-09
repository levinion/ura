#pragma once

#include <memory>
#include <utility>
#include <vector>

#include <wayland-server-core.h>

#include "core/world_context.hpp"

namespace ura {

struct WlListenerNode {
  wl_listener listener {};
  hierro::World* world = nullptr;
  entt::entity entity = entt::null;
  void* data = nullptr;
};

// Move-only RAII owner for wl_listener registrations. Nodes are heap
// allocated so a wl_listener link remains valid when the group itself moves.
class WlListenerGroup {
public:
  WlListenerGroup() = default;
  WlListenerGroup(const WlListenerGroup&) = delete;
  WlListenerGroup& operator=(const WlListenerGroup&) = delete;

  WlListenerGroup(WlListenerGroup&& other) noexcept :
    nodes(std::move(other.nodes)) {}

  WlListenerGroup& operator=(WlListenerGroup&& other) noexcept {
    if (this != &other) {
      this->clear();
      this->nodes = std::move(other.nodes);
    }
    return *this;
  }

  ~WlListenerGroup() {
    this->clear();
  }

  void clear() {
    for (auto& node : this->nodes) wl_list_remove(&node->listener.link);
    this->nodes.clear();
  }

  template<typename F>
  void register_callback(
    wl_signal* signal,
    F callback,
    void* data = nullptr,
    entt::entity entity = entt::null
  ) {
    auto node = std::make_unique<WlListenerNode>();
    node->world = WorldContext::bound() ? &world() : nullptr;
    node->entity = entity;
    node->data = data;
    node->listener.notify = callback;
    wl_signal_add(signal, &node->listener);
    this->nodes.push_back(std::move(node));
  }

  template<typename T>
  static T fetch(wl_listener* listener) {
    WlListenerNode* node = nullptr;
    node = wl_container_of(listener, node, listener);
    return static_cast<T>(node->data);
  }

  void remove(void* data) {
    std::erase_if(this->nodes, [&](const auto& node) {
      if (node->data != data)
        return false;
      wl_list_remove(&node->listener.link);
      return true;
    });
  }

private:
  std::vector<std::unique_ptr<WlListenerNode>> nodes;
};

inline WlListenerGroup& wl_listeners() {
  return resource<WlListenerGroup>();
}

} // namespace ura
