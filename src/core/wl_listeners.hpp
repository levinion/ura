#pragma once

#include <functional>
#include <memory>
#include <utility>
#include <vector>

#include <wayland-server-core.h>

#include "core/world_context.hpp"

namespace ura {

struct WlListenerNode {
  wl_listener listener {};
  entt::entity entity = entt::null;
  void* data = nullptr;
};

class WlListeners {
public:
  WlListeners() = default;
  WlListeners(const WlListeners&) = delete;
  WlListeners& operator=(const WlListeners&) = delete;

  ~WlListeners() {
    for (auto& node : this->nodes)
      wl_list_remove(&node->listener.link);
  }

  template<typename F>
  void register_callback(wl_signal* signal, F callback, void* data) {
    auto node = std::make_unique<WlListenerNode>();
    node->data = data;
    node->entity = entt::null;
    node->listener.notify = callback;
    wl_signal_add(signal, &node->listener);
    this->nodes.push_back(std::move(node));
  }

  template<typename T>
  T fetch(wl_listener* listener) {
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

inline WlListeners& wl_listeners() {
  return resource<WlListeners>();
}

} // namespace ura
