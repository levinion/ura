#include "lua/api.hpp"

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <fcntl.h>
#include <fstream>
#include <pwd.h>
#include <regex>
#include <sstream>
#include <optional>
#include <string>
#include <unordered_set>
#include <unistd.h>
#include <sys/prctl.h>
#include <vector>

#include "core/entity.hpp"
#include "core/log.hpp"
#include "lua/lua.hpp"
#include "core/app.hpp"
#include "util/flexible.hpp"
#include "util/string.hpp"

namespace ura::api::core {

std::string expand(std::string path) {
  return expanduser(expandvars(path));
}

void prepend_package_path(std::string path) {
  auto package =
    lua_state().lua->state.get<std::optional<sol::table>>("package");
  if (!package)
    return;
  auto package_path = package.value().get<std::optional<std::string>>("path");
  if (!package_path)
    return;
  auto paths = util::split(package_path.value(), ';');
  auto set = std::unordered_set(paths.begin(), paths.end());
  if (set.contains(path))
    return;
  paths.insert(paths.begin(), path);
  std::string result = util::join(paths, ";");
  package.value().set("path", result);
}

void append_package_path(std::string path) {
  auto package =
    lua_state().lua->state.get<std::optional<sol::table>>("package");
  if (!package)
    return;
  auto package_path = package.value().get<std::optional<std::string>>("path");
  if (!package_path)
    return;
  auto paths = util::split(package_path.value(), ';');
  auto set = std::unordered_set(paths.begin(), paths.end());
  if (set.contains(path))
    return;
  paths.push_back(path);
  std::string result = util::join(paths, ";");
  package.value().set("path", result);
}

std::string to_json(flexible::object obj) {
  return ura::util::stringify_json(flexible::to_json(obj));
}

void notify(std::string summary, std::string body) {
  log::notify(summary, body);
}

flexible::object get_userdata(uint64_t id) {
  auto value = entity_userdata(application_world(), id);
  std::string text;
  if (glz::write_json(value, text))
    return {};
  ura::util::json parsed;
  if (!ura::util::parse_json(text, parsed))
    return {};
  return flexible::from(parsed);
}

void set_env(std::string name, std::string value) {
  setenv(name.data(), value.data(), true);
}

std::string expanduser(std::string path) {
  if (!path.starts_with("~"))
    return path;
  std::string userhome;
  auto i = path.find('/', 1);
  if (i == std::string::npos) {
    i = path.size();
  }
  if (i == 1) {
    auto home = getenv("HOME");
    if (home) {
      userhome = home;
    } else {
      auto pwent = getpwuid(getuid());
      if (!pwent)
        return path;
      userhome = pwent->pw_dir;
    }
  } else {
    auto username = path.substr(1, i - 1);
    auto pwent = getpwnam(username.data());
    if (!pwent)
      return path;
    userhome = pwent->pw_dir;
  }
  // rstrip '/'
  while (!userhome.empty() && userhome.back() == '/') {
    userhome.pop_back();
  }
  path = userhome + path.substr(i);
  return path.empty() ? "/" : path;
}

void terminate() {
  runtime_state().terminate();
}

sol::optional<int> set_timeout(flexible::function f, double timeout) {
  if (timeout <= 0) {
    f();
    return {};
  }
  std::chrono::duration<double, std::milli> duration(timeout);
  return runtime_state().dispatcher->set_timeout(
    [=]() { f(); },
    std::chrono::round<std::chrono::nanoseconds>(duration)
  );
}

std::string expandvars(std::string path) {
  std::regex re(
    "\\$([a-zA-Z_][a-zA-Z0-9_]*)|\\$\\{([a-zA-Z_][a-zA-Z0-9_]*)\\}"
  );
  std::string result = "";
  std::smatch match;
  auto search_start = path.cbegin();

  while (std::regex_search(search_start, path.cend(), match, re)) {
    result += match.prefix().str();
    auto var_name = match[1].matched ? match[1].str() : match[2].str();
    auto var_value = getenv(var_name.c_str());
    if (var_value) {
      result += var_value;
    }
    search_start = match.suffix().first;
  }
  result += std::string(search_start, path.cend());
  return result;
}

void spawn(std::string cmd) {
  pid_t pid = fork();

  if (pid < 0)
    return;

  if (pid == 0) {
    // try redirecting stdout and stderr to /dev/null to avoid log pollution
    int dev_null = open("/dev/null", O_WRONLY);
    if (dev_null != -1) {
      dup2(dev_null, STDOUT_FILENO);
      dup2(dev_null, STDERR_FILENO);
      close(dev_null);
    }
    prctl(PR_SET_PDEATHSIG, SIGTERM);
    if (getppid() == 1)
      exit(1);
    execl("/bin/sh", "sh", "-c", cmd.c_str(), (char*)nullptr);
  }
}

void clear_interval(int fd) {
  runtime_state().dispatcher->clear_timer(fd);
}

sol::optional<int> set_interval(flexible::function f, double interval) {
  if (interval <= 0) {
    f();
    return {};
  }
  std::chrono::duration<double, std::milli> duration(interval);
  return runtime_state().dispatcher->set_interval(
    [=]() { f(); },
    std::chrono::round<std::chrono::nanoseconds>(duration)
  );
}

void clear_timeout(int fd) {
  runtime_state().dispatcher->clear_timer(fd);
}

flexible::object parse_json(std::string str) {
  return flexible::from_str(str);
}

long time_since_epoch() {
  return std::chrono::steady_clock::now().time_since_epoch().count();
}

void unset_env(std::string name) {
  unsetenv(name.data());
}

void set_userdata(uint64_t id, flexible::object obj) {
  auto value = flexible::to_json(obj);
  std::string text;
  if (glz::write_json(value, text))
    return;
  glz::generic json;
  if (glz::read_json(json, text))
    return;
  set_entity_userdata(application_world(), id, std::move(json));
}

} // namespace ura::api::core

namespace ura::api::lua {

// redirect print result to buffer
void print(sol::variadic_args args) {
  auto& state = lua_state().lua->state;
  if (args.size() == 0) {
    lua_state().lua->lua_stdout += '\n';
    return;
  }
  std::string r;
  for (std::size_t i = 0; i < args.size() - 1; i++) {
    r += state["tostring"](args[i]).get<std::string>() + ' ';
  }
  r += state["tostring"](args[args.size() - 1]).get<std::string>();
  r.push_back('\n');
  lua_state().lua->lua_stdout += r;
}

} // namespace ura::api::lua
