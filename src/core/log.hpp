#pragma once

#include <string>
#include <string_view>
#include <utility>

#include <hierro/core/log.hpp>

#include <libnotify/notification.h>
#include <libnotify/notify.h>

namespace ura::log {

inline void notify(const std::string& summary, const std::string& body) {
  static bool initialized = notify_init("ura");
  (void)initialized;
  auto* notification =
    notify_notification_new(summary.c_str(), body.c_str(), nullptr);
  if (notification) {
    (void)notify_notification_show(notification, nullptr);
    g_object_unref(notification);
  }
}

template<typename... Args>
void error(std::string_view fmt, Args&&... args) {
  hierro::log::error("ura", fmt, std::forward<Args>(args)...);
}

template<typename... Args>
void warn(std::string_view fmt, Args&&... args) {
  hierro::log::warn("ura", fmt, std::forward<Args>(args)...);
}

template<typename... Args>
void debug(std::string_view fmt, Args&&... args) {
  hierro::log::debug("ura", fmt, std::forward<Args>(args)...);
}

template<typename... Args>
void info(std::string_view fmt, Args&&... args) {
  hierro::log::info("ura", fmt, std::forward<Args>(args)...);
}

template<typename... Args>
void trace(std::string_view fmt, Args&&... args) {
  hierro::log::trace("ura", fmt, std::forward<Args>(args)...);
}

template<typename... Args>
void critical(std::string_view fmt, Args&&... args) {
  hierro::log::error("ura", fmt, std::forward<Args>(args)...);
}

} // namespace ura::log
