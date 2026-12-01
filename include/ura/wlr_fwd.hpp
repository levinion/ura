#pragma once

// Forward declarations for wlroots types used by public Ura headers. Public
// headers must not pull in <wlr/...>; only .cpp files include the internal
// wlroots header. Types passed by value (wlr_box / wlr_fbox) and the
// wl_output_transform enum live in ura/geometry_types.hpp instead.

struct wlr_allocator;
struct wlr_backend;
struct wlr_buffer;
struct wlr_cursor;
struct wlr_cursor_shape_manager_v1;
struct wlr_damage_ring;
struct wlr_drm_syncobj_timeline;
struct wlr_foreign_toplevel_handle_v1;
struct wlr_foreign_toplevel_manager_v1;
struct wlr_idle_inhibit_manager_v1;
struct wlr_idle_notifier_v1;
struct wlr_input_device;
struct wlr_input_method_keyboard_grab_v2;
struct wlr_input_method_manager_v2;
struct wlr_input_method_v2;
struct wlr_input_popup_surface_v2;
struct wlr_keyboard;
struct wlr_keyboard_key_event;
struct wlr_keyboard_shortcuts_inhibit_manager_v1;
struct wlr_layer_shell_v1;
struct wlr_layer_surface_v1;
struct wlr_output;
struct wlr_output_configuration_v1;
struct wlr_output_layout;
struct wlr_output_manager_v1;
struct wlr_output_power_manager_v1;
struct wlr_pointer;
struct wlr_pointer_axis_event;
struct wlr_pointer_button_event;
struct wlr_pointer_constraints_v1;
struct wlr_pointer_motion_absolute_event;
struct wlr_pointer_motion_event;
struct wlr_relative_pointer_manager_v1;
struct wlr_render_pass;
struct wlr_render_rect_options;
struct wlr_render_texture_options;
struct wlr_renderer;
struct wlr_seat;
struct wlr_server_decoration;
struct wlr_server_decoration_manager;
struct wlr_session;
struct wlr_session_lock_manager_v1;
struct wlr_session_lock_surface_v1;
struct wlr_session_lock_v1;
struct wlr_surface;
struct wlr_tablet_manager_v2;
struct wlr_tablet_v2_tablet;
struct wlr_text_input_manager_v3;
struct wlr_text_input_v3;
struct wlr_texture;
struct wlr_virtual_keyboard_manager_v1;
struct wlr_virtual_pointer_manager_v1;
struct wlr_xcursor_manager;
struct wlr_xdg_activation_v1;
struct wlr_xdg_decoration_manager_v1;
struct wlr_xdg_popup;
struct wlr_xdg_shell;
struct wlr_xdg_toplevel;
struct wlr_xdg_toplevel_decoration_v1;
struct wlr_xdg_toplevel_icon_manager_v1;
struct wlr_xdg_toplevel_icon_v1;
