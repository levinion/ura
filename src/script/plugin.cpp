#include "script/plugin.hpp"

#include <algorithm>
#include <numbers>
#include <cmath>
#include "script/events.hpp"
#include "script/init.hpp"
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <fcntl.h>
#include <filesystem>
#include <spawn.h>
#include <string>
#include <string_view>
#include <type_traits>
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
#include "util/paths.hpp"
#include "scene/components.hpp"
#include "scene/scene.hpp"
#include "seat/seat.hpp"
#include "seat/keyboard.hpp"
#include "seat/pointer.hpp"
#include "seat/cursor.hpp"
#include "util/keybinding.hpp"
#include "util/tag.hpp"
#include "view/output.hpp"
#include "view/toplevel.hpp"

extern char** environ;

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
    options.duration =
      std::chrono::milliseconds(static_cast<int64_t>(millis));
    options.easing = easing_curve(easing);
    return options;
  }

  AnimationOptions visual_options(
    double duration,
    const EasingParam& easing,
    const std::optional<double>& opacity,
    const std::optional<double>& rotation
  ) {
    auto options = animation_options(duration, easing);
    if (opacity && std::isfinite(*opacity)) {
      options.animate_opacity = true;
      options.opacity = static_cast<float>(std::clamp(*opacity, 0.0, 1.0));
    }
    if (rotation && std::isfinite(*rotation)) {
      // JS-facing rotation is in degrees (like window.rotation and
      // setRotation); AnimationOptions carries radians.
      options.animate_rotation = true;
      options.rotation =
        static_cast<float>(*rotation * std::numbers::pi / 180.0);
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

  std::optional<uint64_t> event_id(const glz::generic& data) {
    auto* object = data.get_if<glz::generic::object_t>();
    if (!object)
      return {};
    auto it = object->find("id");
    if (it == object->end() || !it->second.is_number())
      return {};
    return static_cast<uint64_t>(it->second.get<double>());
  }

  std::shared_ptr<const WorldSnapshot> build_snapshot(hierro::World& world) {
    auto snapshot = std::make_shared<WorldSnapshot>();
    auto* seat = world.try_resource<SeatState>();
    auto focused_window = seat ? seat->focused_toplevel() : nullptr;
    auto focused_output = output::current(world);

    if (focused_window)
      snapshot->focused_window_id = focused_window->id();
    if (focused_output != entt::null)
      snapshot->focused_output_id = output::id(world, focused_output);

    for (auto* toplevel : toplevel::all(world)) {
      if (!toplevel)
        continue;
      WindowSnapshot item;
      item.id = toplevel->id();
      item.app_id = toplevel->app_id();
      item.title = toplevel->title();
      auto output_entity = toplevel->output_entity();
      item.output = output_entity == entt::null ? 0 : to_id(output_entity);
      auto bounds = toplevel->node().bounds;
      item.x = bounds.x;
      item.y = bounds.y;
      item.width = bounds.width;
      item.height = bounds.height;
      item.focused = toplevel->is_focused();
      item.fullscreen = toplevel->is_fullscreen();
      item.maximized = toplevel->is_maximized();
      item.mapped = toplevel->mapped();
      if (auto* script = world.try_resource<ScriptState>())
        item.floating = script->floating_windows.contains(item.id);
      item.opacity = toplevel->opacity().value;
      item.pid = toplevel->pid();
      item.lru = toplevel->lru;
      item.rotation = toplevel->node().rotation * 180.0 / std::numbers::pi;
      item.border_color = toplevel->border_color;
      item.z_index = toplevel->z_order().layer;
      for (const auto& tag : toplevel->tags().values)
        item.tags.push_back(tag.name());
      snapshot->windows.push_back(std::move(item));
    }

    if (auto* cursor = world.try_resource<CursorState>()) {
      auto [cx, cy] = cursor->position();
      snapshot->cursor_x = cx;
      snapshot->cursor_y = cy;
      snapshot->cursor_visible = cursor->visible;
    }
    snapshot->idle = seat::is_idle(world);

    auto output_view = world.view<Output, OutputTags>();
    for (auto entity : output_view) {
      auto* output = &output_view.get<Output>(entity);
      auto* tags = &output_view.get<OutputTags>(entity);
      auto geometry = output::logical_geometry(world, entity);
      OutputSnapshot item;
      item.id = output::id(world, entity);
      item.name = output->name;
      item.x = geometry.x;
      item.y = geometry.y;
      item.width = geometry.width;
      item.height = geometry.height;
      item.usable_x = output->usable_area.x;
      item.usable_y = output->usable_area.y;
      item.usable_width = output->usable_area.width;
      item.usable_height = output->usable_area.height;
      item.scale = output::scale(world, entity);
      item.focused = entity == focused_output;
      item.dpms = !output->dpms_off;
      for (const auto& tag : tags->values) item.tags.push_back(tag.name());
      snapshot->outputs.push_back(std::move(item));
    }
    return snapshot;
  }

  void flush_script_snapshot(hierro::World& world) {
    auto* state = world.try_resource<ScriptState>();
    if (!state || !state->engine || !state->snapshot_dirty)
      return;
    state->engine->update_snapshot(build_snapshot(world));
    state->snapshot_dirty = false;
  }

  void apply_window_rules(hierro::World& world, uint64_t id) {
    auto* state = world.try_resource<ScriptState>();
    if (!state || state->rules.empty())
      return;
    auto* toplevel = toplevel::from_id(world, id);
    if (!toplevel)
      return;
    const bool was_floating = state->floating_windows.contains(id);
    for (const auto& rule : state->rules) {
      if (!rule.app_id.empty() && rule.app_id != toplevel->app_id())
        continue;
      if (!rule.title.empty() && rule.title != toplevel->title())
        continue;
      if (!rule.output.empty()) {
        auto output_entity = toplevel->output_entity();
        if (output_entity == entt::null)
          continue;
        auto* output = world.try_get_mut<Output>(output_entity);
        if (!output || output->name != rule.output)
          continue;
      }
      if (!rule.tags.empty()) {
        std::vector<Tag> tags;
        for (const auto& value : rule.tags) {
          if (auto tag = Tag::parse_or_default(value))
            tags.push_back(std::move(*tag));
        }
        toplevel->set_tags(std::move(tags));
      }
      if (rule.floating) {
        if (*rule.floating)
          state->floating_windows.insert(id);
        else
          state->floating_windows.erase(id);
      }
      if (rule.fullscreen)
        toplevel->set_fullscreen(*rule.fullscreen);
      if (rule.opacity)
        toplevel->set_opacity(static_cast<float>(*rule.opacity));
      if (rule.border_color && !rule.border_color->empty())
        toplevel->set_border_color(*rule.border_color);
    }
    const bool is_floating = state->floating_windows.contains(id);
    if (is_floating != was_floating) {
      mark_script_snapshot_dirty(world);
      emit_compositor_event(
        world,
        "window.floating",
        glz::generic { { "id", id }, { "floating", is_floating } }
      );
    }
  }

  void run_command(hierro::World& world, const CompositorCommand& command) {
    if (auto* close = std::get_if<WindowClose>(&command)) {
      if (auto* toplevel = toplevel::from_id(world, close->id))
        toplevel->close();
    } else if (auto* focus = std::get_if<WindowFocus>(&command)) {
      if (auto* toplevel = toplevel::from_id(world, focus->id))
        seat::focus_toplevel(world, toplevel->entity);
    } else if (auto* move = std::get_if<WindowMove>(&command)) {
      if (auto* toplevel = toplevel::from_id(world, move->id)) {
        auto options = visual_options(
          move->duration,
          move->easing,
          move->opacity,
          move->rotation
        );
        snap_start_opacity(toplevel, move->from_opacity);
        if (move->from) {
          auto target = toplevel->layout().target;
          toplevel->set_geometry_from(
            *move->from,
            Rect<int> {
              move->x,
              move->y,
              static_cast<int>(std::lround(target.width)),
              static_cast<int>(std::lround(target.height)),
            },
            options
          );
        } else {
          toplevel->move(move->x, move->y, options);
        }
      }
    } else if (auto* resize = std::get_if<WindowResize>(&command)) {
      if (auto* toplevel = toplevel::from_id(world, resize->id)) {
        auto options = visual_options(
          resize->duration,
          resize->easing,
          resize->opacity,
          resize->rotation
        );
        snap_start_opacity(toplevel, resize->from_opacity);
        if (resize->from) {
          auto target = toplevel->layout().target;
          toplevel->set_geometry_from(
            *resize->from,
            Rect<int> {
              static_cast<int>(std::lround(target.x)),
              static_cast<int>(std::lround(target.y)),
              resize->width,
              resize->height,
            },
            options
          );
        } else {
          toplevel->resize(resize->width, resize->height, options);
        }
      }
    } else if (auto* opacity = std::get_if<WindowSetOpacity>(&command)) {
      if (auto* toplevel = toplevel::from_id(world, opacity->id)) {
        if (opacity->duration > 0) {
          toplevel->animate_opacity(
            static_cast<float>(opacity->opacity),
            animation_options(opacity->duration, opacity->easing)
          );
        } else {
          toplevel->set_opacity(static_cast<float>(opacity->opacity));
        }
      }
    } else if (auto* rotation = std::get_if<WindowSetRotation>(&command)) {
      if (
        auto* toplevel = toplevel::from_id(world, rotation->id);
        toplevel && std::isfinite(rotation->rotation)
      ) {
        const float radians = static_cast<float>(
          rotation->rotation * std::numbers::pi / 180.0
        );
        if (rotation->duration > 0) {
          auto options =
            animation_options(rotation->duration, rotation->easing);
          options.animate_rotation = true;
          options.rotation = radians;
          const auto bounds = toplevel->node().bounds;
          const Rect<int> rect {
            static_cast<int>(std::lround(bounds.x)),
            static_cast<int>(std::lround(bounds.y)),
            static_cast<int>(std::lround(bounds.width)),
            static_cast<int>(std::lround(bounds.height)),
          };
          toplevel->set_geometry_from(rect, rect, options);
        } else {
          world.resource<Scene>().set_node_rotation(
            toplevel->entity,
            radians
          );
          mark_script_snapshot_dirty(world);
        }
      }
    } else if (auto* geometry = std::get_if<WindowSetGeometry>(&command)) {
      if (auto* toplevel = toplevel::from_id(world, geometry->id)) {
        auto options = visual_options(
          geometry->duration,
          geometry->easing,
          geometry->opacity,
          geometry->rotation
        );
        snap_start_opacity(toplevel, geometry->from_opacity);
        Rect<int> to {
          geometry->x,
          geometry->y,
          geometry->width,
          geometry->height,
        };
        if (geometry->from) {
          toplevel->set_geometry_from(*geometry->from, to, options);
        } else {
          toplevel->move(to.x, to.y, options);
          toplevel->resize(to.width, to.height, options);
        }
      }
    } else if (auto* z_index = std::get_if<WindowSetZIndex>(&command)) {
      if (auto* toplevel = toplevel::from_id(world, z_index->id))
        toplevel->set_z_index(z_index->z_index);
    } else if (auto* tags = std::get_if<WindowSetTags>(&command)) {
      if (auto* toplevel = toplevel::from_id(world, tags->id)) {
        std::vector<Tag> parsed;
        for (const auto& value : tags->tags) {
          if (auto tag = Tag::parse_or_default(value))
            parsed.push_back(std::move(*tag));
        }
        toplevel->set_tags(std::move(parsed));
      }
    } else if (auto* fullscreen = std::get_if<WindowSetFullscreen>(&command)) {
      if (auto* toplevel = toplevel::from_id(world, fullscreen->id))
        toplevel->set_fullscreen(fullscreen->fullscreen);
    } else if (auto* floating = std::get_if<WindowSetFloating>(&command)) {
      if (auto* state = world.try_resource<ScriptState>()) {
        const bool was_floating =
          state->floating_windows.contains(floating->id);
        if (floating->floating)
          state->floating_windows.insert(floating->id);
        else
          state->floating_windows.erase(floating->id);
        if (was_floating != floating->floating) {
          mark_script_snapshot_dirty(world);
          emit_compositor_event(
            world,
            "window.floating",
            glz::generic {
              { "id", floating->id }, { "floating", floating->floating }
            }
          );
        }
      }
    } else if (auto* output_tags = std::get_if<OutputSelectTags>(&command)) {
      std::vector<Tag> parsed;
      for (const auto& value : output_tags->tags) {
        if (auto tag = Tag::parse_or_default(value))
          parsed.push_back(std::move(*tag));
      }
      output::set_tags(world, from_id(output_tags->id), std::move(parsed));
    } else if (auto* dpms = std::get_if<OutputSetDpms>(&command)) {
      if (auto entity = output::find_by_id(world, dpms->id);
          entity != entt::null) {
        output::set_dpms_mode(world, entity, dpms->enabled);
        mark_script_snapshot_dirty(world);
      }
    } else if (auto* spawn = std::get_if<SpawnProcess>(&command)) {
      if (!spawn->argv.empty())
        spawn_detached(spawn->argv);
    } else if (auto* notify = std::get_if<Notify>(&command)) {
      log::info("[notify] {}: {}", notify->summary, notify->body);
      emit_compositor_event(
        world,
        "compositor.notify",
        glz::generic {
          { "summary", notify->summary },
          { "body", notify->body },
        }
      );
    } else if (std::get_if<CompositorQuit>(&command)) {
      if (auto* runtime = world.try_resource<RuntimeState>())
        runtime->terminate();
    } else if (std::get_if<CompositorReload>(&command)) {
      if (
        auto* state = world.try_resource<ScriptState>(); state && state->engine
      )
        (void)state->engine->reload();
    } else if (auto* table = std::get_if<RegisterKeybindTable>(&command)) {
      if (auto* state = world.try_resource<ScriptState>()) {
        state->keybinds.clear();
        for (const auto& spec : table->keybinds) {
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
    } else if (auto* table = std::get_if<RegisterRuleTable>(&command)) {
      if (auto* state = world.try_resource<ScriptState>())
        state->rules = table->rules;
    } else if (auto* border = std::get_if<WindowSetBorderColor>(&command)) {
      if (auto* toplevel = toplevel::from_id(world, border->id))
        toplevel->set_border_color(border->color);
    } else if (auto* grab = std::get_if<WindowBeginMove>(&command)) {
      if (auto* toplevel = toplevel::from_id(world, grab->id))
        cursor::begin_move(world, toplevel->entity);
    } else if (auto* grab = std::get_if<WindowBeginResize>(&command)) {
      if (auto* toplevel = toplevel::from_id(world, grab->id))
        cursor::begin_resize(world, toplevel->entity);
    } else if (auto* config = std::get_if<InputSetKeyboard>(&command)) {
      auto& seat = world.resource<SeatState>();
      if (config->repeat_rate)
        seat.keyboard_repeat_rate = *config->repeat_rate;
      if (config->repeat_delay)
        seat.keyboard_repeat_delay = *config->repeat_delay;
      if (
        !config->layout.empty() || !config->variant.empty()
        || !config->options.empty()
      ) {
        seat.keyboard_layout_configured = true;
        seat.keyboard_layout = config->layout;
        seat.keyboard_variant = config->variant;
        seat.keyboard_options = config->options;
      }
      auto keyboards = world.view<Keyboard>();
      for (auto entity : keyboards)
        keyboard::apply_config(world, entity);
    } else if (auto* config = std::get_if<InputSetPointer>(&command)) {
      auto& seat = world.resource<SeatState>();
      if (config->accel_speed)
        seat.pointer_accel_speed = config->accel_speed;
      if (!config->accel_profile.empty())
        seat.pointer_accel_profile = config->accel_profile;
      if (config->natural_scroll)
        seat.pointer_natural_scroll = config->natural_scroll;
      auto pointers = world.view<Pointer>();
      for (auto entity : pointers) pointer::apply_config(world, entity);
    } else if (auto* config = std::get_if<InputSetTouchpad>(&command)) {
      auto& seat = world.resource<SeatState>();
      if (config->tap_to_click)
        seat.touchpad_tap_to_click = config->tap_to_click;
      if (config->natural_scroll)
        seat.touchpad_natural_scroll = config->natural_scroll;
      if (config->disable_while_typing)
        seat.touchpad_disable_while_typing = config->disable_while_typing;
      if (config->accel_speed)
        seat.touchpad_accel_speed = config->accel_speed;
      auto pointers = world.view<Pointer>();
      for (auto entity : pointers) pointer::apply_config(world, entity);
    } else if (auto* theme = std::get_if<CursorSetTheme>(&command)) {
      cursor::set_theme(
        world,
        theme->name,
        static_cast<int>(theme->size)
      );
    } else if (auto* shape = std::get_if<CursorSetShape>(&command)) {
      cursor::set_xcursor(world, shape->name);
    } else if (auto* visible = std::get_if<CursorSetVisible>(&command)) {
      cursor::set_visible(world, visible->visible);
      mark_script_snapshot_dirty(world);
    } else if (auto* env_set = std::get_if<EnvSet>(&command)) {
      if (env_set->name.find('=') == std::string::npos)
        setenv(env_set->name.c_str(), env_set->value.c_str(), 1);
    } else if (auto* env_unset = std::get_if<EnvUnset>(&command)) {
      unsetenv(env_unset->name.c_str());
    } else if (auto* idle = std::get_if<IdleSetInhibitor>(&command)) {
      seat::set_idle_inhibitor(world, idle->enabled);
    } else if (std::get_if<IdleNotifyActivity>(&command)) {
      seat::notify_idle_activity(world);
    } else if (auto* idle = std::get_if<IdleAddTimeout>(&command)) {
      world.resource<SeatState>().add_idle_timeout(
        idle->name,
        std::chrono::milliseconds(idle->timeout_ms)
      );
    } else if (auto* idle = std::get_if<IdleRemoveTimeout>(&command)) {
      seat::remove_idle_timeout(world, idle->name);
    } else if (std::get_if<IdleClearTimeouts>(&command)) {
      seat::clear_idle_timeouts(world);
    }
  }

  void coalesce(std::vector<CompositorCommand>& commands) {
    std::vector<CompositorCommand> result;
    result.reserve(commands.size());
    for (auto& command : commands) {
      auto id = std::visit(
        [](auto& value) -> std::optional<uint64_t> {
          using T = std::decay_t<decltype(value)>;
          if constexpr (
            std::is_same_v<T, WindowMove> || std::is_same_v<T, WindowResize>
            || std::is_same_v<T, WindowSetOpacity>
            || std::is_same_v<T, WindowSetGeometry>
            || std::is_same_v<T, WindowSetRotation>
          )
            return value.id;
          return {};
        },
        command
      );
      if (!id) {
        result.push_back(std::move(command));
        continue;
      }
      auto existing =
        std::find_if(result.begin(), result.end(), [&](auto& candidate) {
          return std::visit(
            [&](auto& value) {
              using T = std::decay_t<decltype(value)>;
              if constexpr (
                std::is_same_v<T, WindowMove> || std::is_same_v<T, WindowResize>
                || std::is_same_v<T, WindowSetOpacity>
                || std::is_same_v<T, WindowSetGeometry>
            || std::is_same_v<T, WindowSetRotation>
              )
                return candidate.index() == command.index() && value.id == *id;
              return false;
            },
            candidate
          );
        });
      if (existing != result.end())
        *existing = std::move(command);
      else
        result.push_back(std::move(command));
    }
    commands = std::move(result);
  }

  void drain_commands(hierro::World& world, ScriptState& state) {
    if (!state.engine)
      return;
    auto commands = state.engine->drain_commands();
    coalesce(commands);
    for (const auto& command : commands) {
      run_command(world, command);
      state.snapshot_dirty = true;
    }
  }

  int handle_command_event(int, uint32_t, void* data) {
    auto* state = static_cast<ScriptState*>(data);
    if (!state || !state->world)
      return 0;
    drain_commands(*state->world, *state);
    return 0;
  }

  void
  shutdown_script(hierro::World& world, bool remove_display_listener = true) {
    auto* state = world.try_resource<ScriptState>();
    if (!state)
      return;
    state->command_source.reset();
    if (remove_display_listener && state->display_listener_installed) {
      wl_list_remove(&state->display_destroy.link);
      state->display_listener_installed = false;
    }
    state->engine.reset();
  }

  void handle_display_destroy(wl_listener* listener, void*) {
    ScriptState* state = nullptr;
    state = wl_container_of(listener, state, display_destroy);
    state->display_listener_installed = false;
    if (state->world)
      shutdown_script(*state->world, false);
  }

} // namespace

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
    options.packages_dir = util::packages_dir();
    options.extension_dirs.push_back(std::move(data));
  }
  options.extension_dirs.push_back("/usr/share/ura");
  options.package_dirs.push_back("/usr/share/ura/packages");
  options.system_package_dirs.push_back("/usr/share/ura/packages");

  auto& state = world.ensure_resource<ScriptState>();
  state.world = &world;
  state.engine = std::make_unique<ScriptEngine>(std::move(options));
  if (!state.engine)
    return hierro::ResourceExhausted("failed to create script engine");
  state.flush_snapshot = &flush_script_snapshot;

  // Client commits and scene/bounds changes must schedule a fresh JS
  // snapshot; otherwise handlers read one-step-behind state.
  world.observe<VisualBoundsChangedEvent>(
    [](hierro::World& w, const VisualBoundsChangedEvent&) {
      mark_script_snapshot_dirty(w);
    }
  );
  world.observe<SceneDirtyEvent>([](hierro::World& w, const SceneDirtyEvent&) {
    mark_script_snapshot_dirty(w);
  });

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
        auto* loop = wl_display_get_event_loop(wayland->display);
        state->command_source.reset(wl_event_loop_add_fd(
          loop,
          state->engine->command_event_fd(),
          WL_EVENT_READABLE,
          handle_command_event,
          state
        ));
        if (!state->command_source)
          return hierro::ResourceExhausted(
            "failed to register script command fd"
          );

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
        state->snapshot_dirty = true;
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
      hierro::Stage::Update,
      [](hierro::World& world) -> hierro::Status {
        flush_script_snapshot(world);
        return hierro::Ok();
      }
    )
    .named("publish_script_snapshot_system");

  app
    .add_system(
      hierro::Stage::Shutdown,
      [](hierro::World& world) -> hierro::Status {
        if (auto* state = world.try_resource<ScriptState>(); state && state->engine)
          state->engine->emit_event("compositor.shutdown", glz::generic {});
        shutdown_script(world);
        return hierro::Ok();
      }
    )
    .named("script_shutdown")
    .after_system("ipc_shutdown")
    .before_system("wayland_destroy_display");

  return hierro::Ok();
}

void mark_script_snapshot_dirty(hierro::World& world) {
  if (auto* state = world.try_resource<ScriptState>())
    state->snapshot_dirty = true;
}

bool has_event_interest(
  const hierro::World& world,
  std::string_view event_name
) {
  if (event_name == "window.open")
    return true;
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

  if (event_name == "window.open") {
    if (auto id = event_id(data))
      apply_window_rules(world, *id);
  }

  if (event_name == "cursor.move") {
    if (state->engine->has_event_subscribers(event_name))
      state->pending_cursor_move = std::move(data);
    return;
  }
  if (state->engine->has_event_subscribers(event_name)) {
    // Pure input events cannot change snapshot state, so they may reuse
    // the snapshot as-is when nothing marked it dirty (cursor motion at
    // report rate would otherwise rebuild it every event). Every other
    // event may imply a state change (window.move/resize/activate, tag
    // changes, output changes, ...), so it always rebuilds first.
    const bool pure_input = event_name == "seat.key"
      || event_name == "seat.mouse_button"
      || event_name == "seat.mouse_axis"
      || event_name.starts_with("seat.swipe_")
      || event_name.starts_with("idle.");
    if (state->snapshot_dirty || !pure_input) {
      state->engine->update_snapshot(build_snapshot(world));
      state->snapshot_dirty = false;
    }
    state->engine->emit_event(std::string(event_name), std::move(data));
    return;
  }
  state->snapshot_dirty = true;
}


} // namespace ura
