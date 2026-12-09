#include "internal/wlr_headers.hpp"
#include "view/frame_scheduling.hpp"
#include "view/view_queries.hpp"
#include "util/flexible.hpp"
#include "core/runtime_state.hpp"
#include "seat/seat_state.hpp"
#include "core/lua_state.hpp"
#include "core/wayland_state.hpp"
#include "view/shell_state.hpp"
#include "core/runtime.hpp"
#include "core/callback.hpp"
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
#include "core/lua.hpp"

namespace ura {
void SeatState::init() {
  this->seat = wlr_seat_create(wayland_state().display, "seat0");
  runtime_state().runtime->register_callback(
    &wayland_state().backend->events.new_input,
    on_new_input,
    nullptr
  );
  runtime_state().runtime->register_callback(
    &this->seat->events.request_set_cursor,
    on_seat_request_cursor,
    nullptr
  );
  runtime_state().runtime->register_callback(
    &this->seat->events.request_set_selection,
    on_seat_request_set_selection,
    nullptr
  );
  runtime_state().runtime->register_callback(
    &this->seat->events.request_set_primary_selection,
    on_seat_request_set_primary_selection,
    nullptr
  );
  runtime_state().runtime->register_callback(
    &this->seat->events.request_start_drag,
    on_seat_request_start_drag,
    nullptr
  );
  runtime_state().runtime->register_callback(
    &this->seat->events.start_drag,
    on_seat_start_drag,
    nullptr
  );
  cursor_state().init();
}

Toplevel* SeatState::focused_toplevel() {
  auto client = this->focused_client();
  if (!client || client.value().type != UraSurfaceType::Toplevel)
    return nullptr;
  return client.value().toplevel();
}

// only layer_shell and toplevel can be focused
std::optional<UraClient> SeatState::focused_client() {
  // Keep a logical focus independently from wlr_seat's keyboard surface. A
  // seat can temporarily have no keyboard (headless, device removal, session
  // lock) while a toplevel is still the active logical window.
  if (this->logical_focused != entt::null)
    return UraClient::from(this->logical_focused);
  if (!this->seat->keyboard_state.focused_surface)
    return {};
  auto client = UraClient::from(this->seat->keyboard_state.focused_surface);
  return client;
}

// this function only handles keyboard focus. pointer focus is handled by cursor
void SeatState::unfocus() {
  auto client = this->focused_client();
  if (client) {
    if (client->type == UraSurfaceType::Toplevel)
      client->toplevel()->unfocus();
    else if (client->type == UraSurfaceType::LayerShell)
      layer_shell::unfocus(world(), client->entity);
    else if (client->type == UraSurfaceType::Popup)
      popup::unfocus(world(), client->entity);
    cursor_state().set_xcursor("left_ptr");
  }
  this->logical_focused = entt::null;
  if (this->seat->keyboard_state.focused_surface)
    wlr_seat_keyboard_notify_clear_focus(seat);
}

void SeatState::focus(UraClient client) {
  if (
    !client.surface || client.type == UraSurfaceType::Popup
    || client.type == UraSurfaceType::SessionLock
    || client.type == UraSurfaceType::Null
    || client.type == UraSurfaceType::Unknown
  )
    return;

  auto focused = this->focused_client();
  if (focused && *focused == client)
    return;

  if (client.type == UraSurfaceType::Toplevel) {
    auto* toplevel = client.toplevel();
    if (
      !toplevel || !toplevel->handle->base->initialized || !toplevel->mapped()
    )
      return;
  }

  if (focused)
    this->unfocus();

  client.focus();
  if (client.type == UraSurfaceType::Toplevel)
    this->logical_focused = client.entity;
  else
    this->logical_focused = entt::null;
}

void SeatState::focus_toplevel(entt::entity toplevel) {
  this->focus(UraClient::from(toplevel));
}

void SeatState::focus_layer_shell(entt::entity layer_shell) {
  auto* shell = world().registry().try_get<LayerShell>(layer_shell);
  if (!shell || !shell->surface)
    return;
  this->focus(UraClient::from(shell->surface->surface));
}

void SeatState::focus_lru() {
  auto mapped_toplevels = toplevels(world())
    | std::views::filter([](auto v) { return v->mapped(); })
    | std::ranges::to<std::vector<Toplevel*>>();
  auto toplevel = std::max_element(
    mapped_toplevels.begin(),
    mapped_toplevels.end(),
    [](auto a, auto b) { return a->lru < b->lru; }
  );
  if (toplevel != mapped_toplevels.end())
    seat_state().focus_toplevel((*toplevel)->entity);
  else
    this->logical_focused = entt::null;
}

void SeatState::notify_idle_activity() {
  wake_outputs(world());
  cursor_state().notify_activity();
  wlr_idle_notifier_v1_notify_activity(shell_state().idle_notifier, this->seat);

  if (this->idle) {
    this->idle = false;
    auto elapsed = std::chrono::duration<double>(
      std::chrono::steady_clock::now() - this->idle_since
    );
    auto args = flexible::create_table();
    args.set("idle", elapsed.count());

    std::vector<sol::protected_function> callbacks;
    for (auto& stage : this->idle_timeouts) {
      if (!stage.fired)
        continue;
      stage.fired = false;
      if (stage.on_resume)
        callbacks.push_back(*stage.on_resume);
    }
    for (auto& callback : callbacks) {
      auto result = callback(args);
      if (!result.valid()) {
        sol::error err = result;
        log::error("[lua] idle resume callback: {}", err.what());
      }
    }
    lua_state().lua->emit_hook("resume", args);
  }
  this->restart_idle_timers();
}

void SeatState::set_idle_inhibitor(bool flag) {
  this->idle_inhibited = flag;
  wlr_idle_notifier_v1_set_inhibited(shell_state().idle_notifier, flag);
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
  std::optional<sol::protected_function> on_idle,
  std::optional<sol::protected_function> on_resume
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
      runtime_state().dispatcher->clear_timer(stage.timer);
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
    stage.timer = runtime_state().dispatcher->set_timeout(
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
  if (it->on_idle) {
    auto result = (*it->on_idle)(args);
    if (!result.valid()) {
      sol::error err = result;
      log::error("[lua] idle callback: {}", err.what());
    }
  }
  lua_state().lua->emit_hook("idle", args);
}

void SeatState::update_capability() {
  uint32_t caps = 0;
  if (
    !world().registry().view<Pointer>().empty()
    || !world().registry().view<Tablet>().empty()
  ) {
    caps |= WL_SEAT_CAPABILITY_POINTER;
  }
  if (!world().registry().view<Keyboard>().empty()) {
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
      auto entity = world().spawn();
      world().registry().emplace<LuaUserdata>(entity);
      auto& keyboard = world().registry().emplace<Keyboard>(entity);
      keyboard.entity = entity;
      keyboard.init(device);
      break;
    }
    case WLR_INPUT_DEVICE_POINTER: {
      cursor_state().attach_device(device);
      auto entity = world().spawn();
      world().registry().emplace<LuaUserdata>(entity);
      auto& pointer = world().registry().emplace<Pointer>(entity);
      pointer.entity = entity;
      pointer.init(device);
      break;
    }
    case WLR_INPUT_DEVICE_TABLET: {
      cursor_state().attach_device(device);
      auto entity = world().spawn();
      world().registry().emplace<LuaUserdata>(entity);
      auto& tablet = world().registry().emplace<Tablet>(entity);
      tablet.entity = entity;
      tablet.init(device);
      break;
    }
    case WLR_INPUT_DEVICE_TOUCH: {
      cursor_state().attach_device(device);
      break;
    }
    default:
      break;
  }

  seat_state().update_capability();

  auto args = flexible::create_table();
  args.set("name", device->name);
  lua_state().lua->emit_hook("new-input", args);
}

uint32_t SeatState::get_modifiers() {
  uint32_t modifiers = 0u;
  auto keyboards = world().registry().view<Keyboard>();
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

} // namespace ura
