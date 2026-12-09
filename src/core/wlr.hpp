#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>

#include <hierro/core/function.hpp>

extern "C" {
#include <wayland-server-core.h>
#include <wayland-util.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/types/wlr_damage_ring.h>
}

#include "core/world_context.hpp"

namespace ura::wlr {

namespace detail {
  inline std::size_t member_offset(std::uintptr_t address) {
    return address;
  }

  template<typename T, typename M>
  std::size_t offset_of(M T::* member) {
    return member_offset(
      reinterpret_cast<std::uintptr_t>(&(reinterpret_cast<T*>(0)->*member))
    );
  }
} // namespace detail

template<typename T, typename M>
T* container_of(void* pointer, M T::* member) {
  auto* bytes = static_cast<char*>(pointer);
  return reinterpret_cast<T*>(bytes - detail::offset_of(member));
}

template<typename T, typename M>
const T* container_of(const void* pointer, M T::* member) {
  auto* bytes = static_cast<const char*>(pointer);
  return reinterpret_cast<const T*>(bytes - detail::offset_of(member));
}

// Move-only owner for wl_listener registrations. The node address is stable
// even when the group moves, and every node is unlinked on destruction.
class SignalGroup {
public:
  SignalGroup() = default;
  SignalGroup(const SignalGroup&) = delete;
  SignalGroup& operator=(const SignalGroup&) = delete;

  SignalGroup(SignalGroup&& other) noexcept : nodes_(std::move(other.nodes_)) {}

  SignalGroup& operator=(SignalGroup&& other) noexcept {
    if (this != &other) {
      this->clear();
      this->nodes_ = std::move(other.nodes_);
    }
    return *this;
  }

  ~SignalGroup() {
    this->clear();
  }

  template<typename EventT, typename Fn>
    requires std::invocable<Fn, EventT*>
  void connect(wl_signal* signal, Fn&& fn) {
    this->add(
      signal,
      [fn = std::forward<Fn>(fn)](wl_listener*, void* data) mutable {
        fn(static_cast<EventT*>(data));
      },
      nullptr
    );
  }

  template<typename Fn>
    requires std::invocable<Fn>
  void connect(wl_signal* signal, Fn&& fn) {
    this->add(
      signal,
      [fn = std::forward<Fn>(fn)](wl_listener*, void*) mutable { fn(); },
      nullptr
    );
  }

  template<typename Fn>
    requires std::invocable<Fn, wl_listener*, void*>
  void connect(wl_signal* signal, Fn&& fn, void* data) {
    this->add(
      signal,
      [fn =
         std::forward<Fn>(fn)](wl_listener* listener, void* payload) mutable {
        fn(listener, payload);
      },
      data
    );
  }

  template<typename T>
  static T fetch(wl_listener* listener) {
    auto* node = container_of(listener, &Node::listener);
    return static_cast<T>(node->data);
  }

  void remove(void* data) {
    std::erase_if(this->nodes_, [&](const auto& node) {
      if (node->data != data)
        return false;
      wl_list_remove(&node->listener.link);
      return true;
    });
  }

  void clear() {
    for (auto& node : this->nodes_) wl_list_remove(&node->listener.link);
    this->nodes_.clear();
  }

private:
  struct Node {
    wl_listener listener {};
    hierro::MoveOnlyFunction<void(wl_listener*, void*)> callback;
    void* data = nullptr;
  };

  template<typename Fn>
  void add(wl_signal* signal, Fn&& fn, void* data) {
    auto node = std::make_unique<Node>();
    node->data = data;
    node->callback = std::forward<Fn>(fn);
    node->listener.notify = [](wl_listener* listener, void* payload) {
      auto* node = container_of(listener, &Node::listener);
      node->callback(listener, payload);
    };
    wl_signal_add(signal, &node->listener);
    this->nodes_.push_back(std::move(node));
  }

  std::vector<std::unique_ptr<Node>> nodes_;
};

template<typename T, typename Fn>
void for_each(wl_list* head, wl_list T::* link, Fn&& fn) {
  for (auto* position = head->next; position != head;
       position = position->next) {
    auto* item = container_of(position, link);
    fn(*item);
  }
}

template<typename T, typename Fn>
void for_each_safe(wl_list* head, wl_list T::* link, Fn&& fn) {
  auto* position = head->next;
  while (position != head) {
    auto* next = position->next;
    auto* item = container_of(position, link);
    fn(*item);
    position = next;
  }
}

class EventSource {
public:
  EventSource() = default;

  explicit EventSource(wl_event_source* source) : source_(source) {}

  ~EventSource() {
    this->reset();
  }

  EventSource(const EventSource&) = delete;
  EventSource& operator=(const EventSource&) = delete;

  EventSource(EventSource&& other) noexcept : source_(other.release()) {}

  EventSource& operator=(EventSource&& other) noexcept {
    if (this != &other)
      this->reset(other.release());
    return *this;
  }

  void reset(wl_event_source* source = nullptr) {
    if (this->source_)
      wl_event_source_remove(this->source_);
    this->source_ = source;
  }

  wl_event_source* release() {
    auto* source = this->source_;
    this->source_ = nullptr;
    return source;
  }

  explicit operator bool() const {
    return this->source_ != nullptr;
  }

private:
  wl_event_source* source_ = nullptr;
};

class DamageRing {
public:
  DamageRing() {
    wlr_damage_ring_init(&this->ring_);
  }

  ~DamageRing() {
    wlr_damage_ring_finish(&this->ring_);
  }

  DamageRing(const DamageRing&) = delete;
  DamageRing& operator=(const DamageRing&) = delete;

  wlr_damage_ring* get() {
    return &this->ring_;
  }

  const wlr_damage_ring* get() const {
    return &this->ring_;
  }

private:
  wlr_damage_ring ring_ {};
};

class BufferRef {
public:
  BufferRef() = default;

  explicit BufferRef(wlr_buffer* buffer) : buffer_(buffer) {
    if (this->buffer_)
      wlr_buffer_lock(this->buffer_);
  }

  ~BufferRef() {
    this->reset();
  }

  BufferRef(const BufferRef&) = delete;
  BufferRef& operator=(const BufferRef&) = delete;

  BufferRef(BufferRef&& other) noexcept : buffer_(other.release()) {}

  BufferRef& operator=(BufferRef&& other) noexcept {
    if (this != &other)
      this->reset(other.release());
    return *this;
  }

  void reset(wlr_buffer* buffer = nullptr) {
    if (this->buffer_)
      wlr_buffer_unlock(this->buffer_);
    this->buffer_ = buffer;
  }

  wlr_buffer* release() {
    auto* buffer = this->buffer_;
    this->buffer_ = nullptr;
    return buffer;
  }

  wlr_buffer* get() const {
    return this->buffer_;
  }

private:
  wlr_buffer* buffer_ = nullptr;
};

inline SignalGroup& signals() {
  return resource<SignalGroup>();
}

} // namespace ura::wlr

// The only remaining raw C idioms live in this boundary.
#define URA_WL_CONTAINER_OF(pointer, type, member) \
  reinterpret_cast<type*>( \
    reinterpret_cast<char*>(pointer) \
    - reinterpret_cast<std::uintptr_t>(&(reinterpret_cast<type*>(0)->member)) \
  )
