#include "view/protocols.hpp"
#include "core/wlr_headers.hpp"
#include "render/plugin.hpp"
#include "view/client.hpp"
#include "view/layer_shell.hpp"
#include "view/output.hpp"
#include "view/toplevel.hpp"
#include "core/app.hpp"
#include "seat/seat.hpp"
#include "core/wlr.hpp"
#include "view/popup.hpp"
#include "view/session_lock.hpp"
#include "seat/cursor.hpp"
#include "seat/keyboard.hpp"
#include "seat/pointer.hpp"
#include "seat/tablet.hpp"
#include <algorithm>
#include <ranges>
#include "seat/text_input.hpp"
#include "script/events.hpp"
#include "script/plugin.hpp"

namespace ura {

namespace {

  void handle_new_input(hierro::World& world, wlr_input_device* device);
  void handle_new_idle_inhibitor(
    hierro::World& world,
    wlr_idle_inhibitor_v1* inhibitor
  );

} // namespace

void SeatState::init() {
  this->seat =
    wlr_seat_create(this->world->resource<WaylandState>().display, "seat0");
  this->signals.connect<wlr_input_device>(
    &this->world->resource<WaylandState>().backend->events.new_input,
    [world = this->world](wlr_input_device* device) {
      handle_new_input(*world, device);
    }
  );
  this->world->resource<CursorState>().init();
}

Toplevel* SeatState::focused_toplevel() {
  if (this->logical_focused != entt::null)
    return this->world->try_get_mut<Toplevel>(this->logical_focused);
  if (!this->seat || !this->seat->keyboard_state.focused_surface)
    return nullptr;
  return toplevel::from_surface(
    *this->world, this->seat->keyboard_state.focused_surface
  );
}

// only layer_shell and toplevel can be focused
std::optional<Client> SeatState::focused_client() {
  // Keep a logical focus independently from wlr_seat's keyboard surface. A
  // seat can temporarily have no keyboard (headless, device removal, session
  // lock) while a toplevel is still the active logical window.
  if (this->logical_focused != entt::null)
    return Client::from(*this->world, this->logical_focused);
  if (!this->seat->keyboard_state.focused_surface)
    return {};
  auto client =
    Client::from(*this->world, this->seat->keyboard_state.focused_surface);
  return client;
}

void SeatState::clear_focus_state(const std::optional<Client>& current) {
  if (current) {
    if (current->type == SurfaceType::Toplevel)
      current->toplevel()->unfocus();
    else if (current->type == SurfaceType::LayerShell)
      layer_shell::unfocus(*this->world, current->entity);
    else if (current->type == SurfaceType::Popup)
      popup::unfocus(*this->world, current->entity);
    this->world->resource<CursorState>().set_xcursor("left_ptr");
  }
  this->logical_focused = entt::null;
  if (this->seat->keyboard_state.focused_surface)
    wlr_seat_keyboard_notify_clear_focus(this->seat);
}

// this function only handles keyboard focus. pointer focus is handled by cursor
void SeatState::unfocus() {
  this->clear_focus_state(this->focused_client());
  keyboard::sync_shortcuts_inhibitor(*this->world);
  if (this->locked)
    pointer::sync_constraint(*this->world);
}

bool SeatState::set_locked(bool next_locked) {
  const bool changed = this->locked != next_locked;
  this->locked = next_locked;
  this->unfocus();
  if (next_locked) {
    if (auto* text_input = this->world->try_resource<TextInputState>())
      text_input->deactivate_input_method();
  }
  this->sync_idle_inhibitor();
  if (!next_locked && this->seat) {
    // Prefer a physical keyboard when re-entering desktop focus so unlocking
    // without typing cannot carry over stale state from a virtual keyboard.
    auto keyboards = this->world->view<Keyboard>();
    for (auto entity : keyboards) {
      auto& kb = keyboards.get<Keyboard>(entity);
      if (!kb.virt && kb.handle) {
        wlr_seat_set_keyboard(this->seat, kb.handle);
        break;
      }
    }
  }
  return changed;
}

void SeatState::focus(Client client) {
  if (
    !client.surface || client.type == SurfaceType::Popup
    || client.type == SurfaceType::SessionLock
    || client.type == SurfaceType::Null || client.type == SurfaceType::Unknown
  )
    return;

  auto focused = this->focused_client();
  if (focused && *focused == client)
    return;

  if (client.type == SurfaceType::Toplevel) {
    auto* toplevel = client.toplevel();
    if (
      !toplevel || !toplevel->handle->base->initialized || !toplevel->mapped()
    )
      return;
  }

  if (focused)
    this->clear_focus_state(focused);

  client.focus();
  if (client.type == SurfaceType::Toplevel)
    this->logical_focused = client.entity;
  else
    this->logical_focused = entt::null;
  keyboard::sync_shortcuts_inhibitor(*this->world);
  if (this->locked)
    pointer::sync_constraint(*this->world);
}

void SeatState::focus_toplevel(entt::entity toplevel) {
  this->focus(Client::from(*this->world, toplevel));
}

void SeatState::focus_layer_shell(entt::entity layer_shell) {
  this->focus(Client::from(*this->world, layer_shell));
}

void SeatState::focus_lru(entt::entity preferred_output) {
  Toplevel* best_preferred = nullptr;
  Toplevel* best_any = nullptr;
  auto view = this->world->view<Toplevel>();
  for (auto entity : view) {
    auto& candidate = view.get<Toplevel>(entity);
    if (!candidate.mapped())
      continue;
    if (!best_any || candidate.lru > best_any->lru)
      best_any = &candidate;
    if (
      preferred_output != entt::null
      && candidate.output_entity() == preferred_output
      && (!best_preferred || candidate.lru > best_preferred->lru)
    ) {
      best_preferred = &candidate;
    }
  }

  Toplevel* best = best_preferred ? best_preferred : best_any;
  if (best)
    this->focus_toplevel(best->entity);
  else
    this->logical_focused = entt::null;
}

void SeatState::notify_idle_activity() {
  output::wake_all(*this->world);
  wlr_idle_notifier_v1_notify_activity(
    this->world->resource<SessionLockProtocolState>().idle_notifier,
    this->seat
  );

  const bool resumed = this->idle;
  if (this->idle) {
    this->idle = false;
    auto elapsed = std::chrono::duration<double>(
      std::chrono::steady_clock::now() - this->idle_since
    );
    auto args = glz::generic { { "idle", elapsed.count() } };

    for (auto& stage : this->idle_timeouts)
      stage.fired = false;
    emit_compositor_event(*this->world, "idle.resume", std::move(args));
  }

  // Pointer motion can arrive at 500-1000 Hz while idle timeouts are
  // tens of seconds; re-arming every event is wasted timerfd updates.
  // Reset at most every min(500ms, shortest timeout / 4) -- short
  // timeouts still reset accurately -- and always on resume.
  if (resumed) {
    this->last_idle_timer_reset = std::chrono::steady_clock::now();
    this->restart_idle_timers();
    return;
  }
  if (this->idle_timeouts.empty())
    return;
  const auto now = std::chrono::steady_clock::now();
  if (
    this->last_idle_timer_reset == std::chrono::steady_clock::time_point {}
    || now - this->last_idle_timer_reset >= this->idle_reset_interval
  ) {
    this->last_idle_timer_reset = now;
    this->restart_idle_timers();
  }
}

void SeatState::recompute_idle_reset_interval() {
  auto interval = std::chrono::milliseconds(500);
  for (const auto& stage : this->idle_timeouts)
    if (stage.timeout.count() > 0)
      interval = std::min(interval, stage.timeout / 4);
  this->idle_reset_interval = interval;
}

void SeatState::set_idle_inhibitor(bool flag) {
  this->manual_idle_inhibited = flag;
  this->sync_idle_inhibitor();
}

void SeatState::sync_idle_inhibitor() {
  bool client_inhibited = false;
  for (const auto& [inhibitor, signals] : this->idle_inhibitors) {
    (void)signals;
    if (!inhibitor || !inhibitor->surface || !inhibitor->surface->mapped)
      continue;
    // Desktop idle inhibitors hidden behind a session lock must not keep the
    // screen awake (e.g. blocking post-lock DPMS off from DMS).
    if (
      this->locked
      && get_surface_type(inhibitor->surface) != SurfaceType::SessionLock
    )
      continue;
    client_inhibited = true;
    break;
  }
  const bool active = this->manual_idle_inhibited || client_inhibited;
  this->idle_inhibited = active;
  if (auto* lock_state = this->world->try_resource<SessionLockProtocolState>();
      lock_state && lock_state->idle_notifier) {
    wlr_idle_notifier_v1_set_inhibited(lock_state->idle_notifier, active);
  }
  if (active)
    this->cancel_idle_timers();
  else {
    this->last_idle_timer_reset = {};
    this->restart_idle_timers();
  }
}

void SeatState::clear_idle_timeouts() {
  this->cancel_idle_timers();
  this->idle_timeouts.clear();
  this->recompute_idle_reset_interval();
  this->idle = false;
  this->last_idle_timer_reset = {};
}

void SeatState::add_idle_timeout(
  std::string name,
  std::chrono::milliseconds timeout
) {
  if (name.empty())
    name = "default";
  this->cancel_idle_timers();
  this->idle = false;
  this->last_idle_timer_reset = {};

  auto it = std::ranges::find_if(this->idle_timeouts, [&name](auto& value) {
    return value.name == name;
  });
  if (timeout.count() <= 0) {
    if (it != this->idle_timeouts.end())
      this->idle_timeouts.erase(it);
    this->recompute_idle_reset_interval();
    this->restart_idle_timers();
    return;
  }

  if (it != this->idle_timeouts.end()) {
    it->timeout = timeout;
    it->fired = false;
  } else {
    this->idle_timeouts.push_back(
      IdleTimeout {
        .name = std::move(name),
        .timeout = timeout,
        .timer = {},
      }
    );
  }
  this->recompute_idle_reset_interval();
  this->restart_idle_timers();
}

void SeatState::remove_idle_timeout(const std::string& name) {
  this->cancel_idle_timers();
  this->idle = false;
  this->last_idle_timer_reset = {};
  std::erase_if(this->idle_timeouts, [&name](auto& value) {
    return value.name == name;
  });
  this->recompute_idle_reset_interval();
  this->restart_idle_timers();
}

bool SeatState::is_idle() const {
  return this->idle;
}

void SeatState::cancel_idle_timers() {
  for (auto& stage : this->idle_timeouts) {
    stage.timer.disarm();
    stage.fired = false;
  }
}

void SeatState::restart_idle_timers() {
  if (this->idle_inhibited || this->idle) {
    this->cancel_idle_timers();
    return;
  }
  auto* display = this->world->resource<WaylandState>().display;
  if (!display)
    return;
  auto* loop = wl_display_get_event_loop(display);

  for (auto& stage : this->idle_timeouts) {
    if (stage.timeout.count() <= 0)
      continue;
    // Create each timerfd once; later resets just re-arm it in place
    // (arm() updates the existing timerfd expiry). Recreating per call
    // made every pointer motion event destroy/recreate every timer.
    if (!stage.timer) {
      auto name = stage.name;
      if (!stage.timer.create(loop, [this, name] {
            this->handle_idle_stage(name);
          }))
        continue;
    }
    stage.timer.arm(stage.timeout);
  }
}

void SeatState::handle_idle_stage(const std::string& name) {
  auto it = std::ranges::find_if(this->idle_timeouts, [&name](auto& value) {
    return value.name == name;
  });
  if (it == this->idle_timeouts.end() || it->fired)
    return;

  it->fired = true;
  if (!this->idle) {
    this->idle = true;
    this->idle_since = std::chrono::steady_clock::now();
  }

  auto args = glz::generic {
    { "name", it->name },
    { "timeout", std::chrono::duration<double>(it->timeout).count() },
  };
  emit_compositor_event(*this->world, "idle.timeout", std::move(args));
}

void SeatState::update_capability() {
  uint32_t caps = 0;
  if (
    !(*this->world).view<Pointer>().empty()
    || !(*this->world).view<Tablet>().empty()
  ) {
    caps |= WL_SEAT_CAPABILITY_POINTER;
  }
  if (!(*this->world).view<Keyboard>().empty()) {
    caps |= WL_SEAT_CAPABILITY_KEYBOARD;
  }
  wlr_seat_set_capabilities(this->seat, caps);
}

void SeatState::attach_new_input(wlr_input_device* device) {
  switch (device->type) {
    case WLR_INPUT_DEVICE_KEYBOARD: {
      auto entity = this->world->spawn();
      auto& keyboard = (*this->world).emplace<Keyboard>(entity);
      keyboard.entity = entity;
      keyboard.world = this->world;
      keyboard.init(device);
      break;
    }
    case WLR_INPUT_DEVICE_POINTER: {
      this->world->resource<CursorState>().attach_device(device);
      auto entity = this->world->spawn();
      auto& pointer = (*this->world).emplace<Pointer>(entity);
      pointer.entity = entity;
      pointer.world = this->world;
      pointer.init(device);
      break;
    }
    case WLR_INPUT_DEVICE_TABLET: {
      this->world->resource<CursorState>().attach_device(device);
      auto entity = this->world->spawn();
      auto& tablet = (*this->world).emplace<Tablet>(entity);
      tablet.entity = entity;
      tablet.world = this->world;
      tablet.init(device);
      break;
    }
    case WLR_INPUT_DEVICE_TOUCH: {
      this->world->resource<CursorState>().attach_device(device);
      break;
    }
    default:
      break;
  }

  this->world->resource<SeatState>().update_capability();

  emit_compositor_event(
    *this->world,
    "seat.input_add",
    glz::generic { { "name", device->name ? device->name : "" } }
  );
}

uint32_t SeatState::get_modifiers() {
  // Prefer physical keyboards so a virtual keyboard whose release was dropped
  // while locked cannot leave modifiers stuck for keybinding matching.
  uint32_t physical_modifiers = 0u;
  uint32_t all_modifiers = 0u;
  bool has_physical = false;
  auto keyboards = (*this->world).view<Keyboard>();
  for (auto entity : keyboards) {
    auto& kb = keyboards.get<Keyboard>(entity);
    if (!kb.handle)
      continue;
    auto mods = wlr_keyboard_get_modifiers(kb.handle);
    all_modifiers |= mods;
    if (!kb.virt) {
      has_physical = true;
      physical_modifiers |= mods;
    }
  }
  return has_physical ? physical_modifiers : all_modifiers;
}

namespace seat {
  void focus_toplevel(hierro::World& world, entt::entity toplevel) {
    world.resource<SeatState>().focus_toplevel(toplevel);
  }

  void notify_idle_activity(hierro::World& world) {
    world.resource<SeatState>().notify_idle_activity();
  }

  void set_idle_inhibitor(hierro::World& world, bool flag) {
    world.resource<SeatState>().set_idle_inhibitor(flag);
  }

  void remove_idle_timeout(hierro::World& world, const std::string& name) {
    world.resource<SeatState>().remove_idle_timeout(name);
  }

  void clear_idle_timeouts(hierro::World& world) {
    world.resource<SeatState>().clear_idle_timeouts();
  }

  bool is_idle(hierro::World& world) {
    return world.resource<SeatState>().is_idle();
  }

  void install_idle_inhibitor(
    hierro::World& world,
    wlr_idle_inhibit_manager_v1* manager
  ) {
    world.resource<SeatState>().signals.connect<wlr_idle_inhibitor_v1>(
      &manager->events.new_inhibitor,
      [&world](wlr_idle_inhibitor_v1* inhibitor) {
        handle_new_idle_inhibitor(world, inhibitor);
      }
    );
  }
} // namespace seat

namespace {

  void handle_new_input(hierro::World& world, wlr_input_device* device) {
    world.resource<SeatState>().attach_new_input(device);
  }

  void handle_new_idle_inhibitor(
    hierro::World& world,
    wlr_idle_inhibitor_v1* inhibitor
  ) {
    auto& seat = world.resource<SeatState>();
    auto& signals = seat.idle_inhibitors[inhibitor];
    signals.connect(&inhibitor->events.destroy, [&world, inhibitor] {
      auto& seat = world.resource<SeatState>();
      seat.idle_inhibitors.erase(inhibitor);
      seat.sync_idle_inhibitor();
    });
    seat.sync_idle_inhibitor();
  }

} // namespace

} // namespace ura
