#include "view/protocols.hpp"
#include "core/wlr_headers.hpp"
#include "render/plugin.hpp"
#include "view/client.hpp"
#include "view/layer_shell.hpp"
#include "view/toplevel.hpp"
#include "util/flexible.hpp"
#include "core/app.hpp"
#include "seat/seat.hpp"
#include "lua/lua.hpp"
#include "core/app.hpp"
#include "core/wlr.hpp"
#include "view/protocols.hpp"
#include "view/client.hpp"
#include "view/layer_shell.hpp"
#include "view/popup.hpp"
#include "view/session_lock.hpp"
#include "view/toplevel.hpp"
#include "seat/seat.hpp"
#include "seat/cursor.hpp"
#include "seat/keyboard.hpp"
#include "seat/pointer.hpp"
#include "seat/tablet.hpp"
#include <algorithm>
#include <ranges>
#include "seat/text_input.hpp"
#include "lua/lua.hpp"
#include "view/protocols.hpp"

namespace ura {

void on_new_input(hierro::World& world, wlr_input_device* device);
void on_new_idle_inhibitor(
  hierro::World& world,
  wlr_idle_inhibitor_v1* inhibitor
);
void on_seat_request_cursor(
  hierro::World& world,
  wlr_seat_pointer_request_set_cursor_event* event
);
void on_seat_request_set_selection(
  hierro::World& world,
  wlr_seat_request_set_selection_event* event
);
void on_seat_request_set_primary_selection(
  hierro::World& world,
  wlr_seat_request_set_primary_selection_event* event
);
void on_seat_request_start_drag(
  hierro::World& world,
  wlr_seat_request_start_drag_event* event
);
void on_seat_start_drag(hierro::World& world);

void SeatState::init() {
  this->seat =
    wlr_seat_create(this->world->resource<WaylandState>().display, "seat0");
  this->signals.connect<wlr_input_device>(
    &this->world->resource<WaylandState>().backend->events.new_input,
    [world = this->world](wlr_input_device* device) {
      on_new_input(*world, device);
    }
  );
  this->signals.connect<wlr_seat_pointer_request_set_cursor_event>(
    &this->seat->events.request_set_cursor,
    [world = this->world](wlr_seat_pointer_request_set_cursor_event* event) {
      on_seat_request_cursor(*world, event);
    }
  );
  this->signals.connect<wlr_seat_request_set_selection_event>(
    &this->seat->events.request_set_selection,
    [world = this->world](wlr_seat_request_set_selection_event* event) {
      on_seat_request_set_selection(*world, event);
    }
  );
  this->signals.connect<wlr_seat_request_set_primary_selection_event>(
    &this->seat->events.request_set_primary_selection,
    [world = this->world](wlr_seat_request_set_primary_selection_event* event) {
      on_seat_request_set_primary_selection(*world, event);
    }
  );
  this->signals.connect<wlr_seat_request_start_drag_event>(
    &this->seat->events.request_start_drag,
    [world = this->world](wlr_seat_request_start_drag_event* event) {
      on_seat_request_start_drag(*world, event);
    }
  );
  this->signals.connect(&this->seat->events.start_drag, [world = this->world] {
    on_seat_start_drag(*world);
  });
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
}

void SeatState::focus_toplevel(entt::entity toplevel) {
  this->focus(Client::from(*this->world, toplevel));
}

void SeatState::focus_layer_shell(entt::entity layer_shell) {
  auto* shell = (*this->world).registry().try_get<LayerShell>(layer_shell);
  if (!shell || !shell->surface)
    return;
  this->focus(Client::from(*this->world, shell->surface->surface));
}

void SeatState::focus_lru() {
  auto mapped_toplevels = ToplevelView::all(*this->world)
    | std::views::filter([](auto v) { return v->mapped(); })
    | std::ranges::to<std::vector<Toplevel*>>();
  auto toplevel = std::max_element(
    mapped_toplevels.begin(),
    mapped_toplevels.end(),
    [](auto a, auto b) { return a->lru < b->lru; }
  );
  if (toplevel != mapped_toplevels.end())
    this->world->resource<SeatState>().focus_toplevel((*toplevel)->entity);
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

  if (this->idle) {
    this->idle = false;
    auto elapsed = std::chrono::duration<double>(
      std::chrono::steady_clock::now() - this->idle_since
    );
    auto args = flexible::create_table();
    args.set("idle", elapsed.count());

    for (auto& stage : this->idle_timeouts) {
      if (!stage.fired)
        continue;
      stage.fired = false;
      if (stage.on_resume)
        stage.on_resume();
    }
    this->world->resource<LuaState>().lua->emit_hook("resume", args);
  }
  this->restart_idle_timers();
}

void SeatState::set_idle_inhibitor(bool flag) {
  this->idle_inhibited = flag;
  wlr_idle_notifier_v1_set_inhibited(
    this->world->resource<SessionLockProtocolState>().idle_notifier,
    flag
  );
  if (flag)
    this->cancel_idle_timers();
  else
    this->restart_idle_timers();
}

void SeatState::clear_idle_timeouts() {
  this->cancel_idle_timers();
  this->idle_timeouts.clear();
  this->idle = false;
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
    it->timer = -1;
    it->on_idle = std::move(on_idle);
    it->on_resume = std::move(on_resume);
  } else {
    this->idle_timeouts.push_back(
      IdleTimeout {
        .name = std::move(name),
        .timeout = timeout,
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
    if (stage.timer != -1) {
      this->world->resource<RuntimeState>().dispatcher->clear_timer(
        stage.timer
      );
      stage.timer = -1;
    }
    stage.fired = false;
  }
}

void SeatState::restart_idle_timers() {
  this->cancel_idle_timers();
  if (this->idle_inhibited || this->idle)
    return;

  for (auto& stage : this->idle_timeouts) {
    if (stage.timeout.count() <= 0)
      continue;
    auto name = stage.name;
    stage.timer = this->world->resource<RuntimeState>().dispatcher->set_timeout(
      [this, name]() { this->on_idle_stage(name); },
      stage.timeout
    );
  }
}

void SeatState::on_idle_stage(const std::string& name) {
  auto it = std::ranges::find_if(this->idle_timeouts, [&name](auto& value) {
    return value.name == name;
  });
  if (it == this->idle_timeouts.end() || it->fired)
    return;

  it->fired = true;
  it->timer = -1;
  if (!this->idle) {
    this->idle = true;
    this->idle_since = std::chrono::steady_clock::now();
  }

  auto args = flexible::create_table();
  args.set("name", it->name);
  args.set("timeout", std::chrono::duration<double>(it->timeout).count());
  if (it->on_idle)
    it->on_idle();
  this->world->resource<LuaState>().lua->emit_hook("idle", args);
}

void SeatState::update_capability() {
  uint32_t caps = 0;
  if (
    !(*this->world).registry().view<Pointer>().empty()
    || !(*this->world).registry().view<Tablet>().empty()
  ) {
    caps |= WL_SEAT_CAPABILITY_POINTER;
  }
  if (!(*this->world).registry().view<Keyboard>().empty()) {
    caps |= WL_SEAT_CAPABILITY_KEYBOARD;
  }
  wlr_seat_set_capabilities(this->seat, caps);
}

void SeatState::attach_new_input(wlr_input_device* device) {
  // TODO: enable libinput lua plugins
  // This should be called before iterating devices,
  // which means it should be implemented by wlroots' libinput backend.
  // We could do nothing without wlroots impl that.

  // static auto libinput_plugin_loaded = false;
  // if (!libinput_plugin_loaded && wlr_input_device_is_libinput(device)) {
  //   auto handle = wlr_libinput_get_device_handle(device);
  //   auto context = libinput_device_get_context(handle);
  //   libinput_plugin_system_append_default_paths(context);
  //   if (libinput_plugin_system_load_plugins(
  //         context,
  //         LIBINPUT_PLUGIN_SYSTEM_FLAG_NONE
  //       )
  //       == 0) {
  //     libinput_plugin_loaded = true;
  //     log::info("LIBINPUT LUA PLUGINS LOADED");
  //   } else {
  //     log::error("FAILED TO LOAD LIBINPUT LUA PLUGINS");
  //   }
  // }

  switch (device->type) {
    case WLR_INPUT_DEVICE_KEYBOARD: {
      auto entity = this->world->spawn();
      (*this->world).registry().emplace<LuaUserdata>(entity);
      auto& keyboard = (*this->world).registry().emplace<Keyboard>(entity);
      keyboard.entity = entity;
      keyboard.world = this->world;
      keyboard.init(device);
      break;
    }
    case WLR_INPUT_DEVICE_POINTER: {
      this->world->resource<CursorState>().attach_device(device);
      auto entity = this->world->spawn();
      (*this->world).registry().emplace<LuaUserdata>(entity);
      auto& pointer = (*this->world).registry().emplace<Pointer>(entity);
      pointer.entity = entity;
      pointer.world = this->world;
      pointer.init(device);
      break;
    }
    case WLR_INPUT_DEVICE_TABLET: {
      this->world->resource<CursorState>().attach_device(device);
      auto entity = this->world->spawn();
      (*this->world).registry().emplace<LuaUserdata>(entity);
      auto& tablet = (*this->world).registry().emplace<Tablet>(entity);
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

  auto args = flexible::create_table();
  args.set("name", device->name);
  this->world->resource<LuaState>().lua->emit_hook("new-input", args);
}

uint32_t SeatState::get_modifiers() {
  uint32_t modifiers = 0u;
  auto keyboards = (*this->world).registry().view<Keyboard>();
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
} // namespace seat

void on_new_input(hierro::World& world, wlr_input_device* device) {
  world.resource<SeatState>().attach_new_input(device);
}

void on_new_idle_inhibitor(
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

} // namespace ura

#include "seat/seat.hpp"
#include "seat/seat.hpp"
#include "core/wlr_headers.hpp"
