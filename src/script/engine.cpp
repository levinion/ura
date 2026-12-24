#include "script/engine.hpp"
#include <algorithm>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <utility>
#include <vector>
#include <glaze/json/generic.hpp>
#include <quickjs.h>
#include <wayland-server-core.h>
#include "script/bindings.hpp"
#include "script/engine_modules.hpp"
#include "script/host.hpp"
#include "script/js_value.hpp"
#include "script/module_loader.hpp"
#include "script/runtime.hpp"
#include "util/paths.hpp"

namespace ura {

namespace {

  using Clock = std::chrono::steady_clock;
  using Json = glz::generic;

  int64_t steady_now_ns() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
             Clock::now().time_since_epoch()
    )
      .count();
  }

  bool looks_like_module(std::string_view source) {
    return source.find("import ") != std::string_view::npos
      || source.find("export ") != std::string_view::npos;
  }

  void collect_package_extensions(
    const std::filesystem::path& package_dir,
    std::vector<std::string>& found
  ) {
    std::error_code ec;
    if (!std::filesystem::is_directory(package_dir, ec))
      return;
    std::string source;
    if (!read_file((package_dir / "package.json").string(), source))
      return;
    Json value;
    if (glz::read_json(value, source) || !value.is_object())
      return;
    auto* object = value.get_if<Json::object_t>();
    if (!object)
      return;
    auto ura = object->find("ura");
    if (ura == object->end() || !ura->second.is_object())
      return;
    auto* ura_object = ura->second.get_if<Json::object_t>();
    if (!ura_object)
      return;
    auto extensions = ura_object->find("extensions");
    if (extensions == ura_object->end() || !extensions->second.is_array())
      return;
    auto root = normalize_path(package_dir);
    for (auto& entry : extensions->second.get<Json::array_t>()) {
      if (!entry.is_string())
        continue;
      std::filesystem::path path = package_dir / entry.get<std::string>();
      auto normalized = normalize_path(path);
      if (normalized != root && normalized.rfind(root + "/", 0) != 0)
        continue;
      if (std::filesystem::is_regular_file(path, ec))
        found.push_back(std::move(normalized));
    }
  }

  // Host wrapper used during atomic reload staging: queries read live state
  // from the real host while every mutation is deferred until all extensions
  // load cleanly. A failed reload simply drops the staged mutations.
  class StagingHost final: public ScriptHost {
  public:
    explicit StagingHost(ScriptHost* target) : target_(target) {}

    void replay(ScriptHost& host) {
      for (auto& action : this->deferred_) action(host);
      this->deferred_.clear();
    }

    std::optional<WindowInfo> window(uint64_t id) const override {
      return this->target_ ? this->target_->window(id) : std::nullopt;
    }
    std::vector<WindowInfo> windows() const override {
      return this->target_ ? this->target_->windows() : std::vector<WindowInfo> {};
    }
    std::optional<uint64_t> focused_window_id() const override {
      return this->target_ ? this->target_->focused_window_id() : std::nullopt;
    }
    std::optional<OutputInfo> output(uint64_t id) const override {
      return this->target_ ? this->target_->output(id) : std::nullopt;
    }
    std::vector<OutputInfo> outputs() const override {
      return this->target_ ? this->target_->outputs() : std::vector<OutputInfo> {};
    }
    std::optional<uint64_t> focused_output_id() const override {
      return this->target_ ? this->target_->focused_output_id() : std::nullopt;
    }
    CursorInfo cursor() const override {
      return this->target_ ? this->target_->cursor() : CursorInfo {};
    }
    bool is_idle() const override {
      return this->target_ ? this->target_->is_idle() : false;
    }

    void close_window(uint64_t id) override {
      this->defer([id](ScriptHost& h) { h.close_window(id); });
    }
    void focus_window(uint64_t id) override {
      this->defer([id](ScriptHost& h) { h.focus_window(id); });
    }
    void
    move_window(uint64_t id, int x, int y, const WindowAnimParams& anim) override {
      this->defer([id, x, y, anim](ScriptHost& h) {
        h.move_window(id, x, y, anim);
      });
    }
    void resize_window(
      uint64_t id,
      int width,
      int height,
      const WindowAnimParams& anim
    ) override {
      this->defer([id, width, height, anim](ScriptHost& h) {
        h.resize_window(id, width, height, anim);
      });
    }
    void set_window_geometry(
      uint64_t id,
      int x,
      int y,
      int width,
      int height,
      const WindowAnimParams& anim
    ) override {
      this->defer([id, x, y, width, height, anim](ScriptHost& h) {
        h.set_window_geometry(id, x, y, width, height, anim);
      });
    }
    bool swap_window_order(uint64_t id_a, uint64_t id_b) override {
      this->defer([id_a, id_b](ScriptHost& h) {
        h.swap_window_order(id_a, id_b);
      });
      return true;
    }
    bool move_window_before(uint64_t id, uint64_t target_id) override {
      this->defer([id, target_id](ScriptHost& h) {
        h.move_window_before(id, target_id);
      });
      return true;
    }
    void apply_layout_batch(
      const std::vector<LayoutPlacement>& placements
    ) override {
      this->defer([placements](ScriptHost& h) {
        h.apply_layout_batch(placements);
      });
    }
    void animate_window_close(
      uint64_t id,
      int x,
      int y,
      int width,
      int height,
      const WindowAnimParams& anim
    ) override {
      this->defer([id, x, y, width, height, anim](ScriptHost& h) {
        h.animate_window_close(id, x, y, width, height, anim);
      });
    }
    void set_window_opacity(
      uint64_t id,
      double opacity,
      double duration,
      const EasingParam& easing
    ) override {
      this->defer([id, opacity, duration, easing](ScriptHost& h) {
        h.set_window_opacity(id, opacity, duration, easing);
      });
    }
    void set_window_rotation(
      uint64_t id,
      double rotation,
      double duration,
      const EasingParam& easing
    ) override {
      this->defer([id, rotation, duration, easing](ScriptHost& h) {
        h.set_window_rotation(id, rotation, duration, easing);
      });
    }
    void set_window_z_index(uint64_t id, int z_index) override {
      this->defer([id, z_index](ScriptHost& h) {
        h.set_window_z_index(id, z_index);
      });
    }
    void set_window_tags(
      uint64_t id,
      const std::vector<std::string>& tags
    ) override {
      this->defer([id, tags](ScriptHost& h) { h.set_window_tags(id, tags); });
    }
    void set_window_fullscreen(uint64_t id, bool fullscreen) override {
      this->defer([id, fullscreen](ScriptHost& h) {
        h.set_window_fullscreen(id, fullscreen);
      });
    }
    void set_window_corner_radius(uint64_t id, float radius) override {
      this->defer([id, radius](ScriptHost& h) {
        h.set_window_corner_radius(id, radius);
      });
    }
    void
    set_window_border_color(uint64_t id, const std::string& color) override {
      this->defer([id, color](ScriptHost& h) {
        h.set_window_border_color(id, color);
      });
    }
    void begin_window_move(uint64_t id) override {
      this->defer([id](ScriptHost& h) { h.begin_window_move(id); });
    }
    void begin_window_resize(uint64_t id) override {
      this->defer([id](ScriptHost& h) { h.begin_window_resize(id); });
    }
    void select_output_tags(
      uint64_t id,
      const std::vector<std::string>& tags
    ) override {
      this->defer([id, tags](ScriptHost& h) { h.select_output_tags(id, tags); });
    }
    void set_output_dpms(uint64_t id, bool enabled) override {
      this->defer([id, enabled](ScriptHost& h) { h.set_output_dpms(id, enabled); });
    }
    void
    set_default_output_tags(const std::vector<std::string>& tags) override {
      this->defer([tags](ScriptHost& h) { h.set_default_output_tags(tags); });
    }
    void set_keyboard_config(const KeyboardConfig& config) override {
      this->defer([config](ScriptHost& h) { h.set_keyboard_config(config); });
    }
    void set_pointer_config(const PointerConfig& config) override {
      this->defer([config](ScriptHost& h) { h.set_pointer_config(config); });
    }
    void set_touchpad_config(const TouchpadConfig& config) override {
      this->defer([config](ScriptHost& h) { h.set_touchpad_config(config); });
    }
    void set_focus_config(const FocusConfig& config) override {
      this->defer([config](ScriptHost& h) { h.set_focus_config(config); });
    }
    void set_cursor_theme(const std::string& name, double size) override {
      this->defer([name, size](ScriptHost& h) { h.set_cursor_theme(name, size); });
    }
    void set_cursor_shape(const std::string& name) override {
      this->defer([name](ScriptHost& h) { h.set_cursor_shape(name); });
    }
    void set_cursor_visible(bool visible) override {
      this->defer([visible](ScriptHost& h) { h.set_cursor_visible(visible); });
    }
    void set_idle_inhibitor(bool enabled) override {
      this->defer([enabled](ScriptHost& h) { h.set_idle_inhibitor(enabled); });
    }
    void notify_idle_activity() override {
      this->defer([](ScriptHost& h) { h.notify_idle_activity(); });
    }
    void add_idle_timeout(const std::string& name, int64_t timeout_ms) override {
      this->defer([name, timeout_ms](ScriptHost& h) {
        h.add_idle_timeout(name, timeout_ms);
      });
    }
    void remove_idle_timeout(const std::string& name) override {
      this->defer([name](ScriptHost& h) { h.remove_idle_timeout(name); });
    }
    void clear_idle_timeouts() override {
      this->defer([](ScriptHost& h) { h.clear_idle_timeouts(); });
    }
    void set_env(const std::string& name, const std::string& value) override {
      this->defer([name, value](ScriptHost& h) { h.set_env(name, value); });
    }
    void unset_env(const std::string& name) override {
      this->defer([name](ScriptHost& h) { h.unset_env(name); });
    }
    void spawn(const std::vector<std::string>& argv) override {
      this->defer([argv](ScriptHost& h) { h.spawn(argv); });
    }
    void
    notify(const std::string& summary, const std::string& body) override {
      this->defer([summary, body](ScriptHost& h) { h.notify(summary, body); });
    }
    void quit() override {
      this->defer([](ScriptHost& h) { h.quit(); });
    }
    void reload() override {
      this->defer([](ScriptHost& h) { h.reload(); });
    }
    void replace_keybinds(const std::vector<KeybindSpec>& keybinds) override {
      this->defer([keybinds](ScriptHost& h) { h.replace_keybinds(keybinds); });
    }

  private:
    void defer(std::function<void(ScriptHost&)> fn) {
      this->deferred_.push_back(std::move(fn));
    }

    ScriptHost* target_ = nullptr;
    std::vector<std::function<void(ScriptHost&)>> deferred_;
  };

} // namespace

struct ScriptEngine::Impl {
  struct Realm {
    JSRuntime* runtime = nullptr;
    JSContext* ctx = nullptr;
    script::RawBridge bridge;
    std::map<int64_t, script::Timer> timers;
    int64_t next_timer_id = 1;
    std::map<std::string, int, std::less<>> subscriptions;
    std::vector<std::string> command_names;
    std::unordered_map<std::string, std::optional<std::string>> env_overlay;
    std::vector<std::uint64_t> active_scopes;
    std::uint64_t next_scope = 1;

    void bind(ScriptHost* host, std::function<void()> on_timers_changed = {}) {
      this->bridge.host = host;
      this->bridge.command_names = &this->command_names;
      this->bridge.subscriptions = &this->subscriptions;
      this->bridge.timers = &this->timers;
      this->bridge.next_timer_id = &this->next_timer_id;
      this->bridge.env_overlay = &this->env_overlay;
      this->bridge.on_timers_changed = std::move(on_timers_changed);
      if (this->ctx)
        JS_SetContextOpaque(this->ctx, &this->bridge);
    }

    void destroy() {
      if (this->ctx)
        script::clear_timers(this->ctx, this->timers);
      this->timers.clear();
      this->subscriptions.clear();
      this->active_scopes.clear();
      this->command_names.clear();
      this->env_overlay.clear();
      this->next_scope = 1;
      this->next_timer_id = 1;
      if (this->ctx) {
        JS_FreeContext(this->ctx);
        this->ctx = nullptr;
      }
      if (this->runtime) {
        JS_FreeRuntime(this->runtime);
        this->runtime = nullptr;
      }
    }
  };

  // Re-entrant watchdog scope: nested JS invocations (e.g., a host mutation
  // synchronously emitting an event back into JS) preserve and never loosen
  // an outer deadline.
  struct DeadlineGuard {
    Impl* self = nullptr;
    int64_t prev_deadline = 0;

    DeadlineGuard(Impl* s, std::chrono::milliseconds timeout) : self(s) {
      this->prev_deadline = this->self->deadline_ns;
      int64_t next = steady_now_ns() + timeout.count() * 1000000LL;
      if (this->prev_deadline != 0 && this->prev_deadline < next)
        next = this->prev_deadline;
      this->self->deadline_ns = next;
    }

    ~DeadlineGuard() {
      this->self->deadline_ns = this->prev_deadline;
    }
  };

  Impl(ScriptHost* host, ScriptOptions options, wl_event_loop* event_loop) :
    options(std::move(options)),
    host(host),
    event_loop(event_loop) {
    auto add_pkg_dir = [&](std::string dir) {
      if (
        !dir.empty()
        && std::ranges::find(this->options.package_dirs, dir)
          == this->options.package_dirs.end()
      )
        this->options.package_dirs.push_back(std::move(dir));
    };
    if (this->options.package_dirs.empty())
      add_pkg_dir(util::packages_dir());
    add_pkg_dir("/usr/share/ura/packages");

    this->module_host.options = &this->options;
    std::string error;
    auto status = this->init_realm(
      this->live,
      this->active_host(),
      [this] { this->reschedule_timer(); },
      error
    );
    if (!status) {
      this->last_error = error.empty() ? status.error().message : std::move(error);
      this->running = false;
    } else {
      this->running = true;
    }
    this->attach_timer_source();
  }

  ~Impl() {
    this->detach_timer_source();
    this->live.destroy();
    this->running = false;
  }

  ScriptOptions options;
  ScriptHost default_host;
  ScriptHost* host = nullptr;
  wl_event_loop* event_loop = nullptr;
  wl_event_source* timer_source = nullptr;

  int64_t deadline_ns = 0;
  bool running = false;
  std::string last_error;
  std::vector<std::string> extension_paths;

  script::ModuleHost module_host;
  Realm live;

  ScriptHost* active_host() {
    return this->host ? this->host : &this->default_host;
  }

  void detach_timer_source() {
    if (this->timer_source) {
      wl_event_source_remove(this->timer_source);
      this->timer_source = nullptr;
    }
  }

  void attach_timer_source() {
    this->detach_timer_source();
    if (!this->event_loop)
      return;
    this->timer_source =
      wl_event_loop_add_timer(this->event_loop, &Impl::timer_callback, this);
    this->reschedule_timer();
  }

  static int timer_callback(void* data) {
    auto* self = static_cast<Impl*>(data);
    self->run_due_timers(steady_now_ns());
    return 0;
  }

  void reschedule_timer() {
    if (!this->timer_source)
      return;
    auto deadline = script::next_timer_deadline(this->live.timers);
    if (deadline == 0) {
      wl_event_source_timer_update(this->timer_source, 0);
      return;
    }
    int64_t remaining_ns = deadline - steady_now_ns();
    // wl_event_source_timer_update(source, 0) disarms the timer; clamp due
    // timers to 1 ms so they fire on the next loop iteration.
    int64_t ms = remaining_ns <= 0 ? 1 : (remaining_ns + 999999) / 1000000;
    ms = std::clamp<int64_t>(ms, 1, INT_MAX);
    wl_event_source_timer_update(this->timer_source, static_cast<int>(ms));
  }

  static int interrupt_callback(JSContext*, void* opaque) {
    auto* self = static_cast<Impl*>(opaque);
    return self->deadline_ns != 0 && steady_now_ns() >= self->deadline_ns ? 1
                                                                          : 0;
  }

  std::size_t compute_memory_usage() const {
    if (!this->live.runtime)
      return 0;
    JSMemoryUsage usage {};
    JS_ComputeMemoryUsage(this->live.runtime, &usage);
    return static_cast<std::size_t>(usage.malloc_size);
  }

  static void drain_jobs(JSRuntime* runtime) {
    if (!runtime)
      return;
    JSContext* job_ctx = nullptr;
    while (JS_ExecutePendingJob(runtime, &job_ctx) > 0) {}
  }

  static bool promise_rejected_reason(
    JSContext* ctx,
    JSValueConst value,
    std::string& reason
  ) {
    if (
      !JS_IsPromise(value) || JS_PromiseState(ctx, value) != JS_PROMISE_REJECTED
    )
      return false;
    auto rejected = JsValue(ctx, JS_PromiseResult(ctx, value));
    reason = value_text(ctx, rejected.get());
    (void)JS_PromiseMarkAsHandled(ctx, value);
    return true;
  }

  static JsValue call_global(
    JSContext* ctx,
    std::string_view name,
    int argc,
    JSValueConst* argv
  ) {
    auto global_object = JsValue(ctx, JS_GetGlobalObject(ctx));
    auto function = JsValue(
      ctx,
      JS_GetPropertyStr(ctx, global_object.get(), std::string(name).c_str())
    );
    if (!JS_IsFunction(ctx, function.get()))
      return {};
    return JsValue(
      ctx,
      JS_Call(ctx, function.get(), JS_UNDEFINED, argc, argv)
    );
  }

  bool eval_module_source(
    Realm& realm,
    std::string_view source,
    std::string_view filename,
    JsValue& result,
    std::string& error
  ) {
    auto compiled = JsValue(
      realm.ctx,
      JS_Eval(
        realm.ctx,
        source.data(),
        source.size(),
        std::string(filename).c_str(),
        JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY
      )
    );
    if (compiled.is_exception()) {
      error = exception_text(realm.ctx);
      return false;
    }
    auto* module = static_cast<JSModuleDef*>(JS_VALUE_GET_PTR(compiled.get()));
    result = JsValue(realm.ctx, JS_EvalFunction(realm.ctx, compiled.release()));
    if (result.is_exception()) {
      error = exception_text(realm.ctx);
      return false;
    }
    drain_jobs(realm.runtime);
    if (promise_rejected_reason(realm.ctx, result.get(), error))
      return false;
    auto namespace_value =
      JsValue(realm.ctx, JS_GetModuleNamespace(realm.ctx, module));
    if (namespace_value.is_exception()) {
      error = exception_text(realm.ctx);
      return false;
    }
    if (!namespace_value.is_undefined())
      result = std::move(namespace_value);
    return true;
  }

  hierro::Status init_realm(
    Realm& realm,
    ScriptHost* realm_host,
    std::function<void()> on_timers_changed,
    std::string& error
  ) {
    realm.runtime = JS_NewRuntime();
    if (!realm.runtime)
      return hierro::ResourceExhausted("failed to create QuickJS runtime");
    JS_SetMemoryLimit(realm.runtime, 64 * 1024 * 1024);
    JS_SetMaxStackSize(realm.runtime, 1024 * 1024);
    JS_SetInterruptHandler(realm.runtime, &Impl::interrupt_callback, this);
    JS_SetModuleLoaderFunc(
      realm.runtime,
      &script::normalize_module,
      &script::load_module,
      &this->module_host
    );

    realm.ctx = JS_NewContext(realm.runtime);
    if (!realm.ctx)
      return hierro::ResourceExhausted("failed to create QuickJS context");
    realm.bind(realm_host, std::move(on_timers_changed));

    script::install_raw_api(realm.ctx);
    script::install_timers(realm.ctx);

    JsValue result;
    if (
      !this->eval_module_source(
        realm, script::builtin_runtime_js(), "ura", result, error
      )
    )
      return hierro::Internal("failed to initialize built-in runtime");
    return hierro::Ok();
  }

  hierro::Status
  load_extension_in(Realm& realm, const std::string& path, std::string& error) {
    if (!realm.ctx)
      return hierro::NotInitialized("script engine is not initialized");
    std::string source;
    if (!read_file(path, source)) {
      error = "cannot read extension: " + path;
      return hierro::Internal("failed to load extension: " + path + ": " + error);
    }
    JsValue module;
    if (!this->eval_module_source(realm, source, path, module, error)) {
      std::string message = "failed to load extension: " + path;
      if (!error.empty())
        message += ": " + error;
      return hierro::Internal(std::move(message));
    }
    auto default_export =
      JsValue(realm.ctx, JS_GetPropertyStr(realm.ctx, module.get(), "default"));
    if (default_export.is_exception()) {
      error = exception_text(realm.ctx);
      return hierro::Internal(error);
    }
    if (!JS_IsFunction(realm.ctx, default_export.get()))
      return hierro::Ok();

    auto scope_id = realm.next_scope++;
    auto scope_value = JsValue(realm.ctx, JS_NewInt64(realm.ctx, scope_id));
    JSValueConst scope_arg = scope_value.get();
    auto api = call_global(realm.ctx, "__ura_create_api", 1, &scope_arg);
    if (api.is_exception()) {
      error = exception_text(realm.ctx);
      return hierro::Internal(error);
    }
    JSValueConst api_arg = api.get();
    auto result = JsValue(
      realm.ctx,
      JS_Call(realm.ctx, default_export.get(), JS_UNDEFINED, 1, &api_arg)
    );
    if (result.is_exception()) {
      error = exception_text(realm.ctx);
      std::string message = "failed to load extension: " + path;
      if (!error.empty())
        message += ": " + error;
      return hierro::Internal(std::move(message));
    }
    drain_jobs(realm.runtime);
    if (promise_rejected_reason(realm.ctx, result.get(), error)) {
      return hierro::Internal(
        "failed to load extension: " + path + ": " + error
      );
    }
    realm.active_scopes.push_back(scope_id);
    return hierro::Ok();
  }

  void run_due_timers(int64_t now) {
    if (!this->live.ctx)
      return;
    std::vector<int64_t> due;
    for (const auto& [id, timer] : this->live.timers) {
      if (timer.deadline_ns <= now)
        due.push_back(id);
    }
    for (auto id : due) {
      auto it = this->live.timers.find(id);
      if (it == this->live.timers.end())
        continue;
      auto callback = JS_DupValue(this->live.ctx, it->second.callback);
      auto repeat = it->second.repeat;
      auto interval = it->second.interval_ns;
      if (repeat) {
        it->second.deadline_ns = now + interval;
      } else {
        JS_FreeValue(this->live.ctx, it->second.callback);
        this->live.timers.erase(it);
      }
      {
        DeadlineGuard guard(this, this->options.event_timeout);
        auto result = JsValue(
          this->live.ctx,
          JS_Call(this->live.ctx, callback, JS_UNDEFINED, 0, nullptr)
        );
        if (result.is_exception())
          this->last_error = exception_text(this->live.ctx);
        drain_jobs(this->live.runtime);
      }
      JS_FreeValue(this->live.ctx, callback);
    }
    this->reschedule_timer();
  }

  void emit_event_impl(std::string_view event, const Json& data) {
    if (!this->live.ctx)
      return;
    DeadlineGuard guard(this, this->options.event_timeout);
    auto event_value = JsValue(
      this->live.ctx,
      JS_NewStringLen(this->live.ctx, event.data(), event.size())
    );
    auto data_value =
      JsValue(this->live.ctx, js_from_generic(this->live.ctx, data));
    JSValueConst args[] = { event_value.get(), data_value.get() };
    auto result = call_global(this->live.ctx, "__ura_dispatch_event", 2, args);
    if (result.is_exception())
      this->last_error = exception_text(this->live.ctx);
    drain_jobs(this->live.runtime);
  }

  hierro::StatusOr<Json>
  run_command_impl(std::string_view name, const Json& args) {
    if (!this->live.ctx)
      return hierro::NotInitialized("script engine is not initialized");
    this->last_error.clear();
    DeadlineGuard guard(this, this->options.eval_timeout);
    auto name_value = JsValue(
      this->live.ctx,
      JS_NewStringLen(this->live.ctx, name.data(), name.size())
    );
    auto args_value =
      JsValue(this->live.ctx, js_from_generic(this->live.ctx, args));
    JSValueConst values[] = { name_value.get(), args_value.get() };
    auto result = call_global(this->live.ctx, "__ura_run_command", 2, values);
    if (result.is_exception()) {
      auto message = exception_text(this->live.ctx);
      this->last_error = message;
      return std::unexpected(hierro::Internal(std::move(message)));
    }
    drain_jobs(this->live.runtime);
    if (result.is_undefined())
      return Json { { "ok", true } };
    return generic_from_js(this->live.ctx, result.get());
  }

  hierro::StatusOr<std::string>
  eval_impl(std::string_view code, std::chrono::milliseconds timeout) {
    if (!this->live.ctx)
      return hierro::NotInitialized("script engine is not initialized");

    struct Cleanup {
      JSRuntime* runtime;
      ~Cleanup() {
        if (runtime)
          JS_RunGC(runtime);
      }
    } cleanup { this->live.runtime };

    this->last_error.clear();
    DeadlineGuard guard(this, timeout);
    auto began = steady_now_ns();
    auto filename = std::string("<eval>");
    JsValue result;
    auto global_object = JsValue(this->live.ctx, JS_GetGlobalObject(this->live.ctx));
    if (looks_like_module(code)) {
      JS_SetPropertyStr(
        this->live.ctx, global_object.get(), "__ura_eval_result", JS_UNDEFINED
      );
      std::string error;
      if (!this->eval_module_source(this->live, code, filename, result, error)) {
        auto elapsed = steady_now_ns() - began;
        std::string message = elapsed >= timeout.count() * 1000000LL
          ? "script interrupted"
          : (error.empty() ? "script evaluation failed" : error);
        this->last_error = message;
        return std::unexpected(hierro::Internal(std::move(message)));
      }
      auto explicit_result = JsValue(
        this->live.ctx,
        JS_GetPropertyStr(
          this->live.ctx, global_object.get(), "__ura_eval_result"
        )
      );
      if (!explicit_result.is_undefined()) {
        result = std::move(explicit_result);
        JS_SetPropertyStr(
          this->live.ctx, global_object.get(), "__ura_eval_result", JS_UNDEFINED
        );
      }
    } else {
      std::string wrapped;
      wrapped.reserve(code.size() + 4);
      wrapped += "{\n";
      wrapped += code;
      wrapped += "\n}";
      result = JsValue(
        this->live.ctx,
        JS_Eval(
          this->live.ctx,
          wrapped.data(),
          wrapped.size(),
          filename.c_str(),
          0
        )
      );
    }
    auto elapsed = steady_now_ns() - began;
    if (result.is_exception()) {
      auto message = elapsed >= timeout.count() * 1000000LL
        ? std::string("script interrupted")
        : exception_text(this->live.ctx);
      this->last_error = message;
      return std::unexpected(hierro::Internal(std::move(message)));
    }
    drain_jobs(this->live.runtime);
    if (result.is_undefined())
      return std::string {};
    return js_string(this->live.ctx, result.get());
  }

  hierro::Status reload_impl() {
    std::vector<std::string> paths = this->extension_paths;
    std::erase_if(paths, [](const std::string& path) {
      std::error_code ec;
      return !std::filesystem::is_regular_file(path, ec);
    });

    if (paths.empty()) {
      this->last_error =
        "no configuration found; run 'ura init' to create one";
      return hierro::NotFound(this->last_error);
    }

    StagingHost staging_host(this->active_host());
    Realm staged;
    std::string stage_error;
    if (auto status = this->init_realm(staged, &staging_host, {}, stage_error);
        !status) {
      staged.destroy();
      this->last_error = status.error().message;
      return status;
    }

    for (const auto& path : paths) {
      if (auto status = this->load_extension_in(staged, path, stage_error);
          !status) {
        staged.destroy();
        this->last_error = status.error().message;
        return status;
      }
    }

    // Success: dispose old scopes in the live realm, then swap in the staged
    // realm and replay its buffered host mutations.
    for (auto scope : this->live.active_scopes) {
      auto value = JsValue(this->live.ctx, JS_NewInt64(this->live.ctx, scope));
      JSValueConst arg = value.get();
      auto res = call_global(this->live.ctx, "__ura_dispose_scope", 1, &arg);
      if (res.is_exception())
        this->last_error = exception_text(this->live.ctx);
    }
    this->live.destroy();

    this->live = std::move(staged);
    staged.runtime = nullptr;
    staged.ctx = nullptr;
    this->live.bind(this->active_host(), [this] { this->reschedule_timer(); });

    this->last_error.clear();
    this->running = true;
    this->extension_paths = std::move(paths);
    this->reschedule_timer();

    staging_host.replay(*this->active_host());
    return hierro::Ok();
  }

  hierro::Status load_extension_impl(const std::string& path) {
    std::string error;
    auto status = this->load_extension_in(this->live, path, error);
    if (!status) {
      this->last_error = error.empty() ? status.error().message : std::move(error);
      return status;
    }
    if (
      std::ranges::find(this->extension_paths, path)
      == this->extension_paths.end()
    )
      this->extension_paths.push_back(path);
    return status;
  }
};

ScriptEngine::ScriptEngine() : ScriptEngine(nullptr, ScriptOptions {}, nullptr) {}

ScriptEngine::ScriptEngine(ScriptOptions options) :
  ScriptEngine(nullptr, std::move(options), nullptr) {}

ScriptEngine::ScriptEngine(
  ScriptHost* host,
  ScriptOptions options,
  wl_event_loop* event_loop
) :
  impl_(std::make_unique<Impl>(host, std::move(options), event_loop)) {}

ScriptEngine::~ScriptEngine() = default;

bool ScriptEngine::has_event_subscribers(std::string_view event) const {
  auto it = this->impl_->live.subscriptions.find(event);
  if (it != this->impl_->live.subscriptions.end() && it->second > 0)
    return true;
  auto wildcard = this->impl_->live.subscriptions.find("*");
  return wildcard != this->impl_->live.subscriptions.end()
    && wildcard->second > 0;
}

hierro::StatusOr<std::string>
ScriptEngine::eval(std::string_view code, std::chrono::milliseconds timeout) {
  return this->impl_->eval_impl(code, timeout);
}

void ScriptEngine::emit_event(std::string_view event, const glz::generic& data) {
  this->impl_->emit_event_impl(event, data);
}

hierro::StatusOr<glz::generic>
ScriptEngine::run_command(std::string_view name, const glz::generic& args) {
  return this->impl_->run_command_impl(name, args);
}

hierro::Status ScriptEngine::load_extension_file(std::string path) {
  auto normalized = normalize_path(std::filesystem::path(path));
  return this->impl_->load_extension_impl(normalized);
}

hierro::Status
ScriptEngine::discover_extensions(const std::vector<std::string>& dirs) {
  std::vector<std::string> found;
  auto roots = dirs;
  if (roots.empty())
    roots = this->impl_->options.extension_dirs;

  for (const auto& root : roots) {
    std::error_code ec;
    auto extensions_dir = std::filesystem::path(root) / "extensions";
    if (!std::filesystem::is_directory(extensions_dir, ec))
      continue;
    for (const auto& entry :
         std::filesystem::directory_iterator(extensions_dir, ec)) {
      if (entry.is_regular_file() && entry.path().extension() == ".js")
        found.push_back(normalize_path(entry.path()));
    }
  }

  for (const auto& plugin : load_declared_plugins(
         this->impl_->options.config_dir,
         this->impl_->options.packages_dir
       ))
    collect_package_extensions(plugin.target_dir, found);

  for (const auto& root : this->impl_->options.system_package_dirs) {
    std::error_code ec;
    if (!std::filesystem::is_directory(root, ec))
      continue;
    for (const auto& entry : std::filesystem::directory_iterator(root, ec)) {
      if (entry.is_directory())
        collect_package_extensions(entry.path(), found);
    }
  }

  for (auto& path : found) {
    if (
      std::ranges::find(this->impl_->extension_paths, path)
      == this->impl_->extension_paths.end()
    )
      this->impl_->extension_paths.push_back(std::move(path));
  }
  return hierro::Ok();
}

bool ScriptEngine::has_extensions() const {
  return !this->impl_->extension_paths.empty();
}

hierro::Status ScriptEngine::reload() {
  (void)this->discover_extensions({});
  return this->impl_->reload_impl();
}

void ScriptEngine::tick_timers() {
  this->impl_->run_due_timers(steady_now_ns());
}

ScriptStatus ScriptEngine::status() const {
  ScriptStatus result;
  result.running = this->impl_->running;
  result.active_extensions = this->impl_->live.active_scopes.size();
  result.memory_usage = this->impl_->compute_memory_usage();
  result.commands = this->impl_->live.command_names;
  result.last_error = this->impl_->last_error;
  return result;
}

} // namespace ura
