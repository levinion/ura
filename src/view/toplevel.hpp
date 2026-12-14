#pragma once

#include "core/entity.hpp"
#include "scene/components.hpp"
#include "core/wlr_fwd.hpp"
#include "util/rect.hpp"
#include "util/tag.hpp"
#include <array>
#include <string>
#include <string_view>
#include "core/wlr.hpp"

namespace ura {

class Scene;

struct Toplevel {
  hierro::World* world = nullptr;
  wlr::SignalGroup listeners;

public:
  entt::entity entity { entt::null };
  bool destroying = false;
  wlr_xdg_toplevel* handle = nullptr;
  wlr_xdg_toplevel_decoration_v1* decoration = nullptr;
  wlr_foreign_toplevel_handle_v1* foreign_handle = nullptr;
  uint64_t lru = 0;

  const WindowLayout& layout();
  const SurfaceContent& content();
  const SceneNode& node();
  const Visibility& visibility();
  const ZOrder& z_order();
  const WindowTags& tags();
  const Opacity& opacity();

  static Toplevel* from(hierro::World& world, wlr_surface* surface);
  static Toplevel* from(hierro::World& world, uint64_t id);

  void init(wlr_xdg_toplevel* xdg_toplevel);
  void destroy();
  void commit();
  void focus();
  void unfocus();
  bool move(int x, int y);
  bool move(int x, int y, const AnimationOptions& options);
  bool resize(int width, int height);
  bool resize(int width, int height, const AnimationOptions& options);
  void set_geometry_from(
    const Rect<int>& from,
    const Rect<int>& to,
    const AnimationOptions& options
  );
  void animate_opacity(float opacity, const AnimationOptions& options);
  void animate_rotation(float radians, const AnimationOptions& options);
  void animate_open(
    const AnimationOptions& options,
    float from_scale,
    float from_opacity,
    float from_rotation,
    float to_scale,
    float to_opacity,
    float to_rotation
  );
  void request_close_animation(
    const AnimationOptions& options,
    float to_scale,
    float to_opacity
  );
  void center();
  void close();
  bool mapped();
  void map(bool focus_on_map = true);
  void unmap(bool refocus_on_unmap = true, bool tag_switch = false);
  std::string title();
  std::string app_id();
  void set_title(std::string title); // inner api
  void set_app_id(std::string app_id); // inner api
  void set_icon(wlr_xdg_toplevel_icon_v1* icon);
  int pid() const;
  void activate();
  void set_z_index(int z);
  bool is_focused();
  uint64_t id() const;
  void set_fullscreen(bool flag);
  void set_fullscreen_output(entt::entity output);
  bool is_fullscreen();
  bool is_maximized();
  entt::entity output_entity();

  void update_output();
  void output_destroyed(entt::entity output);
  double scale();
  void set_scale(double scale);
  void set_tags(std::vector<Tag>&& tags);
  bool is_tag_matched();
  void set_opacity(float opacity);

  unsigned int border_width() const;
  std::string border_color = "#00000000";
  std::array<float, 4> border_rgba { 0.f, 0.f, 0.f, 0.f };
  void set_border_color(std::string_view color);

  float corner_radius() const;
  void set_corner_radius(float radius);

private:
  Scene& scene_model();
  void dismiss_popups();
  void set_output(entt::entity output);
  bool update_surface_content_from_surface();
  bool check_transition_commit();
  void start_window_animation();
  Rect<double> layout_target_rect();
  void apply_fullscreen_output(entt::entity output, bool save_restore);
  void save_fullscreen_restore_geometry();
  void apply_fullscreen_geometry();
  void restore_fullscreen_geometry();
  [[nodiscard]] bool floating();
  void apply_pending_fullscreen_output();
  void restore_fullscreen_output();
  entt::entity foreign_output = entt::null;
  double preferred_scale = -1.0;
  bool fullscreen_output_restore_valid = false;
  Rect<int> fullscreen_output_restore_geometry;
  // Pre-fullscreen geometry of the window itself (as opposed to the
  // cross-output restore above). Saved on set_fullscreen(true) and applied
  // again on set_fullscreen(false) for floating windows.
  bool fullscreen_restore_valid = false;
  Rect<int> fullscreen_restore_geometry;
  // Layer the window had before going fullscreen. Fullscreen windows sit on
  // SceneLayer::Fullscreen (and are raised) so they cover bars and floating
  // windows; leaving fullscreen puts the old layer back.
  bool fullscreen_restore_layer_valid = false;
  int fullscreen_restore_layer = SceneLayer::Normal;
  // Last requested fullscreen state. `wlr_xdg_toplevel` only flips
  // `current` after the client acks and commits, so scripts would otherwise
  // see a stale value and retile a window that is already leaving.
  bool fullscreen_intended = false;
  std::vector<Tag> fullscreen_output_restore_tags;
  std::string pending_fullscreen_output;
  std::string cached_title;
  std::string cached_app_id;
  int client_pid = 0;
  wlr_xdg_toplevel_icon_v1* icon = nullptr;
  bool prepared = false;
  bool committed_fullscreen = false;
  bool committed_maximized = false;
  bool initial_map = true;
  uint64_t pending_close_target = 0;
  AnimationOptions pending_close_options;
  Rect<double> pending_close_bounds;
  float pending_close_scale = 1.f;
  float pending_close_opacity = 0.f;
  float corner_radius_ = 0.f;
};

namespace toplevel {
  Toplevel* from_surface(hierro::World& world, wlr_surface* surface);
  Toplevel* from_id(hierro::World& world, uint64_t id);
  entt::entity spawn(hierro::World& world, wlr_xdg_toplevel* handle);

  inline std::vector<Toplevel*> all(hierro::World& world) {
    std::vector<Toplevel*> result;
    auto view = world.view<Toplevel>();
    for (auto entity : view) result.push_back(&view.get<Toplevel>(entity));
    return result;
  }
} // namespace toplevel

} // namespace ura
