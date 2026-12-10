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
#include "script/commands.hpp"
#include "script/js_value.hpp"
#include "script/module_loader.hpp"
#include "script/runtime.hpp"
#include "script/snapshot.hpp"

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

  std::filesystem::path default_package_dir(std::string_view suffix) {
    if (const auto* data = std::getenv("XDG_DATA_HOME"); data && *data)
      return std::filesystem::path(data) / "ura" / suffix;
    if (const auto* home = std::getenv("HOME"); home && *home)
      return std::filesystem::path(home) / ".local/share/ura" / suffix;
    return std::filesystem::path("/usr/share/ura") / suffix;
  }

} // namespace

struct ScriptEngine::Impl {
  struct Timer {
    JSValue callback = JS_UNDEFINED;
    int64_t deadline_ns = 0;
    int64_t interval_ns = 0;
    bool repeat = false;
  };

  struct SyncResult {
    std::mutex mutex;
    std::condition_variable cv;
    bool done = false;
    hierro::Status status;
  };

  explicit Impl(ScriptOptions options) : options(std::move(options)) {
    if (this->options.package_dirs.empty()) {
      this->options.package_dirs.push_back(
        default_package_dir("packages").string()
      );
    }
    this->options.package_dirs.push_back("/usr/share/ura/packages");
    this->command_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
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
  std::uint64_t next_scope = 1;
  std::vector<std::uint64_t> active_scopes;
  std::vector<std::string> extension_paths;

  std::mutex state_mutex;
  std::vector<std::string> command_names;
  std::string last_error;

  std::map<int64_t, Timer> timers;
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

  JsValue call_global(std::string_view name, int argc, JSValueConst* argv) {
    auto function = this->global_property(name);
    if (!JS_IsFunction(this->ctx, function.get()))
      return {};
    return JsValue(
      this->ctx,
      JS_Call(this->ctx, function.get(), JS_UNDEFINED, argc, argv)
    );
  }

  bool eval_module_source(
    std::string_view source,
    std::string_view filename,
    JsValue& result
  ) {
    auto compiled = JsValue(
      this->ctx,
      JS_Eval(
        this->ctx,
        source.data(),
        source.size(),
        std::string(filename).c_str(),
        JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY
      )
    );
    if (compiled.is_exception()) {
      this->append_error(exception_text(this->ctx));
      return false;
    }
    auto* module = static_cast<JSModuleDef*>(JS_VALUE_GET_PTR(compiled.get()));
    result = JsValue(this->ctx, JS_EvalFunction(this->ctx, compiled.release()));
    if (result.is_exception()) {
      this->append_error(exception_text(this->ctx));
      return false;
    }
    this->drain_jobs();
    // Module evaluation is asynchronous: JS_EvalFunction() returns the module
    // promise and a top-level throw rejects it. Without checking the promise
    // the error would be silently dropped (init.js would "load" fine).
    if (
      JS_IsPromise(result.get())
      && JS_PromiseState(this->ctx, result.get()) == JS_PROMISE_REJECTED
    ) {
      auto reason =
        JsValue(this->ctx, JS_PromiseResult(this->ctx, result.get()));
      this->append_error(value_text(this->ctx, reason.get()));
      (void)JS_PromiseMarkAsHandled(this->ctx, result.get());
      return false;
    }
    auto namespace_value =
      JsValue(this->ctx, JS_GetModuleNamespace(this->ctx, module));
    if (namespace_value.is_exception()) {
      this->append_error(exception_text(this->ctx));
      return false;
    }
    if (!namespace_value.is_undefined())
      result = std::move(namespace_value);
    return true;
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
      this->clear_timers();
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
      &Impl::normalize_module,
      &Impl::load_module,
      this
    );

    this->ctx = JS_NewContext(this->runtime);
    if (!this->ctx)
      return hierro::ResourceExhausted("failed to create QuickJS context");
    JS_SetContextOpaque(this->ctx, this);

    this->install_raw_api();
    this->install_timers();

    JsValue result;
    if (!this->eval_module_source(script::builtin_runtime_js(), "ura", result))
      return hierro::Internal("failed to initialize built-in runtime");
    this->running.store(true);
    return hierro::Ok();
  }

  void install_raw_api() {
    auto global_object = this->global();
    auto raw = JsValue(this->ctx, JS_NewObject(this->ctx));
    auto add = [&](const char* name, JSCFunction* function, int length) {
      JS_SetPropertyStr(
        this->ctx,
        raw.get(),
        name,
        JS_NewCFunction(this->ctx, function, name, length)
      );
    };
    add("snapshot", &Impl::raw_snapshot, 0);
    add("windowClose", &Impl::raw_window_close, 1);
    add("windowFocus", &Impl::raw_window_focus, 1);
    add("windowMove", &Impl::raw_window_move, 5);
    add("windowResize", &Impl::raw_window_resize, 5);
    add("windowSetOpacity", &Impl::raw_window_opacity, 4);
    add("windowSetGeometry", &Impl::raw_window_geometry, 7);
    add("windowSetZIndex", &Impl::raw_window_zindex, 2);
    add("windowSetTags", &Impl::raw_window_tags, 2);
    add("windowSetFloating", &Impl::raw_window_floating, 2);
    add("windowSetFullscreen", &Impl::raw_window_fullscreen, 2);
    add("outputSelectTags", &Impl::raw_output_tags, 2);
    add("spawn", &Impl::raw_spawn, 1);
    add("notify", &Impl::raw_notify, 2);
    add("quit", &Impl::raw_quit, 0);
    add("reload", &Impl::raw_reload, 0);
    add("log", &Impl::raw_log, 1);
    add("registerCommand", &Impl::raw_register_command, 1);
    add("unregisterCommand", &Impl::raw_unregister_command, 1);
    add("replaceKeybinds", &Impl::raw_replace_keybinds, 1);
    add("replaceRules", &Impl::raw_replace_rules, 1);
    add("subscribeEvent", &Impl::raw_subscribe_event, 1);
    add("unsubscribeEvent", &Impl::raw_unsubscribe_event, 1);
    JS_SetPropertyStr(
      this->ctx,
      global_object.get(),
      "__ura_raw",
      raw.release()
    );
  }

  void install_timers() {
    auto global_object = this->global();
    JS_SetPropertyStr(
      this->ctx,
      global_object.get(),
      "setTimeout",
      JS_NewCFunction(this->ctx, &Impl::raw_set_timeout, "setTimeout", 2)
    );
    JS_SetPropertyStr(
      this->ctx,
      global_object.get(),
      "setInterval",
      JS_NewCFunction(this->ctx, &Impl::raw_set_interval, "setInterval", 2)
    );
    JS_SetPropertyStr(
      this->ctx,
      global_object.get(),
      "clearTimeout",
      JS_NewCFunction(this->ctx, &Impl::raw_clear_timer, "clearTimeout", 1)
    );
    JS_SetPropertyStr(
      this->ctx,
      global_object.get(),
      "clearInterval",
      JS_NewCFunction(this->ctx, &Impl::raw_clear_timer, "clearInterval", 1)
    );
  }

  static Impl* self(JSContext* ctx) {
    return static_cast<Impl*>(JS_GetContextOpaque(ctx));
  }

  static uint64_t arg_u64(JSContext* ctx, JSValueConst value) {
    int64_t result = 0;
    if (JS_ToInt64(ctx, &result, value) < 0 || result < 0)
      return 0;
    return static_cast<uint64_t>(result);
  }

  static double arg_double(JSContext* ctx, JSValueConst value) {
    double result = 0;
    JS_ToFloat64(ctx, &result, value);
    return result;
  }

  static std::string arg_string(JSContext* ctx, JSValueConst value) {
    return js_string(ctx, value);
  }

  static void push_command(Impl* impl, CompositorCommand command) {
    {
      std::scoped_lock lock(impl->command_mutex);
      impl->commands.push_back(std::move(command));
    }
    if (impl->command_fd != -1) {
      uint64_t value = 1;
      (void)write(impl->command_fd, &value, sizeof(value));
    }
  }

  static JSValue
  raw_snapshot(JSContext* ctx, JSValueConst, int, JSValueConst*) {
    auto* impl = self(ctx);
    auto snapshot = impl->snapshot.load();
    if (!snapshot)
      return JS_NewString(ctx, R"({"windows":[],"outputs":[]})");

    Json root;
    root["focused_window_id"] = snapshot->focused_window_id
      ? Json(*snapshot->focused_window_id)
      : Json(nullptr);
    root["focused_output_id"] = snapshot->focused_output_id
      ? Json(*snapshot->focused_output_id)
      : Json(nullptr);

    Json::array_t windows;
    for (const auto& window : snapshot->windows) {
      Json item;
      item["id"] = window.id;
      item["app_id"] = window.app_id;
      item["title"] = window.title;
      item["output"] = window.output;
      item["x"] = window.x;
      item["y"] = window.y;
      item["width"] = window.width;
      item["height"] = window.height;
      item["focused"] = window.focused;
      item["fullscreen"] = window.fullscreen;
      item["maximized"] = window.maximized;
      item["floating"] = window.floating;
      item["mapped"] = window.mapped;
      item["opacity"] = window.opacity;
      item["z_index"] = window.z_index;
      Json::array_t tags;
      for (const auto& tag : window.tags) tags.emplace_back(tag);
      item["tags"] = Json(std::move(tags));
      windows.push_back(std::move(item));
    }
    root["windows"] = Json(std::move(windows));

    Json::array_t outputs;
    for (const auto& output : snapshot->outputs) {
      Json item;
      item["id"] = output.id;
      item["name"] = output.name;
      item["x"] = output.x;
      item["y"] = output.y;
      item["width"] = output.width;
      item["height"] = output.height;
      item["usable_x"] = output.usable_x;
      item["usable_y"] = output.usable_y;
      item["usable_width"] = output.usable_width;
      item["usable_height"] = output.usable_height;
      item["scale"] = output.scale;
      item["focused"] = output.focused;
      Json::array_t tags;
      for (const auto& tag : output.tags) tags.emplace_back(tag);
      item["tags"] = Json(std::move(tags));
      outputs.push_back(std::move(item));
    }
    root["outputs"] = Json(std::move(outputs));

    std::string text;
    if (glz::write_json(root, text))
      return JS_NewString(ctx, "{}");
    return JS_NewStringLen(ctx, text.data(), text.size());
  }

  static std::optional<double> finite_number(const Json& value) {
    if (!value.is_number())
      return std::nullopt;
    auto number = value.get<double>();
    if (!std::isfinite(number))
      return std::nullopt;
    return number;
  }

  static EasingParam easing_arg(JSContext* ctx, JSValueConst value) {
    Json parsed;
    if (JS_IsString(value)) {
      if (glz::read_json(parsed, js_string(ctx, value)))
        return std::monostate {};
    } else {
      auto json =
        JsValue(ctx, JS_JSONStringify(ctx, value, JS_UNDEFINED, JS_UNDEFINED));
      if (json.is_exception())
        return std::monostate {};
      if (glz::read_json(parsed, js_string(ctx, json.get())))
        return std::monostate {};
    }
    if (!parsed.is_array())
      return std::monostate {};
    // `Json::as<double>()` aborts (glaze type_mismatch) on null/strings, so
    // every element is validated before it is used. Invalid easing values fall
    // back to a linear animation instead of taking the compositor down.
    auto values = parsed.get<Json::array_t>();
    if (values.size() == 4) {
      std::array<float, 4> bezier {};
      for (std::size_t i = 0; i < 4; ++i) {
        auto number = finite_number(values[i]);
        if (!number)
          return std::monostate {};
        bezier[i] = static_cast<float>(*number);
      }
      return bezier;
    }
    std::vector<float> samples;
    samples.reserve(values.size());
    for (auto& item : values) {
      auto number = finite_number(item);
      if (!number)
        return std::monostate {};
      samples.push_back(static_cast<float>(*number));
    }
    if (samples.empty())
      return std::monostate {};
    return samples;
  }

  static std::optional<Rect<int>> rect_arg(const Json& value) {
    auto* object = value.get_if<Json::object_t>();
    if (!object)
      return std::nullopt;
    auto number = [&](std::string_view key) -> std::optional<int> {
      auto it = object->find(key);
      if (it == object->end())
        return std::nullopt;
      auto number = finite_number(it->second);
      if (!number)
        return std::nullopt;
      return static_cast<int>(std::lround(*number));
    };
    auto x = number("x");
    auto y = number("y");
    auto width = number("width");
    auto height = number("height");
    if (!x || !y || !width || !height)
      return std::nullopt;
    return Rect<int> { *x, *y, *width, *height };
  }

  template<typename T>
  static void
  animation_fields_arg(JSContext* ctx, JSValueConst value, T& command) {
    Json parsed;
    if (!JS_IsString(value) || glz::read_json(parsed, js_string(ctx, value)))
      return;
    auto* object = parsed.get_if<Json::object_t>();
    if (!object)
      return;
    auto member = [&](std::string_view key) -> const Json* {
      auto it = object->find(key);
      return it == object->end() ? nullptr : &it->second;
    };
    if (auto* from = member("from"))
      command.from = rect_arg(*from);
    if (auto* from_opacity = member("from_opacity"))
      command.from_opacity = finite_number(*from_opacity);
    if (auto* opacity = member("opacity"))
      command.opacity = finite_number(*opacity);
    if (auto* rotation = member("rotation"))
      command.rotation = finite_number(*rotation);
  }

  static JSValue
  raw_window_close(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    if (argc < 1)
      return JS_UNDEFINED;
    push_command(self(ctx), WindowClose { arg_u64(ctx, argv[0]) });
    return JS_UNDEFINED;
  }

  static JSValue
  raw_window_focus(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    if (argc < 1)
      return JS_UNDEFINED;
    push_command(self(ctx), WindowFocus { arg_u64(ctx, argv[0]) });
    return JS_UNDEFINED;
  }

  static JSValue
  raw_window_move(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    if (argc < 5)
      return JS_UNDEFINED;
    WindowMove command;
    command.id = arg_u64(ctx, argv[0]);
    command.x = static_cast<int>(arg_double(ctx, argv[1]));
    command.y = static_cast<int>(arg_double(ctx, argv[2]));
    command.duration = arg_double(ctx, argv[3]);
    command.easing = easing_arg(ctx, argv[4]);
    if (argc >= 6)
      animation_fields_arg(ctx, argv[5], command);
    push_command(self(ctx), std::move(command));
    return JS_UNDEFINED;
  }

  static JSValue raw_window_resize(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 5)
      return JS_UNDEFINED;
    WindowResize command;
    command.id = arg_u64(ctx, argv[0]);
    command.width = static_cast<int>(arg_double(ctx, argv[1]));
    command.height = static_cast<int>(arg_double(ctx, argv[2]));
    command.duration = arg_double(ctx, argv[3]);
    command.easing = easing_arg(ctx, argv[4]);
    if (argc >= 6)
      animation_fields_arg(ctx, argv[5], command);
    push_command(self(ctx), std::move(command));
    return JS_UNDEFINED;
  }

  static JSValue raw_window_opacity(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 4)
      return JS_UNDEFINED;
    WindowSetOpacity command;
    command.id = arg_u64(ctx, argv[0]);
    command.opacity = arg_double(ctx, argv[1]);
    command.duration = arg_double(ctx, argv[2]);
    command.easing = easing_arg(ctx, argv[3]);
    push_command(self(ctx), std::move(command));
    return JS_UNDEFINED;
  }

  static JSValue raw_window_geometry(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 7)
      return JS_UNDEFINED;
    WindowSetGeometry command;
    command.id = arg_u64(ctx, argv[0]);
    command.x = static_cast<int>(arg_double(ctx, argv[1]));
    command.y = static_cast<int>(arg_double(ctx, argv[2]));
    command.width = static_cast<int>(arg_double(ctx, argv[3]));
    command.height = static_cast<int>(arg_double(ctx, argv[4]));
    command.duration = arg_double(ctx, argv[5]);
    command.easing = easing_arg(ctx, argv[6]);
    if (argc >= 8)
      animation_fields_arg(ctx, argv[7], command);
    push_command(self(ctx), std::move(command));
    return JS_UNDEFINED;
  }

  static JSValue raw_window_zindex(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 2)
      return JS_UNDEFINED;
    WindowSetZIndex command;
    command.id = arg_u64(ctx, argv[0]);
    command.z_index = static_cast<int>(arg_double(ctx, argv[1]));
    push_command(self(ctx), std::move(command));
    return JS_UNDEFINED;
  }

  static JSValue raw_reload(JSContext* ctx, JSValueConst, int, JSValueConst*) {
    push_command(self(ctx), CompositorReload {});
    return JS_UNDEFINED;
  }

  static JSValue
  raw_window_tags(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    if (argc < 2)
      return JS_UNDEFINED;
    WindowSetTags command;
    command.id = arg_u64(ctx, argv[0]);
    auto json =
      JsValue(ctx, JS_JSONStringify(ctx, argv[1], JS_UNDEFINED, JS_UNDEFINED));
    Json value;
    if (
      !json.is_exception() && !glz::read_json(value, js_string(ctx, json.get()))
    ) {
      if (value.is_array()) {
        for (auto& item : value.get<Json::array_t>()) {
          if (item.is_string())
            command.tags.push_back(item.get<std::string>());
        }
      }
    }
    push_command(self(ctx), std::move(command));
    return JS_UNDEFINED;
  }

  static JSValue raw_window_floating(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 2)
      return JS_UNDEFINED;
    WindowSetFloating command;
    command.id = arg_u64(ctx, argv[0]);
    command.floating = JS_ToBool(ctx, argv[1]) > 0;
    push_command(self(ctx), command);
    return JS_UNDEFINED;
  }

  static JSValue raw_window_fullscreen(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 2)
      return JS_UNDEFINED;
    WindowSetFullscreen command;
    command.id = arg_u64(ctx, argv[0]);
    command.fullscreen = JS_ToBool(ctx, argv[1]) > 0;
    push_command(self(ctx), command);
    return JS_UNDEFINED;
  }

  static JSValue
  raw_output_tags(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    if (argc < 2)
      return JS_UNDEFINED;
    OutputSelectTags command;
    command.id = arg_u64(ctx, argv[0]);
    auto json =
      JsValue(ctx, JS_JSONStringify(ctx, argv[1], JS_UNDEFINED, JS_UNDEFINED));
    Json value;
    if (
      !json.is_exception() && !glz::read_json(value, js_string(ctx, json.get()))
    ) {
      if (value.is_array()) {
        for (auto& item : value.get<Json::array_t>()) {
          if (item.is_string())
            command.tags.push_back(item.get<std::string>());
        }
      }
    }
    push_command(self(ctx), std::move(command));
    return JS_UNDEFINED;
  }

  static JSValue
  raw_spawn(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    if (argc < 1)
      return JS_UNDEFINED;
    auto json =
      JsValue(ctx, JS_JSONStringify(ctx, argv[0], JS_UNDEFINED, JS_UNDEFINED));
    Json value;
    SpawnProcess command;
    if (
      !json.is_exception() && !glz::read_json(value, js_string(ctx, json.get()))
    ) {
      if (value.is_array()) {
        for (auto& item : value.get<Json::array_t>()) {
          if (item.is_string())
            command.argv.push_back(item.get<std::string>());
        }
      }
    }
    push_command(self(ctx), std::move(command));
    return JS_UNDEFINED;
  }

  static JSValue
  raw_notify(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    if (argc < 2)
      return JS_UNDEFINED;
    Notify command;
    command.summary = arg_string(ctx, argv[0]);
    command.body = arg_string(ctx, argv[1]);
    push_command(self(ctx), std::move(command));
    return JS_UNDEFINED;
  }

  static JSValue raw_quit(JSContext* ctx, JSValueConst, int, JSValueConst*) {
    push_command(self(ctx), CompositorQuit {});
    return JS_UNDEFINED;
  }

  static JSValue
  raw_log(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    std::string text;
    for (int i = 0; i < argc; ++i) {
      if (i)
        text.push_back(' ');
      text += arg_string(ctx, argv[i]);
    }
    std::println(stderr, "[ura-script] {}", text);
    return JS_UNDEFINED;
  }

  static JSValue raw_register_command(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 1)
      return JS_UNDEFINED;
    auto name = arg_string(ctx, argv[0]);
    if (name.starts_with("__ura_"))
      return JS_UNDEFINED;
    auto* impl = self(ctx);
    std::scoped_lock lock(impl->state_mutex);
    if (
      std::find(impl->command_names.begin(), impl->command_names.end(), name)
      == impl->command_names.end()
    )
      impl->command_names.push_back(std::move(name));
    return JS_UNDEFINED;
  }

  static JSValue raw_unregister_command(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 1)
      return JS_UNDEFINED;
    auto name = arg_string(ctx, argv[0]);
    auto* impl = self(ctx);
    std::scoped_lock lock(impl->state_mutex);
    std::erase(impl->command_names, name);
    return JS_UNDEFINED;
  }

  static JSValue raw_replace_keybinds(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 1)
      return JS_UNDEFINED;
    auto text = arg_string(ctx, argv[0]);
    Json value;
    RegisterKeybindTable table;
    if (!glz::read_json(value, text) && value.is_array()) {
      for (auto& item : value.get<Json::array_t>()) {
        if (!item.is_object())
          continue;
        auto* object = item.get_if<Json::object_t>();
        if (!object)
          continue;
        KeybindSpec spec;
        if (
          auto it = object->find("mods");
          it != object->end() && it->second.is_string()
        )
          spec.mods = it->second.get<std::string>();
        if (
          auto it = object->find("key");
          it != object->end() && it->second.is_string()
        )
          spec.key = it->second.get<std::string>();
        if (
          auto it = object->find("command");
          it != object->end() && it->second.is_string()
        )
          spec.command = it->second.get<std::string>();
        table.keybinds.push_back(std::move(spec));
      }
    }
    push_command(self(ctx), std::move(table));
    return JS_UNDEFINED;
  }

  static JSValue raw_replace_rules(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 1)
      return JS_UNDEFINED;
    auto text = arg_string(ctx, argv[0]);
    Json value;
    RegisterRuleTable table;
    if (!glz::read_json(value, text) && value.is_array()) {
      for (auto& item : value.get<Json::array_t>()) {
        if (!item.is_object())
          continue;
        auto* object = item.get_if<Json::object_t>();
        if (!object)
          continue;
        WindowRuleSpec spec;
        auto string_field = [&](std::string_view key) -> std::string {
          auto it = object->find(key);
          return it != object->end() && it->second.is_string()
            ? it->second.get<std::string>()
            : std::string {};
        };
        spec.app_id = string_field("app_id");
        spec.title = string_field("title");
        spec.output = string_field("output");
        if (
          auto it = object->find("tags");
          it != object->end() && it->second.is_array()
        ) {
          for (auto& tag : it->second.get<Json::array_t>())
            if (tag.is_string())
              spec.tags.push_back(tag.get<std::string>());
        }
        if (
          auto it = object->find("floating");
          it != object->end() && it->second.is_boolean()
        )
          spec.floating = it->second.get<bool>();
        if (
          auto it = object->find("fullscreen");
          it != object->end() && it->second.is_boolean()
        )
          spec.fullscreen = it->second.get<bool>();
        table.rules.push_back(std::move(spec));
      }
    }
    push_command(self(ctx), std::move(table));
    return JS_UNDEFINED;
  }

  static JSValue raw_subscribe_event(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 1)
      return JS_UNDEFINED;
    auto* impl = self(ctx);
    auto event = arg_string(ctx, argv[0]);
    std::scoped_lock lock(impl->subscription_mutex);
    impl->subscriptions[event]++;
    return JS_UNDEFINED;
  }

  static JSValue raw_unsubscribe_event(
    JSContext* ctx,
    JSValueConst,
    int argc,
    JSValueConst* argv
  ) {
    if (argc < 1)
      return JS_UNDEFINED;
    auto* impl = self(ctx);
    auto event = arg_string(ctx, argv[0]);
    std::scoped_lock lock(impl->subscription_mutex);
    auto it = impl->subscriptions.find(event);
    if (it == impl->subscriptions.end())
      return JS_UNDEFINED;
    if (--it->second <= 0)
      impl->subscriptions.erase(it);
    return JS_UNDEFINED;
  }

  void clear_timers() {
    for (auto& [_, timer] : this->timers)
      JS_FreeValue(this->ctx, timer.callback);
    this->timers.clear();
  }

  static JSValue
  raw_set_timeout(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    return add_timer(ctx, argc, argv, false);
  }

  static JSValue
  raw_set_interval(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    return add_timer(ctx, argc, argv, true);
  }

  static JSValue
  add_timer(JSContext* ctx, int argc, JSValueConst* argv, bool repeat) {
    if (argc < 2 || !JS_IsFunction(ctx, argv[0]))
      return JS_UNDEFINED;
    auto* impl = self(ctx);
    auto id = impl->next_timer_id++;
    auto interval =
      std::max<int64_t>(0, static_cast<int64_t>(arg_double(ctx, argv[1])));
    Timer timer;
    timer.callback = JS_DupValue(ctx, argv[0]);
    timer.deadline_ns = now_ns() + interval * 1000000LL;
    timer.interval_ns = interval * 1000000LL;
    timer.repeat = repeat;
    impl->timers.emplace(id, timer);
    return JS_NewInt64(ctx, id);
  }

  static JSValue
  raw_clear_timer(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    if (argc < 1)
      return JS_UNDEFINED;
    int64_t id = 0;
    if (JS_ToInt64(ctx, &id, argv[0]) < 0)
      return JS_UNDEFINED;
    auto* impl = self(ctx);
    auto it = impl->timers.find(id);
    if (it != impl->timers.end()) {
      JS_FreeValue(ctx, it->second.callback);
      impl->timers.erase(it);
    }
    return JS_UNDEFINED;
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

  int64_t next_timer_deadline() const {
    int64_t result = 0;
    for (const auto& [_, timer] : this->timers) {
      if (result == 0 || timer.deadline_ns < result)
        result = timer.deadline_ns;
    }
    return result;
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
            auto deadline = this->next_timer_deadline();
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
    this->clear_timers();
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

  // Compile every extension and resolve its imports in a throwaway realm.
  // JS_EVAL_FLAG_COMPILE_ONLY and JS_ResolveModule have no side effects, so a
  // broken edit is rejected before the live realm and its keybindings are
  // touched. Package resolution reads plugins.json from disk on each call, so
  // newly declared plugins are visible even if the live realm predates them.
  hierro::Status validate_extensions(const std::vector<std::string>& paths) {
    if (paths.empty()) {
      auto message =
        std::string("no configuration found; run 'ura init' to create one");
      this->append_error(message);
      return hierro::NotFound(std::move(message));
    }

    JSRuntime* runtime = JS_NewRuntime();
    if (!runtime)
      return hierro::ResourceExhausted(
        "failed to create reload validation runtime"
      );
    JS_SetMemoryLimit(runtime, 64 * 1024 * 1024);
    JS_SetMaxStackSize(runtime, 1024 * 1024);
    JS_SetModuleLoaderFunc(
      runtime,
      &Impl::normalize_module,
      &Impl::load_module,
      this
    );
    JSContext* ctx = JS_NewContext(runtime);
    if (!ctx) {
      JS_FreeRuntime(runtime);
      return hierro::ResourceExhausted(
        "failed to create reload validation context"
      );
    }

    hierro::Status status = hierro::Ok();
    for (const auto& path : paths) {
      std::string source;
      if (!read_file(path, source)) {
        status = hierro::IoError("cannot read extension: " + path);
        break;
      }
      auto compiled = JS_Eval(
        ctx,
        source.data(),
        source.size(),
        path.c_str(),
        JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY
      );
      if (JS_IsException(compiled)) {
        status = hierro::Internal(
          "failed to load extension: " + path + ": " + exception_text(ctx)
        );
        break;
      }
      if (JS_ResolveModule(ctx, compiled) < 0) {
        // Failed unresolved modules are freed by JS_ResolveModule itself, so
        // the compiled value must not be released again.
        status = hierro::Internal(
          "failed to load extension: " + path + ": " + exception_text(ctx)
        );
        break;
      }
      JS_FreeValue(ctx, compiled);
    }

    JS_FreeContext(ctx);
    JS_FreeRuntime(runtime);
    if (!status)
      this->append_error(status.error().message);
    return status;
  }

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

    // Refuse a reload that cannot fully load. The live realm, its scopes,
    // keybindings, and commands stay as they are.
    if (auto status = this->validate_extensions(paths); !status)
      return status;

    for (auto scope : this->active_scopes) this->dispose_scope(scope);

    {
      std::scoped_lock lock(this->mutex);
      this->extension_paths = paths;
    }

    // QuickJS caches modules per runtime. Recreate the realm so reloads
    // observe edits to init.js and its local imports.
    this->shutdown_context();
    if (auto status = this->initialize(); !status)
      return status;

    hierro::Status last = hierro::Ok();
    for (const auto& path : paths) {
      hierro::Status status = hierro::Ok();
      this->create_extension(path, status);
      if (!status) {
        last = status;
        this->append_error(status.error().message);
      }
    }
    return last;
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

  static char* normalize_module(
    JSContext* ctx,
    const char* base_name,
    const char* module_name,
    void* opaque
  ) {
    auto* impl = static_cast<Impl*>(opaque);
    std::string name = module_name ? module_name : "";
    if (name == "ura")
      return js_strdup(ctx, name.c_str());

    std::string resolved;
    if (!name.empty() && (name[0] == '.' || name[0] == '/')) {
      std::filesystem::path base = base_name ? base_name : "";
      std::filesystem::path path = name[0] == '/'
        ? std::filesystem::path(name)
        : (base.has_parent_path() ? base.parent_path()
                                  : std::filesystem::path("."))
          / name;
      if (path.extension().empty())
        path += ".js";
      resolved = normalize_path(path);
    } else {
      resolved = resolve_package(
        name,
        impl->options.config_dir,
        impl->options.packages_dir,
        impl->options.package_dirs
      );
      if (resolved.empty()) {
        std::error_code ec;
        auto path = std::filesystem::path(name);
        if (path.extension().empty())
          path += ".js";
        if (std::filesystem::exists(path, ec))
          resolved = normalize_path(path);
      }
    }
    if (resolved.empty())
      return js_strdup(ctx, name.c_str());
    return js_strdup(ctx, resolved.c_str());
  }

  static JSModuleDef*
  load_module(JSContext* ctx, const char* module_name, void* opaque) {
    auto* impl = static_cast<Impl*>(opaque);
    std::string name = module_name ? module_name : "";
    std::string source;
    std::string filename = name;
    if (name == "ura") {
      source = std::string(script::builtin_runtime_js());
      filename = "ura";
    } else if (!read_file(name, source)) {
      JS_ThrowReferenceError(ctx, "could not load module '%s'", name.c_str());
      return nullptr;
    }
    (void)impl;
    auto value = JS_Eval(
      ctx,
      source.data(),
      source.size(),
      filename.c_str(),
      JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY
    );
    if (JS_IsException(value))
      return nullptr;
    auto* module = static_cast<JSModuleDef*>(JS_VALUE_GET_PTR(value));
    JS_FreeValue(ctx, value);
    return module;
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
