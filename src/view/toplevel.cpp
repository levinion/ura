#include "protocols/protocols.hpp"
#include "view/toplevel.hpp"

#include <cmath>

#include "scene/animation_system.hpp"
#include "scene/scene.hpp"
#include "scene/layer.hpp"
#include "util/flexible.hpp"
#include "internal/wlr_headers.hpp"
#include "util/rgb.hpp"
#include "core/wl_listeners.hpp"
#include "core/runtime_state.hpp"
#include "seat/seat.hpp"
#include "core/lua.hpp"
#include "core/wayland_state.hpp"
#include "core/entity.hpp"
#include "view/output.hpp"
#include "ext_workspace.hpp"
#include "protocols/callbacks.hpp"
#include "seat/seat.hpp"
#include "seat/text_input.hpp"
#include "core/lua.hpp"
#include "view/frozen_surface_store.hpp"
#include "frame/plugin.hpp"
#include "protocols/surface_extensions.hpp"
#include "view/view_queries.hpp"
#include "protocols/callbacks.hpp"

namespace ura {

namespace {

  Rect<double>
  scale_rect_around_center(const Rect<double>& bounds, float scale) {
    if (scale == 1.f || bounds.empty())
      return bounds;
    auto width = bounds.width * static_cast<double>(scale);
    auto height = bounds.height * static_cast<double>(scale);
    return Rect<double> {
      .x = bounds.x + (bounds.width - width) / 2.0,
      .y = bounds.y + (bounds.height - height) / 2.0,
      .width = width,
      .height = height,
    };
  }

} // namespace

Scene& Toplevel::scene_model() {
  return scene_resource();
}

const WindowLayout& Toplevel::layout() {
  return this->scene_model().get<WindowLayout>(this->entity);
}

const SurfaceContent& Toplevel::content() {
  return this->scene_model().get<SurfaceContent>(this->entity);
}

const SceneNode& Toplevel::node() {
  return this->scene_model().get<SceneNode>(this->entity);
}

const Visibility& Toplevel::visibility() {
  return this->scene_model().get<Visibility>(this->entity);
}

const ZOrder& Toplevel::z_order() {
  return this->scene_model().get<ZOrder>(this->entity);
}

const WindowTags& Toplevel::tags() {
  return this->scene_model().get<WindowTags>(this->entity);
}

const Opacity& Toplevel::opacity() {
  return this->scene_model().get<Opacity>(this->entity);
}

void Toplevel::init(wlr_xdg_toplevel* xdg_toplevel) {
  this->handle = xdg_toplevel;
  this->cached_title = xdg_toplevel->title ? xdg_toplevel->title : "";
  this->cached_app_id = xdg_toplevel->app_id ? xdg_toplevel->app_id : "";
  if (auto* resource = xdg_toplevel->base->surface->resource) {
    if (auto* client = wl_resource_get_client(resource)) {
      pid_t client_pid = 0;
      uid_t uid = 0;
      gid_t gid = 0;
      wl_client_get_credentials(client, &client_pid, &uid, &gid);
      this->client_pid = static_cast<int>(client_pid);
    }
  }

  if (auto* meta = world().registry().try_get<ToplevelMeta>(this->entity)) {
    meta->title = this->cached_title;
    meta->app_id = this->cached_app_id;
    meta->client_pid = this->client_pid;
  }

  auto output = output::current(world());
  WindowTags tags;
  if (output != entt::null)
    tags.values = world().registry().get<OutputTags>(output).values;

  scene_resource().attach_toplevel(
    this->entity,
    Rect<double> {},
    std::move(tags),
    ZOrder { SceneLayer::Normal, 0 }
  );
  auto entity_data = entity_to_userdata(this->entity);
  xdg_toplevel->base->data = entity_data;
  xdg_toplevel->base->surface->data = entity_data;
  this->set_scale(this->scale());

  if (wayland_state().ext_workspace)
    wayland_state().ext_workspace->refresh();

  // register callback
  {
    this->listeners.register_callback(
      &xdg_toplevel->base->surface->events.map,
      on_toplevel_map,
      entity_data
    );
    this->listeners.register_callback(
      &xdg_toplevel->base->surface->events.unmap,
      on_toplevel_unmap,
      entity_data
    );
    this->listeners.register_callback(
      &xdg_toplevel->base->surface->events.commit,
      on_toplevel_commit,
      entity_data
    );
    this->listeners.register_callback(
      &xdg_toplevel->events.destroy,
      on_toplevel_destroy,
      entity_data
    );
    // this->listeners.register_callback(
    //   &xdg_toplevel->events.request_resize,
    //   on_toplevel_request_resize,
    //   toplevel
    // );
    this->listeners.register_callback(
      &xdg_toplevel->events.request_maximize,
      on_toplevel_request_maximize,
      entity_data
    );
    this->listeners.register_callback(
      &xdg_toplevel->events.request_fullscreen,
      on_toplevel_request_fullscreen,
      entity_data
    );
    this->listeners.register_callback(
      &xdg_toplevel->events.set_app_id,
      on_toplevel_set_app_id,
      entity_data
    );
    this->listeners.register_callback(
      &xdg_toplevel->events.set_title,
      on_toplevel_set_title,
      entity_data
    );
  }

  // forign toplevel handle
  this->foreign_handle = wlr_foreign_toplevel_handle_v1_create(
    xdg_shell_protocol_state().foreign_manager
  );
  this->foreign_handle->data = entity_to_userdata(this->entity);

  this->listeners.register_callback(
    &this->foreign_handle->events.request_fullscreen,
    on_foreign_toplevel_handle_request_fullscreen,
    entity_data
  );
  this->listeners.register_callback(
    &this->foreign_handle->events.request_activate,
    on_foreign_toplevel_handle_request_activate,
    entity_data
  );
}

void Toplevel::destroy() {
  this->destroying = true;
  this->listeners = WlListenerGroup {};
  this->cancel_transition_timer();
  if (this->icon) {
    wlr_xdg_toplevel_icon_v1_unref(this->icon);
    this->icon = nullptr;
  }
  for (auto* popup : text_input_state().popups) {
    if (popup->parent == this->entity)
      popup->parent = entt::null;
  }
  if (wayland_state().ext_workspace)
    wayland_state().ext_workspace->refresh();
  if (this->is_focused()) {
    seat_state().focus_lru();
  }
  wlr_foreign_toplevel_handle_v1_destroy(this->foreign_handle);
  this->dismiss_popups();

  auto args = flexible::create_table();
  args.set("id", this->id());
  lua_state().lua->emit_hook("window-close", args);

  // Close animations are opt-in. A plugin requests one from the window-close
  // hook with ura.api.animate_window_close(); the request captured the final
  // committed content while it was still alive.
  auto* animations = &animation_system();
  auto close_target = this->pending_close_target;
  auto close_bounds = this->pending_close_bounds;
  auto close_options = this->pending_close_options;
  auto close_scale = this->pending_close_scale;
  auto close_opacity = this->pending_close_opacity;

  if (animations && close_target != 0 && close_options.duration.count() > 0) {
    auto ghost = spawn_lua_entity(world());
    auto& registry = world().registry();
    auto& scene = this->scene_model();
    registry.emplace_or_replace<WindowLayout>(ghost, this->layout());
    registry.emplace_or_replace<SurfaceContent>(ghost, this->content());
    auto node = this->node();
    node.bounds = close_bounds;
    registry.emplace_or_replace<SceneNode>(ghost, node);
    registry.emplace_or_replace<Visibility>(
      ghost,
      Visibility { .visible = true, .occluded = false }
    );
    registry.emplace_or_replace<ZOrder>(ghost, this->z_order());
    registry.emplace_or_replace<Opacity>(ghost, this->opacity());
    registry.emplace_or_replace<ShaderEffect>(
      ghost,
      ShaderEffect { .effect = this->effect() }
    );
    registry.emplace_or_replace<RenderTarget>(
      ghost,
      RenderTarget { .resource = close_target }
    );
    if (
      auto* effect_animation =
        registry.try_get<EffectUniformAnimation>(this->entity)
    ) {
      registry.emplace_or_replace<EffectUniformAnimation>(
        ghost,
        *effect_animation
      );
    }
    registry.emplace_or_replace<WindowTransition>(ghost, WindowTransition {});
    registry.emplace_or_replace<WindowAnimation>(ghost, WindowAnimation {});
    scene.invalidate();

    auto from = close_bounds;
    auto to = scale_rect_around_center(from, close_scale);
    auto options = close_options;
    options.animate_opacity = true;
    options.opacity = close_opacity;
    animations->animate_from(ghost, from, to, options);
    if (
      auto* animation = registry.try_get<WindowAnimation>(ghost);
      animation && animation->running
    ) {
      animation->destroy_on_finish = true;
    } else {
      frozen_surface_store().destroy_scene_entity(world(), ghost);
    }
  } else if (close_target != 0) {
    frozen_surface_store().release_render_target(close_target);
  }
  this->pending_close_target = 0;

  // Keep the entity resolvable while window-close runs, then invalidate it.
  auto entity = this->entity;
  this->entity = entt::null;
  destroy_entity(world(), entity);
  request_all_output_frames(world(), true);
}

void Toplevel::commit() {
  entt::entity output = entt::null;
  if (
    this->handle->requested.fullscreen
    && this->handle->requested.fullscreen_output
  ) {
    output =
      output::find_by_wlr(world(), this->handle->requested.fullscreen_output);
  }
  if (output == entt::null)
    output = this->output_entity();
  if (output == entt::null)
    output = output::current(world());
  if (output == entt::null || !this->handle->base->initialized) {
    return;
  }
  this->set_output(output);
  auto previous_content = this->content();
  this->update_surface_content_from_surface();
  auto content_changed = previous_content != this->content();
  // first commit
  if (this->handle->base->initial_commit) {
    if (this->decoration)
      wlr_xdg_toplevel_decoration_v1_set_mode(
        this->decoration,
        WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE
      );
    // let the client to decide its size
    if (
      this->handle->base->current.geometry.width == 0
      || this->handle->base->current.geometry.height == 0
    ) {
      wlr_xdg_toplevel_set_size(this->handle, 0, 0);
      return;
    }
  }

  // second commit
  if (!this->prepared) {
    // set a default size if the given size is invalid
    if (
      this->handle->base->current.geometry.width == 0
      || this->handle->base->current.geometry.height == 0
    ) {
      this->resize(800, 600);
    } else {
      auto target = this->layout().target;
      auto content = this->content();
      if (!content.empty()) {
        target.width = static_cast<double>(content.geometry.width);
        target.height = static_cast<double>(content.geometry.height);
      } else {
        target.width =
          static_cast<double>(this->handle->base->current.geometry.width);
        target.height =
          static_cast<double>(this->handle->base->current.geometry.height);
      }
      scene_resource().set_layout_target(this->entity, target);
    }
    if (this->handle->requested.fullscreen) {
      auto geo = output::logical_geometry(world(), output);
      this->resize(geo.width, geo.height);
      this->move(geo.x, geo.y);
    } else if (this->handle->requested.maximized) {
      auto geo = world().registry().get<Output>(output).usable_area;
      this->resize(geo.width, geo.height);
      this->move(geo.x, geo.y);
    } else {
      this->center();
    }
    this->prepared = true;
    this->apply_pending_fullscreen_output();
    this->scene_model().sync_scene_node(this->entity);

    auto args = flexible::create_table();
    args.set("id", this->id());
    args.set("pid", this->pid());
    lua_state().lua->emit_hook("window-new", args);
  }

  auto started_transition = this->check_transition_commit();
  if (content_changed && !started_transition && this->prepared) {
    auto* transition =
      this->scene_model().try_get<WindowTransition>(this->entity);
    auto waiting = transition
      && transition->phase == WindowTransitionPhase::WaitingForCommit;
    if (!waiting) {
      auto* animation =
        this->scene_model().try_get<WindowAnimation>(this->entity);
      auto* animations = &animation_system();
      if (animation && animation->running && animations) {
        auto now = AnimationClock::now();
        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
          now - animation->start
        );
        auto remaining = animation->options.duration - elapsed;
        if (remaining < std::chrono::milliseconds::zero())
          remaining = std::chrono::milliseconds::zero();
        auto options = animation->options;
        options.duration = remaining;
        animations->animate_from(
          this->entity,
          animations->sample(this->entity, now),
          this->layout_target_rect(),
          options,
          now
        );
      } else {
        this->scene_model().sync_scene_node(this->entity);
      }
    }
  }

  // update opacity
  this->set_opacity(this->opacity().value);
}

void Toplevel::focus() {
  if (!this->handle->base->initialized || this->is_focused() || !this->mapped())
    return;

  auto seat = seat_state().seat;
  auto surface = this->handle->base->surface;

  scene_resource().raise(this->entity);
  wlr_xdg_toplevel_set_activated(this->handle, true);
  wlr_foreign_toplevel_handle_v1_set_activated(this->foreign_handle, true);
  auto keyboard = wlr_seat_get_keyboard(seat);
  if (keyboard) {
    wlr_seat_keyboard_notify_enter(
      seat,
      surface,
      keyboard->keycodes,
      keyboard->num_keycodes,
      &keyboard->modifiers
    );
  }
  text_input_state().focus_text_input(surface);
  this->lru = std::chrono::steady_clock::now().time_since_epoch().count();

  auto args = flexible::create_table();
  args.set("id", this->id());
  lua_state().lua->emit_hook("window-focus", args);
}

void Toplevel::unfocus() {
  if (!this->handle->base->initialized)
    return;

  auto focused = this->is_focused();
  if (!this->destroying) {
    wlr_xdg_toplevel_set_activated(this->handle, false);
    wlr_foreign_toplevel_handle_v1_set_activated(this->foreign_handle, false);
  }
  if (!focused)
    return;

  text_input_state().unfocus_active_text_input();

  this->dismiss_popups();

  auto args = flexible::create_table();
  args.set("id", this->id());
  lua_state().lua->emit_hook("window-unfocus", args);
}

// get toplevel instance from wlr_surface, it asserts the surface's role is xdg_toplevel
Toplevel* Toplevel::from(wlr_surface* surface) {
  if (!surface)
    return nullptr;
  auto entity = entity_from_userdata(surface->data);
  if (entity == entt::null) {
    auto* xdg_surface = wlr_xdg_surface_try_from_wlr_surface(surface);
    if (xdg_surface)
      entity = entity_from_userdata(xdg_surface->data);
  }
  auto* toplevel = world().registry().try_get<Toplevel>(entity);
  return toplevel;
}

Toplevel* Toplevel::from(uint64_t id) {
  auto entity = ura::from_id(id);
  return world().registry().try_get<Toplevel>(entity);
}

namespace toplevel {
  Toplevel* from_surface(hierro::World& world, wlr_surface* surface) {
    if (!surface)
      return nullptr;
    auto entity = entity_from_userdata(surface->data);
    if (entity == entt::null) {
      if (auto* xdg_surface = wlr_xdg_surface_try_from_wlr_surface(surface))
        entity = entity_from_userdata(xdg_surface->data);
    }
    return world.registry().try_get<Toplevel>(entity);
  }

  Toplevel* from_id(hierro::World& world, uint64_t id) {
    auto entity = ura::from_id(id);
    return world.registry().try_get<Toplevel>(entity);
  }

  entt::entity spawn(hierro::World& world, wlr_xdg_toplevel* handle) {
    if (!handle)
      return entt::null;
    auto entity = world.spawn();
    auto& registry = world.registry();
    registry.emplace<LuaUserdata>(entity);
    auto& toplevel = registry.emplace<Toplevel>(entity);
    toplevel.entity = entity;
    toplevel.init(handle);
    return entity;
  }
} // namespace toplevel

void Toplevel::activate() {
  auto args = flexible::create_table();
  args.set("id", this->id());

  auto results =
    lua_state().lua->emit_hook<std::vector<bool>>("pre-window-activate", args);
  if (
    results
    && std::find(results->begin(), results->end(), false) != results->end()
  )
    return;

  auto output = this->output_entity();
  if (output == entt::null)
    return;
  auto tags = this->tags().values;
  output::set_tags(world(), output, std::move(tags));
  seat_state().focus_toplevel(this->entity);
  lua_state().lua->emit_hook("window-activate", args);
}

bool Toplevel::move(int x, int y) {
  return this->move(x, y, AnimationOptions {});
}

bool Toplevel::move(int x, int y, const AnimationOptions& options) {
  auto target = this->layout().target;
  if (x == target.x && y == target.y)
    return false;

  auto old_output = this->prepared ? this->output_entity() : entt::null;
  target.x = static_cast<double>(x);
  target.y = static_cast<double>(y);
  this->scene_model().set_layout_target(this->entity, target);
  if (this->prepared) {
    auto new_output = this->output_entity();
    this->set_output(new_output);
    if (old_output != new_output) {
      if (this->is_tag_matched()) {
        this->map();
      } else {
        auto refocus = this->is_focused();
        this->unmap();
        if (refocus)
          seat_state().focus_lru();
      }
    }
  }

  auto* scene = &this->scene_model();
  if (this->prepared && this->visibility().visible) {
    auto* transition = scene->try_get<WindowTransition>(this->entity);
    if (
      transition && transition->phase == WindowTransitionPhase::WaitingForCommit
    ) {
      // A resize is waiting for the client. Keep the old visual state but
      // remember the new layout anchor; the FLIP animation will use it once
      // the matching surface commit arrives.
      transition->requested_target.x = static_cast<double>(x);
      transition->requested_target.y = static_cast<double>(y);

      // Layout plugins usually call resize() and move() together. If only the
      // move rule is animated, the resize transition must inherit its timing;
      // otherwise the commit would complete with a zero-duration snap.
      transition->inherit(options);
    } else if (auto* animations = &animation_system()) {
      animations->settle(this->entity);
      auto from = scene->node_bounds(this->entity);
      auto content = this->content();
      auto to = Rect<double> {
        .x = static_cast<double>(x),
        .y = static_cast<double>(y),
        .width = static_cast<double>(content.geometry.width),
        .height = static_cast<double>(content.geometry.height),
      };
      if (to.empty()) {
        scene->sync_scene_node(this->entity);
      } else {
        animations->animate_from(this->entity, from, to, options);
      }
    }
  } else {
    scene->sync_scene_node(this->entity);
  }

  auto args = flexible::create_table();
  args.set("id", this->id());
  lua_state().lua->emit_hook("window-move", args);

  return true;
}

bool Toplevel::resize(int width, int height) {
  return this->resize(width, height, AnimationOptions {});
}

bool Toplevel::resize(int width, int height, const AnimationOptions& options) {
  if (!this->handle->base->initialized)
    return false;

  if (width <= 0 || height <= 0)
    return false;

  // if (this->handle->current.max_width > 0) {
  //   width = std::min(width, this->handle->current.max_width);
  // }
  if (this->handle->current.min_width > 0) {
    width = std::max(width, this->handle->current.min_width);
  }
  // if (this->handle->current.max_height > 0) {
  //   height = std::min(height, this->handle->current.max_height);
  // }
  if (this->handle->current.min_height > 0) {
    height = std::max(height, this->handle->current.min_height);
  }

  auto target = this->layout().target;
  if (
    width == static_cast<int>(target.width)
    && height == static_cast<int>(target.height)
  )
    return false;

  auto* scene = &this->scene_model();
  auto* transition = scene->try_get<WindowTransition>(this->entity);
  auto previous_request =
    transition ? transition->requested_target : Rect<double> {};
  auto was_waiting =
    transition && transition->phase == WindowTransitionPhase::WaitingForCommit;
  auto same_pending_size = was_waiting
    && static_cast<int>(previous_request.width) == width
    && static_cast<int>(previous_request.height) == height;

  target.width = static_cast<double>(width);
  target.height = static_cast<double>(height);
  scene->set_layout_target(this->entity, target);

  if (!this->prepared || !this->visibility().visible) {
    this->cancel_transition_timer();
    if (transition) {
      transition->phase = WindowTransitionPhase::Idle;
      transition->generation++;
    }
    wlr_xdg_toplevel_set_size(this->handle, width, height);
    scene->sync_scene_node(this->entity);

    auto args = flexible::create_table();
    args.set("id", this->id());
    lua_state().lua->emit_hook("window-resize", args);
    return true;
  }

  if (!transition)
    transition = &scene->ensure_window_transition(this->entity);

  auto* animations = &animation_system();
  if (animations)
    animations->settle(this->entity);

  auto from = scene->node_bounds(this->entity);
  auto layout = this->layout();
  auto content = this->content();

  transition->generation++;
  transition->from = from;
  transition->resolved_target = {};
  transition->requested_target = Rect<double> {
    .x = layout.target.x,
    .y = layout.target.y,
    .width = static_cast<double>(width),
    .height = static_cast<double>(height),
  };
  transition->options = options;

  auto size_matches_content =
    content.geometry.width == width && content.geometry.height == height;
  auto needs_configure =
    !size_matches_content || (was_waiting && !same_pending_size);

  if (!needs_configure) {
    transition->phase = WindowTransitionPhase::Idle;
    transition->resolved_target = Rect<double> {
      .x = layout.target.x,
      .y = layout.target.y,
      .width = static_cast<double>(content.geometry.width),
      .height = static_cast<double>(content.geometry.height),
    };
    this->cancel_transition_timer();
    if (animations) {
      animations->animate_from(
        this->entity,
        from,
        transition->resolved_target,
        options
      );
    }
  } else {
    transition->phase = WindowTransitionPhase::WaitingForCommit;
    if (!same_pending_size) {
      transition->base_configure_serial =
        this->handle->base->current.configure_serial;
      transition->base_seq = this->handle->base->surface->current.seq;
      transition->configure_serial =
        wlr_xdg_toplevel_set_size(this->handle, width, height);
    }
    transition->deadline =
      AnimationClock::now() + std::chrono::milliseconds(250);
    this->schedule_transition_timeout(transition->generation);
  }

  auto args = flexible::create_table();
  args.set("id", this->id());
  lua_state().lua->emit_hook("window-resize", args);
  return true;
}

void Toplevel::animate_opacity(float opacity, const AnimationOptions& options) {
  auto opacity_value = std::clamp(opacity, 0.f, 1.f);
  auto* scene = &this->scene_model();
  if (!this->prepared || !this->visibility().visible) {
    scene->set_opacity(this->entity, opacity_value);
    return;
  }

  auto* animations = &animation_system();
  if (!animations) {
    scene->set_opacity(this->entity, opacity_value);
    return;
  }

  auto animation_options = options;
  animation_options.animate_opacity = true;
  animation_options.opacity = opacity_value;

  // Bounds stay at their current value; only Opacity is interpolated. The
  // animation system keeps the opacity transition alive if a layout change
  // retargets the bounds animation in the meantime.
  auto bounds = scene->node_bounds(this->entity);
  animations->animate_from(this->entity, bounds, bounds, animation_options);
}

void Toplevel::animate_open(
  const AnimationOptions& options,
  float from_scale,
  float from_opacity,
  float from_rotation,
  float to_scale,
  float to_opacity,
  float to_rotation
) {
  auto* animations = &animation_system();
  auto* scene = &this->scene_model();
  if (!animations || !this->prepared || !this->visibility().visible)
    return;

  auto base = scene->node_bounds(this->entity);
  if (base.empty())
    return;

  auto from = scale_rect_around_center(base, from_scale);
  auto to = scale_rect_around_center(base, to_scale);
  auto animation_options = options;
  animation_options.animate_opacity = true;
  animation_options.opacity = std::clamp(to_opacity, 0.f, 1.f);
  animation_options.animate_rotation = from_rotation != to_rotation;
  animation_options.rotation = to_rotation;

  scene->set_opacity(this->entity, std::clamp(from_opacity, 0.f, 1.f));
  scene->set_node_rotation(this->entity, from_rotation);
  animations->animate_from(this->entity, from, to, animation_options);
}

void Toplevel::request_close_animation(
  const AnimationOptions& options,
  float to_scale,
  float to_opacity
) {
  if (
    !this->prepared || !this->handle->base->surface
    || options.duration.count() <= 0
  )
    return;

  if (this->pending_close_target != 0)
    frozen_surface_store().release_render_target(this->pending_close_target);

  auto content = this->content();
  auto handle = frozen_surface_store().capture_surface(
    this->handle->base->surface,
    content.geometry.x,
    content.geometry.y
  );
  if (handle == 0)
    return;

  this->pending_close_target = handle;
  this->pending_close_bounds = this->node().bounds;
  this->pending_close_options = options;
  this->pending_close_scale = to_scale;
  this->pending_close_opacity = std::clamp(to_opacity, 0.f, 1.f);
  world().registry().emplace_or_replace<PendingCloseAnimation>(
    this->entity,
    PendingCloseAnimation {
      .target = this->pending_close_target,
      .options = this->pending_close_options,
      .bounds = this->pending_close_bounds,
      .scale = this->pending_close_scale,
      .opacity = this->pending_close_opacity,
    }
  );
}

void Toplevel::close() {
  wlr_xdg_toplevel_send_close(this->handle);
  this->set_output(entt::null);
}

void Toplevel::map() {
  if (
    this->mapped() || !this->handle->base->surface->mapped
    || !this->is_tag_matched()
  )
    return;

  auto args = flexible::create_table();
  args.set("id", this->id());
  args.set("initial", this->initial_map);
  args.set("pid", this->pid());

  lua_state().lua->emit_hook("pre-window-map", args);

  this->scene_model().set_visible(this->entity, true);
  this->scene_model().sync_scene_node(this->entity);
  if (this->pending_close_target != 0) {
    frozen_surface_store().release_render_target(this->pending_close_target);
    this->pending_close_target = 0;
    this->pending_close_options = {};
    this->pending_close_bounds = {};
  }

  lua_state().lua->emit_hook("window-map", args);

  this->initial_map = false;
}

void Toplevel::unmap() {
  // Keep the foreign-toplevel state in sync even if the scene visibility was
  // already cleared by another path.
  wlr_foreign_toplevel_handle_v1_set_activated(this->foreign_handle, false);

  // The surface's mapped flag may already be false when the unmap signal is
  // emitted, so use our scene visibility as the source of truth here.
  if (!this->visibility().visible) {
    if (seat_state().focused_toplevel() == this) {
      seat_state().unfocus();
      seat_state().focus_lru();
    }
    return;
  }

  auto args = flexible::create_table();
  args.set("id", this->id());
  lua_state().lua->emit_hook("pre-window-unmap", args);

  // Hidden windows must not keep a pending commit transition or a running
  // layout animation alive. They are re-synchronized on the next map/commit.
  this->cancel_transition_timer();
  if (
    auto* transition =
      this->scene_model().try_get<WindowTransition>(this->entity)
  ) {
    transition->phase = WindowTransitionPhase::Idle;
    transition->generation++;
  }
  if (auto* animations = &animation_system())
    animations->cancel(this->entity);

  this->scene_model().set_visible(this->entity, false);

  if (seat_state().focused_toplevel() == this) {
    seat_state().unfocus();
    // The client may unmap as part of surface destruction before the
    // xdg_toplevel destroy event. Move keyboard focus immediately so a
    // closing/hidden window does not leave the seat without a focus.
    seat_state().focus_lru();
  }

  lua_state().lua->emit_hook("window-unmap", args);
}

std::string Toplevel::title() {
  return this->cached_title;
}

std::string Toplevel::app_id() {
  return this->cached_app_id;
}

int Toplevel::pid() const {
  return this->client_pid;
}

void Toplevel::set_icon(wlr_xdg_toplevel_icon_v1* next) {
  if (next)
    wlr_xdg_toplevel_icon_v1_ref(next);
  if (this->icon)
    wlr_xdg_toplevel_icon_v1_unref(this->icon);
  this->icon = next;
  auto args = flexible::create_table();
  args.set("id", this->id());
  lua_state().lua->emit_hook("window-icon-change", args);
}

std::string Toplevel::icon_name() {
  return this->icon && this->icon->name ? this->icon->name : "";
}

std::vector<std::array<int, 3>> Toplevel::icon_buffers() {
  std::vector<std::array<int, 3>> buffers;
  if (!this->icon)
    return buffers;

  wlr_xdg_toplevel_icon_v1_buffer* buffer = nullptr;
  wl_list_for_each(buffer, &this->icon->buffers, link) {
    if (!buffer->buffer)
      continue;
    buffers.push_back(
      std::array<int, 3> {
        buffer->buffer->width,
        buffer->buffer->height,
        buffer->scale,
      }
    );
  }
  return buffers;
}

void Toplevel::set_title(std::string title) {
  this->cached_title = title;
  if (auto* meta = world().registry().try_get<ToplevelMeta>(this->entity))
    meta->title = title;
  wlr_foreign_toplevel_handle_v1_set_title(this->foreign_handle, title.data());
  auto args = flexible::create_table();
  args.set("id", this->id());
  lua_state().lua->emit_hook("window-title-change", args);
}

void Toplevel::set_app_id(std::string app_id) {
  this->cached_app_id = app_id;
  if (auto* meta = world().registry().try_get<ToplevelMeta>(this->entity))
    meta->app_id = app_id;
  wlr_foreign_toplevel_handle_v1_set_app_id(
    this->foreign_handle,
    app_id.data()
  );
  auto args = flexible::create_table();
  args.set("id", this->id());
  lua_state().lua->emit_hook("window-app_id-change", args);
}

void Toplevel::set_z_index(int z_index) {
  if (this->z_order().layer == z_index)
    return;
  this->scene_model().set_layer(this->entity, z_index);
}

bool Toplevel::is_focused() {
  return seat_state().focused_toplevel() == this;
}

void Toplevel::center() {
  auto output = this->output_entity();
  if (output == entt::null)
    return;
  auto area = world().registry().get<Output>(output).usable_area;
  auto target = this->layout().target;
  auto geo = Rect<int> {
    static_cast<int>(std::lround(target.x)),
    static_cast<int>(std::lround(target.y)),
    static_cast<int>(std::lround(target.width)),
    static_cast<int>(std::lround(target.height)),
  };
  geo.center(area);
  this->move(geo.x, geo.y);
}

Rect<double> Toplevel::layout_target_rect() {
  return this->layout().resolve(this->content());
}

void Toplevel::update_surface_content_from_surface() {
  auto* base = this->handle->base;
  auto geometry = base->geometry;
  if (geometry.width <= 0 || geometry.height <= 0)
    geometry = base->current.geometry;
  if (geometry.width <= 0 || geometry.height <= 0) {
    geometry.x = 0;
    geometry.y = 0;
    geometry.width = base->surface->current.width;
    geometry.height = base->surface->current.height;
  }
  if (geometry.width <= 0 || geometry.height <= 0)
    return;

  this->scene_model().set_surface_content(
    this->entity,
    SurfaceContent {
      .geometry =
        Rect<int> {
          .x = geometry.x,
          .y = geometry.y,
          .width = geometry.width,
          .height = geometry.height,
        },
    }
  );
}

bool Toplevel::check_transition_commit() {
  auto* transition =
    this->scene_model().try_get<WindowTransition>(this->entity);
  if (
    !transition || transition->phase != WindowTransitionPhase::WaitingForCommit
    || !this->prepared
  )
    return false;

  auto* base = this->handle->base;
  auto acked = base->current.configure_serial;
  auto requested = transition->configure_serial;
  if (acked == 0 || requested == 0)
    return false;

  // Accept the requested configure or any later one that includes the
  // requested size. Serial arithmetic is modular, so compare as signed.
  auto delta = static_cast<int32_t>(acked - requested);
  if (delta < 0)
    return false;
  if (acked == transition->base_configure_serial)
    return false;

  // Acknowledgement alone is not enough: the matching buffer commit must have
  // happened too. This is why the callback is a surface commit listener.
  if (base->surface->current.seq == transition->base_seq)
    return false;

  this->start_window_animation(false);
  return true;
}

void Toplevel::start_window_animation(bool timed_out) {
  (void)timed_out;
  auto* transition =
    this->scene_model().try_get<WindowTransition>(this->entity);
  if (
    !transition || transition->phase != WindowTransitionPhase::WaitingForCommit
  )
    return;

  auto target = this->layout_target_rect();
  if (target.empty())
    target = transition->requested_target;

  transition->resolved_target = target;
  transition->phase = WindowTransitionPhase::Animating;
  this->cancel_transition_timer();

  if (auto* animations = &animation_system()) {
    animations->animate_from(
      this->entity,
      transition->from,
      target,
      transition->options
    );
  }
}

void Toplevel::cancel_transition_timer() {
  if (this->transition_timer < 0)
    return;
  if (runtime_state().dispatcher)
    runtime_state().dispatcher->clear_timer(this->transition_timer);
  this->transition_timer = -1;
}

void Toplevel::schedule_transition_timeout(uint64_t generation) {
  this->cancel_transition_timer();
  if (!runtime_state().dispatcher)
    return;

  this->transition_timer = runtime_state().dispatcher->set_timeout(
    [this, generation]() {
      this->transition_timer = -1;
      if (this->entity == entt::null)
        return;
      auto* transition =
        this->scene_model().try_get<WindowTransition>(this->entity);
      if (
        !transition
        || transition->phase != WindowTransitionPhase::WaitingForCommit
        || transition->generation != generation
      )
        return;
      // Fall back to the last valid content geometry. This moves the window
      // without stretching stale content when a client never answers.
      this->start_window_animation(true);
    },
    std::chrono::milliseconds(250)
  );
}

void Toplevel::dismiss_popups() {
  wlr_xdg_popup *_popup, *tmp;
  wl_list_for_each_safe(_popup, tmp, &this->handle->base->popups, link) {
    wlr_xdg_popup_destroy(_popup);
  }
}

uint64_t Toplevel::id() const {
  return to_id(this->entity);
}

void Toplevel::set_fullscreen(bool flag) {
  if (!flag) {
    this->pending_fullscreen_output.clear();
    this->restore_fullscreen_output();
  }
  if (!this->handle->base->initialized)
    return;
  wlr_xdg_toplevel_set_fullscreen(this->handle, flag);
  if (this->foreign_handle)
    wlr_foreign_toplevel_handle_v1_set_fullscreen(this->foreign_handle, flag);
}

void Toplevel::set_fullscreen_output(entt::entity output) {
  if (output == entt::null)
    return;
  auto* out = world().registry().try_get<Output>(output);
  if (!out)
    return;
  if (!this->prepared) {
    this->pending_fullscreen_output = out->name;
    if (
      auto* full = world().registry().try_get<ToplevelFullscreen>(this->entity)
    )
      full->pending_output = out->name;
    return;
  }
  if (this->output_entity() == output)
    return;
  this->apply_fullscreen_output(output, true);
}

void Toplevel::apply_fullscreen_output(entt::entity output, bool save_restore) {
  auto geometry = output::logical_geometry(world(), output);
  if (geometry.width <= 0 || geometry.height <= 0)
    return;
  if (save_restore && !this->fullscreen_output_restore_valid) {
    auto target = this->layout().target;
    this->fullscreen_output_restore_geometry = Rect<int> {
      static_cast<int>(std::lround(target.x)),
      static_cast<int>(std::lround(target.y)),
      static_cast<int>(std::lround(target.width)),
      static_cast<int>(std::lround(target.height)),
    };
    auto tags = this->tags().values;
    this->fullscreen_output_restore_tags = tags;
    this->fullscreen_output_restore_valid = true;
    if (
      auto* full = world().registry().try_get<ToplevelFullscreen>(this->entity)
    ) {
      full->restore_valid = true;
      full->restore_geometry = this->fullscreen_output_restore_geometry;
      full->restore_tags = this->fullscreen_output_restore_tags;
    }
  }
  this->move(geometry.x, geometry.y);
  auto tags = world().registry().get<OutputTags>(output).values;
  this->set_tags(std::move(tags));
}

void Toplevel::apply_pending_fullscreen_output() {
  if (this->pending_fullscreen_output.empty())
    return;
  auto output = output::find_by_name(world(), this->pending_fullscreen_output);
  this->pending_fullscreen_output.clear();
  if (auto* full = world().registry().try_get<ToplevelFullscreen>(this->entity))
    full->pending_output.clear();
  if (output != entt::null)
    this->apply_fullscreen_output(output, false);
}

void Toplevel::restore_fullscreen_output() {
  if (!this->fullscreen_output_restore_valid)
    return;
  this->fullscreen_output_restore_valid = false;
  if (auto* full = world().registry().try_get<ToplevelFullscreen>(this->entity))
    full->restore_valid = false;
  auto geometry = this->fullscreen_output_restore_geometry;
  auto tags = std::move(this->fullscreen_output_restore_tags);
  this->move(geometry.x, geometry.y);
  this->resize(geometry.width, geometry.height);
  this->set_tags(std::move(tags));
}

bool Toplevel::is_fullscreen() {
  return this->handle->current.fullscreen;
}

void Toplevel::set_resizing(bool flag) {
  if (!this->handle->base->initialized)
    return;
  wlr_xdg_toplevel_set_resizing(this->handle, flag);
}

bool Toplevel::is_resizing() {
  return this->handle->current.resizing;
}

void Toplevel::set_maximized(bool flag) {
  if (!this->handle->base->initialized)
    return;
  wlr_xdg_toplevel_set_maximized(this->handle, flag);
}

bool Toplevel::is_maximized() {
  return this->handle->current.maximized;
}

bool Toplevel::mapped() {
  if (!this->handle->base->initialized)
    return false;
  return this->handle->base->surface->mapped && this->visibility().visible;
}

entt::entity Toplevel::output_entity() {
  auto target = this->layout().target;
  if (target.width <= 0 || target.height <= 0)
    return output::current(world());

  auto x = static_cast<int>(std::lround(target.x));
  auto y = static_cast<int>(std::lround(target.y));
  auto* handle =
    wlr_output_layout_output_at(wayland_state().output_layout, x, y);
  if (!handle) {
    auto center_x =
      static_cast<int>(std::lround(target.x + target.width / 2.0));
    auto center_y =
      static_cast<int>(std::lround(target.y + target.height / 2.0));
    handle = wlr_output_layout_output_at(
      wayland_state().output_layout,
      center_x,
      center_y
    );
  }
  auto entity = output::find_by_wlr(world(), handle);
  if (entity != entt::null)
    return entity;
  return output::current(world());
}

void Toplevel::set_output(entt::entity output) {
  auto& registry = world().registry();
  auto* previous = registry.try_get<Output>(this->foreign_output);
  auto* next = registry.try_get<Output>(output);
  if (this->foreign_output != output) {
    if (previous && previous->handle) {
      wlr_foreign_toplevel_handle_v1_output_leave(
        this->foreign_handle,
        previous->handle
      );
    }
    if (next && next->handle) {
      wlr_foreign_toplevel_handle_v1_output_enter(
        this->foreign_handle,
        next->handle
      );
    }
    this->foreign_output = output;
  }
  this->set_scale(next ? next->handle->scale : 1.0);
}

void Toplevel::update_output() {
  this->set_output(this->output_entity());
}

void Toplevel::output_destroyed(entt::entity output) {
  if (this->foreign_output == output)
    this->set_output(entt::null);
}

double Toplevel::scale() {
  auto output = this->output_entity();
  if (output != entt::null)
    return output::scale(world(), output);
  return 1.;
}

void Toplevel::set_scale(double scale) {
  if (this->preferred_scale == scale)
    return;
  this->preferred_scale = scale;
  surface_extensions().notify_scale(this->handle->base->surface, scale);
}

void Toplevel::set_tags(std::vector<Tag>&& tags) {
  auto old_tags = this->tags().values;
  WindowTags next_tags;
  next_tags.values.assign(tags.begin(), tags.end());
  std::ranges::sort(next_tags.values, TagLess {});
  this->scene_model().set_tags(this->entity, std::move(next_tags));

  if (wayland_state().ext_workspace)
    wayland_state().ext_workspace->refresh();

  if (this->is_tag_matched()) {
    this->map();
    seat_state().focus_toplevel(this->entity);
  } else {
    this->unmap();
    seat_state().focus_lru();
  }

  auto args = flexible::create_table();
  args.set("id", this->id());
  auto tag_names = [](const std::vector<Tag>& values) {
    std::vector<std::string> names;
    names.reserve(values.size());
    for (auto& tag : values) names.push_back(tag.name());
    return names;
  };
  args.set("from", sol::as_table(tag_names(old_tags)));
  args.set("to", sol::as_table(tag_names(this->tags().values)));
  lua_state().lua->emit_hook("window-tags-change", args);
}

bool Toplevel::is_tag_matched() {
  auto output = this->output_entity();
  if (output == entt::null)
    return false;
  auto* tags = world().registry().try_get<OutputTags>(output);
  if (!tags)
    return false;
  for (auto& tag : tags->values) {
    if (this->tags().contains(tag))
      return true;
  }
  return false;
}

void Toplevel::set_opacity(float opacity) {
  this->scene_model().set_opacity(this->entity, opacity);
}

const EffectInstance& Toplevel::effect() {
  return this->scene_model().get<ShaderEffect>(this->entity).effect;
}

void Toplevel::set_effect(const EffectInstance& effect) {
  this->scene_model().set_effect(this->entity, effect);
}

unsigned int Toplevel::border_width() const {
  return this->get_userdata<unsigned int>("border_width").value_or(1);
}

void Toplevel::set_border_color(std::string_view color) {
  if (!util::hex2rgba(color))
    return;
  this->border_color = color;
  request_all_output_frames(world(), true);
}

namespace toplevel {
  void
  init(hierro::World& world, entt::entity entity, wlr_xdg_toplevel* handle) {
    world.registry().get<Toplevel>(entity).init(handle);
  }

  void destroy(hierro::World& world, entt::entity entity) {
    world.registry().get<Toplevel>(entity).destroy();
  }

  void commit(hierro::World& world, entt::entity entity) {
    world.registry().get<Toplevel>(entity).commit();
  }

  void focus(hierro::World& world, entt::entity entity) {
    world.registry().get<Toplevel>(entity).focus();
  }

  void unfocus(hierro::World& world, entt::entity entity) {
    world.registry().get<Toplevel>(entity).unfocus();
  }

  bool move(hierro::World& world, entt::entity entity, int x, int y) {
    return world.registry().get<Toplevel>(entity).move(x, y);
  }

  bool move(
    hierro::World& world,
    entt::entity entity,
    int x,
    int y,
    const AnimationOptions& options
  ) {
    return world.registry().get<Toplevel>(entity).move(x, y, options);
  }

  bool
  resize(hierro::World& world, entt::entity entity, int width, int height) {
    return world.registry().get<Toplevel>(entity).resize(width, height);
  }

  bool resize(
    hierro::World& world,
    entt::entity entity,
    int width,
    int height,
    const AnimationOptions& options
  ) {
    return world.registry().get<Toplevel>(entity).resize(
      width,
      height,
      options
    );
  }

  void animate_opacity(
    hierro::World& world,
    entt::entity entity,
    float opacity,
    const AnimationOptions& options
  ) {
    world.registry().get<Toplevel>(entity).animate_opacity(opacity, options);
  }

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
  ) {
    world.registry().get<Toplevel>(entity).animate_open(
      options,
      from_scale,
      from_opacity,
      from_rotation,
      to_scale,
      to_opacity,
      to_rotation
    );
  }

  void request_close_animation(
    hierro::World& world,
    entt::entity entity,
    const AnimationOptions& options,
    float to_scale,
    float to_opacity
  ) {
    world.registry().get<Toplevel>(entity).request_close_animation(
      options,
      to_scale,
      to_opacity
    );
  }

  void center(hierro::World& world, entt::entity entity) {
    world.registry().get<Toplevel>(entity).center();
  }

  void close(hierro::World& world, entt::entity entity) {
    world.registry().get<Toplevel>(entity).close();
  }

  bool mapped(hierro::World& world, entt::entity entity) {
    return world.registry().get<Toplevel>(entity).mapped();
  }

  void map(hierro::World& world, entt::entity entity) {
    world.registry().get<Toplevel>(entity).map();
  }

  void unmap(hierro::World& world, entt::entity entity) {
    world.registry().get<Toplevel>(entity).unmap();
  }

  std::string title(hierro::World& world, entt::entity entity) {
    return world.registry().get<Toplevel>(entity).title();
  }

  std::string app_id(hierro::World& world, entt::entity entity) {
    return world.registry().get<Toplevel>(entity).app_id();
  }

  void set_title(hierro::World& world, entt::entity entity, std::string title) {
    world.registry().get<Toplevel>(entity).set_title(std::move(title));
  }

  void set_app_id(hierro::World& world, entt::entity entity, std::string id) {
    world.registry().get<Toplevel>(entity).set_app_id(std::move(id));
  }

  void set_icon(
    hierro::World& world,
    entt::entity entity,
    wlr_xdg_toplevel_icon_v1* icon
  ) {
    world.registry().get<Toplevel>(entity).set_icon(icon);
  }

  int pid(hierro::World& world, entt::entity entity) {
    return world.registry().get<Toplevel>(entity).pid();
  }

  std::string icon_name(hierro::World& world, entt::entity entity) {
    return world.registry().get<Toplevel>(entity).icon_name();
  }

  std::vector<std::array<int, 3>>
  icon_buffers(hierro::World& world, entt::entity entity) {
    return world.registry().get<Toplevel>(entity).icon_buffers();
  }

  void activate(hierro::World& world, entt::entity entity) {
    world.registry().get<Toplevel>(entity).activate();
  }

  void set_z_index(hierro::World& world, entt::entity entity, int z) {
    world.registry().get<Toplevel>(entity).set_z_index(z);
  }

  bool is_focused(hierro::World& world, entt::entity entity) {
    return world.registry().get<Toplevel>(entity).is_focused();
  }

  uint64_t id(hierro::World& world, entt::entity entity) {
    return world.registry().get<Toplevel>(entity).id();
  }

  void set_fullscreen(hierro::World& world, entt::entity entity, bool flag) {
    world.registry().get<Toplevel>(entity).set_fullscreen(flag);
  }

  void set_fullscreen_output(
    hierro::World& world,
    entt::entity entity,
    entt::entity output
  ) {
    world.registry().get<Toplevel>(entity).set_fullscreen_output(output);
  }

  bool is_fullscreen(hierro::World& world, entt::entity entity) {
    return world.registry().get<Toplevel>(entity).is_fullscreen();
  }

  void set_resizing(hierro::World& world, entt::entity entity, bool flag) {
    world.registry().get<Toplevel>(entity).set_resizing(flag);
  }

  bool is_resizing(hierro::World& world, entt::entity entity) {
    return world.registry().get<Toplevel>(entity).is_resizing();
  }

  void set_maximized(hierro::World& world, entt::entity entity, bool flag) {
    world.registry().get<Toplevel>(entity).set_maximized(flag);
  }

  bool is_maximized(hierro::World& world, entt::entity entity) {
    return world.registry().get<Toplevel>(entity).is_maximized();
  }

  entt::entity output_entity(hierro::World& world, entt::entity entity) {
    return world.registry().get<Toplevel>(entity).output_entity();
  }

  void update_output(hierro::World& world, entt::entity entity) {
    world.registry().get<Toplevel>(entity).update_output();
  }

  void output_destroyed(
    hierro::World& world,
    entt::entity entity,
    entt::entity output
  ) {
    world.registry().get<Toplevel>(entity).output_destroyed(output);
  }

  double scale(hierro::World& world, entt::entity entity) {
    return world.registry().get<Toplevel>(entity).scale();
  }

  void set_scale(hierro::World& world, entt::entity entity, double scale) {
    world.registry().get<Toplevel>(entity).set_scale(scale);
  }

  void
  set_tags(hierro::World& world, entt::entity entity, std::vector<Tag>&& tags) {
    world.registry().get<Toplevel>(entity).set_tags(std::move(tags));
  }

  bool is_tag_matched(hierro::World& world, entt::entity entity) {
    return world.registry().get<Toplevel>(entity).is_tag_matched();
  }

  void set_opacity(hierro::World& world, entt::entity entity, float opacity) {
    world.registry().get<Toplevel>(entity).set_opacity(opacity);
  }

  const EffectInstance& effect(hierro::World& world, entt::entity entity) {
    return world.registry().get<Toplevel>(entity).effect();
  }

  void set_effect(
    hierro::World& world,
    entt::entity entity,
    const EffectInstance& value
  ) {
    world.registry().get<Toplevel>(entity).set_effect(value);
  }

  unsigned int border_width(hierro::World& world, entt::entity entity) {
    return world.registry().get<Toplevel>(entity).border_width();
  }

  void set_border_color(
    hierro::World& world,
    entt::entity entity,
    std::string_view color
  ) {
    world.registry().get<Toplevel>(entity).set_border_color(color);
  }
} // namespace toplevel

} // namespace ura

#include "protocols/callbacks.hpp"
#include "core/entity.hpp"
#include "core/lua.hpp"
#include "core/lua.hpp"
#include "core/wl_listeners.hpp"
#include "core/runtime_state.hpp"
#include "internal/wlr_headers.hpp"
#include "util/flexible.hpp"
#include "view/output.hpp"
#include "view/toplevel.hpp"

namespace ura {
namespace {

  Toplevel* toplevel_from_listener(wl_listener* listener) {
    auto entity = entity_from_userdata(wl_listeners().fetch<void*>(listener));
    return world().registry().try_get<Toplevel>(entity);
  }

} // namespace

void on_new_toplevel(wl_listener* listener, void* data) {
  (void)listener;
  toplevel::spawn(world(), static_cast<wlr_xdg_toplevel*>(data));
}

void on_toplevel_map(wl_listener* listener, void* data) {
  (void)data;
  if (auto* toplevel = toplevel_from_listener(listener))
    toplevel->map();
}

void on_toplevel_unmap(wl_listener* listener, void* data) {
  (void)data;
  if (auto* toplevel = toplevel_from_listener(listener))
    toplevel->unmap();
}

void on_toplevel_commit(wl_listener* listener, void* data) {
  (void)data;
  if (auto* toplevel = toplevel_from_listener(listener))
    toplevel->commit();
}

void on_toplevel_destroy(wl_listener* listener, void* data) {
  (void)data;
  if (auto* toplevel = toplevel_from_listener(listener))
    toplevel->destroy();
}

void on_toplevel_request_maximize(wl_listener* listener, void* data) {
  (void)data;
  auto* toplevel = toplevel_from_listener(listener);
  if (!toplevel)
    return;
  auto args = flexible::create_table();
  args.set("id", toplevel->id());
  lua_state().lua->emit_hook("window-request-maximize", args);
}

void on_toplevel_request_fullscreen(wl_listener* listener, void* data) {
  (void)data;
  auto* toplevel = toplevel_from_listener(listener);
  if (!toplevel)
    return;
  auto args = flexible::create_table();
  args.set("id", toplevel->id());
  args.set("requested_fullscreen", toplevel->handle->requested.fullscreen);
  auto output =
    output::find_by_wlr(world(), toplevel->handle->requested.fullscreen_output);
  if (output != entt::null)
    args.set("output_id", output::id(world(), output));
  if (toplevel->handle->requested.fullscreen)
    toplevel->set_fullscreen_output(output);
  lua_state().lua->emit_hook("window-request-fullscreen", args);
}

void on_toplevel_set_app_id(wl_listener* listener, void* data) {
  (void)data;
  auto* toplevel = toplevel_from_listener(listener);
  if (toplevel)
    toplevel->set_app_id(
      toplevel->handle->app_id ? toplevel->handle->app_id : ""
    );
}

void on_toplevel_set_icon(wl_listener* listener, void* data) {
  (void)listener;
  auto* event =
    static_cast<wlr_xdg_toplevel_icon_manager_v1_set_icon_event*>(data);
  if (!event || !event->toplevel)
    return;
  auto* toplevel = Toplevel::from(event->toplevel->base->surface);
  if (toplevel)
    toplevel->set_icon(event->icon);
}

void on_toplevel_set_title(wl_listener* listener, void* data) {
  (void)data;
  auto* toplevel = toplevel_from_listener(listener);
  if (toplevel)
    toplevel->set_title(toplevel->handle->title ? toplevel->handle->title : "");
}

} // namespace ura

#include "protocols/callbacks.hpp"
#include "view/client.hpp"
#include "view/toplevel.hpp"
#include "internal/wlr_headers.hpp"

namespace ura {
void on_activation_request_activate(wl_listener* listener, void* data) {
  auto event = static_cast<wlr_xdg_activation_v1_request_activate_event*>(data);
  auto surface = event->surface;
  auto client = Client::from(surface);
  if (client.type == SurfaceType::Toplevel) {
    auto toplevel = client.toplevel();
    toplevel->activate();
  }
}
} // namespace ura

#include "core/runtime_state.hpp"
#include "protocols/callbacks.hpp"
#include "core/wl_listeners.hpp"
#include "view/toplevel.hpp"
#include "internal/wlr_headers.hpp"

namespace ura {

void on_new_toplevel_decoration(wl_listener* listener, void* data) {
  auto toplevel_decoration = static_cast<wlr_xdg_toplevel_decoration_v1*>(data);
  auto toplevel = Toplevel::from(toplevel_decoration->toplevel->base->surface);
  toplevel->decoration = toplevel_decoration;

  wl_listeners().register_callback(
    &toplevel_decoration->events.request_mode,
    on_toplevel_decoration_request_mode,
    toplevel_decoration
  );
  wl_listeners().register_callback(
    &toplevel_decoration->events.destroy,
    on_toplevel_decoration_destroy,
    toplevel_decoration
  );

  if (toplevel->handle->base->initialized) {
    wlr_xdg_toplevel_decoration_v1_set_mode(
      toplevel_decoration,
      WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE
    );
  }
}

void on_toplevel_decoration_destroy(wl_listener* listener, void* data) {
  auto toplevel_decoration =
    wl_listeners().fetch<wlr_xdg_toplevel_decoration_v1*>(listener);
  wl_listeners().remove(toplevel_decoration);
}

void on_toplevel_decoration_request_mode(wl_listener* listener, void* data) {
  auto toplevel_decoration =
    wl_listeners().fetch<wlr_xdg_toplevel_decoration_v1*>(listener);
  auto toplevel = Toplevel::from(toplevel_decoration->toplevel->base->surface);
  if (toplevel->handle->base->initialized) {
    wlr_xdg_toplevel_decoration_v1_set_mode(
      toplevel_decoration,
      WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE
    );
  }
}

void on_new_server_decoration(wl_listener* listener, void* data) {
  auto server_decoration = static_cast<wlr_server_decoration*>(data);
  wl_listeners().register_callback(
    &server_decoration->events.mode,
    on_server_decoration_mode,
    server_decoration
  );
  wl_listeners().register_callback(
    &server_decoration->events.destroy,
    on_server_decoration_destroy,
    server_decoration
  );
}

void on_server_decoration_mode(wl_listener* listener, void* data) {
  // DO NOTHING
}

void on_server_decoration_destroy(wl_listener* listener, void* data) {
  auto server_decoration =
    wl_listeners().fetch<wlr_server_decoration*>(listener);
  wl_listeners().remove(server_decoration);
}

} // namespace ura

#include "view/toplevel.hpp"
#include "view/output.hpp"
#include "core/entity.hpp"
#include "core/world_context.hpp"
#include "core/lua.hpp"
#include "internal/wlr_headers.hpp"
#include "protocols/callbacks.hpp"
#include "core/lua.hpp"

namespace ura {
// toplevel/foreign.cpp
void on_foreign_toplevel_handle_request_activate(
  wl_listener* listener,
  void* data
) {
  auto event =
    static_cast<wlr_foreign_toplevel_handle_v1_activated_event*>(data);
  auto entity = entity_from_userdata(event->toplevel->data);
  auto* toplevel = world().registry().try_get<Toplevel>(entity);
  if (toplevel)
    toplevel->activate();
}

void on_foreign_toplevel_handle_request_fullscreen(
  wl_listener* listener,
  void* data
) {
  auto event =
    static_cast<wlr_foreign_toplevel_handle_v1_fullscreen_event*>(data);
  auto entity = entity_from_userdata(event->toplevel->data);
  auto* toplevel = world().registry().try_get<Toplevel>(entity);
  if (!toplevel)
    return;

  auto args = flexible::create_table();
  args.set("id", toplevel->id());
  args.set("fullscreen", event->fullscreen);
  auto output = output::find_by_wlr(world(), event->output);
  if (output != entt::null) {
    args.set("output_id", output::id(world(), output));
    if (event->fullscreen)
      toplevel->set_fullscreen_output(output);
  }
  lua_state().lua->emit_hook("window-request-fullscreen", args);
}
} // namespace ura
