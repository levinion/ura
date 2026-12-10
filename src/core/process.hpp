#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace ura {

bool systemd_user_active();
int spawn_process_sync(const std::vector<std::string>& argv);
int spawn_detached(const std::vector<std::string>& argv);
void sync_systemd_environment(
  std::string_view wayland_display,
  std::string_view ura_socket,
  bool remove = false
);

} // namespace ura
