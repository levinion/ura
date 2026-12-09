#include "core/log.hpp"

#include <libnotify/notification.h>
#include <libnotify/notify.h>

namespace ura::log {

void notify(const std::string& summary, const std::string& body) {
  static bool initialized = notify_init("ura");
  (void)initialized;
  auto* notification =
    notify_notification_new(summary.c_str(), body.c_str(), nullptr);
  if (notification) {
    (void)notify_notification_show(notification, nullptr);
    g_object_unref(notification);
  }
}

} // namespace ura::log
