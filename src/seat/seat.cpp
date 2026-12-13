#include "view/protocols.hpp"
#include "core/wlr_headers.hpp"
#include "render/plugin.hpp"
#include "view/client.hpp"
#include "view/layer_shell.hpp"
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
  auto client = this->focused_client();
  if (!client || client.value().type != SurfaceType::Toplevel)
    return nullptr;
  return client.value().toplevel();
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

// this function only handles keyboard focus. pointer focus is handled by cursor
void SeatState::unfocus() {
  auto client = this->focused_client();
  if (client) {
    if (client->type == SurfaceType::Toplevel)
      client->toplevel()->unfocus();
    else if (client->type == SurfaceType::LayerShell)
      layer_shell::unfocus(*this->world, client->entity);
    else if (client->type == SurfaceType::Popup)
      popup::unfocus(*this->world, client->entity);
    this->world->resource<CursorState>().set_xcursor("left_ptr");
  }
  this->logical_focused = entt::null;
  if (this->seat->keyboard_state.focused_surface)
    wlr_seat_keyboard_notify_clear_focus(seat);
  mark_script_snapshot_dirty(*this->world);
  keyboard::sync_shortcuts_inhibitor(*this->world);
  if (this->locked)
    pointer::sync_constraint(*this->world);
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
    this->unfocus();

  client.focus();
  if (client.type == SurfaceType::Toplevel)
    this->logical_focused = client.entity;
  else
    this->logical_focused = entt::null;
  mark_script_snapshot_dirty(*this->world);
  keyboard::sync_shortcuts_inhibitor(*this->world);
}

void SeatState::focus_toplevel(entt::entity toplevel) {
  this->focus(Client::from(*this->world, toplevel));
}

void SeatState::focus_layer_shell(entt::entity layer_shell) {
  auto* shell = (*this->world).try_get_mut<LayerShell>(layer_shell);
  if (!shell || !shell->surface)
    return;
  this->focus(Client::from(*this->world, shell->surface->surface));
}

void SeatState::focus_lru(entt::entity preferred_output) {
  auto mapped_toplevels = toplevel::all(*this->world)
    | std::views::filter([](auto v) { return v->mapped(); })
    | std::ranges::to<std::vector<Toplevel*>>();

  Toplevel* best = nullptr;
  auto consider = [&best](Toplevel* candidate) {
    if (!best || candidate->lru > best->lru)
      best = candidate;
  };
  if (preferred_output != entt::null) {
    for (auto* candidate : mapped_toplevels)
      if (candidate->output_entity() == preferred_output)
        consider(candidate);
  }
  if (!best) {
    for (auto* candidate : mapped_toplevels) consider(candidate);
  }

  if (best)
    this->world->resource<SeatState>().focus_toplevel(best->entity);
  else
    this->logical_focused = entt::null;
}

void SeatState::notify_idle_activity() {
  wake_outputs(*this->world);
  this->world->resource<CursorState>().notify_activity();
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
    auto args = glz::generic { { "idle.timeout", elapsed.count() } };

    for (auto& stage : this->idle_timeouts) {
      if (!stage.fired)
        continue;
      stage.fired = false;
      if (stage.on_resume)
        stage.on_resume();
    }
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
  auto interval = std::chrono::milliseconds(500);
  for (const auto& stage : this->idle_timeouts)
    if (stage.timeout.count() > 0)
      interval = std::min(interval, stage.timeout / 4);
  if (
    this->last_idle_timer_reset == std::chrono::steady_clock::time_point {}
    || now - this->last_idle_timer_reset >= interval
  ) {
    this->last_idle_timer_reset = now;
    this->restart_idle_timers();
  }
}

void SeatState::set_idle_inhibitor(bool flag) {
  this->idle_inhibited = flag;
  wlr_idle_notifier_v1_set_inhibited(
    this->world->resource<SessionLockProtocolState>().idle_notifier,
    flag
  );
  if (flag)
    this->cancel_idle_timers();
  else {
    this->last_idle_timer_reset = {};
    this->restart_idle_timers();
  }
}

void SeatState::clear_idle_timeouts() {
  this->cancel_idle_timers();
  this->idle_timeouts.clear();
  this->idle = false;
  this->last_idle_timer_reset = {};
}

void SeatState::add_idle_timeout(
  std::string name,
  std::chrono::milliseconds timeout,
  std::function<void()> on_idle,
  std::function<void()> on_resume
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
    this->restart_idle_timers();
    return;
  }

  if (it != this->idle_timeouts.end()) {
    it->timeout = timeout;
    it->fired = false;
    it->on_idle = std::move(on_idle);
    it->on_resume = std::move(on_resume);
  } else {
    this->idle_timeouts.push_back(
      IdleTimeout {
        .name = std::move(name),
        .timeout = timeout,
        .timer = {},
        .on_idle = std::move(on_idle),
        .on_resume = std::move(on_resume),
      }
    );
  }
  this->restart_idle_timers();
}

void SeatState::remove_idle_timeout(const std::string& name) {
  this->cancel_idle_timers();
  this->idle = false;
  this->last_idle_timer_reset = {};
  std::erase_if(this->idle_timeouts, [&name](auto& value) {
    return value.name == name;
  });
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
  if (it->on_idle)
    it->on_idle();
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
  uint32_t modifiers = 0u;
  auto keyboards = (*this->world).view<Keyboard>();
  for (auto entity : keyboards)
    modifiers |=
      wlr_keyboard_get_modifiers(keyboards.get<Keyboard>(entity).handle);
  return modifiers;
}

namespace seat {
  void init(hierro::World& world) {
    world.resource<SeatState>().init();
  }

  void focus_toplevel(hierro::World& world, entt::entity toplevel) {
    world.resource<SeatState>().focus_toplevel(toplevel);
  }

  void focus_layer_shell(hierro::World& world, entt::entity layer_shell) {
    world.resource<SeatState>().focus_layer_shell(layer_shell);
  }

  void unfocus(hierro::World& world) {
    world.resource<SeatState>().unfocus();
  }

  void focus_lru(hierro::World& world) {
    world.resource<SeatState>().focus_lru();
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

  uint32_t get_modifiers(hierro::World& world) {
    return world.resource<SeatState>().get_modifiers();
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
    auto& signals = world.resource<SeatState>().idle_inhibitors[inhibitor];
    signals.connect(&inhibitor->events.destroy, [&world, inhibitor] {
      world.resource<SeatState>().set_idle_inhibitor(false);
      world.resource<SeatState>().idle_inhibitors.erase(inhibitor);
    });
    world.resource<SeatState>().set_idle_inhibitor(true);
  }

} // namespace

} // namespace ura
