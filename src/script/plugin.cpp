#include "script/plugin.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <glaze/json/generic.hpp>
#include "core/app.hpp"
#include "core/entity.hpp"
#include "core/ipc.hpp"
#include "core/log.hpp"
#include "core/process.hpp"
#include "core/wlr_headers.hpp"
#include "scene/animation.hpp"
#include "scene/components.hpp"
#include "scene/scene.hpp"
#include "script/events.hpp"
#include "script/init.hpp"
#include "seat/cursor.hpp"
#include "seat/keyboard.hpp"
#include "seat/pointer.hpp"
#include "seat/seat.hpp"
#include "util/keybinding.hpp"
#include "util/paths.hpp"
#include "util/tag.hpp"
#include "view/frozen_surface_store.hpp"
#include "view/output.hpp"
#include "view/toplevel.hpp"

namespace ura {

namespace {

  EasingCurve easing_curve(const EasingParam& easing) {
    if (auto* bezier = std::get_if<std::array<float, 4>>(&easing))
      return EasingCurve::cubic_bezier(
        (*bezier)[0],
        (*bezier)[1],
        (*bezier)[2],
        (*bezier)[3]
      );
    if (auto* samples = std::get_if<std::vector<float>>(&easing))
      return EasingCurve::from_samples(*samples);
    return EasingCurve::linear();
  }

  AnimationOptions
  animation_options(double duration, const EasingParam& easing) {
    AnimationOptions options;
    double millis = std::isfinite(duration) && duration > 0 ? duration : 0.0;
    millis = std::min(millis, 9.0e18);
    options.duration = std::chrono::milliseconds(static_cast<int64_t>(millis));
    options.easing = easing_curve(easing);
    return options;
  }

  AnimationOptions visual_options(const WindowAnimParams& anim) {
    auto options = animation_options(anim.duration, anim.easing);
    if (anim.opacity && std::isfinite(*anim.opacity)) {
      options.animate_opacity = true;
      options.opacity = static_cast<float>(std::clamp(*anim.opacity, 0.0, 1.0));
    }
    if (anim.rotation && std::isfinite(*anim.rotation)) {
      // JS-facing rotation is in degrees (like window.rotation and
      // setRotation); AnimationOptions carries radians.
      options.animate_rotation = true;
      options.rotation =
        static_cast<float>(*anim.rotation * std::numbers::pi / 180.0);
    }
    return options;
  }

  void snap_start_opacity(
    Toplevel* toplevel,
    const std::optional<double>& from_opacity
  ) {
    if (!from_opacity || !std::isfinite(*from_opacity))
      return;
    toplevel->set_opacity(
      static_cast<float>(std::clamp(*from_opacity, 0.0, 1.0))
    );
  }

  WindowInfo window_info_from(Toplevel& toplevel) {
    WindowInfo item;
    item.id = toplevel.id();
    item.app_id = toplevel.app_id();
    item.title = toplevel.title();
    auto output_entity = toplevel.output_entity();
    item.output = output_entity == entt::null ? 0 : to_id(output_entity);
    auto bounds = toplevel.node().bounds;
    auto target = toplevel.layout().target;
    if (!target.empty())
      bounds = target.rounded().cast<double>();
    item.x = bounds.x;
    item.y = bounds.y;
    item.width = bounds.width;
    item.height = bounds.height;
    item.focused = toplevel.is_focused();
    item.fullscreen = toplevel.is_fullscreen();
    item.maximized = toplevel.is_maximized();
    item.mapped = toplevel.mapped();
    item.opacity = toplevel.opacity().value;
    item.pid = toplevel.pid();
    item.lru = toplevel.lru;
    item.rotation = toplevel.node().rotation * 180.0 / std::numbers::pi;
    item.border_color = toplevel.border_color;
    item.corner_radius = toplevel.corner_radius();
    item.z_index = toplevel.z_order().layer;
    for (const auto& tag : toplevel.tags().values)
      item.tags.push_back(tag.name());
    return item;
  }

  OutputInfo output_info_from(
    hierro::World& world,
    entt::entity entity,
    entt::entity focused_output
  ) {
    auto& output = world.get_mut<Output>(entity);
    auto& tags = world.get_mut<OutputTags>(entity);
    auto geometry = output::logical_geometry(world, entity);
    OutputInfo item;
    item.id = output::id(world, entity);
    item.name = output.name;
    item.x = geometry.x;
    item.y = geometry.y;
    item.width = geometry.width;
    item.height = geometry.height;
    item.usable_x = output.usable_area.x;
    item.usable_y = output.usable_area.y;
    item.usable_width = output.usable_area.width;
    item.usable_height = output.usable_area.height;
    item.scale = output::scale(world, entity);
    item.focused = entity == focused_output;
    item.dpms = !output.dpms_off;
    for (const auto& tag : tags.values) item.tags.push_back(tag.name());
    return item;
  }

  void handle_deferred_reload(void* data) {
    auto* state = static_cast<ScriptState*>(data);
    if (!state)
      return;
    // wl_event_loop_add_idle removes the source automatically before invoking
    // the callback; release our handle so reset() does not double-remove it.
    (void)state->reload_idle_source.release();
    if (state->engine) {
      if (auto status = state->engine->reload(); !status)
        log::warn("script reload failed: {}", status.error().message);
    }
  }

  class WorldScriptHost final: public ScriptHost {
  public:
    explicit WorldScriptHost(hierro::World& world) : world_(world) {}

    std::optional<WindowInfo> window(uint64_t id) const override {
      auto* toplevel = toplevel::from_id(this->world_, id);
      if (!toplevel)
        return std::nullopt;
      return window_info_from(*toplevel);
    }

    std::vector<WindowInfo> windows() const override {
      std::vector<WindowInfo> result;
      std::vector<uint64_t> seen;
      auto append = [&](Toplevel* toplevel) {
        if (!toplevel)
          return;
        const auto id = toplevel->id();
        if (std::find(seen.begin(), seen.end(), id) != seen.end())
          return;
        seen.push_back(id);
        result.push_back(window_info_from(*toplevel));
      };
      if (auto* scene = this->world_.try_resource<Scene>()) {
        for (auto entity : scene->layout_order()) {
          if (auto* toplevel = this->world_.try_get_mut<Toplevel>(entity))
            append(toplevel);
        }
      }
      for (auto* toplevel : toplevel::all(this->world_)) append(toplevel);
      return result;
    }

    std::optional<uint64_t> focused_window_id() const override {
      auto* seat = this->world_.try_resource<SeatState>();
      auto* focused = seat ? seat->focused_toplevel() : nullptr;
      if (!focused)
        return std::nullopt;
      return focused->id();
    }

    std::optional<OutputInfo> output(uint64_t id) const override {
      auto entity = output::find_by_id(this->world_, id);
      if (
        entity == entt::null || !this->world_.try_get_mut<Output>(entity)
        || !this->world_.try_get_mut<OutputTags>(entity)
      )
        return std::nullopt;
      return output_info_from(
        this->world_,
        entity,
        output::current(this->world_)
      );
    }

    std::vector<OutputInfo> outputs() const override {
      std::vector<OutputInfo> result;
      auto focused = output::current(this->world_);
      auto view = this->world_.view<Output, OutputTags>();
      for (auto entity : view)
        result.push_back(output_info_from(this->world_, entity, focused));
      return result;
    }

    std::optional<uint64_t> focused_output_id() const override {
      auto focused = output::current(this->world_);
      if (focused == entt::null)
        return std::nullopt;
      return output::id(this->world_, focused);
    }

    CursorInfo cursor() const override {
      CursorInfo info;
      if (auto* cursor = this->world_.try_resource<CursorState>()) {
        auto [cx, cy] = cursor->position();
        info.x = cx;
        info.y = cy;
        info.visible = cursor->visible;
      }
      return info;
    }

    bool is_idle() const override {
      return seat::is_idle(this->world_);
    }

    void close_window(uint64_t id) override {
      if (auto* toplevel = toplevel::from_id(this->world_, id))
        toplevel->close();
    }

    void focus_window(uint64_t id) override {
      if (auto* toplevel = toplevel::from_id(this->world_, id))
        seat::focus_toplevel(this->world_, toplevel->entity);
    }

    void move_window(
      uint64_t id,
      int x,
      int y,
      const WindowAnimParams& anim
    ) override {
      auto* toplevel = toplevel::from_id(this->world_, id);
      if (!toplevel)
        return;
      auto options = visual_options(anim);
      snap_start_opacity(toplevel, anim.from_opacity);
      if (anim.from) {
        auto target = toplevel->layout().target;
        toplevel->set_geometry_from(
          *anim.from,
          Rect<int> {
            x,
            y,
            static_cast<int>(std::lround(target.width)),
            static_cast<int>(std::lround(target.height)),
          },
          options
        );
      } else {
        toplevel->move(x, y, options);
      }
    }

    void resize_window(
      uint64_t id,
      int width,
      int height,
      const WindowAnimParams& anim
    ) override {
      auto* toplevel = toplevel::from_id(this->world_, id);
      if (!toplevel)
        return;
      auto options = visual_options(anim);
      snap_start_opacity(toplevel, anim.from_opacity);
      if (anim.from) {
        auto target = toplevel->layout().target;
        toplevel->set_geometry_from(
          *anim.from,
          Rect<int> {
            static_cast<int>(std::lround(target.x)),
            static_cast<int>(std::lround(target.y)),
            width,
            height,
          },
          options
        );
      } else {
        toplevel->resize(width, height, options);
      }
    }

    void set_window_geometry(
      uint64_t id,
      int x,
      int y,
      int width,
      int height,
      const WindowAnimParams& anim
    ) override {
      auto* toplevel = toplevel::from_id(this->world_, id);
      if (!toplevel)
        return;
      this->apply_placement(*toplevel, Rect<int> { x, y, width, height }, anim);
    }

    bool swap_window_order(uint64_t id_a, uint64_t id_b) override {
      auto* a = toplevel::from_id(this->world_, id_a);
      auto* b = toplevel::from_id(this->world_, id_b);
      if (!a || !b)
        return false;
      return this->world_.resource<Scene>().swap_layout_order(
        a->entity,
        b->entity
      );
    }

    bool move_window_before(uint64_t id, uint64_t target_id) override {
      auto* entity = toplevel::from_id(this->world_, id);
      auto* target = toplevel::from_id(this->world_, target_id);
      if (!entity || !target)
        return false;
      return this->world_.resource<Scene>().move_layout_before(
        entity->entity,
        target->entity
      );
    }

    void apply_layout_batch(
      const std::vector<LayoutPlacement>& placements
    ) override {
      for (const auto& placement : placements) {
        auto* toplevel = toplevel::from_id(this->world_, placement.id);
        if (!toplevel)
          continue;
        const auto target = toplevel->layout().target;
        const Rect<double> requested {
          .x = static_cast<double>(placement.rect.x),
          .y = static_cast<double>(placement.rect.y),
          .width = static_cast<double>(placement.rect.width),
          .height = static_cast<double>(placement.rect.height),
        };
        if (target == requested)
          continue;
        this->apply_placement(
          *toplevel,
          placement.rect,
          placement.anim.value_or(WindowAnimParams {})
        );
      }
    }

    void animate_window_close(
      uint64_t id,
      int x,
      int y,
      int width,
      int height,
      const WindowAnimParams& anim
    ) override {
      auto* toplevel = toplevel::from_id(this->world_, id);
      auto* frozen = this->world_.try_resource<FrozenSurfaceStore>();
      if (!toplevel || !frozen)
        return;
      auto options = visual_options(anim);
      Rect<double> to {
        .x = static_cast<double>(x),
        .y = static_cast<double>(y),
        .width = static_cast<double>(width),
        .height = static_cast<double>(height),
      };
      frozen->spawn_close_animation(this->world_, *toplevel, to, options);
    }

    void set_window_opacity(
      uint64_t id,
      double opacity,
      double duration,
      const EasingParam& easing
    ) override {
      auto* toplevel = toplevel::from_id(this->world_, id);
      if (!toplevel)
        return;
      if (duration > 0) {
        toplevel->animate_opacity(
          static_cast<float>(opacity),
          animation_options(duration, easing)
        );
      } else {
        toplevel->set_opacity(static_cast<float>(opacity));
      }
    }

    void set_window_rotation(
      uint64_t id,
      double rotation,
      double duration,
      const EasingParam& easing
    ) override {
      auto* toplevel = toplevel::from_id(this->world_, id);
      if (!toplevel || !std::isfinite(rotation))
        return;
      const float radians =
        static_cast<float>(rotation * std::numbers::pi / 180.0);
      if (duration > 0) {
        toplevel->animate_rotation(
          radians,
          animation_options(duration, easing)
        );
      } else {
        this->world_.resource<Scene>().set_node_rotation(
          toplevel->entity,
          radians
        );
      }
    }

    void set_window_z_index(uint64_t id, int z_index) override {
      if (auto* toplevel = toplevel::from_id(this->world_, id))
        toplevel->set_z_index(z_index);
    }

    void set_window_tags(
      uint64_t id,
      const std::vector<std::string>& tags
    ) override {
      auto* toplevel = toplevel::from_id(this->world_, id);
      if (!toplevel)
        return;
      std::vector<Tag> parsed;
      for (const auto& value : tags) {
        if (auto tag = Tag::parse_or_default(value))
          parsed.push_back(std::move(*tag));
      }
      toplevel->set_tags(std::move(parsed));
    }

    void set_window_fullscreen(uint64_t id, bool fullscreen) override {
      if (auto* toplevel = toplevel::from_id(this->world_, id))
        toplevel->set_fullscreen(fullscreen);
    }

    void set_window_corner_radius(uint64_t id, float radius) override {
      if (auto* toplevel = toplevel::from_id(this->world_, id))
        toplevel->set_corner_radius(radius);
    }

    void
    set_window_border_color(uint64_t id, const std::string& color) override {
      if (auto* toplevel = toplevel::from_id(this->world_, id))
        toplevel->set_border_color(color);
    }

    void begin_window_move(uint64_t id) override {
      if (auto* toplevel = toplevel::from_id(this->world_, id))
        cursor::begin_move(this->world_, toplevel->entity);
    }

    void begin_window_resize(uint64_t id) override {
      if (auto* toplevel = toplevel::from_id(this->world_, id))
        cursor::begin_resize(this->world_, toplevel->entity);
    }

    void select_output_tags(
      uint64_t id,
      const std::vector<std::string>& tags
    ) override {
      std::vector<Tag> parsed;
      for (const auto& value : tags) {
        if (auto tag = Tag::parse_or_default(value))
          parsed.push_back(std::move(*tag));
      }
      output::set_tags(this->world_, from_id(id), std::move(parsed));
    }

    void set_output_dpms(uint64_t id, bool enabled) override {
      if (
        auto entity = output::find_by_id(this->world_, id); entity != entt::null
      ) {
        output::set_dpms_mode(this->world_, entity, enabled);
      }
    }

    void
    set_default_output_tags(const std::vector<std::string>& tags) override {
      auto* state = this->world_.try_resource<ScriptState>();
      if (!state || tags.empty())
        return;
      state->default_output_tags = tags;
    }

    void set_keyboard_config(const KeyboardConfig& config) override {
      auto& seat = this->world_.resource<SeatState>();
      if (config.repeat_rate)
        seat.keyboard_repeat_rate = *config.repeat_rate;
      if (config.repeat_delay)
        seat.keyboard_repeat_delay = *config.repeat_delay;
      if (
        !config.layout.empty() || !config.variant.empty()
        || !config.options.empty()
      ) {
        seat.keyboard_layout_configured = true;
        seat.keyboard_layout = config.layout;
        seat.keyboard_variant = config.variant;
        seat.keyboard_options = config.options;
      }
      auto keyboards = this->world_.view<Keyboard>();
      for (auto entity : keyboards)
        keyboard::apply_config(this->world_, entity);
    }

    void set_pointer_config(const PointerConfig& config) override {
      auto& seat = this->world_.resource<SeatState>();
      if (config.accel_speed)
        seat.pointer_accel_speed = config.accel_speed;
      if (!config.accel_profile.empty())
        seat.pointer_accel_profile = config.accel_profile;
      if (config.natural_scroll)
        seat.pointer_natural_scroll = config.natural_scroll;
      auto pointers = this->world_.view<Pointer>();
      for (auto entity : pointers) pointer::apply_config(this->world_, entity);
    }

    void set_touchpad_config(const TouchpadConfig& config) override {
      auto& seat = this->world_.resource<SeatState>();
      if (config.tap_to_click)
        seat.touchpad_tap_to_click = config.tap_to_click;
      if (config.natural_scroll)
        seat.touchpad_natural_scroll = config.natural_scroll;
      if (config.disable_while_typing)
        seat.touchpad_disable_while_typing = config.disable_while_typing;
      if (config.accel_speed)
        seat.touchpad_accel_speed = config.accel_speed;
      auto pointers = this->world_.view<Pointer>();
      for (auto entity : pointers) pointer::apply_config(this->world_, entity);
    }

    void set_focus_config(const FocusConfig& config) override {
      auto* state = this->world_.try_resource<ScriptState>();
      if (!state)
        return;
      if (config.follow_mouse)
        state->focus_follow_mouse = *config.follow_mouse;
      if (config.unfocus_on_leave)
        state->unfocus_on_leave = *config.unfocus_on_leave;
      if (config.delay)
        state->focus_delay = std::max(0, *config.delay);
    }

    void set_cursor_theme(const std::string& name, double size) override {
      cursor::set_theme(this->world_, name, static_cast<int>(size));
    }

    void set_cursor_shape(const std::string& name) override {
      cursor::set_xcursor(this->world_, name);
    }

    void set_cursor_visible(bool visible) override {
      cursor::set_visible(this->world_, visible);
    }

    void set_idle_inhibitor(bool enabled) override {
      seat::set_idle_inhibitor(this->world_, enabled);
    }

    void notify_idle_activity() override {
      seat::notify_idle_activity(this->world_);
    }

    void
    add_idle_timeout(const std::string& name, int64_t timeout_ms) override {
      this->world_.resource<SeatState>().add_idle_timeout(
        name,
        std::chrono::milliseconds(timeout_ms)
      );
    }

    void remove_idle_timeout(const std::string& name) override {
      seat::remove_idle_timeout(this->world_, name);
    }

    void clear_idle_timeouts() override {
      seat::clear_idle_timeouts(this->world_);
    }

    void set_env(const std::string& name, const std::string& value) override {
      if (name.find('=') == std::string::npos)
        setenv(name.c_str(), value.c_str(), 1);
    }

    void unset_env(const std::string& name) override {
      unsetenv(name.c_str());
    }

    void spawn(const std::vector<std::string>& argv) override {
      if (!argv.empty())
        spawn_detached(argv);
    }

    void notify(const std::string& summary, const std::string& body) override {
      log::info("[notify] {}: {}", summary, body);
      emit_compositor_event(
        this->world_,
        "compositor.notify",
        glz::generic {
          { "summary", summary },
          { "body", body },
        }
      );
    }

    void quit() override {
      if (auto* runtime = this->world_.try_resource<RuntimeState>())
        runtime->terminate();
    }

    void reload() override {
      // Defer reload to the next Wayland idle turn so the active JS call stack
      // unwinds before its QuickJS context is torn down and swapped.
      auto* state = this->world_.try_resource<ScriptState>();
      auto* wayland = this->world_.try_resource<WaylandState>();
      if (!state || !state->engine || state->reload_idle_source)
        return;
      if (wayland && wayland->display) {
        auto* loop = wl_display_get_event_loop(wayland->display);
        state->reload_idle_source.reset(
          wl_event_loop_add_idle(loop, handle_deferred_reload, state)
        );
      }
    }

    void replace_keybinds(const std::vector<KeybindSpec>& keybinds) override {
      auto* state = this->world_.try_resource<ScriptState>();
      if (!state)
        return;
      state->keybinds.clear();
      for (const auto& spec : keybinds) {
        auto pattern =
          spec.mods.empty() ? spec.key : spec.mods + "+" + spec.key;
        if (auto id = util::get_keybinding_id(pattern)) {
          state->keybinds[*id] = ScriptState::KeybindBinding {
            .command = spec.command,
            .repeat = spec.repeat,
            .locked = spec.locked,
            .release = spec.release,
          };
        }
      }
    }

  private:
    void apply_placement(
      Toplevel& toplevel,
      const Rect<int>& to,
      const WindowAnimParams& anim
    ) {
      auto options = visual_options(anim);
      snap_start_opacity(&toplevel, anim.from_opacity);
      if (anim.from) {
        toplevel.set_geometry_from(*anim.from, to, options);
      } else {
        // Call resize() before move() so WaitingForCommit absorbs the new
        // anchor without starting a throwaway move animation first.
        toplevel.resize(to.width, to.height, options);
        toplevel.move(to.x, to.y, options);
      }
    }

    hierro::World& world_;
  };

  void
  shutdown_script(hierro::World& world, bool remove_display_listener = true) {
    auto* state = world.try_resource<ScriptState>();
    if (!state)
      return;
    state->reload_idle_source.reset();
    if (remove_display_listener && state->display_listener_installed) {
      wl_list_remove(&state->display_destroy.link);
      state->display_listener_installed = false;
    }
    state->engine.reset();
    state->host.reset();
  }

  void handle_display_destroy(wl_listener* listener, void*) {
    ScriptState* state = nullptr;
    state = wl_container_of(listener, state, display_destroy);
    state->display_listener_installed = false;
    if (state->world)
      shutdown_script(*state->world, false);
  }

} // namespace

std::unique_ptr<ScriptHost> make_world_script_host(hierro::World& world) {
  return std::make_unique<WorldScriptHost>(world);
}

std::string_view ScriptPlugin::name() const {
  return "ura_script";
}

std::vector<hierro::PluginId> ScriptPlugin::requires_plugins() const {
  return {
    hierro::plugin_id<WaylandPlugin>(),
    hierro::plugin_id<ScenePlugin>(),
    hierro::plugin_id<SeatPlugin>(),
  };
}

hierro::Status ScriptPlugin::build(hierro::App& app) {
  auto& world = app.world();
  auto* wayland = world.try_resource<WaylandState>();
  if (!wayland || !wayland->display)
    return hierro::FailedPrecondition("Wayland plugin must be built first");

  ScriptOptions options;
  if (auto config = util::config_dir(); !config.empty()) {
    options.config_dir = config;
    options.extension_dirs.push_back(std::move(config));
  }
  if (auto data = util::data_dir(); !data.empty()) {
    auto pkg = util::packages_dir();
    options.packages_dir = pkg;
    if (!pkg.empty())
      options.package_dirs.push_back(std::move(pkg));
    options.extension_dirs.push_back(std::move(data));
  }
  options.extension_dirs.push_back("/usr/share/ura");
  options.package_dirs.push_back("/usr/share/ura/packages");
  options.system_package_dirs.push_back("/usr/share/ura/packages");

  auto& state = world.ensure_resource<ScriptState>();
  state.world = &world;
  state.host = make_world_script_host(world);
  state.engine = std::make_unique<ScriptEngine>(
    state.host.get(),
    std::move(options),
    wl_display_get_event_loop(wayland->display)
  );
  if (!state.engine->status().running)
    return hierro::ResourceExhausted("failed to initialize script engine");

  app.configure_set<StartupSet::StartScript>(hierro::Stage::Startup)
    .after<StartupSet::StartBackend>()
    .before<StartupSet::StartIpc>();

  app.configure_set<StartupSet::ReadyScript>(hierro::Stage::Startup)
    .after<StartupSet::StartIpc>();

  app
    .add_system(
      hierro::Stage::Startup,
      [](hierro::World& world) -> hierro::Status {
        auto* wayland = world.try_resource<WaylandState>();
        auto* state = world.try_resource<ScriptState>();
        if (!wayland || !wayland->display || !state || !state->engine)
          return hierro::NotInitialized("script plugin is not initialized");

        state->world = &world;
        state->display_destroy.notify = handle_display_destroy;
        wl_display_add_destroy_listener(
          wayland->display,
          &state->display_destroy
        );
        state->display_listener_installed = true;

        // A session without a configuration would run with zero keybindings
        // and no way out. Refuse to start instead of blanking the display.
        auto init = find_init_script(util::config_dir());
        if (!init) {
          log::error("script init failed: {}", init.error().message);
          return std::unexpected(init.error());
        }

        if (auto status = state->engine->discover_extensions(); !status)
          log::warn(
            "script extension discovery failed: {}",
            status.error().message
          );
        // A reload without any extension is rejected, so only reload when
        // there is something to load.
        if (state->engine->has_extensions()) {
          if (auto status = state->engine->reload(); !status)
            log::warn(
              "script extension reload failed: {}",
              status.error().message
            );
        }

        auto status = state->engine->load_extension_file(init->string());
        if (!status) {
          log::error("script init failed: {}", status.error().message);
          return status;
        }
        if (state->engine->status().active_extensions == 0)
          log::warn(
            "script: no extensions were loaded from {}; "
            "the session will have no keybindings",
            init->string()
          );
        return hierro::Ok();
      }
    )
    .in_set<StartupSet::StartScript>()
    .named("start_script_engine");

  app
    .add_system(
      hierro::Stage::Startup,
      [](hierro::World& world) -> hierro::Status {
        // StartIpc has completed, so WAYLAND_DISPLAY and URA_SOCKET are live
        // for processes spawned from a compositor.ready handler. The ready
        // event fires once per process; reloads do not run startup systems.
        auto* state = world.try_resource<ScriptState>();
        if (state && state->engine)
          state->engine->emit_event("compositor.ready", glz::generic {});
        return hierro::Ok();
      }
    )
    .in_set<StartupSet::ReadyScript>()
    .named("emit_compositor_ready");

  app
    .add_system(
      hierro::Stage::PreUpdate,
      [](hierro::World& world) -> hierro::Status {
        auto* state = world.try_resource<ScriptState>();
        if (!state || !state->engine || !state->pending_cursor_move)
          return hierro::Ok();
        if (state->engine->has_event_subscribers("cursor.move"))
          state->engine->emit_event(
            "cursor.move",
            std::move(*state->pending_cursor_move)
          );
        state->pending_cursor_move.reset();
        return hierro::Ok();
      }
    )
    .named("flush_script_cursor_move_system");

  app
    .add_system(
      hierro::Stage::Shutdown,
      [](hierro::World& world) -> hierro::Status {
        if (
          auto* state = world.try_resource<ScriptState>();
          state && state->engine
        )
          state->engine->emit_event("compositor.shutdown", glz::generic {});
        shutdown_script(world);
        return hierro::Ok();
      }
    )
    .named("script_shutdown")
    .in_set<ShutdownSet::Script>();

  return hierro::Ok();
}

bool has_event_interest(
  const hierro::World& world,
  std::string_view event_name
) {
  if (
    auto* ipc = world.try_resource<IpcState>();
    ipc && ipc->server && ipc->server->has_event_subscribers(event_name)
  )
    return true;
  if (
    auto* state = world.try_resource<ScriptState>();
    state && state->engine && state->engine->has_event_subscribers(event_name)
  )
    return true;
  return false;
}

void emit_compositor_event(
  hierro::World& world,
  std::string_view event_name,
  glz::generic data
) {
  if (auto* ipc = world.try_resource<IpcState>(); ipc && ipc->server)
    ipc->server->publish_event(event_name, data);

  auto* state = world.try_resource<ScriptState>();
  if (!state || !state->engine)
    return;

  if (event_name == "cursor.move") {
    if (state->engine->has_event_subscribers(event_name))
      state->pending_cursor_move = std::move(data);
    return;
  }
  if (state->engine->has_event_subscribers(event_name))
    state->engine->emit_event(std::string(event_name), std::move(data));
}

} // namespace ura
