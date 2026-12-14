#pragma once

#include "core/entity.hpp"
#include "core/wlr_fwd.hpp"

struct wlr_backend;
struct wlr_renderer;
struct wl_event_loop;

extern "C" {

// Creates the hierro Vulkan compositor renderer.
struct wlr_renderer* ura_renderer_create(struct wlr_backend* backend);

struct wlr_renderer* ura_hierro_renderer_create(struct wlr_backend* backend);

} // extern "C"

namespace ura {

// Upper bound for waiting on the retire timeline (2 s). A stalled GPU must
// never hang the compositor main thread forever.
inline constexpr uint64_t kRetireWaitTimeoutNs = 2'000'000'000ULL;

struct RenderState {
  wlr_renderer* renderer = nullptr;
  wlr_allocator* allocator = nullptr;
};

// Gives the renderer the Wayland event loop it uses to poll the retire
// timeline while GPU resources are waiting to be released.
void bind_render_event_loop(RenderState& state, struct wl_event_loop* loop);

// True while GPU resources (retired wlr_buffers, deferred handles) await
// release. The event loop uses it to decide whether polling is worth it.
bool has_retired(RenderState& state);

// Defers `buffer`'s unlock until GPU work submitted so far has completed.
// The call consumes one reference: the caller must hold a lock, which the
// retire poller releases without waiting for another rendered frame.
void retire_buffer(RenderState& state, struct wlr_buffer* buffer);

// Releases every deferred resource whose GPU work has completed. Retired
// wlr_buffers are unlocked here, which is what lets their clients receive
// wl_buffer.release. Returns true when anything was freed, so callers can
// flush Wayland clients immediately.
bool collect_retired(RenderState& state);

} // namespace ura
