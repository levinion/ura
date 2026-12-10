#include "script/engine.hpp"
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <print>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <sys/eventfd.h>
#include <thread>
#include <unistd.h>
#include <unordered_map>
#include <utility>
#include <vector>
#include <glaze/json/generic.hpp>
#include <quickjs.h>
#include "script/bindings.hpp"
#include "script/commands.hpp"
#include "script/engine_modules.hpp"
#include "script/js_value.hpp"
#include "script/module_loader.hpp"
#include "script/runtime.hpp"
#include "script/snapshot.hpp"
#include "util/paths.hpp"

namespace ura {

namespace {

  using Clock = std::chrono::steady_clock;
  using Json = glz::generic;

  int64_t now_ns() {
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

} // namespace

struct ScriptEngine::Impl {
  struct SyncResult {
    std::mutex mutex;
    std::condition_variable cv;
    bool done = false;
    hierro::Status status;
  };

  // A fully isolated realm used to stage a reload. Its bridge queues
  // commands, timers, subscriptions, and env writes locally so a failed
  // load can be discarded without touching the live realm.
  struct Stage {
    JSRuntime* runtime = nullptr;
    JSContext* ctx = nullptr;
    script::RawBridge bridge;
    std::vector<CompositorCommand> commands;
    int command_fd = -1;
    std::map<int64_t, script::Timer> timers;
    int64_t next_timer_id = 1;
    std::map<std::string, int, std::less<>> subscriptions;
    std::vector<std::string> command_names;
    std::unordered_map<std::string, std::optional<std::string>> env_overlay;
    std::vector<std::uint64_t> active_scopes;
    std::uint64_t next_scope = 1;
    std::string error;
  };

  explicit Impl(ScriptOptions options) : options(std::move(options)) {
    if (this->options.package_dirs.empty()) {
      this->options.package_dirs.push_back(util::packages_dir());
    }
    this->options.package_dirs.push_back("/usr/share/ura/packages");
    this->command_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    this->module_host.options = &this->options;
    this->raw_bridge.command_mutex = &this->command_mutex;
    this->raw_bridge.commands = &this->commands;
    this->raw_bridge.command_fd = &this->command_fd;
    this->raw_bridge.state_mutex = &this->state_mutex;
    this->raw_bridge.command_names = &this->command_names;
    this->raw_bridge.snapshot = &this->snapshot;
    this->raw_bridge.subscription_mutex = &this->subscription_mutex;
    this->raw_bridge.subscriptions = &this->subscriptions;
    this->raw_bridge.timers = &this->timers;
    this->raw_bridge.next_timer_id = &this->next_timer_id;
    this->raw_bridge.env_overlay = &this->env_overlay;
    this->thread = std::jthread([this] { this->run(); });
    std::unique_lock lock(this->mutex);
    this->init_cv.wait(lock, [&] { return this->initialized; });
  }

  ~Impl() {
    this->cancel_requested.store(true);
    {
      std::scoped_lock lock(this->mutex);
      this->stopping = true;
    }
    this->cv.notify_all();
    this->thread.join();
    this->shutdown_context();
    if (this->command_fd != -1)
      close(this->command_fd);
  }

  ScriptOptions options;
  std::jthread thread;
  std::mutex mutex;
  std::condition_variable cv;
  std::condition_variable idle_cv;
  std::condition_variable init_cv;
  bool initialized = false;
  std::deque<std::function<void()>> queue;
  bool stopping = false;
  bool busy = false;
  std::atomic<bool> cancel_requested { false };
  std::atomic<int64_t> deadline_ns { 0 };
  std::atomic<std::size_t> memory_usage { 0 };
  std::atomic<bool> running { false };
  std::atomic<std::size_t> active_extensions { 0 };

  int command_fd = -1;
  std::mutex command_mutex;
  std::vector<CompositorCommand> commands;

  std::atomic<std::shared_ptr<const WorldSnapshot>> snapshot;

  JSRuntime* runtime = nullptr;
  JSContext* ctx = nullptr;
  script::RawBridge raw_bridge;
  script::ModuleHost module_host;
  std::unordered_map<std::string, std::optional<std::string>> env_overlay;
  std::uint64_t next_scope = 1;
  std::vector<std::uint64_t> active_scopes;
  std::vector<std::string> extension_paths;

  std::mutex state_mutex;
  std::vector<std::string> command_names;
  std::string last_error;

  std::map<int64_t, script::Timer> timers;
  std::int64_t next_timer_id = 1;
  mutable std::mutex subscription_mutex;
  std::map<std::string, int, std::less<>> subscriptions;

  void enqueue(std::function<void()> task) {
    {
      std::scoped_lock lock(this->mutex);
      this->queue.push_back(std::move(task));
    }
    this->cv.notify_one();
  }

  bool run_sync(const std::function<hierro::Status()>& task) {
    auto result = std::make_shared<SyncResult>();
    this->enqueue([this, result, task] {
      auto status = task();
      {
        std::scoped_lock lock(result->mutex);
        result->status = std::move(status);
        result->done = true;
      }
      result->cv.notify_one();
    });
    std::unique_lock lock(result->mutex);
    result->cv.wait(lock, [&] { return result->done; });
    return result->status.has_value();
  }

  hierro::Status run_sync_status(const std::function<hierro::Status()>& task) {
    auto result = std::make_shared<SyncResult>();
    this->enqueue([this, result, task] {
      auto status = task();
      {
        std::scoped_lock lock(result->mutex);
        result->status = std::move(status);
        result->done = true;
      }
      result->cv.notify_one();
    });
    std::unique_lock lock(result->mutex);
    result->cv.wait(lock, [&] { return result->done; });
    return result->status;
  }

  int interrupt_handler() {
    if (this->cancel_requested.load())
      return 1;
    auto deadline = this->deadline_ns.load();
    if (deadline != 0 && now_ns() >= deadline)
      return 1;
    return 0;
  }

  static int interrupt_callback(JSContext*, void* opaque) {
    return static_cast<Impl*>(opaque)->interrupt_handler();
  }

  void set_deadline(std::chrono::milliseconds timeout) {
    this->cancel_requested.store(false);
    this->deadline_ns.store(now_ns() + timeout.count() * 1000000LL);
  }

  void clear_deadline() {
    this->deadline_ns.store(0);
    this->cancel_requested.store(false);
  }

  void append_error(std::string message) {
    std::scoped_lock lock(this->state_mutex);
    this->last_error = std::move(message);
  }

  void refresh_memory() {
    if (!this->runtime)
      return;
    JSMemoryUsage usage {};
    JS_ComputeMemoryUsage(this->runtime, &usage);
    this->memory_usage.store(static_cast<std::size_t>(usage.malloc_size));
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

  // An async default export reports failures through its returned promise,
  // not a synchronous exception. Callers drain jobs first so microtask
  // continuations settle, then ask here whether the promise rejected.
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

  // Evaluate a module in an arbitrary realm. Errors are reported through
  // `error` instead of last_error so staged reloads can discard them without
  // touching the live realm's state.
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
    if (runtime) {
      JSContext* job_ctx = nullptr;
      while (JS_ExecutePendingJob(runtime, &job_ctx) > 0) {}
    }
    // Module evaluation is asynchronous: JS_EvalFunction() returns the module
    // promise and a top-level throw rejects it. Without checking the promise
    // the error would be silently dropped (init.js would "load" fine).
    if (
      JS_IsPromise(result.get())
      && JS_PromiseState(ctx, result.get()) == JS_PROMISE_REJECTED
    ) {
      auto reason =
        JsValue(ctx, JS_PromiseResult(ctx, result.get()));
      error = value_text(ctx, reason.get());
      (void)JS_PromiseMarkAsHandled(ctx, result.get());
      return false;
    }
    auto namespace_value =
      JsValue(ctx, JS_GetModuleNamespace(ctx, module));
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
    if (!this->runtime)
      return;
    JSContext* job_ctx = nullptr;
    while (JS_ExecutePendingJob(this->runtime, &job_ctx) > 0) {}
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
    this->active_extensions.store(0);
    this->next_scope = 1;
    this->next_timer_id = 1;
    {
      std::scoped_lock lock(this->state_mutex);
      this->command_names.clear();
      this->last_error.clear();
    }
    if (this->ctx) {
      JS_FreeContext(this->ctx);
      this->ctx = nullptr;
    }
    if (this->runtime) {
      JS_FreeRuntime(this->runtime);
      this->runtime = nullptr;
    }
    this->running.store(false);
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
    this->running.store(true);
    return hierro::Ok();
  }

  void run_due_timers() {
    auto now = now_ns();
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
        it->second.deadline_ns = now_ns() + interval;
      } else {
        JS_FreeValue(this->ctx, it->second.callback);
        this->timers.erase(it);
      }
      this->set_deadline(this->options.event_timeout);
      auto result = JsValue(
        this->ctx,
        JS_Call(this->ctx, callback, JS_UNDEFINED, 0, nullptr)
      );
      this->clear_deadline();
      JS_FreeValue(this->ctx, callback);
      if (result.is_exception())
        this->append_error(exception_text(this->ctx));
      this->refresh_memory();
    }
  }

  void run() {
    auto status = this->initialize();
    if (!status) {
      this->append_error(status.error().message);
      this->running.store(false);
    }
    this->refresh_memory();
    {
      std::scoped_lock lock(this->mutex);
      this->initialized = true;
    }
    this->init_cv.notify_all();
    while (true) {
      std::function<void()> task;
      {
        std::unique_lock lock(this->mutex);
        if (this->stopping && this->queue.empty())
          break;
        if (this->queue.empty()) {
          if (this->timers.empty()) {
            this->cv.wait(lock, [&] {
              return this->stopping || !this->queue.empty();
            });
          } else {
            auto deadline = script::next_timer_deadline(this->timers);
            auto wait = deadline == 0
              ? std::chrono::milliseconds(10)
              : std::chrono::milliseconds(
                  std::max<int64_t>(0, (deadline - now_ns()) / 1000000)
                );
            this->cv.wait_for(lock, wait);
          }
        }
        if (!this->queue.empty()) {
          task = std::move(this->queue.front());
          this->queue.pop_front();
          this->busy = true;
        }
      }
      if (task) {
        task();
        {
          std::scoped_lock lock(this->mutex);
          this->busy = false;
        }
        this->idle_cv.notify_all();
      }
      this->run_due_timers();
      this->refresh_memory();
    }
    script::clear_timers(this->ctx, this->timers);
  }

  void emit_event_impl(const std::string& event, const Json& data) {
    std::string json;
    if (glz::write_json(data, json))
      json = "null";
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
  }

  hierro::StatusOr<std::string>
  run_command_impl(const std::string& name, const Json& args) {
    {
      std::scoped_lock lock(this->state_mutex);
      this->last_error.clear();
    }
    std::string json;
    if (glz::write_json(args, json))
      json = "null";
    auto name_value =
      JsValue(this->ctx, JS_NewStringLen(this->ctx, name.data(), name.size()));
    auto args_value =
      JsValue(this->ctx, JS_NewStringLen(this->ctx, json.data(), json.size()));
    JSValueConst values[] = { name_value.get(), args_value.get() };
    auto result = this->call_global("__ura_run_command", 2, values);
    if (result.is_exception())
      return std::unexpected(hierro::Internal(exception_text(this->ctx)));
    return js_string(this->ctx, result.get());
  }

  hierro::StatusOr<std::string>
  eval_impl(const std::string& code, std::chrono::milliseconds timeout) {
    if (!this->ctx)
      return hierro::NotInitialized("script worker is not initialized");

    // Snippets may allocate a lot before they succeed or fail. Reclaim the
    // garbage (and the deadline) on every exit path so a single failing eval
    // cannot pin the runtime at its memory limit.
    struct Cleanup {
      Impl* self;
      ~Cleanup() {
        self->clear_deadline();
        if (self->runtime)
          JS_RunGC(self->runtime);
        self->refresh_memory();
      }
    } cleanup { this };

    {
      std::scoped_lock lock(this->state_mutex);
      this->last_error.clear();
    }
    this->set_deadline(timeout);
    auto began = now_ns();
    auto filename = std::string("<eval>");
    JsValue result;
    bool module = looks_like_module(code);
    if (module) {
      this->set_global("__ura_eval_result", JS_UNDEFINED);
      if (!this->eval_module_source(code, filename, result)) {
        auto cancelled = this->cancel_requested.load();
        auto elapsed = now_ns() - began;
        std::string message;
        if (cancelled || elapsed >= timeout.count() * 1000000LL) {
          message = "script interrupted";
        } else {
          std::scoped_lock lock(this->state_mutex);
          message = this->last_error.empty() ? "script evaluation failed"
                                             : this->last_error;
        }
        return std::unexpected(hierro::Internal(message));
      }
      auto explicit_result = this->global_property("__ura_eval_result");
      if (!explicit_result.is_undefined()) {
        result = std::move(explicit_result);
        // Do not retain the previous result (and anything it references) in
        // the global object.
        this->set_global("__ura_eval_result", JS_UNDEFINED);
      }
    } else {
      // Evaluate in a lexical block: top-level `let`/`const` bindings would
      // otherwise leak into the global lexical environment, breaking the next
      // eval with "redeclaration of ..." and keeping their values alive.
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
    auto elapsed = now_ns() - began;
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

  std::string last_error_text() {
    std::scoped_lock lock(this->state_mutex);
    return this->last_error;
  }

  void create_extension(const std::string& path, hierro::Status& status) {
    if (!this->ctx) {
      status = hierro::NotInitialized("script worker is not initialized");
      return;
    }
    JsValue module;
    if (!this->eval_module_file(path, module)) {
      std::string message = "failed to load extension: " + path;
      // Keep the module error (message + stack): a broken init.js should say
      // what failed and where.
      if (auto detail = this->last_error_text(); !detail.empty())
        message += ": " + detail;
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
    this->active_extensions.store(this->active_scopes.size());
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
    stage.bridge.command_mutex = &this->command_mutex;
    stage.bridge.commands = &stage.commands;
    stage.bridge.command_fd = &stage.command_fd;
    stage.bridge.state_mutex = &this->state_mutex;
    stage.bridge.command_names = &stage.command_names;
    stage.bridge.snapshot = &this->snapshot;
    stage.bridge.subscription_mutex = &this->subscription_mutex;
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
    stage.commands.clear();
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

  void create_extension_in(Stage& stage, const std::string& path, hierro::Status& status) {
    if (!stage.ctx) {
      status = hierro::NotInitialized("script worker is not initialized");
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

  // Atomic reload: load every extension (including executing init.js) in a
  // staging realm first. Only a fully successful load disposes the live
  // scopes, swaps the staged realm in, and forwards its queued commands.
  // Any compile, resolution, or runtime failure discards the staging realm
  // and leaves the live realm, its keybindings, and its commands untouched.
  hierro::Status reload_impl() {
    std::vector<std::string> paths;
    {
      std::scoped_lock lock(this->mutex);
      paths = this->extension_paths;
    }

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

    Stage stage;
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
    {
      std::scoped_lock lock(this->state_mutex);
      this->command_names = std::move(stage.command_names);
      this->last_error.clear();
    }
    this->active_extensions.store(this->active_scopes.size());
    this->running.store(true);
    this->refresh_memory();

    {
      std::scoped_lock lock(this->mutex);
      this->extension_paths = paths;
    }

    // Forward everything the staged realm queued (keybind/rule tables,
    // spawns, geometry) to the compositor in one wakeup.
    if (!stage.commands.empty()) {
      {
        std::scoped_lock lock(this->command_mutex);
        for (auto& command : stage.commands)
          this->commands.push_back(std::move(command));
      }
      if (this->command_fd != -1) {
        uint64_t value = 1;
        (void)write(this->command_fd, &value, sizeof(value));
      }
    }
    this->destroy_stage(stage);
    return hierro::Ok();
  }

  hierro::Status load_extension_impl(const std::string& path) {
    hierro::Status status = hierro::Ok();
    this->create_extension(path, status);
    if (status) {
      std::scoped_lock lock(this->mutex);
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

ScriptEngine::ScriptEngine() : ScriptEngine(ScriptOptions {}) {}

ScriptEngine::ScriptEngine(ScriptOptions options) :
  impl_(std::make_unique<Impl>(std::move(options))) {}

ScriptEngine::~ScriptEngine() = default;

void ScriptEngine::update_snapshot(
  std::shared_ptr<const WorldSnapshot> snapshot
) {
  this->impl_->snapshot.store(std::move(snapshot));
}

bool ScriptEngine::has_event_subscribers(std::string_view event) const {
  std::scoped_lock lock(this->impl_->subscription_mutex);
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
  this->impl_->enqueue([impl = this->impl_.get(),
                        code = std::move(code),
                        callback = std::move(callback),
                        timeout] {
    auto result = impl->eval_impl(code, timeout);
    if (!result && !result.error().message.empty())
      impl->append_error(result.error().message);
    if (callback)
      callback(std::move(result));
  });
}

void ScriptEngine::emit_event(std::string event, glz::generic data) {
  this->impl_->enqueue([impl = this->impl_.get(),
                        event = std::move(event),
                        data = std::move(data)] {
    impl->emit_event_impl(event, data);
  });
}

void ScriptEngine::run_command_async(
  std::string name,
  glz::generic args,
  EvalCallback callback
) {
  this->impl_->enqueue([impl = this->impl_.get(),
                        name = std::move(name),
                        args = std::move(args),
                        callback = std::move(callback)] {
    auto result = impl->run_command_impl(name, args);
    if (!result)
      impl->append_error(result.error().message);
    if (callback)
      callback(std::move(result));
  });
}

hierro::Status ScriptEngine::load_extension_file(std::string path) {
  auto normalized = normalize_path(std::filesystem::path(path));
  return this->impl_->run_sync_status([impl = this->impl_.get(), normalized] {
    return impl->load_extension_impl(normalized);
  });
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

  // Declared plugins contribute auto-loaded extensions. Only the plugins
  // listed in plugins.json are scanned: sibling subdirectories of the same
  // repository stay private until they are declared.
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

  {
    std::scoped_lock lock(this->impl_->mutex);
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
  }
  return hierro::Ok();
}

bool ScriptEngine::has_extensions() const {
  std::scoped_lock lock(this->impl_->mutex);
  return !this->impl_->extension_paths.empty();
}

hierro::Status ScriptEngine::reload() {
  (void)this->discover_extensions({});
  return this->impl_->run_sync_status([impl = this->impl_.get()] {
    return impl->reload_impl();
  });
}

void ScriptEngine::reload_async(std::function<void(hierro::Status)> callback) {
  this->impl_->enqueue([impl = this->impl_.get(),
                        callback = std::move(callback)] {
    auto status = impl->reload_impl();
    if (callback)
      callback(std::move(status));
  });
}

void ScriptEngine::cancel_current() {
  this->impl_->cancel_requested.store(true);
}

bool ScriptEngine::wait_until_idle(std::chrono::milliseconds timeout) {
  std::unique_lock lock(this->impl_->mutex);
  return this->impl_->idle_cv.wait_for(lock, timeout, [&] {
    return this->impl_->queue.empty() && !this->impl_->busy;
  });
}

int ScriptEngine::command_event_fd() const {
  return this->impl_->command_fd;
}

std::vector<CompositorCommand> ScriptEngine::drain_commands() {
  if (this->impl_->command_fd != -1) {
    uint64_t value = 0;
    while (read(this->impl_->command_fd, &value, sizeof(value)) > 0) {}
  }
  std::vector<CompositorCommand> result;
  {
    std::scoped_lock lock(this->impl_->command_mutex);
    result.swap(this->impl_->commands);
  }
  return result;
}

ScriptStatus ScriptEngine::status() const {
  ScriptStatus result;
  result.running = this->impl_->running.load();
  result.active_extensions = this->impl_->active_extensions.load();
  result.memory_usage = this->impl_->memory_usage.load();
  {
    std::scoped_lock lock(this->impl_->state_mutex);
    result.commands = this->impl_->command_names;
    result.last_error = this->impl_->last_error;
  }
  return result;
}

} // namespace ura
