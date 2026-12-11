#pragma once

#include <libinput.h>
#include <chrono>
#include <string>
#include <utility>
#include "core/wlr.hpp"
#include "core/entity.hpp"
#include "core/wlr_fwd.hpp"

namespace ura {

struct CursorState {
  hierro::World* world = nullptr;
  wlr::SignalGroup signals;
  wlr_cursor* cursor = nullptr;
  wlr_xcursor_manager* cursor_mgr = nullptr;
  bool visible = true;
  bool idle_hidden = false;
  uint32_t pressed_buttons = 0;
  std::string xcursor_name = "left_ptr";
  std::chrono::steady_clock::time_point last_activity =
    std::chrono::steady_clock::now();
  wlr::Timer focus_timer;

  void init();
  void attach_device(wlr_input_device* device);
  void relative_move(wlr_pointer_motion_event* event);
  void absolute_move(wlr_pointer_motion_absolute_event* event);
  void process_button(wlr_pointer_button_event* event);
  void process_axis(wlr_pointer_axis_event* event);
  void handle_swipe_begin(wlr_pointer_swipe_begin_event* event);
  void handle_swipe_update(wlr_pointer_swipe_update_event* event);
  void handle_swipe_end(wlr_pointer_swipe_end_event* event);
  void set_xcursor(std::string name);
  void set_visible(bool flag, bool from_idle = false);
  void notify_activity();
  void destroy();
  void set_theme(std::string theme, int size);
  std::string get_theme();
  int get_size();
  std::pair<double, double> position();

  // Interactive move/resize grab, active while a pointer button is held.
  struct Interactive {
    entt::entity entity = entt::null;
    uint64_t window_id = 0;
    bool resizing = false;
    double origin_x = 0;
    double origin_y = 0;
    double start_x = 0;
    double start_y = 0;
    double start_width = 0;
    double start_height = 0;
    bool edge_left = false;
    bool edge_right = false;
    bool edge_top = false;
    bool edge_bottom = false;
  };
  Interactive grab;

  void begin_move(entt::entity entity);
  void begin_resize(entt::entity entity);


public:
  void process_motion(
    uint32_t time_msec,
    double dx,
    double dy,
    double dx_unaccel,
    double dy_unaccel
  );
};

namespace cursor {
  void attach_device(hierro::World& world, wlr_input_device* device);
  void process_motion(
    hierro::World& world,
    uint32_t time_msec,
    double dx,
    double dy,
    double dx_unaccel,
    double dy_unaccel
  );
  void set_xcursor(hierro::World& world, std::string name);
  void set_visible(hierro::World& world, bool flag, bool from_idle = false);
  void begin_move(hierro::World& world, entt::entity entity);
  void begin_resize(hierro::World& world, entt::entity entity);
  void notify_activity(hierro::World& world);
  void set_theme(hierro::World& world, std::string theme, int size);
  std::string get_theme(hierro::World& world);
  int get_size(hierro::World& world);
  std::pair<double, double> position(hierro::World& world);
} // namespace cursor

} // namespace ura
