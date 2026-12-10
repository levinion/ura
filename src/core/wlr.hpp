#pragma once

#include <algorithm>
#include <chrono>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <functional>
#include <utility>
#include <hierro/core/function.hpp>
#include <wayland-server-core.h>
#include <wayland-util.h>
#include "core/entity.hpp"
#include "util/rect.hpp"

extern "C" {
#include <wlr/types/wlr_buffer.h>
#include <wlr/util/box.h>
#include <wlr/types/wlr_damage_ring.h>
}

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
      }
    );
  }

  template<typename Fn>
    requires std::invocable<Fn>
  void connect(wl_signal* signal, Fn&& fn) {
    this->add(signal, [fn = std::forward<Fn>(fn)](wl_listener*, void*) mutable {
      fn();
    });
  }

  template<typename Fn>
    requires std::invocable<Fn>
  void connect(wl_display* display, Fn&& fn) {
    auto node = std::make_unique<Node>();
    node->callback = std::make_shared<Callback>(
      [fn = std::forward<Fn>(fn)](wl_listener*, void*) mutable { fn(); }
    );
    node->listener.notify = [](wl_listener* listener, void* payload) {
      auto* node = container_of(listener, &Node::listener);
      invoke(*node, listener, payload);
    };
    wl_display_add_destroy_listener(display, &node->listener);
    this->nodes_.push_back(std::move(node));
  }

  void clear() {
    for (auto& node : this->nodes_) wl_list_remove(&node->listener.link);
    this->nodes_.clear();
  }

private:
  using Callback = hierro::MoveOnlyFunction<void(wl_listener*, void*)>;

  struct Node {
    wl_listener listener {};
    std::shared_ptr<Callback> callback;
  };

  // A callback may clear its own group (or destroy the object owning it) while
  // it runs; the destroy listeners do exactly that. Keep a reference to the
  // callable for the duration of the call so its captures stay valid even when
  // the node is freed from inside the callback.
  static void invoke(Node& node, wl_listener* listener, void* payload) {
    auto callback = node.callback;
    if (callback)
      (*callback)(listener, payload);
  }

  template<typename Fn>
  void add(wl_signal* signal, Fn&& fn) {
    auto node = std::make_unique<Node>();
    node->callback = std::make_shared<Callback>(std::forward<Fn>(fn));
    node->listener.notify = [](wl_listener* listener, void* payload) {
      auto* node = container_of(listener, &Node::listener);
      invoke(*node, listener, payload);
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

  wl_event_source* get() const {
    return this->source_;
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

class Timer {
public:
  Timer() = default;

  Timer(wl_event_loop* loop, std::function<void()> callback) {
    this->create(loop, std::move(callback));
  }

  ~Timer() {
    this->reset();
  }

  Timer(const Timer&) = delete;
  Timer& operator=(const Timer&) = delete;

  Timer(Timer&& other) noexcept : impl_(std::move(other.impl_)) {}

  Timer& operator=(Timer&& other) noexcept {
    if (this != &other) {
      this->reset();
      this->impl_ = std::move(other.impl_);
    }
    return *this;
  }

  bool create(wl_event_loop* loop, std::function<void()> callback) {
    this->reset();
    if (!loop)
      return false;
    auto impl = std::make_unique<Impl>();
    impl->callback = std::move(callback);
    impl->source = wl_event_loop_add_timer(
      loop,
      [](void* data) -> int {
        auto* impl = static_cast<Impl*>(data);
        auto callback = impl->callback;
        if (callback)
          callback();
        return 0;
      },
      impl.get()
    );
    if (!impl->source)
      return false;
    this->impl_ = std::move(impl);
    return true;
  }

  bool arm(std::chrono::milliseconds delay) {
    if (!this->impl_ || !this->impl_->source)
      return false;
    return wl_event_source_timer_update(
             this->impl_->source,
             static_cast<int>(std::max<int64_t>(0, delay.count()))
           )
      >= 0;
  }

  void disarm() {
    if (this->impl_ && this->impl_->source)
      wl_event_source_timer_update(this->impl_->source, 0);
  }

  void reset() {
    if (!this->impl_)
      return;
    if (this->impl_->source) {
      wl_event_source_remove(this->impl_->source);
      this->impl_->source = nullptr;
    }
    this->impl_.reset();
  }

  explicit operator bool() const {
    return this->impl_ && this->impl_->source;
  }

private:
  struct Impl {
    wl_event_source* source = nullptr;
    std::function<void()> callback;
  };

  std::unique_ptr<Impl> impl_;
};

class DamageRing {
public:
  DamageRing() : ring_(std::make_unique<wlr_damage_ring>()) {
    wlr_damage_ring_init(this->ring_.get());
  }

  ~DamageRing() {
    if (this->ring_)
      wlr_damage_ring_finish(this->ring_.get());
  }

  DamageRing(const DamageRing&) = delete;
  DamageRing& operator=(const DamageRing&) = delete;
  DamageRing(DamageRing&&) noexcept = default;
  DamageRing& operator=(DamageRing&&) noexcept = default;

  wlr_damage_ring* get() {
    return this->ring_.get();
  }

  const wlr_damage_ring* get() const {
    return this->ring_.get();
  }

private:
  std::unique_ptr<wlr_damage_ring> ring_;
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

template<typename Scalar>
Rect<Scalar> from_wlr_box(const wlr_box& box) {
  return {
    .x = static_cast<Scalar>(box.x),
    .y = static_cast<Scalar>(box.y),
    .width = static_cast<Scalar>(box.width),
    .height = static_cast<Scalar>(box.height),
  };
}

template<typename Scalar>
wlr_box to_wlr_box(const Rect<Scalar>& rect) {
  return {
    .x = static_cast<int>(rect.x),
    .y = static_cast<int>(rect.y),
    .width = static_cast<int>(rect.width),
    .height = static_cast<int>(rect.height),
  };
}

} // namespace ura::wlr

// The only remaining raw C idioms live in this boundary.
#define URA_WL_CONTAINER_OF(pointer, type, member) \
  reinterpret_cast<type*>( \
    reinterpret_cast<char*>(pointer) \
    - reinterpret_cast<std::uintptr_t>(&(reinterpret_cast<type*>(0)->member)) \
  )
