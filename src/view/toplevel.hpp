#pragma once

#include "core/entity.hpp"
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

struct ToplevelMeta {
  std::string title;
  std::string app_id;
  int client_pid = 0;
};

struct ToplevelBorder {
  std::string color = "#00000000";
};

struct ToplevelFullscreen {
  bool restore_valid = false;
  Rect<int> restore_geometry;
  std::vector<Tag> restore_tags;
  std::string pending_output;
};

struct PendingCloseAnimation {
  uint64_t target = 0;
  AnimationOptions options;
  Rect<double> bounds;
  float scale = 1.f;
  float opacity = 0.f;
};

struct Toplevel {
  wlr::SignalGroup listeners;

public:
  entt::entity entity { entt::null };
  bool destroying = false;
  wlr_xdg_toplevel* handle = nullptr;
  wlr_xdg_toplevel_decoration_v1* decoration;
  wlr_foreign_toplevel_handle_v1* foreign_handle;
  uint64_t lru = 0;

  const WindowLayout& layout();
  const SurfaceContent& content();
  const SceneNode& node();
  const Visibility& visibility();
  const ZOrder& z_order();
  const WindowTags& tags();
  const Opacity& opacity();

  static Toplevel* from(wlr_surface* surface);
  static Toplevel* from(uint64_t id);

  void init(wlr_xdg_toplevel* xdg_toplevel);
  void destroy();
  void commit();
  void focus();
  void unfocus();
  bool move(int x, int y);
  bool move(int x, int y, const AnimationOptions& options);
  bool resize(int width, int height);
  bool resize(int width, int height, const AnimationOptions& options);
  void animate_opacity(float opacity, const AnimationOptions& options);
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
  void map();
  void unmap();
  std::string title();
  std::string app_id();
  void set_title(std::string title); // inner api
  void set_app_id(std::string app_id); // inner api
  void set_icon(wlr_xdg_toplevel_icon_v1* icon);
  int pid() const;
  std::string icon_name();
  std::vector<std::array<int, 3>> icon_buffers();
  void activate();
  void set_z_index(int z);
  bool is_focused();
  uint64_t id() const;
  void set_fullscreen(bool flag);
  void set_fullscreen_output(entt::entity output);
  bool is_fullscreen();
  void set_resizing(bool flag);
  bool is_resizing();
  void set_maximized(bool flag);
  bool is_maximized();
  entt::entity output_entity();

  entt::entity output() {
    return this->output_entity();
  }

  void update_output();
  void output_destroyed(entt::entity output);
  double scale();
  void set_scale(double scale);
  void set_tags(std::vector<Tag>&& tags);
  bool is_tag_matched();
  void set_opacity(float opacity);
  const EffectInstance& effect();
  void set_effect(const EffectInstance& effect);

  unsigned int border_width() const;
  std::string border_color = "#00000000";
  void set_border_color(std::string_view color);

private:
  Scene& scene_model();
  void dismiss_popups();
  void set_output(entt::entity output);
  void update_surface_content_from_surface();
  bool check_transition_commit();
  void start_window_animation(bool timed_out);
  void cancel_transition_timer();
  void schedule_transition_timeout(uint64_t generation);
  Rect<double> layout_target_rect();
  void apply_fullscreen_output(entt::entity output, bool save_restore);
  void apply_pending_fullscreen_output();
  void restore_fullscreen_output();
  entt::entity foreign_output = entt::null;
  double preferred_scale = -1.0;
  bool fullscreen_output_restore_valid = false;
  Rect<int> fullscreen_output_restore_geometry;
  std::vector<Tag> fullscreen_output_restore_tags;
  std::string pending_fullscreen_output;
  std::string cached_title;
  std::string cached_app_id;
  int client_pid = 0;
  wlr_xdg_toplevel_icon_v1* icon = nullptr;
  bool prepared = false;
  bool initial_map = true;
  int transition_timer = -1;
  uint64_t pending_close_target = 0;
  AnimationOptions pending_close_options;
  Rect<double> pending_close_bounds;
  float pending_close_scale = 1.f;
  float pending_close_opacity = 0.f;

  template<typename T>
  std::optional<T> get_userdata(std::string_view name) const {
    return get_lua_userdata<T>(world(), this->id(), name);
  }
};

namespace toplevel {
  Toplevel* from_surface(hierro::World& world, wlr_surface* surface);
  Toplevel* from_id(hierro::World& world, uint64_t id);
  entt::entity spawn(hierro::World& world, wlr_xdg_toplevel* handle);
  void
  init(hierro::World& world, entt::entity entity, wlr_xdg_toplevel* handle);
  void destroy(hierro::World& world, entt::entity entity);
  void commit(hierro::World& world, entt::entity entity);
  void focus(hierro::World& world, entt::entity entity);
  void unfocus(hierro::World& world, entt::entity entity);
  bool move(hierro::World& world, entt::entity entity, int x, int y);
  bool move(
    hierro::World& world,
    entt::entity entity,
    int x,
    int y,
    const AnimationOptions& options
  );
  bool resize(hierro::World& world, entt::entity entity, int width, int height);
  bool resize(
    hierro::World& world,
    entt::entity entity,
    int width,
    int height,
    const AnimationOptions& options
  );
  void animate_opacity(
    hierro::World& world,
    entt::entity entity,
    float opacity,
    const AnimationOptions& options
  );
  void animate_open(
    hierro::World& world,
    entt::entity entity,
    const AnimationOptions& options,
    float from_scale,
    float from_opacity,
    float from_rotation,
    float to_scale,
    float to_opacity,
    float to_rotation
  );
  void request_close_animation(
    hierro::World& world,
    entt::entity entity,
    const AnimationOptions& options,
    float to_scale,
    float to_opacity
  );
  void center(hierro::World& world, entt::entity entity);
  void close(hierro::World& world, entt::entity entity);
  bool mapped(hierro::World& world, entt::entity entity);
  void map(hierro::World& world, entt::entity entity);
  void unmap(hierro::World& world, entt::entity entity);
  std::string title(hierro::World& world, entt::entity entity);
  std::string app_id(hierro::World& world, entt::entity entity);
  void set_title(hierro::World& world, entt::entity entity, std::string title);
  void
  set_app_id(hierro::World& world, entt::entity entity, std::string app_id);
  void set_icon(
    hierro::World& world,
    entt::entity entity,
    wlr_xdg_toplevel_icon_v1* icon
  );
  int pid(hierro::World& world, entt::entity entity);
  std::string icon_name(hierro::World& world, entt::entity entity);
  std::vector<std::array<int, 3>>
  icon_buffers(hierro::World& world, entt::entity entity);
  void activate(hierro::World& world, entt::entity entity);
  void set_z_index(hierro::World& world, entt::entity entity, int z);
  bool is_focused(hierro::World& world, entt::entity entity);
  uint64_t id(hierro::World& world, entt::entity entity);
  void set_fullscreen(hierro::World& world, entt::entity entity, bool flag);
  void set_fullscreen_output(
    hierro::World& world,
    entt::entity entity,
    entt::entity output
  );
  bool is_fullscreen(hierro::World& world, entt::entity entity);
  void set_resizing(hierro::World& world, entt::entity entity, bool flag);
  bool is_resizing(hierro::World& world, entt::entity entity);
  void set_maximized(hierro::World& world, entt::entity entity, bool flag);
  bool is_maximized(hierro::World& world, entt::entity entity);
  entt::entity output_entity(hierro::World& world, entt::entity entity);
  void update_output(hierro::World& world, entt::entity entity);
  void output_destroyed(
    hierro::World& world,
    entt::entity entity,
    entt::entity output
  );
  double scale(hierro::World& world, entt::entity entity);
  void set_scale(hierro::World& world, entt::entity entity, double scale);
  void
  set_tags(hierro::World& world, entt::entity entity, std::vector<Tag>&& tags);
  bool is_tag_matched(hierro::World& world, entt::entity entity);
  void set_opacity(hierro::World& world, entt::entity entity, float opacity);
  const EffectInstance& effect(hierro::World& world, entt::entity entity);
  void set_effect(
    hierro::World& world,
    entt::entity entity,
    const EffectInstance& effect
  );
  unsigned int border_width(hierro::World& world, entt::entity entity);
  void set_border_color(
    hierro::World& world,
    entt::entity entity,
    std::string_view color
  );
} // namespace toplevel

class ToplevelView: public EntityView {
public:
  using EntityView::EntityView;

  static std::vector<Toplevel*> all(hierro::World& world) {
    std::vector<Toplevel*> result;
    auto view = registry_of(world).view<Toplevel>();
    for (auto entity : view) result.push_back(&view.get<Toplevel>(entity));
    return result;
  }

  static ToplevelView spawn(hierro::World& world, wlr_xdg_toplevel* handle) {
    return ToplevelView(world, toplevel::spawn(world, handle));
  }

  static ToplevelView from_id(hierro::World& world, uint64_t id) {
    auto* result = toplevel::from_id(world, id);
    return result ? ToplevelView(world, result->entity) : ToplevelView {};
  }

  void commit() const {
    toplevel::commit(this->world(), this->entity());
  }

  void focus() const {
    toplevel::focus(this->world(), this->entity());
  }

  void unfocus() const {
    toplevel::unfocus(this->world(), this->entity());
  }

  void close() const {
    toplevel::close(this->world(), this->entity());
  }

  void map() const {
    toplevel::map(this->world(), this->entity());
  }

  void unmap() const {
    toplevel::unmap(this->world(), this->entity());
  }

  void activate() const {
    toplevel::activate(this->world(), this->entity());
  }

  void destroy() const {
    toplevel::destroy(this->world(), this->entity());
  }

  std::string title() const {
    return toplevel::title(this->world(), this->entity());
  }

  std::string app_id() const {
    return toplevel::app_id(this->world(), this->entity());
  }

  void set_title(std::string value) const {
    toplevel::set_title(this->world(), this->entity(), std::move(value));
  }

  void set_app_id(std::string value) const {
    toplevel::set_app_id(this->world(), this->entity(), std::move(value));
  }

  bool mapped() const {
    return toplevel::mapped(this->world(), this->entity());
  }

  bool is_focused() const {
    return toplevel::is_focused(this->world(), this->entity());
  }

  void set_z_index(int z) const {
    toplevel::set_z_index(this->world(), this->entity(), z);
  }

  void set_fullscreen(bool flag) const {
    toplevel::set_fullscreen(this->world(), this->entity(), flag);
  }

  bool is_fullscreen() const {
    return toplevel::is_fullscreen(this->world(), this->entity());
  }

  void set_maximized(bool flag) const {
    toplevel::set_maximized(this->world(), this->entity(), flag);
  }

  bool is_maximized() const {
    return toplevel::is_maximized(this->world(), this->entity());
  }

  entt::entity output_entity() const {
    return toplevel::output_entity(this->world(), this->entity());
  }

  void update_output() const {
    toplevel::update_output(this->world(), this->entity());
  }
};
} // namespace ura
