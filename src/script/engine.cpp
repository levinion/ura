#include "script/engine.hpp"
#include <algorithm>
#include <atomic>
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
    auto pos = source.find("import ");
    if (pos != std::string_view::npos)
      return true;
    return source.find("export ") != std::string_view::npos;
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
    void set_keyboard_config(const KeyboardConfig& config) override {
      this->defer([config](ScriptHost& h) { h.set_keyboard_config(config); });
    }
    void set_pointer_config(const PointerConfig& config) override {
      this->defer([config](ScriptHost& h) { h.set_pointer_config(config); });
    }
    void set_touchpad_config(const TouchpadConfig& config) override {
      this->defer([config](ScriptHost& h) { h.set_touchpad_config(config); });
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
  // A fully isolated realm used to stage a reload. Its StagingHost queues
  // mutations, timers, subscriptions, and env writes locally so a failed
  // load can be discarded without touching the live realm.
  struct Stage {
    explicit Stage(ScriptHost* target) : host(target) {}

    JSRuntime* runtime = nullptr;
    JSContext* ctx = nullptr;
    StagingHost host;
    script::RawBridge bridge;
    std::map<int64_t, script::Timer> timers;
    int64_t next_timer_id = 1;
    std::map<std::string, int, std::less<>> subscriptions;
    std::vector<std::string> command_names;
    std::unordered_map<std::string, std::optional<std::string>> env_overlay;
    std::vector<std::uint64_t> active_scopes;
    std::uint64_t next_scope = 1;
    std::string error;
  };

  // Re-entrant watchdog scope: nested JS invocations (for example, a host
  // mutation synchronously emitting an event back into JS) preserve and never
  // loosen an outer deadline.
  struct DeadlineGuard {
    Impl* self = nullptr;
    int64_t prev_deadline = 0;

    DeadlineGuard(Impl* s, std::chrono::milliseconds timeout) : self(s) {
      this->prev_deadline = this->self->deadline_ns.load();
      if (this->prev_deadline == 0)
        this->self->cancel_requested.store(false);
      int64_t next = steady_now_ns() + timeout.count() * 1000000LL;
      if (this->prev_deadline != 0 && this->prev_deadline < next)
        next = this->prev_deadline;
      this->self->deadline_ns.store(next);
    }

    ~DeadlineGuard() {
      this->self->deadline_ns.store(this->prev_deadline);
      if (this->prev_deadline == 0)
        this->self->cancel_requested.store(false);
    }
  };

  Impl(ScriptHost* host, ScriptOptions options, wl_event_loop* event_loop) :
    options(std::move(options)),
    host(host),
    event_loop(event_loop) {
    if (this->options.package_dirs.empty())
      this->options.package_dirs.push_back(util::packages_dir());
    this->options.package_dirs.push_back("/usr/share/ura/packages");

    this->module_host.options = &this->options;
    this->raw_bridge.host = this->active_host();
    this->raw_bridge.command_names = &this->command_names;
    this->raw_bridge.subscriptions = &this->subscriptions;
    this->raw_bridge.timers = &this->timers;
    this->raw_bridge.next_timer_id = &this->next_timer_id;
    this->raw_bridge.env_overlay = &this->env_overlay;
    this->raw_bridge.on_timers_changed = [this] { this->reschedule_timer(); };

    auto status = this->initialize();
    if (!status) {
      this->append_error(status.error().message);
      this->running = false;
    }
    this->attach_timer_source();
    this->refresh_memory();
  }

  ~Impl() {
    this->cancel_requested.store(true);
    this->detach_timer_source();
    this->shutdown_context();
  }

  ScriptOptions options;
  ScriptHost default_host;
  ScriptHost* host = nullptr;
  wl_event_loop* event_loop = nullptr;
  wl_event_source* timer_source = nullptr;

  std::atomic<bool> cancel_requested { false };
  std::atomic<int64_t> deadline_ns { 0 };
  std::size_t memory_usage = 0;
  bool running = false;
  std::size_t active_extensions = 0;

  JSRuntime* runtime = nullptr;
  JSContext* ctx = nullptr;
  script::RawBridge raw_bridge;
  script::ModuleHost module_host;
  std::unordered_map<std::string, std::optional<std::string>> env_overlay;
  std::uint64_t next_scope = 1;
  std::vector<std::uint64_t> active_scopes;
  std::vector<std::string> extension_paths;

  std::vector<std::string> command_names;
  std::string last_error;

  std::map<int64_t, script::Timer> timers;
  std::int64_t next_timer_id = 1;
  std::map<std::string, int, std::less<>> subscriptions;

  ScriptHost* active_host() {
    return this->host ? this->host : &this->default_host;
  }

  void set_host(ScriptHost* next_host) {
    this->host = next_host;
    this->raw_bridge.host = this->active_host();
  }

  void set_event_loop(wl_event_loop* loop) {
    this->event_loop = loop;
    this->attach_timer_source();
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
    auto deadline = script::next_timer_deadline(this->timers);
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

  int interrupt_handler() {
    if (this->cancel_requested.load())
      return 1;
    auto deadline = this->deadline_ns.load();
    if (deadline != 0 && steady_now_ns() >= deadline)
      return 1;
    return 0;
  }

  static int interrupt_callback(JSContext*, void* opaque) {
    return static_cast<Impl*>(opaque)->interrupt_handler();
  }

  void append_error(std::string message) {
    this->last_error = std::move(message);
  }

  void refresh_memory() {
    if (!this->runtime)
      return;
    JSMemoryUsage usage {};
    JS_ComputeMemoryUsage(this->runtime, &usage);
    this->memory_usage = static_cast<std::size_t>(usage.malloc_size);
  }

  JsValue global() {
    return JsValue(this->ctx, JS_GetGlobalObject(this->ctx));
  }

  JsValue global_property(std::string_view name) {
    auto global_object = this->global();
    return JsValue(
      this->ctx,
      JS_GetPropertyStr(
        this->ctx,
        global_object.get(),
        std::string(name).c_str()
      )
    );
  }

  bool set_global(std::string_view name, JSValue value) {
    auto global_object = this->global();
    return JS_SetPropertyStr(
             this->ctx,
             global_object.get(),
             std::string(name).c_str(),
             value
           )
      >= 0;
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

  static void drain_jobs_in(JSRuntime* runtime) {
    if (!runtime)
      return;
    JSContext* job_ctx = nullptr;
    while (JS_ExecutePendingJob(runtime, &job_ctx) > 0) {}
  }

  JsValue call_global(std::string_view name, int argc, JSValueConst* argv) {
    auto function = this->global_property(name);
    if (!JS_IsFunction(this->ctx, function.get()))
      return {};
    return JsValue(
      this->ctx,
      JS_Call(this->ctx, function.get(), JS_UNDEFINED, argc, argv)
    );
  }

  bool eval_module_source_in(
    JSContext* ctx,
    JSRuntime* runtime,
    std::string_view source,
    std::string_view filename,
    JsValue& result,
    std::string& error
  ) {
    auto compiled = JsValue(
      ctx,
      JS_Eval(
        ctx,
        source.data(),
        source.size(),
        std::string(filename).c_str(),
        JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY
      )
    );
    if (compiled.is_exception()) {
      error = exception_text(ctx);
      return false;
    }
    auto* module = static_cast<JSModuleDef*>(JS_VALUE_GET_PTR(compiled.get()));
    result = JsValue(ctx, JS_EvalFunction(ctx, compiled.release()));
    if (result.is_exception()) {
      error = exception_text(ctx);
      return false;
    }
    drain_jobs_in(runtime);
    if (
      JS_IsPromise(result.get())
      && JS_PromiseState(ctx, result.get()) == JS_PROMISE_REJECTED
    ) {
      auto reason = JsValue(ctx, JS_PromiseResult(ctx, result.get()));
      error = value_text(ctx, reason.get());
      (void)JS_PromiseMarkAsHandled(ctx, result.get());
      return false;
    }
    auto namespace_value = JsValue(ctx, JS_GetModuleNamespace(ctx, module));
    if (namespace_value.is_exception()) {
      error = exception_text(ctx);
      return false;
    }
    if (!namespace_value.is_undefined())
      result = std::move(namespace_value);
    return true;
  }

  bool eval_module_source(
    std::string_view source,
    std::string_view filename,
    JsValue& result
  ) {
    std::string error;
    if (
      !this->eval_module_source_in(
        this->ctx, this->runtime, source, filename, result, error
      )
    ) {
      this->append_error(std::move(error));
      return false;
    }
    return true;
  }

  JsValue call_global_in(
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

  void drain_jobs() {
    drain_jobs_in(this->runtime);
  }

  bool eval_module_file(const std::string& path, JsValue& result) {
    std::string source;
    if (!read_file(path, source)) {
      this->append_error("cannot read extension: " + path);
      return false;
    }
    return this->eval_module_source(source, path, result);
  }

  void shutdown_context() {
    if (this->ctx)
      script::clear_timers(this->ctx, this->timers);
    this->subscriptions.clear();
    this->active_scopes.clear();
    this->active_extensions = 0;
    this->next_scope = 1;
    this->next_timer_id = 1;
    this->command_names.clear();
    this->last_error.clear();
    if (this->ctx) {
      JS_FreeContext(this->ctx);
      this->ctx = nullptr;
    }
    if (this->runtime) {
      JS_FreeRuntime(this->runtime);
      this->runtime = nullptr;
    }
    this->running = false;
  }

  hierro::Status initialize() {
    this->runtime = JS_NewRuntime();
    if (!this->runtime)
      return hierro::ResourceExhausted("failed to create QuickJS runtime");
    JS_SetMemoryLimit(this->runtime, 64 * 1024 * 1024);
    JS_SetMaxStackSize(this->runtime, 1024 * 1024);
    JS_SetInterruptHandler(this->runtime, &Impl::interrupt_callback, this);
    JS_SetModuleLoaderFunc(
      this->runtime,
      &script::normalize_module,
      &script::load_module,
      &this->module_host
    );

    this->ctx = JS_NewContext(this->runtime);
    if (!this->ctx)
      return hierro::ResourceExhausted("failed to create QuickJS context");
    JS_SetContextOpaque(this->ctx, &this->raw_bridge);

    script::install_raw_api(this->ctx);
    script::install_timers(this->ctx);

    JsValue result;
    if (!this->eval_module_source(script::builtin_runtime_js(), "ura", result))
      return hierro::Internal("failed to initialize built-in runtime");
    this->running = true;
    return hierro::Ok();
  }

  void run_due_timers(int64_t now) {
    if (!this->ctx)
      return;
    std::vector<int64_t> due;
    for (const auto& [id, timer] : this->timers) {
      if (timer.deadline_ns <= now)
        due.push_back(id);
    }
    for (auto id : due) {
      auto it = this->timers.find(id);
      if (it == this->timers.end())
        continue;
      auto callback = JS_DupValue(this->ctx, it->second.callback);
      auto repeat = it->second.repeat;
      auto interval = it->second.interval_ns;
      if (repeat) {
        it->second.deadline_ns = now + interval;
      } else {
        JS_FreeValue(this->ctx, it->second.callback);
        this->timers.erase(it);
      }
      {
        DeadlineGuard guard(this, this->options.event_timeout);
        auto result = JsValue(
          this->ctx,
          JS_Call(this->ctx, callback, JS_UNDEFINED, 0, nullptr)
        );
        if (result.is_exception())
          this->append_error(exception_text(this->ctx));
        this->drain_jobs();
      }
      JS_FreeValue(this->ctx, callback);
      this->refresh_memory();
    }
    this->reschedule_timer();
  }

  void emit_event_impl(const std::string& event, const Json& data) {
    if (!this->ctx)
      return;
    std::string json;
    if (glz::write_json(data, json))
      json = "null";
    DeadlineGuard guard(this, this->options.event_timeout);
    auto event_value = JsValue(
      this->ctx,
      JS_NewStringLen(this->ctx, event.data(), event.size())
    );
    auto data_value =
      JsValue(this->ctx, JS_NewStringLen(this->ctx, json.data(), json.size()));
    JSValueConst args[] = { event_value.get(), data_value.get() };
    auto result = this->call_global("__ura_dispatch_event", 2, args);
    if (result.is_exception())
      this->append_error(exception_text(this->ctx));
    this->drain_jobs();
    this->refresh_memory();
  }

  hierro::StatusOr<std::string>
  run_command_impl(const std::string& name, const Json& args) {
    if (!this->ctx)
      return hierro::NotInitialized("script engine is not initialized");
    this->last_error.clear();
    std::string json;
    if (glz::write_json(args, json))
      json = "null";
    DeadlineGuard guard(this, this->options.eval_timeout);
    auto name_value =
      JsValue(this->ctx, JS_NewStringLen(this->ctx, name.data(), name.size()));
    auto args_value =
      JsValue(this->ctx, JS_NewStringLen(this->ctx, json.data(), json.size()));
    JSValueConst values[] = { name_value.get(), args_value.get() };
    auto result = this->call_global("__ura_run_command", 2, values);
    if (result.is_exception())
      return std::unexpected(hierro::Internal(exception_text(this->ctx)));
    this->drain_jobs();
    this->refresh_memory();
    return js_string(this->ctx, result.get());
  }

  hierro::StatusOr<std::string>
  eval_impl(const std::string& code, std::chrono::milliseconds timeout) {
    if (!this->ctx)
      return hierro::NotInitialized("script engine is not initialized");

    struct Cleanup {
      Impl* self;
      ~Cleanup() {
        if (self->runtime)
          JS_RunGC(self->runtime);
        self->refresh_memory();
      }
    } cleanup { this };

    this->last_error.clear();
    DeadlineGuard guard(this, timeout);
    auto began = steady_now_ns();
    auto filename = std::string("<eval>");
    JsValue result;
    bool module = looks_like_module(code);
    if (module) {
      this->set_global("__ura_eval_result", JS_UNDEFINED);
      if (!this->eval_module_source(code, filename, result)) {
        auto cancelled = this->cancel_requested.load();
        auto elapsed = steady_now_ns() - began;
        std::string message;
        if (cancelled || elapsed >= timeout.count() * 1000000LL) {
          message = "script interrupted";
        } else {
          message = this->last_error.empty() ? "script evaluation failed"
                                             : this->last_error;
        }
        return std::unexpected(hierro::Internal(message));
      }
      auto explicit_result = this->global_property("__ura_eval_result");
      if (!explicit_result.is_undefined()) {
        result = std::move(explicit_result);
        this->set_global("__ura_eval_result", JS_UNDEFINED);
      }
    } else {
      std::string wrapped;
      wrapped.reserve(code.size() + 4);
      wrapped += "{\n";
      wrapped += code;
      wrapped += "\n}";
      result = JsValue(
        this->ctx,
        JS_Eval(
          this->ctx,
          wrapped.data(),
          wrapped.size(),
          filename.c_str(),
          0
        )
      );
    }
    auto cancelled = this->cancel_requested.load();
    auto elapsed = steady_now_ns() - began;
    if (result.is_exception()) {
      if (cancelled || elapsed >= timeout.count() * 1000000LL) {
        this->append_error("script interrupted");
        return std::unexpected(hierro::Internal("script interrupted"));
      }
      auto message = exception_text(this->ctx);
      this->append_error(message);
      return std::unexpected(hierro::Internal(message));
    }
    this->drain_jobs();
    if (result.is_undefined())
      return std::string {};
    return js_string(this->ctx, result.get());
  }

  void create_extension(const std::string& path, hierro::Status& status) {
    if (!this->ctx) {
      status = hierro::NotInitialized("script engine is not initialized");
      return;
    }
    JsValue module;
    if (!this->eval_module_file(path, module)) {
      std::string message = "failed to load extension: " + path;
      if (!this->last_error.empty())
        message += ": " + this->last_error;
      status = hierro::Internal(std::move(message));
      return;
    }
    auto default_export =
      JsValue(this->ctx, JS_GetPropertyStr(this->ctx, module.get(), "default"));
    if (default_export.is_exception()) {
      status = hierro::Internal(exception_text(this->ctx));
      return;
    }
    if (!JS_IsFunction(this->ctx, default_export.get())) {
      status = hierro::Ok();
      return;
    }

    auto scope_id = this->next_scope++;
    auto scope_value = JsValue(this->ctx, JS_NewInt64(this->ctx, scope_id));
    JSValueConst scope_arg = scope_value.get();
    auto api = this->call_global("__ura_create_api", 1, &scope_arg);
    if (api.is_exception()) {
      status = hierro::Internal(exception_text(this->ctx));
      return;
    }
    JSValueConst api_arg = api.get();
    auto result = JsValue(
      this->ctx,
      JS_Call(this->ctx, default_export.get(), JS_UNDEFINED, 1, &api_arg)
    );
    if (result.is_exception()) {
      status = hierro::Internal(exception_text(this->ctx));
      return;
    }
    this->drain_jobs();
    std::string reason;
    if (promise_rejected_reason(this->ctx, result.get(), reason)) {
      this->append_error(reason);
      status = hierro::Internal(
        "failed to load extension: " + path + ": " + reason
      );
      return;
    }
    this->active_scopes.push_back(scope_id);
    this->active_extensions = this->active_scopes.size();
    this->refresh_memory();
    status = hierro::Ok();
  }

  void dispose_scope(std::uint64_t scope_id) {
    auto value = JsValue(this->ctx, JS_NewInt64(this->ctx, scope_id));
    JSValueConst args[] = { value.get() };
    auto result = this->call_global("__ura_dispose_scope", 1, args);
    if (result.is_exception())
      this->append_error(exception_text(this->ctx));
  }

  void bind_stage(Stage& stage) {
    stage.bridge.host = &stage.host;
    stage.bridge.command_names = &stage.command_names;
    stage.bridge.subscriptions = &stage.subscriptions;
    stage.bridge.timers = &stage.timers;
    stage.bridge.next_timer_id = &stage.next_timer_id;
    stage.bridge.env_overlay = &stage.env_overlay;
  }

  void destroy_stage(Stage& stage) {
    if (stage.ctx)
      script::clear_timers(stage.ctx, stage.timers);
    stage.timers.clear();
    if (stage.ctx) {
      JS_FreeContext(stage.ctx);
      stage.ctx = nullptr;
    }
    if (stage.runtime) {
      JS_FreeRuntime(stage.runtime);
      stage.runtime = nullptr;
    }
  }

  hierro::Status initialize_stage(Stage& stage) {
    stage.runtime = JS_NewRuntime();
    if (!stage.runtime)
      return hierro::ResourceExhausted("failed to create QuickJS runtime");
    JS_SetMemoryLimit(stage.runtime, 64 * 1024 * 1024);
    JS_SetMaxStackSize(stage.runtime, 1024 * 1024);
    JS_SetInterruptHandler(stage.runtime, &Impl::interrupt_callback, this);
    JS_SetModuleLoaderFunc(
      stage.runtime,
      &script::normalize_module,
      &script::load_module,
      &this->module_host
    );

    stage.ctx = JS_NewContext(stage.runtime);
    if (!stage.ctx)
      return hierro::ResourceExhausted("failed to create QuickJS context");
    JS_SetContextOpaque(stage.ctx, &stage.bridge);

    script::install_raw_api(stage.ctx);
    script::install_timers(stage.ctx);

    JsValue result;
    if (
      !this->eval_module_source_in(
        stage.ctx,
        stage.runtime,
        script::builtin_runtime_js(),
        "ura",
        result,
        stage.error
      )
    )
      return hierro::Internal("failed to initialize built-in runtime");
    return hierro::Ok();
  }

  void
  create_extension_in(Stage& stage, const std::string& path, hierro::Status& status) {
    if (!stage.ctx) {
      status = hierro::NotInitialized("script engine is not initialized");
      return;
    }
    std::string source;
    JsValue module;
    if (!read_file(path, source)) {
      status = hierro::Internal(
        "failed to load extension: " + path + ": cannot read extension: " + path
      );
      return;
    }
    if (
      !this->eval_module_source_in(
        stage.ctx, stage.runtime, source, path, module, stage.error
      )
    ) {
      std::string message = "failed to load extension: " + path;
      if (!stage.error.empty())
        message += ": " + stage.error;
      status = hierro::Internal(std::move(message));
      return;
    }
    auto default_export = JsValue(
      stage.ctx,
      JS_GetPropertyStr(stage.ctx, module.get(), "default")
    );
    if (default_export.is_exception()) {
      status = hierro::Internal(exception_text(stage.ctx));
      return;
    }
    if (!JS_IsFunction(stage.ctx, default_export.get())) {
      status = hierro::Ok();
      return;
    }

    auto scope_id = stage.next_scope++;
    auto scope_value = JsValue(stage.ctx, JS_NewInt64(stage.ctx, scope_id));
    JSValueConst scope_arg = scope_value.get();
    auto api = this->call_global_in(stage.ctx, "__ura_create_api", 1, &scope_arg);
    if (api.is_exception()) {
      status = hierro::Internal(exception_text(stage.ctx));
      return;
    }
    JSValueConst api_arg = api.get();
    auto result = JsValue(
      stage.ctx,
      JS_Call(stage.ctx, default_export.get(), JS_UNDEFINED, 1, &api_arg)
    );
    if (result.is_exception()) {
      stage.error = exception_text(stage.ctx);
      std::string message = "failed to load extension: " + path;
      if (!stage.error.empty())
        message += ": " + stage.error;
      status = hierro::Internal(std::move(message));
      return;
    }
    drain_jobs_in(stage.runtime);
    std::string reason;
    if (promise_rejected_reason(stage.ctx, result.get(), reason)) {
      stage.error = reason;
      status = hierro::Internal(
        "failed to load extension: " + path + ": " + reason
      );
      return;
    }
    stage.active_scopes.push_back(scope_id);
    status = hierro::Ok();
  }

  // Atomic reload: load every extension (including init.js) in a staging
  // realm first. Only a fully successful load disposes the live scopes,
  // swaps the staged realm in, and replays its buffered host mutations.
  hierro::Status reload_impl() {
    std::vector<std::string> paths = this->extension_paths;
    std::erase_if(paths, [](const std::string& path) {
      std::error_code ec;
      return !std::filesystem::is_regular_file(path, ec);
    });

    if (paths.empty()) {
      auto message =
        std::string("no configuration found; run 'ura init' to create one");
      this->append_error(message);
      return hierro::NotFound(std::move(message));
    }

    Stage stage(this->active_host());
    this->bind_stage(stage);
    if (auto status = this->initialize_stage(stage); !status) {
      this->destroy_stage(stage);
      this->append_error(status.error().message);
      return status;
    }

    for (const auto& path : paths) {
      hierro::Status status = hierro::Ok();
      this->create_extension_in(stage, path, status);
      if (!status) {
        this->destroy_stage(stage);
        this->append_error(status.error().message);
        return status;
      }
    }

    // Success: dispose the old scopes in the old realm, then swap.
    auto old_scopes = this->active_scopes;
    for (auto scope : old_scopes) this->dispose_scope(scope);
    this->shutdown_context();

    this->runtime = stage.runtime;
    stage.runtime = nullptr;
    this->ctx = stage.ctx;
    stage.ctx = nullptr;
    JS_SetContextOpaque(this->ctx, &this->raw_bridge);

    this->timers = std::move(stage.timers);
    this->subscriptions = std::move(stage.subscriptions);
    this->env_overlay = std::move(stage.env_overlay);
    this->active_scopes = std::move(stage.active_scopes);
    this->next_scope = stage.next_scope;
    this->next_timer_id = stage.next_timer_id;
    this->command_names = std::move(stage.command_names);
    this->last_error.clear();
    this->active_extensions = this->active_scopes.size();
    this->running = true;
    this->extension_paths = std::move(paths);
    this->refresh_memory();
    this->reschedule_timer();

    // Replay every mutation recorded during staging onto the live host.
    stage.host.replay(*this->active_host());
    this->destroy_stage(stage);
    return hierro::Ok();
  }

  hierro::Status load_extension_impl(const std::string& path) {
    hierro::Status status = hierro::Ok();
    this->create_extension(path, status);
    if (status) {
      if (
        std::find(
          this->extension_paths.begin(),
          this->extension_paths.end(),
          path
        )
        == this->extension_paths.end()
      )
        this->extension_paths.push_back(path);
    }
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

void ScriptEngine::set_host(ScriptHost* host) {
  this->impl_->set_host(host);
}

void ScriptEngine::set_event_loop(wl_event_loop* event_loop) {
  this->impl_->set_event_loop(event_loop);
}

bool ScriptEngine::has_event_subscribers(std::string_view event) const {
  auto it = this->impl_->subscriptions.find(event);
  if (it != this->impl_->subscriptions.end() && it->second > 0)
    return true;
  auto wildcard = this->impl_->subscriptions.find("*");
  return wildcard != this->impl_->subscriptions.end() && wildcard->second > 0;
}

void ScriptEngine::eval_async(
  std::string code,
  EvalCallback callback,
  std::chrono::milliseconds timeout
) {
  auto result = this->impl_->eval_impl(code, timeout);
  if (!result && !result.error().message.empty())
    this->impl_->append_error(result.error().message);
  if (callback)
    callback(std::move(result));
}

void ScriptEngine::emit_event(std::string event, glz::generic data) {
  this->impl_->emit_event_impl(event, data);
}

void ScriptEngine::run_command_async(
  std::string name,
  glz::generic args,
  EvalCallback callback
) {
  auto result = this->impl_->run_command_impl(name, args);
  if (!result)
    this->impl_->append_error(result.error().message);
  if (callback)
    callback(std::move(result));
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
      std::find(
        this->impl_->extension_paths.begin(),
        this->impl_->extension_paths.end(),
        path
      )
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

void ScriptEngine::reload_async(std::function<void(hierro::Status)> callback) {
  auto status = this->impl_->reload_impl();
  if (callback)
    callback(std::move(status));
}

void ScriptEngine::tick_timers() {
  this->impl_->run_due_timers(steady_now_ns());
}

void ScriptEngine::tick_timers(int64_t now_ns) {
  this->impl_->run_due_timers(now_ns);
}

void ScriptEngine::cancel_current() {
  this->impl_->cancel_requested.store(true);
}

bool ScriptEngine::wait_until_idle(std::chrono::milliseconds) {
  this->impl_->drain_jobs();
  this->impl_->run_due_timers(steady_now_ns());
  return true;
}

ScriptStatus ScriptEngine::status() const {
  ScriptStatus result;
  result.running = this->impl_->running;
  result.active_extensions = this->impl_->active_extensions;
  result.memory_usage = this->impl_->memory_usage;
  result.commands = this->impl_->command_names;
  result.last_error = this->impl_->last_error;
  return result;
}

} // namespace ura
