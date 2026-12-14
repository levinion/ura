#include "view/protocols.hpp"
#include "view/toplevel.hpp"
#include <algorithm>
#include <cmath>
#include "scene/animator.hpp"
#include "scene/scene.hpp"
#include "scene/components.hpp"
#include "core/wlr_headers.hpp"
#include "util/rect.hpp"
#include "core/wlr.hpp"
#include "core/app.hpp"
#include "seat/seat.hpp"
#include "core/entity.hpp"
#include "view/output.hpp"
#include "view/ext_workspace.hpp"
#include "seat/text_input.hpp"
#include "view/frozen_surface_store.hpp"
#include "render/plugin.hpp"
#include "view/surface_extensions.hpp"
#include "view/client.hpp"
#include "script/events.hpp"
#include "view/layer_shell.hpp"

namespace ura {

namespace {

  void handle_toplevel_map(hierro::World& world, entt::entity entity);
  void handle_toplevel_unmap(hierro::World& world, entt::entity entity);
  void handle_toplevel_commit(hierro::World& world, entt::entity entity);
  void handle_toplevel_destroy(hierro::World& world, entt::entity entity);
  void
  handle_toplevel_request_maximize(hierro::World& world, entt::entity entity);
  void
  handle_toplevel_request_fullscreen(hierro::World& world, entt::entity entity);
  void handle_toplevel_set_app_id(hierro::World& world, entt::entity entity);
  void handle_toplevel_set_title(hierro::World& world, entt::entity entity);
  void handle_foreign_toplevel_handle_request_activate(
    hierro::World& world,
    entt::entity entity,
    wlr_foreign_toplevel_handle_v1_activated_event* event
  );
  void handle_foreign_toplevel_handle_request_fullscreen(
    hierro::World& world,
    entt::entity entity,
    wlr_foreign_toplevel_handle_v1_fullscreen_event* event
  );
  void handle_foreign_toplevel_handle_request_close(
    hierro::World& world,
    entt::entity entity
  );
  void handle_foreign_toplevel_handle_request_maximize(
    hierro::World& world,
    entt::entity entity,
    wlr_foreign_toplevel_handle_v1_maximized_event* event
  );
  void handle_foreign_toplevel_handle_request_minimize(
    hierro::World& world,
    entt::entity entity,
    wlr_foreign_toplevel_handle_v1_minimized_event* event
  );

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
  return this->world->resource<Scene>();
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

  if (auto* meta = (*this->world).try_get_mut<ToplevelMeta>(this->entity)) {
    meta->title = this->cached_title;
    meta->app_id = this->cached_app_id;
    meta->client_pid = this->client_pid;
  }

  auto output = output::current(*this->world);
  WindowTags tags;
  if (output != entt::null)
    tags.values = (*this->world).get_mut<OutputTags>(output).values;

  this->world->resource<Scene>().attach_toplevel(
    this->entity,
    Rect<double> {},
    std::move(tags),
    ZOrder { SceneLayer::Normal, 0 }
  );
  auto entity_data = entity_to_userdata(this->entity);
  xdg_toplevel->base->data = entity_data;
  xdg_toplevel->base->surface->data = entity_data;
  this->set_scale(this->scale());

  if (this->world->resource<WaylandState>().ext_workspace)
    this->world->resource<WaylandState>().ext_workspace->refresh();

  // register callback
  {
    auto entity = this->entity;
    this->listeners.connect(
      &xdg_toplevel->base->surface->events.map,
      [world = this->world, entity] { handle_toplevel_map(*world, entity); }
    );
    this->listeners.connect(
      &xdg_toplevel->base->surface->events.unmap,
      [world = this->world, entity] { handle_toplevel_unmap(*world, entity); }
    );
    this->listeners.connect(
      &xdg_toplevel->base->surface->events.commit,
      [world = this->world, entity] { handle_toplevel_commit(*world, entity); }
    );
    this->listeners.connect(
      &xdg_toplevel->events.destroy,
      [world = this->world, entity] { handle_toplevel_destroy(*world, entity); }
    );
    this->listeners.connect(
      &xdg_toplevel->events.request_maximize,
      [world = this->world, entity] {
        handle_toplevel_request_maximize(*world, entity);
      }
    );
    this->listeners.connect(
      &xdg_toplevel->events.request_fullscreen,
      [world = this->world, entity] {
        handle_toplevel_request_fullscreen(*world, entity);
      }
    );
    this->listeners.connect(
      &xdg_toplevel->events.set_app_id,
      [world = this->world, entity] {
        handle_toplevel_set_app_id(*world, entity);
      }
    );
    this->listeners.connect(
      &xdg_toplevel->events.set_title,
      [world = this->world, entity] {
        handle_toplevel_set_title(*world, entity);
      }
    );
  }

  // forign toplevel handle
  this->foreign_handle = wlr_foreign_toplevel_handle_v1_create(
    this->world->resource<XdgShellProtocolState>().foreign_manager
  );
  this->foreign_handle->data = entity_to_userdata(this->entity);
  if (!this->cached_title.empty())
    wlr_foreign_toplevel_handle_v1_set_title(
      this->foreign_handle,
      this->cached_title.data()
    );
  if (!this->cached_app_id.empty())
    wlr_foreign_toplevel_handle_v1_set_app_id(
      this->foreign_handle,
      this->cached_app_id.data()
    );

  this->listeners.connect<wlr_foreign_toplevel_handle_v1_fullscreen_event>(
    &this->foreign_handle->events.request_fullscreen,
    [world = this->world,
     entity =
       this->entity](wlr_foreign_toplevel_handle_v1_fullscreen_event* event) {
      handle_foreign_toplevel_handle_request_fullscreen(*world, entity, event);
    }
  );
  this->listeners.connect<wlr_foreign_toplevel_handle_v1_activated_event>(
    &this->foreign_handle->events.request_activate,
    [world = this->world,
     entity =
       this->entity](wlr_foreign_toplevel_handle_v1_activated_event* event) {
      handle_foreign_toplevel_handle_request_activate(*world, entity, event);
    }
  );
  this->listeners.connect<wlr_foreign_toplevel_handle_v1_maximized_event>(
    &this->foreign_handle->events.request_maximize,
    [world = this->world,
     entity =
       this->entity](wlr_foreign_toplevel_handle_v1_maximized_event* event) {
      handle_foreign_toplevel_handle_request_maximize(*world, entity, event);
    }
  );
  this->listeners.connect<wlr_foreign_toplevel_handle_v1_minimized_event>(
    &this->foreign_handle->events.request_minimize,
    [world = this->world,
     entity =
       this->entity](wlr_foreign_toplevel_handle_v1_minimized_event* event) {
      handle_foreign_toplevel_handle_request_minimize(*world, entity, event);
    }
  );
  this->listeners.connect(
    &this->foreign_handle->events.request_close,
    [world = this->world, entity = this->entity]() {
      handle_foreign_toplevel_handle_request_close(*world, entity);
    }
  );
}

void Toplevel::destroy() {
  this->destroying = true;
  this->listeners = wlr::SignalGroup {};
  this->cancel_transition_timer();
  if (this->icon) {
    wlr_xdg_toplevel_icon_v1_unref(this->icon);
    this->icon = nullptr;
  }
  for (const auto& popup : this->world->resource<TextInputState>().popups) {
    if (popup->parent == this->entity)
      popup->parent = entt::null;
  }
  if (this->world->resource<WaylandState>().ext_workspace)
    this->world->resource<WaylandState>().ext_workspace->refresh();
  if (this->is_focused()) {
    this->world->resource<SeatState>().focus_lru();
  }
  wlr_foreign_toplevel_handle_v1_destroy(this->foreign_handle);
  this->dismiss_popups();

  emit_compositor_event(
    *this->world,
    "window.close",
    glz::generic { { "id", this->id() } }
  );

  // Close animations are opt-in. A plugin requests one from the window-close
  // hook with ura.api.animate_window_close(); the request captured the final
  // committed content while it was still alive.
  auto* animations = &this->world->resource<Animator>();
  auto close_target = this->pending_close_target;
  auto close_bounds = this->pending_close_bounds;
  auto close_options = this->pending_close_options;
  auto close_scale = this->pending_close_scale;
  auto close_opacity = this->pending_close_opacity;

  if (animations && close_target != 0 && close_options.duration.count() > 0) {
    auto ghost = spawn_entity(*this->world);
    auto& registry = (*this->world);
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
    registry.emplace_or_replace<RenderTarget>(
      ghost,
      RenderTarget { .resource = close_target }
    );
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
      auto* animation = registry.try_get_mut<WindowAnimation>(ghost);
      animation && animation->running
    ) {
      animation->destroy_on_finish = true;
    } else {
      this->world->resource<FrozenSurfaceStore>().destroy_scene_entity(
        *this->world,
        ghost
      );
    }
  } else if (close_target != 0) {
    this->world->resource<FrozenSurfaceStore>().release_render_target(
      close_target
    );
  }
  this->pending_close_target = 0;

  if (this->handle && this->handle->base) {
    this->handle->base->data = nullptr;
    if (this->handle->base->surface)
      this->handle->base->surface->data = nullptr;
  }

  // Keep the entity resolvable while window-close runs, then invalidate it.
  auto entity = this->entity;
  this->entity = entt::null;
  destroy_entity(*this->world, entity);
  request_all_output_frames(*this->world, true);
}

void Toplevel::commit() {
  entt::entity output = entt::null;
  if (
    this->handle->requested.fullscreen
    && this->handle->requested.fullscreen_output
  ) {
    output = output::find_by_wlr(
      *this->world,
      this->handle->requested.fullscreen_output
    );
  }
  if (output == entt::null)
    output = this->output_entity();
  if (output == entt::null)
    output = output::current(*this->world);
  if (output == entt::null || !this->handle->base->initialized) {
    return;
  }
  this->set_output(output);
  auto previous_content = this->content();
  this->update_surface_content_from_surface();
  auto content_changed = previous_content != this->content();
  // The client just committed new fullscreen/maximized/geometry state;
  // the JS snapshot must not stay one commit behind.
  if (
    content_changed
    || this->handle->current.fullscreen != this->committed_fullscreen
    || this->handle->current.maximized != this->committed_maximized
  ) {
    mark_script_snapshot_dirty(*this->world);
    if (this->handle->current.fullscreen != this->committed_fullscreen) {
      emit_compositor_event(
        *this->world,
        "window.fullscreen",
        glz::generic {
          { "id", this->id() },
          { "fullscreen", this->handle->current.fullscreen },
        }
      );
    }
    this->committed_fullscreen = this->handle->current.fullscreen;
    this->committed_maximized = this->handle->current.maximized;
    // Adopt the committed state when it is the one that was asked for (a
    // client-initiated fullscreen with no script handling). While a newer
    // configure is still in flight, keep reporting the requested state.
    if (this->handle->scheduled.fullscreen == this->handle->current.fullscreen)
      this->fullscreen_intended = this->handle->current.fullscreen;
  }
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
      this->world->resource<Scene>().set_layout_target(this->entity, target);
    }
    if (this->handle->requested.fullscreen) {
      auto geo = output::logical_geometry(*this->world, output);
      this->resize(geo.width, geo.height);
      this->move(geo.x, geo.y);
    } else if (this->handle->requested.maximized) {
      auto geo = (*this->world).get_mut<Output>(output).usable_area;
      this->resize(geo.width, geo.height);
      this->move(geo.x, geo.y);
    } else {
      this->center();
    }
    this->prepared = true;
    this->apply_pending_fullscreen_output();
    this->scene_model().sync_scene_node(this->entity);

    emit_compositor_event(
      *this->world,
      "window.open",
      glz::generic {
        { "id", this->id() },
        { "pid", this->pid() },
      }
    );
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
      auto* animations = &this->world->resource<Animator>();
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

  auto seat = this->world->resource<SeatState>().seat;
  auto surface = this->handle->base->surface;

  this->world->resource<Scene>().raise(this->entity);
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
  this->world->resource<TextInputState>().focus_text_input(surface);
  this->lru = std::chrono::steady_clock::now().time_since_epoch().count();

  emit_compositor_event(
    *this->world,
    "window.focus",
    glz::generic { { "id", this->id() } }
  );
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

  this->world->resource<TextInputState>().unfocus_active_text_input();

  this->dismiss_popups();

  emit_compositor_event(
    *this->world,
    "window.unfocus",
    glz::generic { { "id", this->id() } }
  );
}

// get toplevel instance from wlr_surface, it asserts the surface's role is xdg_toplevel
Toplevel* Toplevel::from(hierro::World& world, wlr_surface* surface) {
  if (!surface)
    return nullptr;
  auto entity = entity_from_userdata(surface->data);
  if (entity == entt::null) {
    auto* xdg_surface = wlr_xdg_surface_try_from_wlr_surface(surface);
    if (xdg_surface)
      entity = entity_from_userdata(xdg_surface->data);
  }
  auto* toplevel = world.try_get_mut<Toplevel>(entity);
  return toplevel;
}

Toplevel* Toplevel::from(hierro::World& world, uint64_t id) {
  auto entity = ura::from_id(id);
  return world.try_get_mut<Toplevel>(entity);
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
    return world.try_get_mut<Toplevel>(entity);
  }

  Toplevel* from_id(hierro::World& world, uint64_t id) {
    auto entity = ura::from_id(id);
    return world.try_get_mut<Toplevel>(entity);
  }

  entt::entity spawn(hierro::World& world, wlr_xdg_toplevel* handle) {
    if (!handle)
      return entt::null;
    auto entity = world.spawn();
    auto& registry = world;
    auto& toplevel = registry.emplace<Toplevel>(entity);
    toplevel.world = &world;
    toplevel.entity = entity;
    toplevel.init(handle);
    return entity;
  }
} // namespace toplevel

void Toplevel::activate() {
  auto args = glz::generic { { "id", this->id() } };
  emit_compositor_event(*this->world, "window.pre_activate", args);

  auto output = this->output_entity();
  if (output == entt::null)
    return;
  auto tags = this->tags().values;
  output::set_tags(*this->world, output, std::move(tags));
  this->world->resource<SeatState>().focus_toplevel(this->entity);
  emit_compositor_event(*this->world, "window.activate", std::move(args));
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
          this->world->resource<SeatState>().focus_lru();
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
    } else if (auto* animations = &this->world->resource<Animator>()) {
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

  emit_compositor_event(*this->world, "window.move", [this] {
    return glz::generic { { "id", this->id() } };
  });

  return true;
}

void Toplevel::set_geometry_from(
  const Rect<int>& from,
  const Rect<int>& to,
  const AnimationOptions& options
) {
  if (!this->handle || !this->handle->base)
    return;
  if (to.width <= 0 || to.height <= 0)
    return;

  auto* scene = &this->scene_model();
  auto target = this->layout().target;
  target.x = static_cast<double>(to.x);
  target.y = static_cast<double>(to.y);
  target.width = static_cast<double>(to.width);
  target.height = static_cast<double>(to.height);
  scene->set_layout_target(this->entity, target);
  if (this->handle->base->initialized)
    wlr_xdg_toplevel_set_size(this->handle, to.width, to.height);

  if (
    auto* animations = this->world->try_resource<Animator>(); animations
  ) {
    animations->settle(this->entity);
    animations->animate_from(
      this->entity,
      Rect<double> {
        static_cast<double>(from.x),
        static_cast<double>(from.y),
        static_cast<double>(from.width),
        static_cast<double>(from.height),
      },
      target,
      options
    );
  } else {
    scene->sync_scene_node(this->entity);
  }

  emit_compositor_event(*this->world, "window.move", [this] {
    return glz::generic { { "id", this->id() } };
  });
  emit_compositor_event(*this->world, "window.resize", [this] {
    return glz::generic { { "id", this->id() } };
  });

  this->set_opacity(this->opacity().value);
}

bool Toplevel::resize(int width, int height) {
  return this->resize(width, height, AnimationOptions {});
}

bool Toplevel::resize(int width, int height, const AnimationOptions& options) {
  const bool has_client = this->handle && this->handle->base;

  if (width <= 0 || height <= 0)
    return false;

  // if (this->handle->current.max_width > 0) {
  //   width = std::min(width, this->handle->current.max_width);
  // }
  if (has_client && this->handle->current.min_width > 0) {
    width = std::max(width, this->handle->current.min_width);
  }
  // if (this->handle->current.max_height > 0) {
  //   height = std::min(height, this->handle->current.max_height);
  // }
  if (has_client && this->handle->current.min_height > 0) {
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
    if (has_client && this->handle->base->initialized)
      wlr_xdg_toplevel_set_size(this->handle, width, height);
    scene->sync_scene_node(this->entity);

    emit_compositor_event(*this->world, "window.resize", [this] {
      return glz::generic { { "id", this->id() } };
    });
    return true;
  }

  if (!transition)
    transition = &scene->ensure_window_transition(this->entity);

  auto* animations = &this->world->resource<Animator>();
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
    if (!same_pending_size && has_client) {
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

  emit_compositor_event(*this->world, "window.resize", [this] {
    return glz::generic { { "id", this->id() } };
  });
  return true;
}

void Toplevel::animate_opacity(float opacity, const AnimationOptions& options) {
  auto opacity_value = std::clamp(opacity, 0.f, 1.f);
  auto* scene = &this->scene_model();
  if (!this->prepared || !this->visibility().visible) {
    scene->set_opacity(this->entity, opacity_value);
    return;
  }

  auto* animations = &this->world->resource<Animator>();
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
  auto* animations = &this->world->resource<Animator>();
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
    this->world->resource<FrozenSurfaceStore>().release_render_target(
      this->pending_close_target
    );

  auto content = this->content();
  auto handle = this->world->resource<FrozenSurfaceStore>().capture_surface(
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
  (*this->world)
    .emplace_or_replace<PendingCloseAnimation>(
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

void Toplevel::map(bool focus_on_map) {
  if (
    this->mapped() || !this->handle->base->surface->mapped
    || !this->is_tag_matched()
  )
    return;

  auto args = glz::generic {
    { "id", this->id() },
    { "initial", this->initial_map },
    { "pid", this->pid() },
  };

  emit_compositor_event(*this->world, "window.pre_map", args);

  this->scene_model().set_visible(this->entity, true);
  this->scene_model().sync_scene_node(this->entity);
  if (this->pending_close_target != 0) {
    this->world->resource<FrozenSurfaceStore>().release_render_target(
      this->pending_close_target
    );
    this->pending_close_target = 0;
    this->pending_close_options = {};
    this->pending_close_bounds = {};
  }

  // Newly mapped windows take logical + keyboard focus immediately;
  // without this they stay unfocused until pointer motion or a script
  // focus call, dropping typed input on the floor.
  if (focus_on_map && !this->world->resource<SeatState>().locked)
    this->world->resource<SeatState>().focus_toplevel(this->entity);

  emit_compositor_event(*this->world, "window.map", std::move(args));

  this->initial_map = false;
}

void Toplevel::unmap(bool refocus_on_unmap, bool tag_switch) {
  // Keep the foreign-toplevel state in sync even if the scene visibility was
  // already cleared by another path.
  wlr_foreign_toplevel_handle_v1_set_activated(this->foreign_handle, false);

  // The surface's mapped flag may already be false when the unmap signal is
  // emitted, so use our scene visibility as the source of truth here.
  if (!this->visibility().visible) {
    if (this->world->resource<SeatState>().focused_toplevel() == this) {
      this->world->resource<SeatState>().unfocus();
      if (refocus_on_unmap)
        this->world->resource<SeatState>().focus_lru();
    }
    return;
  }

  auto args = glz::generic {
    { "id", this->id() },
    { "tag_switch", tag_switch },
  };
  emit_compositor_event(*this->world, "window.pre_unmap", args);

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
  if (auto* animations = &this->world->resource<Animator>())
    animations->cancel(this->entity);

  this->scene_model().set_visible(this->entity, false);

  if (this->world->resource<SeatState>().focused_toplevel() == this) {
    this->world->resource<SeatState>().unfocus();
    // The client may unmap as part of surface destruction before the
    // xdg_toplevel destroy event. Move keyboard focus immediately so a
    // closing/hidden window does not leave the seat without a focus.
    if (refocus_on_unmap)
      this->world->resource<SeatState>().focus_lru();
  }

  emit_compositor_event(*this->world, "window.unmap", std::move(args));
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
  emit_compositor_event(
    *this->world,
    "window.icon",
    glz::generic { { "id", this->id() } }
  );
}

std::string Toplevel::icon_name() {
  return this->icon && this->icon->name ? this->icon->name : "";
}

std::vector<std::array<int, 3>> Toplevel::icon_buffers() {
  std::vector<std::array<int, 3>> buffers;
  if (!this->icon)
    return buffers;

  wlr::for_each<wlr_xdg_toplevel_icon_v1_buffer>(
    &this->icon->buffers,
    &wlr_xdg_toplevel_icon_v1_buffer::link,
    [&](wlr_xdg_toplevel_icon_v1_buffer& buffer) {
      if (!buffer.buffer)
        return;
      buffers.push_back(
        std::array<int, 3> {
          buffer.buffer->width,
          buffer.buffer->height,
          buffer.scale,
        }
      );
    }
  );
  return buffers;
}

void Toplevel::set_title(std::string title) {
  if (this->cached_title == title)
    return;
  this->cached_title = title;
  if (auto* meta = (*this->world).try_get_mut<ToplevelMeta>(this->entity))
    meta->title = title;
  wlr_foreign_toplevel_handle_v1_set_title(this->foreign_handle, title.data());
  emit_compositor_event(
    *this->world,
    "window.title",
    glz::generic { { "id", this->id() } }
  );
}

void Toplevel::set_app_id(std::string app_id) {
  if (this->cached_app_id == app_id)
    return;
  this->cached_app_id = app_id;
  if (auto* meta = (*this->world).try_get_mut<ToplevelMeta>(this->entity))
    meta->app_id = app_id;
  wlr_foreign_toplevel_handle_v1_set_app_id(
    this->foreign_handle,
    app_id.data()
  );
  emit_compositor_event(
    *this->world,
    "window.app_id",
    glz::generic { { "id", this->id() } }
  );
}

void Toplevel::set_z_index(int z_index) {
  if (this->z_order().layer == z_index)
    return;
  this->scene_model().set_layer(this->entity, z_index);
}

bool Toplevel::is_focused() {
  return this->world->resource<SeatState>().focused_toplevel() == this;
}

void Toplevel::center() {
  auto output = this->output_entity();
  if (output == entt::null)
    return;
  auto area = (*this->world).get_mut<Output>(output).usable_area;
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

  if (
    auto* animations = this->world->try_resource<Animator>(); animations
  ) {
    animations->animate_from(
      this->entity,
      transition->from,
      target,
      transition->options
    );
  }
}

void Toplevel::cancel_transition_timer() {
  this->transition_timer.disarm();
}

void Toplevel::schedule_transition_timeout(uint64_t generation) {
  this->cancel_transition_timer();
  auto* display = this->world->resource<WaylandState>().display;
  if (!display)
    return;
  auto* loop = wl_display_get_event_loop(display);
  // Toplevel is an EnTT component and can relocate when other windows
  // close during the transition window: capture [world, entity], never
  // raw `this`, and re-fetch on fire.
  auto* world = this->world;
  if (this->transition_timer.create(loop, [world, entity = this->entity, generation] {
        auto* self = world->try_get_mut<Toplevel>(entity);
        if (!self)
          return;
        self->transition_timer.reset();
        if (self->entity == entt::null || self->destroying)
          return;
        auto* transition =
          self->scene_model().try_get<WindowTransition>(self->entity);
        if (
          !transition
          || transition->phase != WindowTransitionPhase::WaitingForCommit
          || transition->generation != generation
        )
          return;
        // Fall back to the last valid content geometry. This moves the window
        // without stretching stale content when a client never answers.
        self->start_window_animation(true);
      }))
    this->transition_timer.arm(std::chrono::milliseconds(250));
}

void Toplevel::dismiss_popups() {
  wlr::for_each_safe<wlr_xdg_popup>(
    &this->handle->base->popups,
    &wlr_xdg_popup::link,
    [](wlr_xdg_popup& popup) { wlr_xdg_popup_destroy(&popup); }
  );
}

uint64_t Toplevel::id() const {
  return to_id(this->entity);
}

bool Toplevel::floating() {
  auto* order = this->scene_model().try_get<ZOrder>(this->entity);
  return order && order->layer == SceneLayer::Floating;
}

void Toplevel::save_fullscreen_restore_geometry() {
  if (this->fullscreen_restore_valid)
    return;
  auto target = this->layout().target;
  if (target.width <= 0 || target.height <= 0)
    return;
  this->fullscreen_restore_geometry = Rect<int> {
    static_cast<int>(std::lround(target.x)),
    static_cast<int>(std::lround(target.y)),
    static_cast<int>(std::lround(target.width)),
    static_cast<int>(std::lround(target.height)),
  };
  this->fullscreen_restore_valid = true;
}

void Toplevel::apply_fullscreen_geometry() {
  auto output = this->output_entity();
  if (output == entt::null)
    output = output::current(*this->world);
  if (output == entt::null)
    return;
  // Full output geometry, not the usable area: fullscreen covers bars.
  auto geometry = output::logical_geometry(*this->world, output);
  if (geometry.width <= 0 || geometry.height <= 0)
    return;
  this->move(geometry.x, geometry.y);
  this->resize(geometry.width, geometry.height);
}

void Toplevel::restore_fullscreen_geometry() {
  if (!this->fullscreen_restore_valid)
    return;
  this->fullscreen_restore_valid = false;
  // Tiled windows are re-arranged by the layout plugin on the
  // window.fullscreen event; restoring here would fight it.
  if (!this->floating())
    return;
  auto geometry = this->fullscreen_restore_geometry;
  this->move(geometry.x, geometry.y);
  this->resize(geometry.width, geometry.height);
}

void Toplevel::set_fullscreen(bool flag) {
  this->fullscreen_intended = flag;
  if (flag) {
    this->save_fullscreen_restore_geometry();
    if (!this->fullscreen_restore_layer_valid) {
      auto layer = this->z_order().layer;
      if (layer != SceneLayer::Fullscreen) {
        this->fullscreen_restore_layer = layer;
        this->fullscreen_restore_layer_valid = true;
      }
    }
    // Cover bars (SceneLayer::Top) and floating windows.
    this->set_z_index(SceneLayer::Fullscreen);
    this->scene_model().raise(this->entity);
  } else {
    this->pending_fullscreen_output.clear();
    this->restore_fullscreen_output();
    // Restore the layer first: restore_fullscreen_geometry() asks floating()
    // whether the window keeps its own geometry.
    if (this->fullscreen_restore_layer_valid) {
      this->set_z_index(this->fullscreen_restore_layer);
      this->fullscreen_restore_layer_valid = false;
    }
  }
  if (this->handle && this->handle->base && this->handle->base->initialized) {
    wlr_xdg_toplevel_set_fullscreen(this->handle, flag);
    if (this->foreign_handle)
      wlr_foreign_toplevel_handle_v1_set_fullscreen(this->foreign_handle, flag);
  }
  // The client only acks the configure on a later commit. Publish the
  // intended state now so layout.js sees !fullscreen and retiles on exit
  // (and so a second toggle sees the first one).
  if (this->committed_fullscreen != flag) {
    this->committed_fullscreen = flag;
    mark_script_snapshot_dirty(*this->world);
    emit_compositor_event(
      *this->world,
      "window.fullscreen",
      glz::generic { { "id", this->id() }, { "fullscreen", flag } }
    );
  }
  // The flag alone changes nothing visible: the window has to be moved and
  // resized to the output, and restored when it leaves fullscreen.
  if (flag)
    this->apply_fullscreen_geometry();
  else
    this->restore_fullscreen_geometry();
}

void Toplevel::set_fullscreen_output(entt::entity output) {
  if (output == entt::null)
    return;
  auto* out = (*this->world).try_get_mut<Output>(output);
  if (!out)
    return;
  if (!this->prepared) {
    this->pending_fullscreen_output = out->name;
    if (
      auto* full = (*this->world).try_get_mut<ToplevelFullscreen>(this->entity)
    )
      full->pending_output = out->name;
    return;
  }
  if (this->output_entity() == output)
    return;
  this->apply_fullscreen_output(output, true);
}

void Toplevel::apply_fullscreen_output(entt::entity output, bool save_restore) {
  auto geometry = output::logical_geometry(*this->world, output);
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
      auto* full = (*this->world).try_get_mut<ToplevelFullscreen>(this->entity)
    ) {
      full->restore_valid = true;
      full->restore_geometry = this->fullscreen_output_restore_geometry;
      full->restore_tags = this->fullscreen_output_restore_tags;
    }
  }
  this->move(geometry.x, geometry.y);
  auto tags = (*this->world).get_mut<OutputTags>(output).values;
  this->set_tags(std::move(tags));
}

void Toplevel::apply_pending_fullscreen_output() {
  if (this->pending_fullscreen_output.empty())
    return;
  auto output =
    output::find_by_name(*this->world, this->pending_fullscreen_output);
  this->pending_fullscreen_output.clear();
  if (auto* full = (*this->world).try_get_mut<ToplevelFullscreen>(this->entity))
    full->pending_output.clear();
  if (output != entt::null)
    this->apply_fullscreen_output(output, false);
}

void Toplevel::restore_fullscreen_output() {
  if (!this->fullscreen_output_restore_valid)
    return;
  this->fullscreen_output_restore_valid = false;
  if (auto* full = (*this->world).try_get_mut<ToplevelFullscreen>(this->entity))
    full->restore_valid = false;
  auto geometry = this->fullscreen_output_restore_geometry;
  auto tags = std::move(this->fullscreen_output_restore_tags);
  this->move(geometry.x, geometry.y);
  this->resize(geometry.width, geometry.height);
  this->set_tags(std::move(tags));
}

bool Toplevel::is_fullscreen() {
  // Intended state: `current` only follows once the client acks and commits
  // the configure, which may be delayed or never happen at all.
  return this->fullscreen_intended;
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
  if (this->destroying)
    return false;
  // An inert (never initialized or destroyed) handle has no client surface;
  // fall back to scene visibility so layout-only state stays testable.
  if (
    !this->handle || !this->handle->base || !this->handle->base->surface
    || !this->handle->base->initialized
  )
    return this->visibility().visible;
  return this->handle->base->surface->mapped && this->visibility().visible;
}

entt::entity Toplevel::output_entity() {
  auto target = this->layout().target;
  if (target.width <= 0 || target.height <= 0)
    return output::current(*this->world);

  auto x = static_cast<int>(std::lround(target.x));
  auto y = static_cast<int>(std::lround(target.y));
  auto* handle = wlr_output_layout_output_at(
    this->world->resource<WaylandState>().output_layout,
    x,
    y
  );
  if (!handle) {
    auto center_x =
      static_cast<int>(std::lround(target.x + target.width / 2.0));
    auto center_y =
      static_cast<int>(std::lround(target.y + target.height / 2.0));
    handle = wlr_output_layout_output_at(
      this->world->resource<WaylandState>().output_layout,
      center_x,
      center_y
    );
  }
  auto entity = output::find_by_wlr(*this->world, handle);
  if (entity != entt::null)
    return entity;
  return output::current(*this->world);
}

void Toplevel::set_output(entt::entity output) {
  auto& registry = (*this->world);
  auto* previous = registry.try_get_mut<Output>(this->foreign_output);
  auto* next = registry.try_get_mut<Output>(output);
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
    return output::scale(*this->world, output);
  return 1.;
}

void Toplevel::set_scale(double scale) {
  if (this->preferred_scale == scale)
    return;
  this->preferred_scale = scale;
  this->world->resource<SurfaceExtensionsState>().notify_scale(
    this->handle->base->surface,
    scale
  );
}

void Toplevel::set_tags(std::vector<Tag>&& tags) {
  auto old_tags = this->tags().values;
  WindowTags next_tags;
  next_tags.values.assign(tags.begin(), tags.end());
  std::ranges::sort(next_tags.values, TagLess {});
  this->scene_model().set_tags(this->entity, std::move(next_tags));

  if (this->world->resource<WaylandState>().ext_workspace)
    this->world->resource<WaylandState>().ext_workspace->refresh();

  if (this->is_tag_matched()) {
    this->map();
    this->world->resource<SeatState>().focus_toplevel(this->entity);
  } else {
    this->unmap();
    this->world->resource<SeatState>().focus_lru();
  }

  auto tag_names = [](const std::vector<Tag>& values) {
    glz::generic::array_t names;
    names.reserve(values.size());
    for (auto& tag : values) names.emplace_back(tag.name());
    return glz::generic(std::move(names));
  };
  emit_compositor_event(
    *this->world,
    "window.tags",
    glz::generic {
      { "id", this->id() },
      { "from", tag_names(old_tags) },
      { "to", tag_names(this->tags().values) },
    }
  );
}

bool Toplevel::is_tag_matched() {
  auto output = this->output_entity();
  if (output == entt::null)
    return false;
  auto* tags = (*this->world).try_get_mut<OutputTags>(output);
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

unsigned int Toplevel::border_width() const {
  return (*this->world).get<ToplevelBorder>(this->entity).width;
}

void Toplevel::set_border_color(std::string_view color) {
  if (!util::hex2rgba(color))
    return;
  this->border_color = color;
  request_all_output_frames(*this->world, true);
}

float Toplevel::corner_radius() const {
  return this->corner_radius_;
}

void Toplevel::set_corner_radius(float radius) {
  radius = std::max(0.f, radius);
  if (radius == this->corner_radius_)
    return;
  this->corner_radius_ = radius;
  mark_script_snapshot_dirty(*this->world);
  request_all_output_frames(*this->world, true);
}

namespace toplevel {
  void
  init(hierro::World& world, entt::entity entity, wlr_xdg_toplevel* handle) {
    world.get_mut<Toplevel>(entity).init(handle);
  }

  void destroy(hierro::World& world, entt::entity entity) {
    world.get_mut<Toplevel>(entity).destroy();
  }

  void commit(hierro::World& world, entt::entity entity) {
    world.get_mut<Toplevel>(entity).commit();
  }

  void focus(hierro::World& world, entt::entity entity) {
    world.get_mut<Toplevel>(entity).focus();
  }

  void unfocus(hierro::World& world, entt::entity entity) {
    world.get_mut<Toplevel>(entity).unfocus();
  }

  bool move(hierro::World& world, entt::entity entity, int x, int y) {
    return world.get_mut<Toplevel>(entity).move(x, y);
  }

  bool move(
    hierro::World& world,
    entt::entity entity,
    int x,
    int y,
    const AnimationOptions& options
  ) {
    return world.get_mut<Toplevel>(entity).move(x, y, options);
  }

  bool
  resize(hierro::World& world, entt::entity entity, int width, int height) {
    return world.get_mut<Toplevel>(entity).resize(width, height);
  }

  bool resize(
    hierro::World& world,
    entt::entity entity,
    int width,
    int height,
    const AnimationOptions& options
  ) {
    return world.get_mut<Toplevel>(entity).resize(width, height, options);
  }

  void animate_opacity(
    hierro::World& world,
    entt::entity entity,
    float opacity,
    const AnimationOptions& options
  ) {
    world.get_mut<Toplevel>(entity).animate_opacity(opacity, options);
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
    world.get_mut<Toplevel>(entity).animate_open(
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
    world.get_mut<Toplevel>(entity)
      .request_close_animation(options, to_scale, to_opacity);
  }

  void center(hierro::World& world, entt::entity entity) {
    world.get_mut<Toplevel>(entity).center();
  }

  void close(hierro::World& world, entt::entity entity) {
    world.get_mut<Toplevel>(entity).close();
  }

  bool mapped(hierro::World& world, entt::entity entity) {
    return world.get_mut<Toplevel>(entity).mapped();
  }

  void map(hierro::World& world, entt::entity entity) {
    world.get_mut<Toplevel>(entity).map();
  }

  void unmap(hierro::World& world, entt::entity entity) {
    world.get_mut<Toplevel>(entity).unmap();
  }

  std::string title(hierro::World& world, entt::entity entity) {
    return world.get_mut<Toplevel>(entity).title();
  }

  std::string app_id(hierro::World& world, entt::entity entity) {
    return world.get_mut<Toplevel>(entity).app_id();
  }

  void set_title(hierro::World& world, entt::entity entity, std::string title) {
    world.get_mut<Toplevel>(entity).set_title(std::move(title));
  }

  void set_app_id(hierro::World& world, entt::entity entity, std::string id) {
    world.get_mut<Toplevel>(entity).set_app_id(std::move(id));
  }

  void set_icon(
    hierro::World& world,
    entt::entity entity,
    wlr_xdg_toplevel_icon_v1* icon
  ) {
    world.get_mut<Toplevel>(entity).set_icon(icon);
  }

  int pid(hierro::World& world, entt::entity entity) {
    return world.get_mut<Toplevel>(entity).pid();
  }

  std::string icon_name(hierro::World& world, entt::entity entity) {
    return world.get_mut<Toplevel>(entity).icon_name();
  }

  std::vector<std::array<int, 3>>
  icon_buffers(hierro::World& world, entt::entity entity) {
    return world.get_mut<Toplevel>(entity).icon_buffers();
  }

  void activate(hierro::World& world, entt::entity entity) {
    world.get_mut<Toplevel>(entity).activate();
  }

  void set_z_index(hierro::World& world, entt::entity entity, int z) {
    world.get_mut<Toplevel>(entity).set_z_index(z);
  }

  bool is_focused(hierro::World& world, entt::entity entity) {
    return world.get_mut<Toplevel>(entity).is_focused();
  }

  uint64_t id(hierro::World& world, entt::entity entity) {
    return world.get_mut<Toplevel>(entity).id();
  }

  void set_fullscreen(hierro::World& world, entt::entity entity, bool flag) {
    world.get_mut<Toplevel>(entity).set_fullscreen(flag);
  }

  void set_fullscreen_output(
    hierro::World& world,
    entt::entity entity,
    entt::entity output
  ) {
    world.get_mut<Toplevel>(entity).set_fullscreen_output(output);
  }

  bool is_fullscreen(hierro::World& world, entt::entity entity) {
    return world.get_mut<Toplevel>(entity).is_fullscreen();
  }

  void set_resizing(hierro::World& world, entt::entity entity, bool flag) {
    world.get_mut<Toplevel>(entity).set_resizing(flag);
  }

  bool is_resizing(hierro::World& world, entt::entity entity) {
    return world.get_mut<Toplevel>(entity).is_resizing();
  }

  void set_maximized(hierro::World& world, entt::entity entity, bool flag) {
    world.get_mut<Toplevel>(entity).set_maximized(flag);
  }

  bool is_maximized(hierro::World& world, entt::entity entity) {
    return world.get_mut<Toplevel>(entity).is_maximized();
  }

  entt::entity output_entity(hierro::World& world, entt::entity entity) {
    return world.get_mut<Toplevel>(entity).output_entity();
  }

  void update_output(hierro::World& world, entt::entity entity) {
    world.get_mut<Toplevel>(entity).update_output();
  }

  void output_destroyed(
    hierro::World& world,
    entt::entity entity,
    entt::entity output
  ) {
    world.get_mut<Toplevel>(entity).output_destroyed(output);
  }

  double scale(hierro::World& world, entt::entity entity) {
    return world.get_mut<Toplevel>(entity).scale();
  }

  void set_scale(hierro::World& world, entt::entity entity, double scale) {
    world.get_mut<Toplevel>(entity).set_scale(scale);
  }

  void
  set_tags(hierro::World& world, entt::entity entity, std::vector<Tag>&& tags) {
    world.get_mut<Toplevel>(entity).set_tags(std::move(tags));
  }

  bool is_tag_matched(hierro::World& world, entt::entity entity) {
    return world.get_mut<Toplevel>(entity).is_tag_matched();
  }

  void set_opacity(hierro::World& world, entt::entity entity, float opacity) {
    world.get_mut<Toplevel>(entity).set_opacity(opacity);
  }

  unsigned int border_width(hierro::World& world, entt::entity entity) {
    return world.get_mut<Toplevel>(entity).border_width();
  }

  void set_border_color(
    hierro::World& world,
    entt::entity entity,
    std::string_view color
  ) {
    world.get_mut<Toplevel>(entity).set_border_color(color);
  }
} // namespace toplevel

} // namespace ura

namespace ura {

namespace {

  void handle_toplevel_map(hierro::World& world, entt::entity entity) {
    if (auto* toplevel = (world).try_get_mut<Toplevel>(entity))
      toplevel->map();
  }

  void handle_toplevel_unmap(hierro::World& world, entt::entity entity) {
    if (auto* toplevel = (world).try_get_mut<Toplevel>(entity))
      toplevel->unmap();
  }

  void handle_toplevel_commit(hierro::World& world, entt::entity entity) {
    if (auto* toplevel = (world).try_get_mut<Toplevel>(entity))
      toplevel->commit();
  }

  void handle_toplevel_destroy(hierro::World& world, entt::entity entity) {
    if (auto* toplevel = (world).try_get_mut<Toplevel>(entity))
      toplevel->destroy();
  }

  void
  handle_toplevel_request_maximize(hierro::World& world, entt::entity entity) {
    auto* toplevel = (world).try_get_mut<Toplevel>(entity);
    if (!toplevel)
      return;
    emit_compositor_event(
      world,
      "window.request_maximize",
      glz::generic { { "id", toplevel->id() } }
    );
  }

  void handle_toplevel_request_fullscreen(
    hierro::World& world,
    entt::entity entity
  ) {
    auto* toplevel = (world).try_get_mut<Toplevel>(entity);
    if (!toplevel)
      return;
    auto args = glz::generic {
      { "id", toplevel->id() },
      { "requested_fullscreen", toplevel->handle->requested.fullscreen },
    };
    auto output =
      output::find_by_wlr(world, toplevel->handle->requested.fullscreen_output);
    if (output != entt::null)
      args["output_id"] = output::id(world, output);
    if (toplevel->handle->requested.fullscreen)
      toplevel->set_fullscreen_output(output);
    emit_compositor_event(world, "window.request_fullscreen", std::move(args));
  }

  void handle_toplevel_set_app_id(hierro::World& world, entt::entity entity) {
    auto* toplevel = (world).try_get_mut<Toplevel>(entity);
    if (toplevel)
      toplevel->set_app_id(
        toplevel->handle->app_id ? toplevel->handle->app_id : ""
      );
  }

  void handle_toplevel_set_title(hierro::World& world, entt::entity entity) {
    auto* toplevel = (world).try_get_mut<Toplevel>(entity);
    if (toplevel)
      toplevel->set_title(
        toplevel->handle->title ? toplevel->handle->title : ""
      );
  }

  void handle_foreign_toplevel_handle_request_activate(
    hierro::World& world,
    entt::entity entity,
    wlr_foreign_toplevel_handle_v1_activated_event* event
  ) {
    (void)event;
    if (auto* toplevel = (world).try_get_mut<Toplevel>(entity))
      toplevel->activate();
  }

  void handle_foreign_toplevel_handle_request_fullscreen(
    hierro::World& world,
    entt::entity entity,
    wlr_foreign_toplevel_handle_v1_fullscreen_event* event
  ) {
    auto* toplevel = (world).try_get_mut<Toplevel>(entity);
    if (!toplevel)
      return;
    auto args = glz::generic {
      { "id", toplevel->id() },
      { "fullscreen", event->fullscreen },
    };
    auto output = output::find_by_wlr(world, event->output);
    if (output != entt::null) {
      args["output_id"] = output::id(world, output);
      if (event->fullscreen)
        toplevel->set_fullscreen_output(output);
    }
    emit_compositor_event(world, "window.request_fullscreen", std::move(args));
  }

  void handle_foreign_toplevel_handle_request_close(
    hierro::World& world,
    entt::entity entity
  ) {
    if (auto* toplevel = (world).try_get_mut<Toplevel>(entity))
      toplevel->close();
  }

  void handle_foreign_toplevel_handle_request_maximize(
    hierro::World& world,
    entt::entity entity,
    wlr_foreign_toplevel_handle_v1_maximized_event* event
  ) {
    auto* toplevel = (world).try_get_mut<Toplevel>(entity);
    if (!toplevel)
      return;
    emit_compositor_event(
      world,
      "window.request_maximize",
      glz::generic { { "id", toplevel->id() }, { "maximized", event->maximized } }
    );
  }

  void handle_foreign_toplevel_handle_request_minimize(
    hierro::World& world,
    entt::entity entity,
    wlr_foreign_toplevel_handle_v1_minimized_event* event
  ) {
    auto* toplevel = (world).try_get_mut<Toplevel>(entity);
    if (!toplevel)
      return;
    emit_compositor_event(
      world,
      "window.request_minimize",
      glz::generic { { "id", toplevel->id() }, { "minimized", event->minimized } }
    );
  }

} // namespace

} // namespace ura
