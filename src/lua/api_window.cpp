#include "lua/api.hpp"

#include <cmath>
#include <vector>

#include "lua/api_detail.hpp"
#include "core/wlr_headers.hpp"
#include "seat/seat.hpp"
#include "seat/seat.hpp"
#include "scene/animation_system.hpp"
#include "scene/scene.hpp"
#include "util/flexible.hpp"
#include "view/output.hpp"
#include "view/toplevel.hpp"
#include "view/client.hpp"
#include "view/layer_shell.hpp"
#include "view/toplevel.hpp"

namespace ura::api::core {

using namespace detail;

void set_window_opacity(uint64_t id, float opacity) {
  if (opacity < 0 || opacity > 1)
    return;
  auto toplevel = toplevel::from_id(application_world(), id);
  if (!toplevel)
    return;
  toplevel->set_opacity(opacity);
}

sol::optional<bool> is_window_fullscreen(uint64_t id) {
  auto toplevel = toplevel::from_id(application_world(), id);
  if (!toplevel)
    return {};
  return toplevel->is_fullscreen();
}

sol::optional<bool> is_window_maximized_requested(uint64_t id) {
  auto toplevel = toplevel::from_id(application_world(), id);
  if (!toplevel)
    return {};
  return toplevel->handle->requested.maximized;
}

sol::optional<bool> is_window_resizing(uint64_t id) {
  auto toplevel = toplevel::from_id(application_world(), id);
  if (!toplevel)
    return {};
  return toplevel->is_resizing();
}

void set_window_maximized(uint64_t id, bool flag) {
  auto toplevel = toplevel::from_id(application_world(), id);
  if (!toplevel)
    return;
  toplevel->set_maximized(flag);
}

flexible::object get_window_visual_geometry(uint64_t id) {
  auto toplevel = toplevel::from_id(application_world(), id);
  if (!toplevel)
    return {};
  auto bounds = toplevel->node().bounds;
  auto table = flexible::create_table();
  table.set("x", bounds.x);
  table.set("y", bounds.y);
  table.set("width", bounds.width);
  table.set("height", bounds.height);
  return table;
}

void animate_window_resize(
  uint64_t id,
  int width,
  int height,
  double duration,
  flexible::object easing
) {
  auto toplevel = toplevel::from_id(application_world(), id);
  if (!toplevel)
    return;
  toplevel->resize(width, height, animation_options(duration, easing));
}

sol::optional<double> get_window_rotation(uint64_t id) {
  auto toplevel = toplevel::from_id(application_world(), id);
  if (!toplevel)
    return {};
  constexpr double radians_to_degrees = 180.0 / 3.14159265358979323846;
  auto* node = scene_resource().try_get<SceneNode>(toplevel->entity);
  if (!node)
    return {};
  return static_cast<double>(node->rotation) * radians_to_degrees;
}

void set_window_tags(uint64_t id, std::vector<std::string> tags) {
  auto toplevel = toplevel::from_id(application_world(), id);
  if (!toplevel)
    return;
  toplevel->set_tags(parse_tags(tags));
}

sol::optional<std::string> get_window_title(uint64_t id) {
  auto toplevel = toplevel::from_id(application_world(), id);
  if (!toplevel)
    return {};
  return toplevel->title();
}

void set_window_border_color(uint64_t id, std::string color) {
  auto toplevel = toplevel::from_id(application_world(), id);
  if (!toplevel)
    return;
  toplevel->set_border_color(color);
}

sol::optional<uint64_t> get_current_window() {
  auto toplevel = seat_state().focused_toplevel();
  if (!toplevel)
    return {};
  return toplevel->id();
}

void focus_window(uint64_t id) {
  auto toplevel = toplevel::from_id(application_world(), id);
  if (!toplevel)
    return;
  seat_state().focus_toplevel(toplevel->entity);
}

flexible::object get_window_geometry(uint64_t id) {
  auto toplevel = toplevel::from_id(application_world(), id);
  if (!toplevel)
    return {};
  auto target = toplevel->layout().target;
  auto box = Rect<int> {
    static_cast<int>(std::lround(target.x)),
    static_cast<int>(std::lround(target.y)),
    static_cast<int>(std::lround(target.width)),
    static_cast<int>(std::lround(target.height)),
  };
  return rect_table(box);
}

void animate_window_move(
  uint64_t id,
  int x,
  int y,
  double duration,
  flexible::object easing
) {
  auto toplevel = toplevel::from_id(application_world(), id);
  if (!toplevel)
    return;
  toplevel->move(x, y, animation_options(duration, easing));
}

sol::optional<float> get_window_opacity(uint64_t id) {
  auto toplevel = toplevel::from_id(application_world(), id);
  if (!toplevel)
    return {};
  return toplevel->opacity().value;
}

sol::optional<int> get_window_z_index(uint64_t id) {
  auto toplevel = toplevel::from_id(application_world(), id);
  if (!toplevel)
    return {};
  return toplevel->z_order().layer;
}

flexible::object get_window_tags(uint64_t id) {
  auto toplevel = toplevel::from_id(application_world(), id);
  if (!toplevel)
    return {};
  return tag_table(toplevel->tags().values);
}

void animate_window_rotation(
  uint64_t id,
  double degrees,
  double duration,
  flexible::object easing
) {
  auto toplevel = toplevel::from_id(application_world(), id);
  if (!toplevel)
    return;

  constexpr double degrees_to_radians = 3.14159265358979323846 / 180.0;
  auto options = animation_options(duration, easing);
  options.animate_rotation = true;
  options.rotation = static_cast<float>(degrees * degrees_to_radians);
  auto bounds = scene_resource().node_bounds(toplevel->entity);
  animation_system().animate_from(toplevel->entity, bounds, bounds, options);
}

void set_window_z_index(uint64_t id, int z) {
  auto toplevel = toplevel::from_id(application_world(), id);
  if (!toplevel)
    return;
  toplevel->set_z_index(z);
}

sol::optional<uint64_t> get_window_output(uint64_t id) {
  auto toplevel = toplevel::from_id(application_world(), id);
  if (!toplevel)
    return {};
  auto output = toplevel->output_entity();
  if (output == entt::null)
    return {};
  return output::id(application_world(), output);
}

sol::optional<bool> is_window_focused(uint64_t id) {
  auto toplevel = toplevel::from_id(application_world(), id);
  if (!toplevel)
    return {};
  return toplevel->is_focused();
}

sol::optional<std::string> get_window_app_id(uint64_t id) {
  auto toplevel = toplevel::from_id(application_world(), id);
  if (!toplevel)
    return {};
  return toplevel->app_id();
}

sol::optional<std::string> get_window_border_color(uint64_t id) {
  auto toplevel = toplevel::from_id(application_world(), id);
  if (!toplevel)
    return {};
  return toplevel->border_color;
}

flexible::object get_all_windows() {
  auto table = flexible::create_table();
  for (auto toplevel : ToplevelView::all(application_world())) {
    table.add(toplevel->id());
  }
  return table;
}

void close_window(uint64_t id) {
  auto toplevel = toplevel::from_id(application_world(), id);
  if (toplevel) {
    toplevel->close();
  }
}

void activate_window(uint64_t id) {
  auto toplevel = toplevel::from_id(application_world(), id);
  if (!toplevel)
    return;
  toplevel->activate();
}

sol::optional<bool> is_window_mapped(uint64_t id) {
  auto toplevel = toplevel::from_id(application_world(), id);
  if (!toplevel)
    return {};
  return toplevel->mapped();
}

void move_window(uint64_t id, int x, int y) {
  auto toplevel = toplevel::from_id(application_world(), id);
  if (!toplevel)
    return;
  auto options = animation_options(0, flexible::object {});
  toplevel->move(x, y, options);
}

sol::optional<bool> is_window_maximized(uint64_t id) {
  auto toplevel = toplevel::from_id(application_world(), id);
  if (!toplevel)
    return {};
  return toplevel->is_maximized();
}

sol::optional<uint64_t> get_window_lru(uint64_t id) {
  auto toplevel = toplevel::from_id(application_world(), id);
  if (!toplevel)
    return {};
  return toplevel->lru;
}

void animate_window_opacity(
  uint64_t id,
  float opacity,
  double duration,
  flexible::object easing
) {
  auto toplevel = toplevel::from_id(application_world(), id);
  if (!toplevel)
    return;
  toplevel->animate_opacity(
    opacity,
    animation_options(duration, easing, true, opacity)
  );
}

sol::optional<int> get_window_pid(uint64_t id) {
  auto toplevel = toplevel::from_id(application_world(), id);
  if (!toplevel)
    return {};
  return toplevel->pid();
}

void set_window_resizing(uint64_t id, bool flag) {
  auto toplevel = toplevel::from_id(application_world(), id);
  if (!toplevel)
    return;
  toplevel->set_resizing(flag);
}

flexible::object get_window_icon(uint64_t id) {
  auto toplevel = toplevel::from_id(application_world(), id);
  if (!toplevel)
    return {};

  auto name = toplevel->icon_name();
  auto icon_buffers = toplevel->icon_buffers();
  if (name.empty() && icon_buffers.empty())
    return {};

  auto table = flexible::create_table();
  if (!name.empty())
    table.set("name", name);

  auto buffers = flexible::create_table();
  for (auto& values : icon_buffers) {
    auto buffer = flexible::create_table();
    buffer.set("width", values[0]);
    buffer.set("height", values[1]);
    buffer.set("scale", values[2]);
    buffers.add(buffer);
  }
  table.set("buffers", buffers);
  return table;
}

sol::optional<bool> is_window_fullscreen_requested(uint64_t id) {
  auto toplevel = toplevel::from_id(application_world(), id);
  if (!toplevel)
    return {};
  return toplevel->handle->requested.fullscreen;
}

void animate_window_open(
  uint64_t id,
  double duration,
  flexible::object easing,
  flexible::object options
) {
  auto toplevel = toplevel::from_id(application_world(), id);
  if (!toplevel)
    return;

  float from_scale = 0.95f;
  float from_opacity = 0.f;
  float from_rotation = 0.f;
  float to_scale = 1.f;
  float to_opacity = 1.f;
  float to_rotation = 0.f;
  if (options.valid() && options.is<sol::table>()) {
    auto table = options.as<sol::table>();
    from_scale = table_number(table, "from_scale", from_scale);
    from_opacity = table_number(table, "from_opacity", from_opacity);
    from_rotation = table_number(table, "from_rotation", from_rotation);
    to_scale = table_number(table, "to_scale", to_scale);
    to_opacity = table_number(table, "to_opacity", to_opacity);
    to_rotation = table_number(table, "to_rotation", to_rotation);
  }

  constexpr double degrees_to_radians = 3.14159265358979323846 / 180.0;
  toplevel->animate_open(
    animation_options(duration, easing),
    from_scale,
    from_opacity,
    static_cast<float>(from_rotation * degrees_to_radians),
    to_scale,
    to_opacity,
    static_cast<float>(to_rotation * degrees_to_radians)
  );
}

void set_window_fullscreen(uint64_t id, bool flag) {
  auto toplevel = toplevel::from_id(application_world(), id);
  if (!toplevel)
    return;
  toplevel->set_fullscreen(flag);
}

void resize_window(uint64_t id, int width, int height) {
  auto toplevel = toplevel::from_id(application_world(), id);
  if (!toplevel)
    return;
  auto options = animation_options(0, flexible::object {});
  toplevel->resize(width, height, options);
}

void animate_window_close(
  uint64_t id,
  double duration,
  flexible::object easing,
  flexible::object options
) {
  auto toplevel = toplevel::from_id(application_world(), id);
  if (!toplevel)
    return;

  float to_scale = 0.95f;
  float to_opacity = 0.f;
  float to_rotation = 0.f;
  if (options.valid() && options.is<sol::table>()) {
    auto table = options.as<sol::table>();
    to_scale = table_number(table, "scale", to_scale);
    to_scale = table_number(table, "to_scale", to_scale);
    to_opacity = table_number(table, "opacity", to_opacity);
    to_opacity = table_number(table, "to_opacity", to_opacity);
    to_rotation = table_number(table, "rotation", to_rotation);
    to_rotation = table_number(table, "to_rotation", to_rotation);
  }

  constexpr double degrees_to_radians = 3.14159265358979323846 / 180.0;
  auto close_options = animation_options(duration, easing);
  close_options.animate_rotation = std::abs(to_rotation) > 1e-6;
  close_options.rotation = static_cast<float>(to_rotation * degrees_to_radians);
  toplevel->request_close_animation(close_options, to_scale, to_opacity);
}

sol::optional<std::string> get_window_icon_name(uint64_t id) {
  auto toplevel = toplevel::from_id(application_world(), id);
  if (!toplevel)
    return {};
  auto name = toplevel->icon_name();
  if (name.empty())
    return {};
  return name;
}

} // namespace ura::api::core
