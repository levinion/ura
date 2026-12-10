#include "core/app.hpp"
#include "util/keybinding.hpp"
#include "util/rect.hpp"
#include "util/string.hpp"
#include <chrono>
#include <cmath>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include <unistd.h>
#include "core/wlr.hpp"
#include "core/wlr_headers.hpp"

namespace {

bool test_string_helpers() {
  using namespace ura::util;
  const std::vector<std::string> expected { "", "alpha", "", "beta", "" };
  const auto parts = split("|alpha||beta|", '|');
  const std::vector<std::string> words { "alpha", "beta" };

  return ascii_lower("AbC-X") == "abc-x"
    && strip_ascii_whitespace(" \t hello\r\n") == "hello"
    && strip_ascii_whitespace(" \t\n").empty() && parts == expected
    && split("", ',') == std::vector<std::string> { "" }
  && join(words, ";") == "alpha;beta";
}

bool test_rgb_parser() {
  using ura::util::hex2rgba;
  const auto rgb = hex2rgba("#336699");
  const auto rgba = hex2rgba("#33669980");
  if (!rgb || !rgba)
    return false;

  constexpr float epsilon = 0.00001f;
  return std::abs((*rgb)[0] - 0x33 / 255.0f) < epsilon
    && std::abs((*rgb)[1] - 0x66 / 255.0f) < epsilon
    && std::abs((*rgb)[2] - 0x99 / 255.0f) < epsilon && (*rgb)[3] == 1.0f
    && std::abs((*rgba)[3] - 0x80 / 255.0f) < epsilon && !hex2rgba("336699")
    && !hex2rgba("#12345") && !hex2rgba("#gggggg");
}

bool test_keybinding_parser() {
  using namespace ura::util;
  const auto letter = get_keybinding_id(" super + shift + a ");
  const auto enter = get_keybinding_id("ctrl+Return");
  const auto wheel = get_keybinding_id("wheel_up");
  const auto mouse_left = get_keybinding_id("mouse_left");
  const auto enter_alias = get_keybinding_id("super+enter");
  const auto esc_alias = get_keybinding_id("super+esc");
  const auto mod4 = get_keybinding_id("mod4+a");
  const auto control = get_keybinding_id("super+control+b");
  const auto shift_tab = get_keybinding_id("super+shift+tab");
  const auto shift_1 = get_keybinding_id("super+shift+1");
  return letter
    == construct_keybinding_id(
           ura::util::ModifierLogo | ura::util::ModifierShift,
           XKB_KEY_A
    )
    && enter == construct_keybinding_id(ura::util::ModifierCtrl, XKB_KEY_Return)
    && wheel
    == construct_keybinding_id(
         0,
         KeybindingDeviceType::Mouse
           | static_cast<uint32_t>(KeyCodeExtra::WheelUp)
    )
    && mouse_left
    == construct_keybinding_id(
         0,
         KeybindingDeviceType::Mouse
           | static_cast<uint32_t>(BTN_LEFT)
    )
    && enter_alias
    == construct_keybinding_id(
         ura::util::ModifierLogo, XKB_KEY_Return
       )
    && esc_alias
    == construct_keybinding_id(
         ura::util::ModifierLogo, XKB_KEY_Escape
       )
    && mod4
    == construct_keybinding_id(ura::util::ModifierLogo, XKB_KEY_a)
    && control
    == construct_keybinding_id(
         ura::util::ModifierLogo | ura::util::ModifierCtrl, XKB_KEY_b
       )
    && shift_tab
    == construct_keybinding_id(
         ura::util::ModifierLogo | ura::util::ModifierShift, XKB_KEY_Tab
       )
    && shift_1
    == construct_keybinding_id(
         ura::util::ModifierLogo | ura::util::ModifierShift, XKB_KEY_1
       )
    && !get_keybinding_id("super++")
    && !get_keybinding_id("super+notakey")
    && !get_keybinding_id("ctrl+not-a-key")
    && !get_keybinding_id("super+unknown-mod+a");
}

ura::StatusOr<int> value_or_error(bool fail) {
  if (fail)
    return ura::InvalidArgument("bad value");
  return 41;
}

ura::Status status_or_error(bool fail) {
  if (fail)
    return ura::NotFound("missing");
  return ura::Ok();
}

ura::StatusOr<int> add_one(bool fail) {
  int value = 0;
  HIERRO_ASSIGN_OR_RETURN(value, value_or_error(fail));
  return value + 1;
}

ura::Status propagate_status(bool fail) {
  HIERRO_RETURN_IF_ERROR(status_or_error(fail));
  return ura::Ok();
}

bool test_signal_group_self_destroy() {
  wl_signal signal;
  wl_signal_init(&signal);

  auto state = std::make_shared<int>(0);
  std::weak_ptr<int> weak = state;
  bool alive_during_call = false;

  auto group = std::make_unique<ura::wlr::SignalGroup>();
  group->connect(&signal, [&, state] {
    // The keyboard destroy listener clears its group (and destroys the owner)
    // from inside the callback. The callable and its captures must survive
    // until the callback returns.
    group.reset();
    alive_during_call = !weak.expired();
  });
  state.reset();

  wl_signal_emit_mutable(&signal, nullptr);
  const bool unlinked = wl_list_empty(&signal.listener_list);
  return alive_during_call && unlinked;
}

bool test_status_helpers() {
  const auto success = add_one(false);
  const auto failure = add_one(true);
  const auto propagated = propagate_status(true);
  return success && *success == 42 && !failure
    && failure.error().code == ura::ErrorCode::InvalidArgument
    && failure.error().message == "bad value" && !propagated
    && propagated.error().code == ura::ErrorCode::NotFound
    && ura::to_string(ura::ErrorCode::InvalidArgument)
    == std::string_view("InvalidArgument");
}

} // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::cerr << "Expected one test case name\n";
    return 2;
  }

  const std::string_view name { argv[1] };
  bool passed = false;
  if (name == "strings")
    passed = test_string_helpers();
  else if (name == "rgb")
    passed = test_rgb_parser();
  else if (name == "keybinding")
    passed = test_keybinding_parser();
  else if (name == "signal-group")
    passed = test_signal_group_self_destroy();
  else if (name == "status")
    passed = test_status_helpers();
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
