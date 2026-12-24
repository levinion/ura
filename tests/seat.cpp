#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <memory>
#include <mutex>
#include <sys/socket.h>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "core/app.hpp"
#include "core/entity.hpp"
#include "core/wlr_headers.hpp"
#include "scene/scene.hpp"
#include "scene/animator.hpp"
#include "script/engine.hpp"
#include "script/events.hpp"
#include "script/host.hpp"
#include "script/plugin.hpp"
#include "seat/cursor.hpp"
#include "seat/keyboard.hpp"
#include "seat/seat.hpp"
#include "seat/text_input.hpp"
#include "util/keybinding.hpp"
#include "view/protocols.hpp"
#include "view/output.hpp"
#include "view/surface_extensions.hpp"
#include "view/toplevel.hpp"

extern "C" {
#include <wlr/backend/headless.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_idle_notify_v1.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_seat.h>
#include <xkbcommon/xkbcommon.h>
}

namespace {

using namespace std::chrono_literals;
using ura::ScriptEngine;

struct Fixture {
  wl_display* display = nullptr;
  wl_event_loop* loop = nullptr;
  wlr_backend* backend = nullptr;
  wlr_output* output = nullptr;
  wlr_output_layout* layout = nullptr;
  wlr_seat* seat = nullptr;
  wlr_keyboard* kb = nullptr;
  wlr_cursor* cursor = nullptr;
  std::unique_ptr<hierro::World> world;
  ura::Keyboard* self = nullptr;
  entt::entity kb_entity = entt::null;
  ura::ScriptEngine* engine_ptr = nullptr;
  std::unique_ptr<ScriptEngine> engine_owned;
  std::vector<std::string> hits;
  std::mutex hits_mutex;
  std::condition_variable hits_cv;

  ~Fixture() {
    if (self) {
      self->stop_keybind_repeat();
      self->listeners.clear();
    }
    if (backend)
      wlr_backend_destroy(backend);
    if (seat)
      wlr_seat_destroy(seat);
    if (layout)
      wlr_output_layout_destroy(layout);
    if (cursor)
      wlr_cursor_destroy(cursor);
    if (kb)
      std::free(kb);
    if (display)
      wl_display_destroy(display);
  }

  void hit(const std::string& name) {
    {
      std::scoped_lock lock(hits_mutex);
      hits.push_back(name);
    }
    hits_cv.notify_all();
  }

  bool wait_hits(std::size_t count, std::chrono::milliseconds timeout) {
    std::unique_lock lock(hits_mutex);
    return hits_cv.wait_for(lock, timeout, [&] {
      return hits.size() >= count;
    });
  }

  void pump_for(std::chrono::milliseconds duration) {
    auto deadline = std::chrono::steady_clock::now() + duration;
    while (std::chrono::steady_clock::now() < deadline) {
      wl_event_loop_dispatch(loop, 10);
    }
  }
};

bool key_id(const char* chord, uint64_t& id) {
  auto parsed = ura::util::get_keybinding_id(chord);
  if (!parsed)
    return false;
  id = *parsed;
  return true;
}

bool setup(Fixture& fx) {
  fx.display = wl_display_create();
  if (!fx.display)
    return false;
  fx.loop = wl_display_get_event_loop(fx.display);
  fx.backend = wlr_headless_backend_create(fx.loop);
  if (!fx.backend)
    return false;
  fx.output = wlr_headless_add_output(fx.backend, 1280, 800);
  if (!fx.output)
    return false;
  fx.layout = wlr_output_layout_create(fx.display);
  wlr_output_layout_add(fx.layout, fx.output, 0, 0);
  fx.seat = wlr_seat_create(fx.display, "seat0");
  if (!fx.seat)
    return false;

  fx.kb = static_cast<wlr_keyboard*>(std::calloc(1, sizeof(wlr_keyboard)));
  if (!fx.kb)
    return false;
  wl_signal_init(&fx.kb->events.modifiers);
  wl_signal_init(&fx.kb->events.key);
  wl_signal_init(&fx.kb->events.keymap);
  wl_signal_init(&fx.kb->events.repeat_info);
  wl_signal_init(&fx.kb->base.events.destroy);
  fx.kb->base.type = WLR_INPUT_DEVICE_KEYBOARD;
  static char keyboard_name[] = "test-keyboard";
  fx.kb->base.name = keyboard_name;

  fx.cursor = wlr_cursor_create();
  if (!fx.cursor)
    return false;
  // No output layout attach: without a renderer the output cursor path
  // asserts. Cursor motion paths under test only read cursor->x/y.

  fx.world = std::make_unique<hierro::World>();
  auto& world = *fx.world;

  auto& wayland = world.ensure_resource<ura::WaylandState>();
  wayland.display = fx.display;
  wayland.backend = fx.backend;
  wayland.output_layout = fx.layout;

  auto& seat = world.ensure_resource<ura::SeatState>();
  seat.world = &world;
  seat.seat = fx.seat;

  auto& idle = world.ensure_resource<ura::SessionLockProtocolState>();
  idle.idle_notifier = wlr_idle_notifier_v1_create(fx.display);

  auto& cursor = world.ensure_resource<ura::CursorState>();
  cursor.world = &world;
  cursor.cursor = fx.cursor;
  cursor.cursor_mgr = wlr_xcursor_manager_create(nullptr, 24);
  cursor.visible = true;

  world.ensure_resource<ura::InputProtocolsState>();
  world.ensure_resource<ura::TextInputState>();
  world.ensure_resource<ura::Scene>(world);
  world.ensure_resource<ura::SurfaceExtensionsState>(world);

  fx.engine_owned = std::make_unique<ScriptEngine>(ura::ScriptOptions {});
  fx.engine_ptr = fx.engine_owned.get();

  auto& script = world.ensure_resource<ura::ScriptState>();
  script.engine_alias = fx.engine_ptr;
  script.world = &world;

  fx.kb_entity = ura::spawn_entity(world);
  auto& keyboard = world.emplace<ura::Keyboard>(fx.kb_entity);
  keyboard.world = &world;
  keyboard.entity = fx.kb_entity;
  keyboard.handle = fx.kb;
  fx.kb->data = ura::entity_to_userdata(fx.kb_entity);
  fx.self = &keyboard;

  auto xkb_context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
  if (!xkb_context)
    return false;
  auto xkb_keymap = xkb_keymap_new_from_names(
    xkb_context,
    nullptr,
    XKB_KEYMAP_COMPILE_NO_FLAGS
  );
  if (!xkb_keymap) {
    xkb_context_unref(xkb_context);
    return false;
  }
  wlr_keyboard_set_keymap(fx.kb, xkb_keymap);
  xkb_keymap_unref(xkb_keymap);
  xkb_context_unref(xkb_context);
  wlr_keyboard_set_repeat_info(fx.kb, 40, 300);
  keyboard.keybind_repeat_rate = 40;
  keyboard.keybind_repeat_delay = 300;
  wlr_seat_set_keyboard(fx.seat, fx.kb);
  keyboard.listeners.connect<wlr_keyboard_key_event>(
    &fx.kb->events.key,
    [&fx](wlr_keyboard_key_event* event) { fx.self->process_key(event); }
  );
  return true;
}

void send_key(Fixture& fx, uint32_t keycode, wl_keyboard_key_state state) {
  wlr_keyboard_key_event event {
    .time_msec = 0,
    .keycode = keycode,
    .update_state = false,
    .state = state,
  };
  fx.self->process_key(&event);
}

void set_modifiers(
  Fixture& fx,
  uint32_t depressed,
  uint32_t latched = 0,
  uint32_t locked = 0,
  uint32_t group = 0
) {
  // xkbcommon group argument is the layout group index.
  xkb_state_update_mask(
    fx.kb->xkb_state,
    depressed,
    latched,
    locked,
    0,
    0,
    group
  );
  fx.kb->modifiers.depressed = depressed;
  fx.kb->modifiers.latched = latched;
  fx.kb->modifiers.locked = locked;
  fx.kb->modifiers.group = group;
}

uint32_t mod_bit(xkb_mod_index_t index) {
  return 1u << index;
}

bool test_keyboard_config() {
  Fixture fx;
  if (!setup(fx))
    return false;
  auto& seat = fx.world->resource<ura::SeatState>();
  auto& keyboard = fx.self;

  // 'a' is keycode 30 (xkeycode 38) in the default us layout.
  auto before_state = fx.kb->xkb_state;
  auto sym_before = xkb_state_key_get_one_sym(before_state, 38);
  bool baseline = sym_before == XKB_KEY_a && fx.kb->keymap != nullptr;

  seat.keyboard_repeat_rate = 25;
  seat.keyboard_repeat_delay = 400;
  seat.keyboard_layout_configured = true;
  seat.keyboard_layout = "us";
  seat.keyboard_variant = "";
  seat.keyboard_options = "";
  keyboard->apply_config();

  auto after_state = fx.kb->xkb_state;
  // set_keymap rebuilds the state; the new state must be live and usable.
  auto sym_after =
    after_state ? xkb_state_key_get_one_sym(after_state, 38) : XKB_KEY_NoSymbol;
  bool ok = baseline && after_state != nullptr && sym_after == XKB_KEY_a
    && fx.kb->keymap != nullptr && fx.kb->repeat_info.rate == 25
    && fx.kb->repeat_info.delay == 400 && keyboard->keybind_repeat_rate == 25
    && keyboard->keybind_repeat_delay == 400;
  (void)before_state;

  // A bogus layout must not invalidate the live state.
  seat.keyboard_layout = "no-such-layout-xyz";
  keyboard->apply_config();
  ok = ok && fx.kb->xkb_state != nullptr
    && xkb_state_key_get_one_sym(fx.kb->xkb_state, 38) == XKB_KEY_a;
  return ok;
}

bool test_keyboard_locked_and_repeat() {
  Fixture fx;
  if (!setup(fx))
    return false;
  auto& world = *fx.world;
  auto& seat = world.resource<ura::SeatState>();
  auto& script = world.resource<ura::ScriptState>();

  auto bind = [&](
                const char* chord,
                const char* command,
                bool repeat,
                bool locked,
                bool release
              ) {
    uint64_t id = 0;
    if (!key_id(chord, id))
      return false;
    script.keybinds[id] = ura::ScriptState::KeybindBinding {
      .command = command,
      .repeat = repeat,
      .locked = locked,
      .release = release,
    };
    return true;
  };

  // Keycodes (libinput): a=30, b=48, c=46, d=32, e=18, r=27, "3"=4.
  constexpr uint32_t kKeyA = 30;
  constexpr uint32_t kKeyB = 48;
  constexpr uint32_t kKeyC = 46;
  constexpr uint32_t kKeyD = 32;
  constexpr uint32_t kKeyR = 19; // libinput keycode; xkeycode = 27 = "r"
  constexpr uint32_t kKey3 = 4;

  auto super_index = xkb_keymap_mod_get_index(fx.kb->keymap, XKB_MOD_NAME_LOGO);
  auto shift_index =
    xkb_keymap_mod_get_index(fx.kb->keymap, XKB_MOD_NAME_SHIFT);
  uint32_t super_bit = mod_bit(super_index);
  uint32_t shift_bit = mod_bit(shift_index);

  (void)fx.engine_ptr->eval(
    R"JS(import { createExtensionApi } from 'ura';
const api = createExtensionApi('seat-keyboard-test');
globalThis.__seat_hits = [];
const hit = (name) => { globalThis.__seat_hits.push(name); };
api.registerCommand('hit.press', { handler: () => hit('press') });
api.registerCommand('hit.rel', { handler: () => hit('release') });
api.registerCommand('hit.locked', { handler: () => hit('locked') });
api.registerCommand('hit.locked_rel', { handler: () => hit('locked_release') });
api.registerCommand('hit.repeat', { handler: () => hit('repeat') });
api.registerCommand('hit.unshifted', { handler: () => hit('unshifted') });
globalThis.__ura_eval_result = 'bound';
)JS"
  );
  // Engine is synchronous on the main thread.

  if (
    !bind("super+a", "hit.press", false, false, false)
    || !bind("super+b", "hit.rel", false, false, true)
    || !bind("super+c", "hit.locked", false, true, false)
    || !bind("super+d", "hit.locked_rel", false, true, true)
    || !bind("super+r", "hit.repeat", true, false, false)
    || !bind("super+shift+3", "hit.unshifted", false, false, false)
  )
    return false;
  (void)bind;

  // Handlers append to globalThis.__seat_hits in the engine realm; read it
  // back with one eval after the event loop has drained (jobs are serial).
  auto js_hits = [&]() {
    auto value = fx.engine_ptr->eval(
      "globalThis.__ura_eval_result = (globalThis.__seat_hits || []).join(',');"
    );
    return value ? *value : value.error().message;
  };

  // Unlocked press.
  set_modifiers(fx, super_bit);
  send_key(fx, kKeyA, WL_KEYBOARD_KEY_STATE_PRESSED);
  send_key(fx, kKeyA, WL_KEYBOARD_KEY_STATE_RELEASED);

  // Unlocked release-only binding: press must not fire, release must.
  send_key(fx, kKeyB, WL_KEYBOARD_KEY_STATE_PRESSED);
  send_key(fx, kKeyB, WL_KEYBOARD_KEY_STATE_RELEASED);

  // Locked: normal and release-only bindings are blocked.
  seat.locked = true;
  send_key(fx, kKeyA, WL_KEYBOARD_KEY_STATE_PRESSED);
  send_key(fx, kKeyA, WL_KEYBOARD_KEY_STATE_RELEASED);
  send_key(fx, kKeyB, WL_KEYBOARD_KEY_STATE_PRESSED);
  send_key(fx, kKeyB, WL_KEYBOARD_KEY_STATE_RELEASED);

  // Locked: locked press and locked release fire.
  send_key(fx, kKeyC, WL_KEYBOARD_KEY_STATE_PRESSED);
  send_key(fx, kKeyC, WL_KEYBOARD_KEY_STATE_RELEASED);
  send_key(fx, kKeyD, WL_KEYBOARD_KEY_STATE_PRESSED);
  send_key(fx, kKeyD, WL_KEYBOARD_KEY_STATE_RELEASED);
  seat.locked = false;

  // Shift+3 fallback: Super+Shift held, level-0 keysym is '3'.
  set_modifiers(fx, super_bit | shift_bit);
  send_key(fx, kKey3, WL_KEYBOARD_KEY_STATE_PRESSED);
  send_key(fx, kKey3, WL_KEYBOARD_KEY_STATE_RELEASED);
  // Repeat: fast rate so several timers fire within the pump window.
  set_modifiers(fx, super_bit);
  fx.self->set_repeat(50, 10);
  send_key(fx, kKeyR, WL_KEYBOARD_KEY_STATE_PRESSED);
  fx.pump_for(120ms);
  send_key(fx, kKeyR, WL_KEYBOARD_KEY_STATE_RELEASED);
  auto after_release = js_hits();
  fx.pump_for(60ms);
  bool repeat_stopped = js_hits() == after_release;

  auto joined = js_hits();
  auto count = [&](const char* name) {
    std::size_t n = 0;
    std::size_t pos = 0;
    std::string target = name;
    while (pos <= joined.size()) {
      auto next = joined.find(',', pos);
      auto token = joined.substr(
        pos,
        next == std::string::npos ? std::string::npos : next - pos
      );
      if (token == target)
        ++n;
      if (next == std::string::npos)
        break;
      pos = next + 1;
    }
    return n;
  };

  std::fprintf(
    stderr,
    "hits=[%s] repeat_stopped=%d\n",
    joined.c_str(),
    repeat_stopped ? 1 : 0
  );
  return count("press") == 1 && count("release") == 1 && count("locked") == 1
    && count("locked_release") == 1 && count("unshifted") == 1
    && count("repeat") >= 3 && repeat_stopped;
}

bool test_keybind_ignores_lock_modifiers() {
  Fixture fx;
  if (!setup(fx))
    return false;
  auto& world = *fx.world;
  auto& cursor = world.resource<ura::CursorState>();
  auto& script = world.resource<ura::ScriptState>();

  auto bind = [&](const char* chord, const char* command) {
    auto id = ura::util::get_keybinding_id(chord);
    if (!id)
      return false;
    script.keybinds[*id] = ura::ScriptState::KeybindBinding {
      .command = command,
      .repeat = false,
      .locked = false,
      .release = false,
    };
    return true;
  };

  auto eval_sync = [&](const char* code) {
    auto value = fx.engine_ptr->eval(code);
    return value ? *value : value.error().message;
  };
  if (
    eval_sync(
      R"JS(import { createExtensionApi } from 'ura';
const api = createExtensionApi('keybind-lock-test');
globalThis.__lock_hits = [];
const hit = (name) => { globalThis.__lock_hits.push(name); };
api.registerCommand('lock.three', { handler: () => hit('three') });
api.registerCommand('lock.ctrl_four', { handler: () => hit('ctrl_four') });
api.registerCommand('lock.shift_o', { handler: () => hit('shift_o') });
api.registerCommand('lock.o', { handler: () => hit('o') });
api.registerCommand('lock.mouse', { handler: () => hit('mouse') });
api.registerCommand('lock.wheel', { handler: () => hit('wheel') });
globalThis.__ura_eval_result = 'bound';
)JS"
    )
    != "bound"
  )
    return false;

  if (
    !bind("super+shift+3", "lock.three")
    || !bind("super+ctrl+shift+4", "lock.ctrl_four")
    || !bind("super+shift+o", "lock.shift_o")
    || !bind("super+o", "lock.o")
    || !bind("super+mouse_left", "lock.mouse")
    || !bind("super+wheel_down", "lock.wheel")
  )
    return false;

  auto super_index =
    xkb_keymap_mod_get_index(fx.kb->keymap, XKB_MOD_NAME_LOGO);
  auto shift_index =
    xkb_keymap_mod_get_index(fx.kb->keymap, XKB_MOD_NAME_SHIFT);
  auto ctrl_index =
    xkb_keymap_mod_get_index(fx.kb->keymap, XKB_MOD_NAME_CTRL);
  auto caps_index =
    xkb_keymap_mod_get_index(fx.kb->keymap, XKB_MOD_NAME_CAPS);
  auto mod2_index =
    xkb_keymap_mod_get_index(fx.kb->keymap, XKB_MOD_NAME_NUM);
  if (
    super_index == XKB_MOD_INVALID || shift_index == XKB_MOD_INVALID
    || ctrl_index == XKB_MOD_INVALID || caps_index == XKB_MOD_INVALID
    || mod2_index == XKB_MOD_INVALID
  )
    return false;
  const uint32_t super_bit = mod_bit(super_index);
  const uint32_t shift_bit = mod_bit(shift_index);
  const uint32_t ctrl_bit = mod_bit(ctrl_index);
  const uint32_t caps_bit = mod_bit(caps_index);
  const uint32_t mod2_bit = mod_bit(mod2_index);

  // libinput keycodes: "3"=4, "4"=5, o=24.
  constexpr uint32_t kKey3 = 4;
  constexpr uint32_t kKey4 = 5;
  constexpr uint32_t kKeyO = 24;

  // Caps Lock and Num Lock active in the effective modifier mask must not
  // change the lookup IDs for these chords.
  set_modifiers(
    fx,
    super_bit | shift_bit | caps_bit | mod2_bit,
    0,
    caps_bit | mod2_bit
  );
  send_key(fx, kKey3, WL_KEYBOARD_KEY_STATE_PRESSED);
  send_key(fx, kKey3, WL_KEYBOARD_KEY_STATE_RELEASED);
  send_key(fx, kKeyO, WL_KEYBOARD_KEY_STATE_PRESSED);
  send_key(fx, kKeyO, WL_KEYBOARD_KEY_STATE_RELEASED);

  set_modifiers(
    fx,
    super_bit | ctrl_bit | shift_bit | caps_bit | mod2_bit,
    0,
    caps_bit | mod2_bit
  );
  send_key(fx, kKey4, WL_KEYBOARD_KEY_STATE_PRESSED);
  send_key(fx, kKey4, WL_KEYBOARD_KEY_STATE_RELEASED);

  set_modifiers(
    fx, super_bit | caps_bit | mod2_bit, 0, caps_bit | mod2_bit
  );
  send_key(fx, kKeyO, WL_KEYBOARD_KEY_STATE_PRESSED);
  send_key(fx, kKeyO, WL_KEYBOARD_KEY_STATE_RELEASED);

  // Real locked Caps Lock makes Shift+o report lowercase 'o'; the physical
  // chord super+shift+o must still match.
  set_modifiers(fx, super_bit | shift_bit, 0, caps_bit);
  send_key(fx, kKeyO, WL_KEYBOARD_KEY_STATE_PRESSED);
  send_key(fx, kKeyO, WL_KEYBOARD_KEY_STATE_RELEASED);

  // Caps Lock without Shift likewise reports uppercase 'O' for super+o.
  set_modifiers(fx, super_bit, 0, caps_bit);
  send_key(fx, kKeyO, WL_KEYBOARD_KEY_STATE_PRESSED);
  send_key(fx, kKeyO, WL_KEYBOARD_KEY_STATE_RELEASED);

  // Num Lock alone must not break super+shift+3 either.
  set_modifiers(fx, super_bit | shift_bit | mod2_bit, 0, mod2_bit);
  send_key(fx, kKey3, WL_KEYBOARD_KEY_STATE_PRESSED);
  send_key(fx, kKey3, WL_KEYBOARD_KEY_STATE_RELEASED);

  // Mouse button and wheel lookups ignore lock modifiers too.
  set_modifiers(
    fx, super_bit | caps_bit | mod2_bit, 0, caps_bit | mod2_bit
  );
  wlr_pointer_button_event press {
    .pointer = nullptr,
    .time_msec = 0,
    .button = BTN_LEFT,
    .state = WL_POINTER_BUTTON_STATE_PRESSED,
  };
  cursor.process_button(&press);
  wlr_pointer_button_event release = press;
  release.state = WL_POINTER_BUTTON_STATE_RELEASED;
  cursor.process_button(&release);

  wlr_pointer_axis_event axis {};
  axis.orientation = WL_POINTER_AXIS_VERTICAL_SCROLL;
  axis.source = WL_POINTER_AXIS_SOURCE_WHEEL;
  axis.delta = 15.0;
  axis.delta_discrete = 1;
  cursor.process_axis(&axis);

  auto joined = eval_sync(
    "globalThis.__ura_eval_result = (globalThis.__lock_hits || []).join(',');"
  );
  auto count = [&](const char* name) {
    std::size_t n = 0;
    std::size_t pos = 0;
    std::string target = name;
    while (pos <= joined.size()) {
      auto next = joined.find(',', pos);
      auto token = joined.substr(
        pos,
        next == std::string::npos ? std::string::npos : next - pos
      );
      if (token == target)
        ++n;
      if (next == std::string::npos)
        break;
      pos = next + 1;
    }
    return n;
  };
  return count("three") == 2 && count("ctrl_four") == 1
    && count("shift_o") == 2 && count("o") == 2 && count("mouse") == 1
    && count("wheel") == 1;
}

entt::entity spawn_fake_toplevel(Fixture& fx) {
  auto& world = *fx.world;
  auto fake_toplevel =
    static_cast<wlr_xdg_toplevel*>(std::calloc(1, sizeof(wlr_xdg_toplevel)));
  auto fake_surface =
    static_cast<wlr_surface*>(std::calloc(1, sizeof(wlr_surface)));
  auto fake_role =
    static_cast<wlr_xdg_surface*>(std::calloc(1, sizeof(wlr_xdg_surface)));
  if (!fake_toplevel || !fake_surface || !fake_role)
    return entt::null;
  fake_surface->mapped = true;
  fake_surface->current.width = 400;
  fake_surface->current.height = 300;
  wl_list_init(&fake_surface->current.subsurfaces_below);
  wl_list_init(&fake_surface->current.subsurfaces_above);
  pixman_region32_init_rect(&fake_surface->input_region, 0, 0, 400, 300);
  wlr_addon_set_init(&fake_surface->addons);
  fake_role->surface = fake_surface;
  fake_role->role = WLR_XDG_SURFACE_ROLE_TOPLEVEL;
  fake_role->initialized = true;
  wl_list_init(&fake_role->popups);
  fake_toplevel->base = fake_role;
  fake_toplevel->base->initialized = false;
  wl_signal_init(&fake_surface->events.destroy);
  wl_signal_init(&fake_surface->events.commit);
  wl_signal_init(&fake_surface->events.map);
  wl_signal_init(&fake_surface->events.unmap);
  wl_signal_init(&fake_surface->events.new_subsurface);

  int fds[2] = { -1, -1 };
  if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0)
    return entt::null;
  auto* client = wl_client_create(fx.display, fds[0]);
  if (!client)
    return entt::null;
  fake_surface->resource =
    wl_resource_create(client, &wl_surface_interface, 4, 0);
  if (!fake_surface->resource)
    return entt::null;
  wl_resource_set_user_data(fake_surface->resource, fake_surface);

  auto entity = ura::spawn_entity(world);
  auto& toplevel = world.emplace<ura::Toplevel>(entity);
  toplevel.entity = entity;
  toplevel.world = &world;
  toplevel.handle = fake_toplevel;
  world.emplace<ura::SceneNode>(entity);
  world.emplace<ura::SurfaceContent>(entity);
  world.emplace<ura::Visibility>(entity, ura::Visibility { .visible = true });
  world.emplace<ura::Opacity>(entity);
  world.emplace<ura::ZOrder>(
    entity,
    ura::ZOrder { .layer = ura::SceneLayer::Normal, .order = 0 }
  );
  world.emplace<ura::WindowTags>(entity);
  auto& scene = world.resource<ura::Scene>();
  scene.attach_toplevel(
    entity,
    ura::Rect<double> { .x = 100, .y = 100, .width = 400, .height = 300 },
    ura::WindowTags {},
    ura::ZOrder { .layer = ura::SceneLayer::Normal, .order = 0 }
  );
  scene.set_visible(entity, true);
  return entity;
}

bool test_cursor_drag_and_theme() {
  Fixture fx;
  if (!setup(fx))
    return false;
  auto& world = *fx.world;
  auto& cursor = world.resource<ura::CursorState>();
  auto& seat = world.resource<ura::SeatState>();

  cursor.set_theme("default", 24);
  bool theme_ok = cursor.visible && cursor.get_size() == 24;

  cursor.set_theme("default", 0);
  theme_ok = theme_ok && cursor.visible && cursor.get_size() == 24;

  cursor.set_theme("default", -5);
  theme_ok = theme_ok && cursor.visible && cursor.get_size() == 24;
  if (!theme_ok)
    return false;

  auto entity = spawn_fake_toplevel(fx);
  if (entity == entt::null)
    return false;
  auto& toplevel = world.get_mut<ura::Toplevel>(entity);
  auto& scene = world.resource<ura::Scene>();

  cursor.cursor->x = 300;
  cursor.cursor->y = 250;
  ura::cursor::process_motion(world, 0, 0, 0, 0, 0);
  if (
    seat.seat->pointer_state.focused_surface != toplevel.handle->base->surface
  )
    return false;

  // Press without a mouse keybind consuming it increments the counter.
  wlr_pointer_button_event press {
    .pointer = nullptr,
    .time_msec = 0,
    .button = BTN_LEFT,
    .state = WL_POINTER_BUTTON_STATE_PRESSED,
  };
  cursor.process_button(&press);
  if (cursor.pressed_buttons != 1)
    return false;

  cursor.begin_move(entity);
  if (
    cursor.grab.entity != entity || cursor.grab.resizing
    || cursor.grab.button != BTN_LEFT
    || seat.seat->pointer_state.focused_surface != nullptr
  )
    return false;

  // Move updates visual SceneNode bounds at subpixel precision and defers the
  // layout target commit until button release.
  cursor.cursor->x = 360.5;
  cursor.cursor->y = 290.25;
  ura::cursor::process_motion(world, 0, 60.5, 40.25, 60.5, 40.25);
  auto visual = scene.node_bounds(entity);
  if (visual.x != 160.5 || visual.y != 140.25)
    return false;
  auto target = toplevel.layout().target;
  if (target.x != 100 || target.y != 100)
    return false;

  // Releasing an unrelated button must not terminate the grab.
  wlr_pointer_button_event right_press = press;
  right_press.button = BTN_RIGHT;
  cursor.process_button(&right_press);
  wlr_pointer_button_event right_release = right_press;
  right_release.state = WL_POINTER_BUTTON_STATE_RELEASED;
  cursor.process_button(&right_release);
  if (cursor.grab.entity != entity)
    return false;

  // Release of the initiating button commits the final integer position once
  // and ends the grab without leaking to the client path.
  cursor.cursor->x = 360;
  cursor.cursor->y = 290;
  ura::cursor::process_motion(world, 0, -0.5, -0.25, -0.5, -0.25);
  wlr_pointer_button_event release = press;
  release.state = WL_POINTER_BUTTON_STATE_RELEASED;
  cursor.process_button(&release);
  if (
    cursor.pressed_buttons != 0 || cursor.grab.entity != entt::null
    || seat.seat->pointer_state.focused_surface
      != toplevel.handle->base->surface
  )
    return false;
  target = toplevel.layout().target;
  if (target.x != 160 || target.y != 140)
    return false;

  // Resize path: press in the top-left quadrant and drag. Top-left MUST stay
  // completely anchored at (160, 140) and only bottom-right moves; client
  // buffer resize is deferred until release.
  cursor.process_button(&press);
  cursor.cursor->x = 180; // top-left quadrant of 160..560 x 140..440
  cursor.cursor->y = 160;
  cursor.begin_resize(entity);
  if (
    cursor.grab.entity != entity || !cursor.grab.resizing
    || cursor.grab.button != BTN_LEFT
  )
    return false;
  cursor.cursor->x = 240; // +60 dx
  cursor.cursor->y = 200; // +40 dy
  ura::cursor::process_motion(world, 0, 60, 40, 60, 40);
  visual = scene.node_bounds(entity);
  if (
    visual.x != 160 || visual.y != 140 || visual.width != 460
    || visual.height != 340
  )
    return false;
  if (
    toplevel.layout().target.width != 400
    || toplevel.layout().target.height != 300
  )
    return false;
  cursor.process_button(&release);
  if (cursor.grab.entity != entt::null)
    return false;
  target = toplevel.layout().target;
  if (
    target.x != 160 || target.y != 140 || target.width != 460
    || target.height != 340
  )
    return false;

  // Unmap clears an active grab on the next motion.
  cursor.process_button(&press);
  cursor.begin_move(entity);
  if (cursor.grab.entity != entity)
    return false;
  world.get_mut<ura::Visibility>(entity).visible = false;
  cursor.cursor->x += 10;
  ura::cursor::process_motion(world, 0, 10, 0, 10, 0);
  if (cursor.grab.entity != entt::null)
    return false;
  cursor.process_button(&release);
  return cursor.pressed_buttons == 0;
}

auto make_eval_sync(Fixture& fx) {
  return [&fx](const char* code) {
    auto value = fx.engine_ptr->eval(code);
    return value ? *value : value.error().message;
  };
}

bool test_cursor_drag_events() {
  Fixture fx;
  if (!setup(fx))
    return false;
  auto& world = *fx.world;
  auto& cursor = world.resource<ura::CursorState>();
  auto eval_sync = make_eval_sync(fx);
  // emit_compositor_event delivers through ScriptState::engine (the
  // owning pointer); the fixture only sets engine_alias by default.
  world.resource<ura::ScriptState>().engine = std::move(fx.engine_owned);
  fx.engine_ptr = world.resource<ura::ScriptState>().engine.get();
  if (
    eval_sync(
      "import { createExtensionApi } from 'ura';"
      "const api = createExtensionApi('drag-test');"
      "globalThis.__drag_events = [];"
      "api.on('*', (data, name) =>"
      " globalThis.__drag_events.push(name + ':' + JSON.stringify(data)));"
      "globalThis.__ura_eval_result = 'ok';"
    )
    != "ok"
  )
    return false;

  auto entity = spawn_fake_toplevel(fx);
  if (entity == entt::null)
    return false;

  wlr_pointer_button_event press {
    .pointer = nullptr,
    .time_msec = 0,
    .button = BTN_LEFT,
    .state = WL_POINTER_BUTTON_STATE_PRESSED,
  };
  wlr_pointer_button_event release = press;
  release.state = WL_POINTER_BUTTON_STATE_RELEASED;

  cursor.cursor->x = 300;
  cursor.cursor->y = 250;
  cursor.process_button(&press);
  cursor.begin_move(entity);
  cursor.process_button(&release);

  cursor.process_button(&press);
  cursor.begin_resize(entity);
  cursor.process_button(&release);

  // Unmap while grabbed ends the drag on the next motion.
  cursor.process_button(&press);
  cursor.begin_move(entity);
  world.get_mut<ura::Visibility>(entity).visible = false;
  cursor.cursor->x += 10;
  ura::cursor::process_motion(world, 0, 10, 0, 10, 0);
  cursor.process_button(&release);

  auto events = eval_sync(
    "globalThis.__ura_eval_result = globalThis.__drag_events.join('|');"
  );
  auto count = [&](std::string_view needle) {
    std::size_t found = 0;
    std::size_t at = 0;
    while ((at = events.find(needle, at)) != std::string::npos) {
      ++found;
      at += needle.size();
    }
    return found;
  };
  return count("window.drag_start:") == 3 && count("window.drag_end:") == 3
    && count("\"kind\":\"move\"") == 4 && count("\"kind\":\"resize\"") == 2
    && count("\"id\":") >= 6;
}

bool test_swipe_events() {
  Fixture fx;
  if (!setup(fx))
    return false;
  auto& world = *fx.world;
  auto& cursor = world.resource<ura::CursorState>();
  auto& seat = world.resource<ura::SeatState>();
  auto eval_sync = make_eval_sync(fx);
  world.resource<ura::ScriptState>().engine = std::move(fx.engine_owned);
  fx.engine_ptr = world.resource<ura::ScriptState>().engine.get();
  if (
    eval_sync(
      "import { createExtensionApi } from 'ura';"
      "const api = createExtensionApi('swipe-test');"
      "globalThis.__swipe_events = [];"
      "api.on('*', (data, name) =>"
      " globalThis.__swipe_events.push(name + ':' + JSON.stringify(data)));"
      "globalThis.__ura_eval_result = 'ok';"
    )
    != "ok"
  )
    return false;

  wlr_pointer_swipe_begin_event begin { .pointer = nullptr,
                                        .time_msec = 1,
                                        .fingers = 3 };
  wlr_pointer_swipe_update_event update { .pointer = nullptr,
                                          .time_msec = 2,
                                          .fingers = 3,
                                          .dx = 12.5,
                                          .dy = -4.0 };
  wlr_pointer_swipe_end_event end { .pointer = nullptr,
                                    .time_msec = 3,
                                    .cancelled = false };
  cursor.handle_swipe_begin(&begin);
  cursor.handle_swipe_update(&update);
  cursor.handle_swipe_end(&end);

  seat.locked = true;
  wlr_pointer_swipe_begin_event locked_begin { .pointer = nullptr,
                                               .time_msec = 4,
                                               .fingers = 2 };
  cursor.handle_swipe_begin(&locked_begin);
  seat.locked = false;

  auto events = eval_sync(
    "globalThis.__ura_eval_result = globalThis.__swipe_events.join('|');"
  );
  auto count = [&](std::string_view needle) {
    std::size_t found = 0;
    std::size_t at = 0;
    while ((at = events.find(needle, at)) != std::string::npos) {
      ++found;
      at += needle.size();
    }
    return found;
  };
  return count("seat.swipe_begin:") == 1 && count("\"fingers\":3") == 2
    && count("\"dx\":12.5") == 1 && count("seat.swipe_end:") == 1
    && count("\"cancelled\":false") == 1;
}

bool test_tag_switch_lru() {
  Fixture fx;
  if (!setup(fx))
    return false;
  auto& world = *fx.world;
  auto& seat = world.resource<ura::SeatState>();

  world.ensure_resource<ura::Animator>(world.resource<ura::Scene>());

  auto out_entity = ura::spawn_entity(world);
  auto& output = world.emplace<ura::Output>(out_entity);
  output.handle = fx.output;
  output.name = "TEST-1";
  world.emplace<ura::OutputTags>(
    out_entity,
    ura::OutputTags { .values = { *ura::Tag::parse_or_default(":1") } }
  );

  // A real (socketpair) client so wlroots focus calls against the
  // fake surfaces marshal against a valid wl_client/resource instead
  // of dereferencing nulls.
  int client_fds[2] = { -1, -1 };
  if (socketpair(AF_UNIX, SOCK_STREAM, 0, client_fds) != 0)
    return false;
  auto* fake_client = wl_client_create(fx.display, client_fds[0]);
  if (!fake_client)
    return false;

  auto make_window = [&](uint64_t lru, const char* tag) -> entt::entity {
    auto* fake_surface =
      static_cast<wlr_surface*>(std::calloc(1, sizeof(wlr_surface)));
    fake_surface->mapped = true;
    wlr_addon_set_init(&fake_surface->addons);
    fake_surface->resource =
      wl_resource_create(fake_client, &wl_surface_interface, 4, 0);
    if (fake_surface->resource)
      wl_resource_set_user_data(fake_surface->resource, fake_surface);
    wl_signal_init(&fake_surface->events.destroy);
    wl_signal_init(&fake_surface->events.commit);
    wl_signal_init(&fake_surface->events.map);
    wl_signal_init(&fake_surface->events.unmap);
    wl_signal_init(&fake_surface->events.new_subsurface);
    auto* fake_role =
      static_cast<wlr_xdg_surface*>(std::calloc(1, sizeof(wlr_xdg_surface)));
    fake_role->surface = fake_surface;
    fake_role->role = WLR_XDG_SURFACE_ROLE_TOPLEVEL;
    fake_role->initialized = true;
    auto* fake_xdg_client =
      static_cast<wlr_xdg_client*>(std::calloc(1, sizeof(wlr_xdg_client)));
    fake_xdg_client->client = fake_client;
    fake_role->client = fake_xdg_client;
    wl_list_init(&fake_role->popups);
    wl_list_init(&fake_role->configure_list);
    // wlroots sends configure events on these resources during
    // focus; the socketpair peer never reads, so a queued dummy
    // resource is enough to keep the send paths safe.
    static uint32_t next_resource_id = 10;
    fake_role->resource = wl_resource_create(
      fake_client,
      &wl_surface_interface,
      4,
      next_resource_id++
    );
    if (fake_role->resource)
      wl_resource_set_user_data(fake_role->resource, fake_role);
    auto* fake_toplevel =
      static_cast<wlr_xdg_toplevel*>(std::calloc(1, sizeof(wlr_xdg_toplevel)));
    fake_toplevel->base = fake_role;
    fake_toplevel->base->initialized = true;
    fake_toplevel->resource = wl_resource_create(
      fake_client,
      &wl_surface_interface,
      4,
      next_resource_id++
    );
    if (fake_toplevel->resource)
      wl_resource_set_user_data(fake_toplevel->resource, fake_toplevel);

    auto entity = ura::spawn_entity(world);
    auto& toplevel = world.emplace<ura::Toplevel>(entity);
    toplevel.entity = entity;
    toplevel.world = &world;
    toplevel.handle = fake_toplevel;
    toplevel.foreign_handle = static_cast<wlr_foreign_toplevel_handle_v1*>(
      std::calloc(1, sizeof(wlr_foreign_toplevel_handle_v1))
    );
    wl_list_init(&toplevel.foreign_handle->resources);
    wl_list_init(&toplevel.foreign_handle->outputs);
    wl_list_init(&toplevel.foreign_handle->link);
    toplevel.foreign_handle->manager =
      static_cast<wlr_foreign_toplevel_manager_v1*>(
        std::calloc(1, sizeof(wlr_foreign_toplevel_manager_v1))
      );
    toplevel.foreign_handle->manager->event_loop =
      wl_display_get_event_loop(fx.display);
    wl_list_init(&toplevel.foreign_handle->manager->resources);
    wl_list_init(&toplevel.foreign_handle->manager->toplevels);
    toplevel.decoration = nullptr;
    toplevel.lru = lru;
    world.emplace<ura::SceneNode>(entity);
    world.emplace<ura::SurfaceContent>(entity);
    world.emplace<ura::Visibility>(entity, ura::Visibility { .visible = true });
    world.emplace<ura::Opacity>(entity);
    world.emplace<ura::ZOrder>(
      entity,
      ura::ZOrder { .layer = ura::SceneLayer::Normal, .order = 0 }
    );
    auto tags = ura::WindowTags {};
    tags.values = { *ura::Tag::parse_or_default(tag) };
    world.emplace<ura::WindowTags>(entity, tags);
    world.resource<ura::Scene>().attach_toplevel(
      entity,
      ura::Rect<double> { .x = 100, .y = 100, .width = 400, .height = 300 },
      tags,
      ura::ZOrder { .layer = ura::SceneLayer::Normal, .order = 0 }
    );
    world.resource<ura::Scene>().set_visible(entity, true);
    return entity;
  };

  auto window_a = make_window(100, ":1");
  auto window_b = make_window(200, ":1");
  auto& top_a = world.get<ura::Toplevel>(window_a);
  auto& top_b = world.get<ura::Toplevel>(window_b);

  seat.focus_toplevel(window_b);
  if (seat.focused_toplevel() != &top_b)
    return false;
  const auto lru_a = top_a.lru;
  const auto lru_b = top_b.lru;
  if (!(lru_b > lru_a))
    return false;

  // Switch away: both unmap without mid-loop refocus or LRU stomping.
  ura::output::set_tags(
    world,
    out_entity,
    { *ura::Tag::parse_or_default(":2") }
  );
  if (seat.focused_toplevel() != nullptr)
    return false;
  if (top_a.lru != lru_a || top_b.lru != lru_b)
    return false;

  // Switch back: maps suppress focus (so A's historical lru is not
  // stomped by a mid-loop map-focus), then one focus_lru(entity)
  // restores the historical winner (B), whose legit refocus may
  // re-stamp its own lru.
  ura::output::set_tags(
    world,
    out_entity,
    { *ura::Tag::parse_or_default(":1") }
  );
  return seat.focused_toplevel() == &top_b && top_a.lru == lru_a
    && top_b.lru >= lru_b;
}

bool test_input_partial_config() {
  Fixture fx;
  if (!setup(fx))
    return false;
  auto& seat = fx.world->resource<ura::SeatState>();

  // The partial-merge policy lives in WorldScriptHost. Mirror it here against
  // SeatState directly: handlers only assign present fields.
  seat.pointer_accel_speed = 0.5;
  seat.pointer_accel_profile = "flat";
  seat.pointer_natural_scroll = false;

  ura::PointerConfig first;
  first.accel_speed = 0.25;
  if (first.accel_speed)
    seat.pointer_accel_speed = first.accel_speed;
  if (!first.accel_profile.empty())
    seat.pointer_accel_profile = first.accel_profile;
  if (first.natural_scroll)
    seat.pointer_natural_scroll = first.natural_scroll;
  bool ok = seat.pointer_accel_speed && *seat.pointer_accel_speed == 0.25
    && seat.pointer_accel_profile == "flat" && seat.pointer_natural_scroll
    && !*seat.pointer_natural_scroll;

  ura::PointerConfig second;
  second.accel_profile = "adaptive";
  second.natural_scroll = true;
  if (second.accel_speed)
    seat.pointer_accel_speed = second.accel_speed;
  if (!second.accel_profile.empty())
    seat.pointer_accel_profile = second.accel_profile;
  if (second.natural_scroll)
    seat.pointer_natural_scroll = second.natural_scroll;
  ok = ok && seat.pointer_accel_speed && *seat.pointer_accel_speed == 0.25
    && seat.pointer_accel_profile == "adaptive" && seat.pointer_natural_scroll
    && *seat.pointer_natural_scroll;

  seat.touchpad_tap_to_click = true;
  seat.touchpad_natural_scroll = true;
  seat.touchpad_disable_while_typing = false;
  seat.touchpad_accel_speed = 0.0;

  ura::TouchpadConfig pad_first;
  pad_first.natural_scroll = false;
  if (pad_first.tap_to_click)
    seat.touchpad_tap_to_click = pad_first.tap_to_click;
  if (pad_first.natural_scroll)
    seat.touchpad_natural_scroll = pad_first.natural_scroll;
  if (pad_first.disable_while_typing)
    seat.touchpad_disable_while_typing = pad_first.disable_while_typing;
  if (pad_first.accel_speed)
    seat.touchpad_accel_speed = pad_first.accel_speed;
  ok = ok && seat.touchpad_tap_to_click && *seat.touchpad_tap_to_click
    && seat.touchpad_natural_scroll && !*seat.touchpad_natural_scroll
    && seat.touchpad_disable_while_typing
    && !*seat.touchpad_disable_while_typing && seat.touchpad_accel_speed
    && *seat.touchpad_accel_speed == 0.0;

  ura::TouchpadConfig pad_second;
  pad_second.accel_speed = 0.75;
  if (pad_second.tap_to_click)
    seat.touchpad_tap_to_click = pad_second.tap_to_click;
  if (pad_second.natural_scroll)
    seat.touchpad_natural_scroll = pad_second.natural_scroll;
  if (pad_second.disable_while_typing)
    seat.touchpad_disable_while_typing = pad_second.disable_while_typing;
  if (pad_second.accel_speed)
    seat.touchpad_accel_speed = pad_second.accel_speed;
  ok = ok && seat.touchpad_accel_speed && *seat.touchpad_accel_speed == 0.75
    && seat.touchpad_tap_to_click && *seat.touchpad_tap_to_click;
  return ok;
}

} // namespace

bool test_virtual_keyboard_enter() {
  Fixture fx;
  if (!setup(fx))
    return false;
  auto& world = *fx.world;
  auto& seat = world.resource<ura::SeatState>();

  // Baseline: the fixture's hand-built keyboard never refreshed capabilities.
  if (seat.seat->capabilities & WL_SEAT_CAPABILITY_KEYBOARD)
    return false;
  if (seat.seat->keyboard_state.focused_surface != nullptr)
    return false;

  // A mapped toplevel that is logically focused before any keyboard exists
  // (the first-window-after-empty-desktop case).
  auto fake_toplevel =
    static_cast<wlr_xdg_toplevel*>(std::calloc(1, sizeof(wlr_xdg_toplevel)));
  auto fake_surface =
    static_cast<wlr_surface*>(std::calloc(1, sizeof(wlr_surface)));
  auto fake_role =
    static_cast<wlr_xdg_surface*>(std::calloc(1, sizeof(wlr_xdg_surface)));
  if (!fake_toplevel || !fake_surface || !fake_role)
    return false;
  fake_surface->mapped = true;
  fake_role->surface = fake_surface;
  fake_role->role = WLR_XDG_SURFACE_ROLE_TOPLEVEL;
  fake_role->initialized = true;
  fake_toplevel->base = fake_role;
  // notify_enter links a destroy listener into the surface signal lists;
  // a calloc'd wlr_surface has zeroed (invalid) lists.
  wl_signal_init(&fake_surface->events.destroy);
  wl_signal_init(&fake_surface->events.commit);
  wl_signal_init(&fake_surface->events.map);
  wl_signal_init(&fake_surface->events.unmap);
  wl_signal_init(&fake_surface->events.new_subsurface);

  // notify_enter resolves the surface's client through its wl_resource;
  // give the fake surface a real one (leaked with the test process).
  int fds[2];
  if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0)
    return false;
  auto* client = wl_client_create(fx.display, fds[0]);
  if (!client)
    return false;
  fake_surface->resource =
    wl_resource_create(client, &wl_surface_interface, 4, 0);
  if (!fake_surface->resource)
    return false;
  wl_resource_set_user_data(fake_surface->resource, fake_surface);

  auto entity = ura::spawn_entity(world);
  auto& toplevel = world.emplace<ura::Toplevel>(entity);
  toplevel.entity = entity;
  toplevel.world = &world;
  toplevel.handle = fake_toplevel;
  world.emplace<ura::SceneNode>(entity);
  world.emplace<ura::SurfaceContent>(entity);
  world.emplace<ura::Visibility>(entity, ura::Visibility { .visible = true });
  world.emplace<ura::Opacity>(entity);
  world.emplace<ura::ZOrder>(
    entity,
    ura::ZOrder { .layer = ura::SceneLayer::Normal, .order = 0 }
  );
  world.emplace<ura::WindowTags>(entity);
  auto& scene = world.resource<ura::Scene>();
  scene.attach_toplevel(
    entity,
    ura::Rect<double> { .x = 10, .y = 10, .width = 400, .height = 300 },
    ura::WindowTags {},
    ura::ZOrder { .layer = ura::SceneLayer::Normal, .order = 0 }
  );
  scene.set_visible(entity, true);
  seat.logical_focused = entity;

  // Fabricate a virtual keyboard and run the real connect handler. The
  // object is intentionally leaked: Keyboard::init wired listeners into its
  // signals and the process exits right after the assertions.
  auto* vkbd = static_cast<wlr_virtual_keyboard_v1*>(
    std::calloc(1, sizeof(wlr_virtual_keyboard_v1))
  );
  if (!vkbd)
    return false;
  vkbd->keyboard.base.type = WLR_INPUT_DEVICE_KEYBOARD;
  wl_signal_init(&vkbd->keyboard.events.key);
  wl_signal_init(&vkbd->keyboard.events.modifiers);
  wl_signal_init(&vkbd->keyboard.events.keymap);
  wl_signal_init(&vkbd->keyboard.events.repeat_info);
  wl_signal_init(&vkbd->keyboard.base.events.destroy);

  ura::keyboard::handle_new_virtual_keyboard(world, vkbd);

  bool capability =
    (seat.seat->capabilities & WL_SEAT_CAPABILITY_KEYBOARD) != 0;
  bool entered = seat.seat->keyboard_state.focused_surface == fake_surface;
  return capability && entered;
}

bool test_keybind_dispatch_flush() {
  Fixture fx;
  if (!setup(fx))
    return false;
  auto& world = *fx.world;
  auto& state = world.resource<ura::ScriptState>();

  auto eval_sync = [&](const char* code) {
    auto value = fx.engine_ptr->eval(code);
    return value ? *value : value.error().message;
  };

  auto bound = eval_sync(
    "import { createExtensionApi } from 'ura';"
    "const api = createExtensionApi('flush-test');"
    "globalThis.__flush_hits = [];"
    "api.registerCommand('hit.flush', { handler: () => { globalThis.__flush_hits.push('hit'); } });"
    "globalThis.__ura_eval_result = 'bound';"
  );
  if (bound != "bound")
    return false;

  auto id = ura::util::get_keybinding_id("super+g");
  if (!id)
    return false;
  state.keybinds[*id] = ura::ScriptState::KeybindBinding {
    .command = "hit.flush",
    .repeat = false,
    .locked = false,
    .release = false,
  };

  // Keybind dispatch runs synchronously on the main thread with live queries
  // (no snapshot flush required).
  if (!ura::dispatch_script_keybinding(world, *id))
    return false;
  return eval_sync(
           "globalThis.__ura_eval_result = (globalThis.__flush_hits || []).join(',');"
         )
    == "hit";
}

// `window.toggle_fullscreen` must change the window geometry, not just the
// flag: move/resize to the output's full logical geometry and restore the
// previous target when leaving fullscreen (floating windows restore
// immediately; tiled ones are retiled by the layout plugin).
bool test_toplevel_fullscreen_geometry() {
  Fixture fx;
  if (!setup(fx))
    return false;
  auto& world = *fx.world;
  auto& scene = world.resource<ura::Scene>();
  world.ensure_resource<ura::Animator>(scene);

  // The fixture's headless output is 1280x800 at 0,0 in the layout.
  auto output_entity = ura::spawn_entity(world);
  world.emplace<ura::Output>(output_entity).handle = fx.output;

  const ura::Rect<double> original { 100, 100, 400, 300 };
  auto make_toplevel = [&](ura::SceneLayer layer) -> ura::Toplevel& {
    auto entity = ura::spawn_entity(world);
    auto& toplevel = world.registry().emplace<ura::Toplevel>(entity);
    toplevel.world = &world;
    toplevel.entity = entity;
    scene.attach_toplevel(
      entity,
      original,
      ura::WindowTags { { *ura::Tag::parse_or_default("1") } },
      ura::ZOrder { ura::SceneLayer::Normal, 0 }
    );
    scene.set_visible(entity, true);
    scene.set_layer(entity, layer);
    return toplevel;
  };
  auto layer_of = [&scene](ura::Toplevel& toplevel) {
    return scene.get<ura::ZOrder>(toplevel.entity).layer;
  };
  auto fullscreen_target = [](ura::Toplevel& toplevel) {
    auto target = toplevel.layout().target;
    return target.x == 0 && target.y == 0 && target.width == 1280
      && target.height == 800;
  };
  auto original_target = [&](ura::Toplevel& toplevel) {
    auto target = toplevel.layout().target;
    return target.x == original.x && target.y == original.y
      && target.width == original.width && target.height == original.height;
  };

  // Tiled window: fullscreen covers the output on SceneLayer::Fullscreen;
  // leaving puts it back on Normal (the layout plugin retiles it).
  auto& tiled = make_toplevel(ura::SceneLayer::Normal);
  tiled.set_fullscreen(true);
  if (
    !tiled.is_fullscreen() || layer_of(tiled) != ura::SceneLayer::Fullscreen
    || !fullscreen_target(tiled)
  ) {
    std::cerr << "tiled fullscreen layer/geometry failed\n";
    return false;
  }
  tiled.set_fullscreen(false);
  // Tiled geometry is the layout plugin's job (layout.js retiles on the
  // window.fullscreen event); C++ only restores the layer.
  if (tiled.is_fullscreen() || layer_of(tiled) != ura::SceneLayer::Normal) {
    std::cerr << "tiled restore layer failed\n";
    return false;
  }

  // Floating window: the pre-fullscreen layer and its own geometry come back.
  auto& floating = make_toplevel(ura::SceneLayer::Floating);
  floating.set_fullscreen(true);
  if (
    !floating.is_fullscreen()
    || layer_of(floating) != ura::SceneLayer::Fullscreen
    || !fullscreen_target(floating)
  ) {
    std::cerr << "floating fullscreen layer/geometry failed\n";
    return false;
  }
  floating.set_fullscreen(false);
  if (
    floating.is_fullscreen() || layer_of(floating) != ura::SceneLayer::Floating
    || !original_target(floating)
  ) {
    std::cerr << "floating restore layer/geometry failed\n";
    return false;
  }

  // A second cycle re-saves state instead of reusing the first snapshot.
  floating.set_fullscreen(true);
  if (layer_of(floating) != ura::SceneLayer::Fullscreen)
    return false;
  floating.set_fullscreen(false);
  return layer_of(floating) == ura::SceneLayer::Floating
    && original_target(floating);
}

// Regression: window_info_from() reports the logical layout target (rounded)
// while a transition is pending, and set_geometry_from() clears a stale
// WaitingForCommit transition so a later client commit cannot hijack the open
// animation with the transition's older options.
bool test_toplevel_script_geometry_animation() {
  Fixture fx;
  if (!setup(fx))
    return false;
  auto& world = *fx.world;
  auto& scene = world.resource<ura::Scene>();
  world.ensure_resource<ura::Animator>(scene);

  auto* fake_role =
    static_cast<wlr_xdg_surface*>(std::calloc(1, sizeof(wlr_xdg_surface)));
  auto* fake_toplevel =
    static_cast<wlr_xdg_toplevel*>(std::calloc(1, sizeof(wlr_xdg_toplevel)));
  if (!fake_role || !fake_toplevel)
    return false;
  fake_role->initialized = false;
  fake_toplevel->base = fake_role;

  auto entity = ura::spawn_entity(world);
  auto& toplevel = world.emplace<ura::Toplevel>(entity);
  toplevel.world = &world;
  toplevel.entity = entity;
  toplevel.handle = fake_toplevel;

  auto tags = ura::WindowTags {
    { *ura::Tag::parse_or_default(":1") },
  };
  scene.attach_toplevel(
    entity,
    ura::Rect<double> { .x = 10.4, .y = 20.6, .width = 480.3, .height = 579.7 },
    tags,
    ura::ZOrder { ura::SceneLayer::Normal, 0 }
  );
  scene.set_visible(entity, true);
  world.emplace_or_replace<ura::SurfaceContent>(
    entity,
    ura::SurfaceContent {
      .geometry =
        ura::Rect<int> { .x = 0, .y = 0, .width = 800, .height = 600 },
    }
  );
  scene.set_node_bounds(
    entity,
    ura::Rect<double> { .x = 50, .y = 60, .width = 800, .height = 600 }
  );

  auto host = ura::make_world_script_host(world);
  ScriptEngine engine(host.get());
  auto eval_rect = [&engine](uint64_t id) {
    auto result = engine.eval(
      "import ura from 'ura';"
      " const w = ura.window.get(" + std::to_string(id) + ");"
      " globalThis.__ura_eval_result ="
      " [w.x, w.y, w.width, w.height].join(',');"
    );
    return result ? *result : result.error().message;
  };

  const auto id = toplevel.id();
  if (eval_rect(id) != "10,21,480,580") {
    std::cerr << "logical target geometry was not reported\n";
    return false;
  }
  scene.set_layout_target(entity, ura::Rect<double> {});
  if (eval_rect(id) != "50,60,800,600") {
    std::cerr << "empty layout target did not fall back to node bounds\n";
    return false;
  }

  scene.set_layout_target(
    entity,
    ura::Rect<double> { .x = 0, .y = 0, .width = 800, .height = 600 }
  );
  auto& transition = scene.get<ura::WindowTransition>(entity);
  transition.phase = ura::WindowTransitionPhase::WaitingForCommit;
  transition.generation = 5;
  ura::AnimationOptions options;
  options.duration = 150ms;
  toplevel.set_geometry_from(
    ura::Rect<int> { .x = 100, .y = 100, .width = 400, .height = 300 },
    ura::Rect<int> { .x = 10, .y = 10, .width = 480, .height = 580 },
    options
  );
  const auto& animation = scene.get<ura::WindowAnimation>(entity);
  if (
    transition.phase != ura::WindowTransitionPhase::Idle
    || transition.generation != 6
  ) {
    std::cerr << "stale WaitingForCommit transition was not cleared\n";
    return false;
  }
  if (
    !world.resource<ura::Animator>().running(entity)
    || animation.from != ura::Rect<double> { 100, 100, 400, 300 }
    || animation.to != ura::Rect<double> { 10, 10, 480, 580 }
    || animation.options.duration != options.duration
  ) {
    std::cerr << "open animation did not take over from the transition\n";
    return false;
  }
  return true;
}

// Regression: wlroots emits surface.map before surface.commit on the first
// buffer commit. Preparation must run in map() so window.open/content are
// ready before layout.js/animation.js handle window.map, and the following
// client commit must not reset the tiled target back to the initial size or
// re-center the window.
bool test_toplevel_layout_order_batch() {
  Fixture fx;
  if (!setup(fx))
    return false;
  auto& world = *fx.world;
  auto first_entity = spawn_fake_toplevel(fx);
  auto second_entity = spawn_fake_toplevel(fx);
  if (first_entity == entt::null || second_entity == entt::null)
    return false;
  auto* first = world.try_get_mut<ura::Toplevel>(first_entity);
  auto* second = world.try_get_mut<ura::Toplevel>(second_entity);
  if (!first || !second)
    return false;
  auto host = ura::make_world_script_host(world);
  auto first_id = first->id();
  auto second_id = second->id();
  auto order = [&]() {
    std::vector<uint64_t> ids;
    for (const auto& window : host->windows())
      ids.push_back(window.id);
    return ids;
  };
  auto initial = order();
  if (
    initial.size() != 2 || initial[0] != first_id
    || initial[1] != second_id
  )
    return false;
  if (!host->swap_window_order(first_id, second_id))
    return false;
  auto swapped = order();
  if (swapped[0] != second_id || swapped[1] != first_id)
    return false;
  if (!host->move_window_before(first_id, second_id))
    return false;
  auto restored = order();
  if (restored[0] != first_id || restored[1] != second_id)
    return false;
  if (host->move_window_before(first_id, first_id))
    return false;

  int dirty_events = 0;
  world.observe<ura::SceneDirtyEvent>(
    [&](hierro::World&, const ura::SceneDirtyEvent&) { dirty_events++; }
  );
  ura::LayoutPlacement placement {
    .id = first_id,
    .rect = ura::Rect<int> { .x = 10, .y = 20, .width = 300, .height = 200 },
    .anim = std::nullopt,
  };
  host->apply_layout_batch({ placement });
  auto target = first->layout().target;
  if (
    target.x != 10 || target.y != 20 || target.width != 300
    || target.height != 200 || dirty_events == 0
  )
    return false;
  const int before_duplicate = dirty_events;
  host->apply_layout_batch({ placement });
  return dirty_events == before_duplicate;
}

bool test_toplevel_map_before_commit() {
  Fixture fx;
  if (!setup(fx))
    return false;
  auto& world = *fx.world;
  auto& scene = world.resource<ura::Scene>();
  world.ensure_resource<ura::Animator>(scene);

  auto output_entity = ura::spawn_entity(world);
  auto& output_comp = world.emplace<ura::Output>(output_entity);
  output_comp.handle = fx.output;
  output_comp.name = fx.output->name ? fx.output->name : "HEADLESS-1";
  output_comp.usable_area =
    ura::Rect<int> { .x = 0, .y = 0, .width = 1280, .height = 800 };
  world.emplace<ura::OutputTags>(
    output_entity,
    ura::OutputTags {
      .values = { *ura::Tag::parse_or_default(":1") },
    }
  );

  auto& script_state = world.resource<ura::ScriptState>();
  script_state.host = ura::make_world_script_host(world);
  script_state.engine =
    std::make_unique<ura::ScriptEngine>(script_state.host.get());
  auto* script = script_state.engine.get();
  auto eval = [script](std::string_view code) {
    auto result = script->eval(code);
    return result ? *result : result.error().message;
  };

  auto init_script = eval(R"JS(import ura, { createExtensionApi } from 'ura';
const api = createExtensionApi('map-race-test');
globalThis.__map_race_events = [];
for (const name of ["window.open", "window.pre_map", "window.map"]) {
  api.on(name, (event) => {
    const w = event.window;
    globalThis.__map_race_events.push(
      name + ":" + (w ? [w.x, w.y, w.width, w.height, w.mapped ? 1 : 0].join(",") : "null")
    );
  });
}
ura.layout.configure({
  default: "slot",
  inner: 0,
  outer: 0,
  custom: {
    slot: {
      name: "slot",
      arrange(ctx) {
        return ctx.windows.map((window) => [
          window.id,
          {
            rect: { x: 50, y: 60, width: 800, height: 600 },
            animation: { duration: 0 },
          },
        ]);
      },
    },
  },
});
ura.animation.configure({
  duration: 150,
  window_open: {
    style: {
      open(to) {
        return {
          duration: 150,
          from: {
            x: to.x + 20,
            y: to.y + 20,
            width: to.width - 40,
            height: to.height - 40,
          },
          from_opacity: 0,
          opacity: 1,
        };
      },
    },
  },
});
globalThis.__ura_eval_result = "ok";
)JS");
  if (init_script != "ok") {
    std::cerr << "script init failed: " << init_script << '\n';
    return false;
  }

  auto* fake_surface =
    static_cast<wlr_surface*>(std::calloc(1, sizeof(wlr_surface)));
  auto* fake_role =
    static_cast<wlr_xdg_surface*>(std::calloc(1, sizeof(wlr_xdg_surface)));
  auto* fake_toplevel =
    static_cast<wlr_xdg_toplevel*>(std::calloc(1, sizeof(wlr_xdg_toplevel)));
  auto* fake_xdg_client =
    static_cast<wlr_xdg_client*>(std::calloc(1, sizeof(wlr_xdg_client)));
  auto* foreign_handle = static_cast<wlr_foreign_toplevel_handle_v1*>(
    std::calloc(1, sizeof(wlr_foreign_toplevel_handle_v1))
  );
  auto* foreign_manager = static_cast<wlr_foreign_toplevel_manager_v1*>(
    std::calloc(1, sizeof(wlr_foreign_toplevel_manager_v1))
  );
  if (
    !fake_surface || !fake_role || !fake_toplevel || !fake_xdg_client
    || !foreign_handle || !foreign_manager
  )
    return false;

  int fds[2] = { -1, -1 };
  if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0)
    return false;
  auto* client = wl_client_create(fx.display, fds[0]);
  if (!client)
    return false;

  // Initial wlroots commit state: the surface is already marked mapped when
  // the map signal fires, while the matching commit event has not run yet.
  fake_surface->mapped = true;
  fake_surface->current.width = 400;
  fake_surface->current.height = 300;
  wl_list_init(&fake_surface->current.subsurfaces_below);
  wl_list_init(&fake_surface->current.subsurfaces_above);
  wl_list_init(&fake_surface->current_outputs);
  wlr_addon_set_init(&fake_surface->addons);
  pixman_region32_init_rect(&fake_surface->input_region, 0, 0, 400, 300);
  wl_signal_init(&fake_surface->events.client_commit);
  wl_signal_init(&fake_surface->events.commit);
  wl_signal_init(&fake_surface->events.map);
  wl_signal_init(&fake_surface->events.unmap);
  wl_signal_init(&fake_surface->events.new_subsurface);
  wl_signal_init(&fake_surface->events.destroy);
  fake_surface->resource =
    wl_resource_create(client, &wl_surface_interface, 4, 0);
  if (!fake_surface->resource)
    return false;
  wl_resource_set_user_data(fake_surface->resource, fake_surface);

  fake_role->surface = fake_surface;
  fake_role->role = WLR_XDG_SURFACE_ROLE_TOPLEVEL;
  fake_role->initialized = true;
  fake_role->initial_commit = true;
  fake_role->current.geometry =
    wlr_box { .x = 0, .y = 0, .width = 400, .height = 300 };
  fake_role->client = fake_xdg_client;
  fake_xdg_client->client = client;
  wl_list_init(&fake_role->popups);
  wl_list_init(&fake_role->configure_list);
  fake_role->resource =
    wl_resource_create(client, &wl_surface_interface, 4, 10);
  if (fake_role->resource)
    wl_resource_set_user_data(fake_role->resource, fake_role);
  fake_toplevel->base = fake_role;
  fake_toplevel->resource =
    wl_resource_create(client, &wl_surface_interface, 4, 11);
  if (fake_toplevel->resource)
    wl_resource_set_user_data(fake_toplevel->resource, fake_toplevel);

  wl_list_init(&foreign_handle->resources);
  wl_list_init(&foreign_handle->outputs);
  wl_list_init(&foreign_handle->link);
  foreign_handle->manager = foreign_manager;
  foreign_manager->event_loop = fx.loop;
  wl_list_init(&foreign_manager->resources);
  wl_list_init(&foreign_manager->toplevels);

  auto entity = ura::spawn_entity(world);
  auto& toplevel = world.emplace<ura::Toplevel>(entity);
  toplevel.world = &world;
  toplevel.entity = entity;
  toplevel.handle = fake_toplevel;
  toplevel.foreign_handle = foreign_handle;
  scene.attach_toplevel(
    entity,
    ura::Rect<double> {},
    ura::WindowTags {
      { *ura::Tag::parse_or_default(":1") },
    },
    ura::ZOrder { .layer = ura::SceneLayer::Normal, .order = 0 }
  );

  // wlroots signal order: map before the first buffer commit's commit event.
  toplevel.map();

  // prepare() must have emitted window.open (before pre_map/map) and updated
  // SurfaceContent from the initial client geometry before map listeners ran.
  auto events = eval(
    "globalThis.__ura_eval_result = (globalThis.__map_race_events || []).join('|');"
  );
  const std::string expected_events =
    "window.open:440,250,400,300,0|"
    "window.pre_map:440,250,400,300,0|"
    "window.map:440,250,400,300,1";
  if (events != expected_events) {
    std::cerr << "unexpected map event sequence: " << events << '\n';
    return false;
  }
  if (
    toplevel.content().geometry
    != ura::Rect<int> { .x = 0, .y = 0, .width = 400, .height = 300 }
  ) {
    std::cerr << "prepare did not update SurfaceContent before map\n";
    return false;
  }

  auto tiled = toplevel.layout().target;
  if (
    tiled.x != 50 || tiled.y != 60 || tiled.width != 800
    || tiled.height != 600
  ) {
    std::cerr << "layout.js did not tile the mapped window: " << tiled.x
              << ',' << tiled.y << ',' << tiled.width << ',' << tiled.height
              << '\n';
    return false;
  }
  const auto& animation = scene.get<ura::WindowAnimation>(entity);
  if (
    !world.resource<ura::Animator>().running(entity)
    || animation.to != ura::Rect<double> { 50, 60, 800, 600 }
  ) {
    std::cerr << "animation.js did not animate to the tiled target\n";
    return false;
  }

  // The commit matching the initial buffer must not re-run preparation and
  // overwrite the tiled target with the initial content size or center().
  toplevel.commit();
  auto after_commit = toplevel.layout().target;
  if (
    after_commit.x != 50 || after_commit.y != 60 || after_commit.width != 800
    || after_commit.height != 600
  ) {
    std::cerr << "commit reverted the tiled target: " << after_commit.x << ','
              << after_commit.y << ',' << after_commit.width << ','
              << after_commit.height << '\n';
    return false;
  }
  return true;
}

int main(int argc, char** argv) {
  if (argc != 2) {
    std::cerr << "Expected one test case name\n";
    return 2;
  }

  std::string_view name { argv[1] };
  bool passed = false;
  if (name == "keyboard-config")
    passed = test_keyboard_config();
  else if (name == "keyboard-locked-and-repeat")
    passed = test_keyboard_locked_and_repeat();
  else if (name == "keybind-ignore-lock-modifiers")
    passed = test_keybind_ignores_lock_modifiers();
  else if (name == "cursor-drag-and-theme")
    passed = test_cursor_drag_and_theme();
  else if (name == "cursor-drag-events")
    passed = test_cursor_drag_events();
  else if (name == "seat-swipe-events")
    passed = test_swipe_events();
  else if (name == "tag-switch-lru")
    passed = test_tag_switch_lru();
  else if (name == "input-partial-config")
    passed = test_input_partial_config();
  else if (name == "virtual-keyboard-enter")
    passed = test_virtual_keyboard_enter();
  else if (name == "keybind-flush")
    passed = test_keybind_dispatch_flush();
  else if (name == "toplevel-fullscreen")
    passed = test_toplevel_fullscreen_geometry();
  else if (name == "toplevel-script-geometry-animation")
    passed = test_toplevel_script_geometry_animation();
  else if (name == "toplevel-layout-order-batch")
    passed = test_toplevel_layout_order_batch();
  else if (name == "toplevel-map-before-commit")
    passed = test_toplevel_map_before_commit();
  else {
    std::cerr << "Unknown test case: " << name << '\n';
    return 2;
  }

  if (!passed) {
    std::cerr << "Test failed: " << name << '\n';
    return 1;
  }
  return 0;
}
