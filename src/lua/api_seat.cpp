#include "lua/api.hpp"

#include <chrono>
#include <functional>
#include <string>
#include <vector>

#include "core/entity.hpp"
#include "seat/cursor.hpp"
#include "seat/keyboard.hpp"
#include "seat/seat.hpp"
#include "seat/seat.hpp"
#include "util/flexible.hpp"
#include "util/keybinding.hpp"

namespace ura::api::core {

bool is_cursor_visible() {
  return cursor_state().visible;
}

bool is_idle() {
  return seat_state().is_idle();
}

void set_cursor_theme(std::string theme, int size) {
  cursor_state().set_theme(theme, size);
}

int get_cursor_size() {
  return cursor_state().get_size();
}

void set_idle_inhibitor(bool flag) {
  seat_state().set_idle_inhibitor(flag);
}

void remove_idle_timeout(std::string name) {
  seat_state().remove_idle_timeout(name);
}

std::string get_cursor_theme() {
  return cursor_state().get_theme();
}

std::string get_cursor_shape() {
  return cursor_state().xcursor_name;
}

void set_cursor_visible(bool flag) {
  cursor_state().set_visible(flag, true);
}

void add_idle_timeout(
  std::string name,
  double seconds,
  sol::optional<flexible::function> on_idle,
  sol::optional<flexible::function> on_resume
) {
  if (seconds <= 0) {
    seat_state().remove_idle_timeout(name);
    return;
  }
  auto ms = static_cast<int64_t>(seconds * 1000.0);
  std::function<void()> idle_callback;
  std::function<void()> resume_callback;
  if (on_idle) {
    auto callback = *on_idle;
    idle_callback = [callback]() mutable { callback(); };
  }
  if (on_resume) {
    auto callback = *on_resume;
    resume_callback = [callback]() mutable { callback(); };
  }
  seat_state().add_idle_timeout(
    std::move(name),
    std::chrono::milliseconds(ms),
    std::move(idle_callback),
    std::move(resume_callback)
  );
}

void set_cursor_shape(std::string name) {
  cursor_state().set_xcursor(name);
}

sol::optional<uint64_t> get_keybinding_id(std::string pattern) {
  if (auto id = util::get_keybinding_id(pattern); id.has_value()) {
    return id.value();
  } else {
    return {};
  }
}

void clear_idle_timeouts() {
  seat_state().clear_idle_timeouts();
}

void notify_idle_activity() {
  seat_state().notify_idle_activity();
}

flexible::object get_cursor_pos() {
  auto [x, y] = cursor_state().position();
  auto table = flexible::create_table();
  table.set("x", x);
  table.set("y", y);
  return table;
}

void set_keyboard_repeat(int rate, int delay) {
  auto keyboards = (application_world()).registry().view<Keyboard>();
  for (auto entity : keyboards)
    keyboards.get<Keyboard>(entity).set_repeat(rate, delay);
}

} // namespace ura::api::core
