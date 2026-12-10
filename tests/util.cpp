#include "core/app.hpp"
#include "core/entity.hpp"
#include "util/keybinding.hpp"
#include "util/tag.hpp"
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

bool test_tag() {
  using ura::Tag;
  auto canonical = Tag::parse(":1");
  auto namespaced = Tag::parse("web:2");
  auto shorthand = Tag::parse_or_default("1");
  // parse_or_default appends ":1": digits become a namespace, so "1" is "1:1".
  auto bare = Tag::parse_or_default("web");
  if (
    !canonical || canonical->name_space != "" || canonical->index != 1
    || canonical->name() != ":1"
    || !namespaced || namespaced->name_space != "web"
    || namespaced->index != 2 || namespaced->name() != "web:2"
    || !shorthand || shorthand->name() != "1:1"
    || !bare || bare->name() != "web:1"
  )
    return false;
  auto multi = Tag::parse("a:b:1");
  return !Tag::parse("")
    && !Tag::parse(":")
    && !Tag::parse("foo:")
    && !Tag::parse(":0") == false
    && Tag::parse(":0")->name() == ":0"
    && multi && multi->name_space == "a:b" && multi->index == 1
    && multi->name() == "a:b:1"
    && !Tag::parse_or_default("");
}

bool test_entity_bridge() {
  auto zero = static_cast<entt::entity>(0);
  auto one = static_cast<entt::entity>(1);
  auto large = static_cast<entt::entity>(0x123456u);
  auto zero_data = ura::entity_to_userdata(zero);
  auto one_data = ura::entity_to_userdata(one);
  auto large_data = ura::entity_to_userdata(large);
  return zero_data != nullptr && one_data != nullptr && large_data != nullptr
    && zero_data != one_data && one_data != large_data
    && ura::entity_from_userdata(zero_data) == zero
    && ura::entity_from_userdata(one_data) == one
    && ura::entity_from_userdata(large_data) == large
    && ura::entity_to_userdata(entt::null) == nullptr
    && ura::entity_from_userdata(nullptr) == entt::null
    && ura::from_id(0) == entt::null
    && ura::from_id(1ull << 40) == entt::null;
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
  else if (name == "tag")
    passed = test_tag();
  else if (name == "entity-bridge")
    passed = test_entity_bridge();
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
