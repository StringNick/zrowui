// Written by tools/gen_wayland_c.py from the XML files of Wayland and wayland-protocols (MIT licence). Do not edit.
#ifndef ZROWUI_WL_TABLES_H
#define ZROWUI_WL_TABLES_H

#include <stddef.h>
#include <stdint.h>

struct wl_interface;
struct wl_message { const char *name; const char *signature; const struct wl_interface **types; };
struct wl_interface { const char *name; int version; int method_count; const struct wl_message *methods; int event_count; const struct wl_message *events; };

extern const struct wl_interface zlx_wl_registry;
extern const struct wl_interface zlx_wl_callback;
extern const struct wl_interface zlx_wl_compositor;
extern const struct wl_interface zlx_wl_surface;
extern const struct wl_interface zlx_wl_region;
extern const struct wl_interface zlx_wl_subcompositor;
extern const struct wl_interface zlx_wl_subsurface;
extern const struct wl_interface zlx_wl_shm;
extern const struct wl_interface zlx_wl_shm_pool;
extern const struct wl_interface zlx_wl_buffer;
extern const struct wl_interface zlx_wl_output;
extern const struct wl_interface zlx_wl_seat;
extern const struct wl_interface zlx_wl_pointer;
extern const struct wl_interface zlx_wl_keyboard;
extern const struct wl_interface zlx_wl_touch;
extern const struct wl_interface zlx_wl_data_device_manager;
extern const struct wl_interface zlx_wl_data_device;
extern const struct wl_interface zlx_wl_data_source;
extern const struct wl_interface zlx_wl_data_offer;
extern const struct wl_interface zlx_xdg_wm_base;
extern const struct wl_interface zlx_xdg_surface;
extern const struct wl_interface zlx_xdg_toplevel;
extern const struct wl_interface zlx_wp_viewporter;
extern const struct wl_interface zlx_wp_viewport;
extern const struct wl_interface zlx_wp_fractional_scale_manager_v1;
extern const struct wl_interface zlx_wp_fractional_scale_v1;
extern const struct wl_interface zlx_wp_cursor_shape_manager_v1;
extern const struct wl_interface zlx_wp_cursor_shape_device_v1;
extern const struct wl_interface zlx_zxdg_decoration_manager_v1;
extern const struct wl_interface zlx_zxdg_toplevel_decoration_v1;
extern const struct wl_interface zlx_zwp_text_input_manager_v3;
extern const struct wl_interface zlx_zwp_text_input_v3;
extern const struct wl_interface zlx_xdg_activation_v1;
extern const struct wl_interface zlx_xdg_activation_token_v1;

// Requests, and events with EV.
enum {
    wl_registry_bind = 0, wl_registry_EV_global = 0, wl_registry_EV_global_remove = 1,
    wl_callback_EV_done = 0,
    wl_compositor_create_surface = 0, wl_compositor_create_region = 1,
    wl_surface_destroy = 0, wl_surface_attach = 1, wl_surface_damage = 2, wl_surface_frame = 3, wl_surface_set_opaque_region = 4, wl_surface_set_input_region = 5, wl_surface_commit = 6, wl_surface_set_buffer_transform = 7, wl_surface_set_buffer_scale = 8, wl_surface_damage_buffer = 9, wl_surface_offset = 10, wl_surface_EV_enter = 0, wl_surface_EV_leave = 1, wl_surface_EV_preferred_buffer_scale = 2, wl_surface_EV_preferred_buffer_transform = 3,
    wl_region_destroy = 0, wl_region_add = 1, wl_region_subtract = 2,
    wl_subcompositor_destroy = 0, wl_subcompositor_get_subsurface = 1,
    wl_subsurface_destroy = 0, wl_subsurface_set_position = 1, wl_subsurface_place_above = 2, wl_subsurface_place_below = 3, wl_subsurface_set_sync = 4, wl_subsurface_set_desync = 5,
    wl_shm_create_pool = 0, wl_shm_release = 1, wl_shm_EV_format = 0,
    wl_shm_pool_create_buffer = 0, wl_shm_pool_destroy = 1, wl_shm_pool_resize = 2,
    wl_buffer_destroy = 0, wl_buffer_EV_release = 0,
    wl_output_release = 0, wl_output_EV_geometry = 0, wl_output_EV_mode = 1, wl_output_EV_done = 2, wl_output_EV_scale = 3, wl_output_EV_name = 4, wl_output_EV_description = 5,
    wl_seat_get_pointer = 0, wl_seat_get_keyboard = 1, wl_seat_get_touch = 2, wl_seat_release = 3, wl_seat_EV_capabilities = 0, wl_seat_EV_name = 1,
    wl_pointer_set_cursor = 0, wl_pointer_release = 1, wl_pointer_EV_enter = 0, wl_pointer_EV_leave = 1, wl_pointer_EV_motion = 2, wl_pointer_EV_button = 3, wl_pointer_EV_axis = 4, wl_pointer_EV_frame = 5, wl_pointer_EV_axis_source = 6, wl_pointer_EV_axis_stop = 7, wl_pointer_EV_axis_discrete = 8, wl_pointer_EV_axis_value120 = 9, wl_pointer_EV_axis_relative_direction = 10,
    wl_keyboard_release = 0, wl_keyboard_EV_keymap = 0, wl_keyboard_EV_enter = 1, wl_keyboard_EV_leave = 2, wl_keyboard_EV_key = 3, wl_keyboard_EV_modifiers = 4, wl_keyboard_EV_repeat_info = 5,
    wl_touch_release = 0, wl_touch_EV_down = 0, wl_touch_EV_up = 1, wl_touch_EV_motion = 2, wl_touch_EV_frame = 3, wl_touch_EV_cancel = 4, wl_touch_EV_shape = 5, wl_touch_EV_orientation = 6,
    wl_data_device_manager_create_data_source = 0, wl_data_device_manager_get_data_device = 1,
    wl_data_device_start_drag = 0, wl_data_device_set_selection = 1, wl_data_device_release = 2, wl_data_device_EV_data_offer = 0, wl_data_device_EV_enter = 1, wl_data_device_EV_leave = 2, wl_data_device_EV_motion = 3, wl_data_device_EV_drop = 4, wl_data_device_EV_selection = 5,
    wl_data_source_offer = 0, wl_data_source_destroy = 1, wl_data_source_set_actions = 2, wl_data_source_EV_target = 0, wl_data_source_EV_send = 1, wl_data_source_EV_cancelled = 2, wl_data_source_EV_dnd_drop_performed = 3, wl_data_source_EV_dnd_finished = 4, wl_data_source_EV_action = 5,
    wl_data_offer_accept = 0, wl_data_offer_receive = 1, wl_data_offer_destroy = 2, wl_data_offer_finish = 3, wl_data_offer_set_actions = 4, wl_data_offer_EV_offer = 0, wl_data_offer_EV_source_actions = 1, wl_data_offer_EV_action = 2,
    xdg_wm_base_destroy = 0, xdg_wm_base_create_positioner = 1, xdg_wm_base_get_xdg_surface = 2, xdg_wm_base_pong = 3, xdg_wm_base_EV_ping = 0,
    xdg_surface_destroy = 0, xdg_surface_get_toplevel = 1, xdg_surface_get_popup = 2, xdg_surface_set_window_geometry = 3, xdg_surface_ack_configure = 4, xdg_surface_EV_configure = 0,
    xdg_toplevel_destroy = 0, xdg_toplevel_set_parent = 1, xdg_toplevel_set_title = 2, xdg_toplevel_set_app_id = 3, xdg_toplevel_show_window_menu = 4, xdg_toplevel_move = 5, xdg_toplevel_resize = 6, xdg_toplevel_set_max_size = 7, xdg_toplevel_set_min_size = 8, xdg_toplevel_set_maximized = 9, xdg_toplevel_unset_maximized = 10, xdg_toplevel_set_fullscreen = 11, xdg_toplevel_unset_fullscreen = 12, xdg_toplevel_set_minimized = 13, xdg_toplevel_EV_configure = 0, xdg_toplevel_EV_close = 1, xdg_toplevel_EV_configure_bounds = 2, xdg_toplevel_EV_wm_capabilities = 3,
    wp_viewporter_destroy = 0, wp_viewporter_get_viewport = 1,
    wp_viewport_destroy = 0, wp_viewport_set_source = 1, wp_viewport_set_destination = 2,
    wp_fractional_scale_manager_v1_destroy = 0, wp_fractional_scale_manager_v1_get_fractional_scale = 1,
    wp_fractional_scale_v1_destroy = 0, wp_fractional_scale_v1_EV_preferred_scale = 0,
    wp_cursor_shape_manager_v1_destroy = 0, wp_cursor_shape_manager_v1_get_pointer = 1, wp_cursor_shape_manager_v1_get_tablet_tool_v2 = 2,
    wp_cursor_shape_device_v1_destroy = 0, wp_cursor_shape_device_v1_set_shape = 1,
    zxdg_decoration_manager_v1_destroy = 0, zxdg_decoration_manager_v1_get_toplevel_decoration = 1,
    zxdg_toplevel_decoration_v1_destroy = 0, zxdg_toplevel_decoration_v1_set_mode = 1, zxdg_toplevel_decoration_v1_unset_mode = 2, zxdg_toplevel_decoration_v1_EV_configure = 0,
    zwp_text_input_manager_v3_destroy = 0, zwp_text_input_manager_v3_get_text_input = 1,
    zwp_text_input_v3_destroy = 0, zwp_text_input_v3_enable = 1, zwp_text_input_v3_disable = 2, zwp_text_input_v3_set_surrounding_text = 3, zwp_text_input_v3_set_text_change_cause = 4, zwp_text_input_v3_set_content_type = 5, zwp_text_input_v3_set_cursor_rectangle = 6, zwp_text_input_v3_commit = 7, zwp_text_input_v3_EV_enter = 0, zwp_text_input_v3_EV_leave = 1, zwp_text_input_v3_EV_preedit_string = 2, zwp_text_input_v3_EV_commit_string = 3, zwp_text_input_v3_EV_delete_surrounding_text = 4, zwp_text_input_v3_EV_done = 5,
    xdg_activation_v1_destroy = 0, xdg_activation_v1_get_activation_token = 1, xdg_activation_v1_activate = 2,
    xdg_activation_token_v1_set_serial = 0, xdg_activation_token_v1_set_app_id = 1, xdg_activation_token_v1_set_surface = 2, xdg_activation_token_v1_commit = 3, xdg_activation_token_v1_destroy = 4, xdg_activation_token_v1_EV_done = 0,
};

#ifdef ZLX_TABLES
static const struct wl_interface *t_wl_registry_requests_bind[] = { NULL, NULL, NULL, NULL };
static const struct wl_message m_wl_registry_requests[] = {
    { "bind", "usun", t_wl_registry_requests_bind },
};
static const struct wl_interface *t_wl_registry_events_global[] = { NULL, NULL, NULL };
static const struct wl_interface *t_wl_registry_events_global_remove[] = { NULL };
static const struct wl_message m_wl_registry_events[] = {
    { "global", "usu", t_wl_registry_events_global },
    { "global_remove", "u", t_wl_registry_events_global_remove },
};
const struct wl_interface zlx_wl_registry = { "wl_registry", 1, 1, m_wl_registry_requests, 2, m_wl_registry_events };
static const struct wl_interface *t_wl_callback_events_done[] = { NULL };
static const struct wl_message m_wl_callback_events[] = {
    { "done", "u", t_wl_callback_events_done },
};
const struct wl_interface zlx_wl_callback = { "wl_callback", 1, 0, NULL, 1, m_wl_callback_events };
static const struct wl_interface *t_wl_compositor_requests_create_surface[] = { &zlx_wl_surface };
static const struct wl_interface *t_wl_compositor_requests_create_region[] = { &zlx_wl_region };
static const struct wl_message m_wl_compositor_requests[] = {
    { "create_surface", "n", t_wl_compositor_requests_create_surface },
    { "create_region", "n", t_wl_compositor_requests_create_region },
};
const struct wl_interface zlx_wl_compositor = { "wl_compositor", 6, 2, m_wl_compositor_requests, 0, NULL };
static const struct wl_interface *t_wl_surface_requests_attach[] = { &zlx_wl_buffer, NULL, NULL };
static const struct wl_interface *t_wl_surface_requests_damage[] = { NULL, NULL, NULL, NULL };
static const struct wl_interface *t_wl_surface_requests_frame[] = { &zlx_wl_callback };
static const struct wl_interface *t_wl_surface_requests_set_opaque_region[] = { &zlx_wl_region };
static const struct wl_interface *t_wl_surface_requests_set_input_region[] = { &zlx_wl_region };
static const struct wl_interface *t_wl_surface_requests_set_buffer_transform[] = { NULL };
static const struct wl_interface *t_wl_surface_requests_set_buffer_scale[] = { NULL };
static const struct wl_interface *t_wl_surface_requests_damage_buffer[] = { NULL, NULL, NULL, NULL };
static const struct wl_interface *t_wl_surface_requests_offset[] = { NULL, NULL };
static const struct wl_message m_wl_surface_requests[] = {
    { "destroy", "", NULL },
    { "attach", "?oii", t_wl_surface_requests_attach },
    { "damage", "iiii", t_wl_surface_requests_damage },
    { "frame", "n", t_wl_surface_requests_frame },
    { "set_opaque_region", "?o", t_wl_surface_requests_set_opaque_region },
    { "set_input_region", "?o", t_wl_surface_requests_set_input_region },
    { "commit", "", NULL },
    { "set_buffer_transform", "2i", t_wl_surface_requests_set_buffer_transform },
    { "set_buffer_scale", "3i", t_wl_surface_requests_set_buffer_scale },
    { "damage_buffer", "4iiii", t_wl_surface_requests_damage_buffer },
    { "offset", "5ii", t_wl_surface_requests_offset },
};
static const struct wl_interface *t_wl_surface_events_enter[] = { &zlx_wl_output };
static const struct wl_interface *t_wl_surface_events_leave[] = { &zlx_wl_output };
static const struct wl_interface *t_wl_surface_events_preferred_buffer_scale[] = { NULL };
static const struct wl_interface *t_wl_surface_events_preferred_buffer_transform[] = { NULL };
static const struct wl_message m_wl_surface_events[] = {
    { "enter", "o", t_wl_surface_events_enter },
    { "leave", "o", t_wl_surface_events_leave },
    { "preferred_buffer_scale", "6i", t_wl_surface_events_preferred_buffer_scale },
    { "preferred_buffer_transform", "6u", t_wl_surface_events_preferred_buffer_transform },
};
const struct wl_interface zlx_wl_surface = { "wl_surface", 6, 11, m_wl_surface_requests, 4, m_wl_surface_events };
static const struct wl_interface *t_wl_region_requests_add[] = { NULL, NULL, NULL, NULL };
static const struct wl_interface *t_wl_region_requests_subtract[] = { NULL, NULL, NULL, NULL };
static const struct wl_message m_wl_region_requests[] = {
    { "destroy", "", NULL },
    { "add", "iiii", t_wl_region_requests_add },
    { "subtract", "iiii", t_wl_region_requests_subtract },
};
const struct wl_interface zlx_wl_region = { "wl_region", 1, 3, m_wl_region_requests, 0, NULL };
static const struct wl_interface *t_wl_subcompositor_requests_get_subsurface[] = { &zlx_wl_subsurface, &zlx_wl_surface, &zlx_wl_surface };
static const struct wl_message m_wl_subcompositor_requests[] = {
    { "destroy", "", NULL },
    { "get_subsurface", "noo", t_wl_subcompositor_requests_get_subsurface },
};
const struct wl_interface zlx_wl_subcompositor = { "wl_subcompositor", 1, 2, m_wl_subcompositor_requests, 0, NULL };
static const struct wl_interface *t_wl_subsurface_requests_set_position[] = { NULL, NULL };
static const struct wl_interface *t_wl_subsurface_requests_place_above[] = { &zlx_wl_surface };
static const struct wl_interface *t_wl_subsurface_requests_place_below[] = { &zlx_wl_surface };
static const struct wl_message m_wl_subsurface_requests[] = {
    { "destroy", "", NULL },
    { "set_position", "ii", t_wl_subsurface_requests_set_position },
    { "place_above", "o", t_wl_subsurface_requests_place_above },
    { "place_below", "o", t_wl_subsurface_requests_place_below },
    { "set_sync", "", NULL },
    { "set_desync", "", NULL },
};
const struct wl_interface zlx_wl_subsurface = { "wl_subsurface", 1, 6, m_wl_subsurface_requests, 0, NULL };
static const struct wl_interface *t_wl_shm_requests_create_pool[] = { &zlx_wl_shm_pool, NULL, NULL };
static const struct wl_message m_wl_shm_requests[] = {
    { "create_pool", "nhi", t_wl_shm_requests_create_pool },
    { "release", "2", NULL },
};
static const struct wl_interface *t_wl_shm_events_format[] = { NULL };
static const struct wl_message m_wl_shm_events[] = {
    { "format", "u", t_wl_shm_events_format },
};
const struct wl_interface zlx_wl_shm = { "wl_shm", 2, 2, m_wl_shm_requests, 1, m_wl_shm_events };
static const struct wl_interface *t_wl_shm_pool_requests_create_buffer[] = { &zlx_wl_buffer, NULL, NULL, NULL, NULL, NULL };
static const struct wl_interface *t_wl_shm_pool_requests_resize[] = { NULL };
static const struct wl_message m_wl_shm_pool_requests[] = {
    { "create_buffer", "niiiiu", t_wl_shm_pool_requests_create_buffer },
    { "destroy", "", NULL },
    { "resize", "i", t_wl_shm_pool_requests_resize },
};
const struct wl_interface zlx_wl_shm_pool = { "wl_shm_pool", 2, 3, m_wl_shm_pool_requests, 0, NULL };
static const struct wl_message m_wl_buffer_requests[] = {
    { "destroy", "", NULL },
};
static const struct wl_message m_wl_buffer_events[] = {
    { "release", "", NULL },
};
const struct wl_interface zlx_wl_buffer = { "wl_buffer", 1, 1, m_wl_buffer_requests, 1, m_wl_buffer_events };
static const struct wl_message m_wl_output_requests[] = {
    { "release", "3", NULL },
};
static const struct wl_interface *t_wl_output_events_geometry[] = { NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL };
static const struct wl_interface *t_wl_output_events_mode[] = { NULL, NULL, NULL, NULL };
static const struct wl_interface *t_wl_output_events_scale[] = { NULL };
static const struct wl_interface *t_wl_output_events_name[] = { NULL };
static const struct wl_interface *t_wl_output_events_description[] = { NULL };
static const struct wl_message m_wl_output_events[] = {
    { "geometry", "iiiiissi", t_wl_output_events_geometry },
    { "mode", "uiii", t_wl_output_events_mode },
    { "done", "2", NULL },
    { "scale", "2i", t_wl_output_events_scale },
    { "name", "4s", t_wl_output_events_name },
    { "description", "4s", t_wl_output_events_description },
};
const struct wl_interface zlx_wl_output = { "wl_output", 4, 1, m_wl_output_requests, 6, m_wl_output_events };
static const struct wl_interface *t_wl_seat_requests_get_pointer[] = { &zlx_wl_pointer };
static const struct wl_interface *t_wl_seat_requests_get_keyboard[] = { &zlx_wl_keyboard };
static const struct wl_interface *t_wl_seat_requests_get_touch[] = { &zlx_wl_touch };
static const struct wl_message m_wl_seat_requests[] = {
    { "get_pointer", "n", t_wl_seat_requests_get_pointer },
    { "get_keyboard", "n", t_wl_seat_requests_get_keyboard },
    { "get_touch", "n", t_wl_seat_requests_get_touch },
    { "release", "5", NULL },
};
static const struct wl_interface *t_wl_seat_events_capabilities[] = { NULL };
static const struct wl_interface *t_wl_seat_events_name[] = { NULL };
static const struct wl_message m_wl_seat_events[] = {
    { "capabilities", "u", t_wl_seat_events_capabilities },
    { "name", "2s", t_wl_seat_events_name },
};
const struct wl_interface zlx_wl_seat = { "wl_seat", 9, 4, m_wl_seat_requests, 2, m_wl_seat_events };
static const struct wl_interface *t_wl_pointer_requests_set_cursor[] = { NULL, &zlx_wl_surface, NULL, NULL };
static const struct wl_message m_wl_pointer_requests[] = {
    { "set_cursor", "u?oii", t_wl_pointer_requests_set_cursor },
    { "release", "3", NULL },
};
static const struct wl_interface *t_wl_pointer_events_enter[] = { NULL, &zlx_wl_surface, NULL, NULL };
static const struct wl_interface *t_wl_pointer_events_leave[] = { NULL, &zlx_wl_surface };
static const struct wl_interface *t_wl_pointer_events_motion[] = { NULL, NULL, NULL };
static const struct wl_interface *t_wl_pointer_events_button[] = { NULL, NULL, NULL, NULL };
static const struct wl_interface *t_wl_pointer_events_axis[] = { NULL, NULL, NULL };
static const struct wl_interface *t_wl_pointer_events_axis_source[] = { NULL };
static const struct wl_interface *t_wl_pointer_events_axis_stop[] = { NULL, NULL };
static const struct wl_interface *t_wl_pointer_events_axis_discrete[] = { NULL, NULL };
static const struct wl_interface *t_wl_pointer_events_axis_value120[] = { NULL, NULL };
static const struct wl_interface *t_wl_pointer_events_axis_relative_direction[] = { NULL, NULL };
static const struct wl_message m_wl_pointer_events[] = {
    { "enter", "uoff", t_wl_pointer_events_enter },
    { "leave", "uo", t_wl_pointer_events_leave },
    { "motion", "uff", t_wl_pointer_events_motion },
    { "button", "uuuu", t_wl_pointer_events_button },
    { "axis", "uuf", t_wl_pointer_events_axis },
    { "frame", "5", NULL },
    { "axis_source", "5u", t_wl_pointer_events_axis_source },
    { "axis_stop", "5uu", t_wl_pointer_events_axis_stop },
    { "axis_discrete", "5ui", t_wl_pointer_events_axis_discrete },
    { "axis_value120", "8ui", t_wl_pointer_events_axis_value120 },
    { "axis_relative_direction", "9uu", t_wl_pointer_events_axis_relative_direction },
};
const struct wl_interface zlx_wl_pointer = { "wl_pointer", 9, 2, m_wl_pointer_requests, 11, m_wl_pointer_events };
static const struct wl_message m_wl_keyboard_requests[] = {
    { "release", "3", NULL },
};
static const struct wl_interface *t_wl_keyboard_events_keymap[] = { NULL, NULL, NULL };
static const struct wl_interface *t_wl_keyboard_events_enter[] = { NULL, &zlx_wl_surface, NULL };
static const struct wl_interface *t_wl_keyboard_events_leave[] = { NULL, &zlx_wl_surface };
static const struct wl_interface *t_wl_keyboard_events_key[] = { NULL, NULL, NULL, NULL };
static const struct wl_interface *t_wl_keyboard_events_modifiers[] = { NULL, NULL, NULL, NULL, NULL };
static const struct wl_interface *t_wl_keyboard_events_repeat_info[] = { NULL, NULL };
static const struct wl_message m_wl_keyboard_events[] = {
    { "keymap", "uhu", t_wl_keyboard_events_keymap },
    { "enter", "uoa", t_wl_keyboard_events_enter },
    { "leave", "uo", t_wl_keyboard_events_leave },
    { "key", "uuuu", t_wl_keyboard_events_key },
    { "modifiers", "uuuuu", t_wl_keyboard_events_modifiers },
    { "repeat_info", "4ii", t_wl_keyboard_events_repeat_info },
};
const struct wl_interface zlx_wl_keyboard = { "wl_keyboard", 9, 1, m_wl_keyboard_requests, 6, m_wl_keyboard_events };
static const struct wl_message m_wl_touch_requests[] = {
    { "release", "3", NULL },
};
static const struct wl_interface *t_wl_touch_events_down[] = { NULL, NULL, &zlx_wl_surface, NULL, NULL, NULL };
static const struct wl_interface *t_wl_touch_events_up[] = { NULL, NULL, NULL };
static const struct wl_interface *t_wl_touch_events_motion[] = { NULL, NULL, NULL, NULL };
static const struct wl_interface *t_wl_touch_events_shape[] = { NULL, NULL, NULL };
static const struct wl_interface *t_wl_touch_events_orientation[] = { NULL, NULL };
static const struct wl_message m_wl_touch_events[] = {
    { "down", "uuoiff", t_wl_touch_events_down },
    { "up", "uui", t_wl_touch_events_up },
    { "motion", "uiff", t_wl_touch_events_motion },
    { "frame", "", NULL },
    { "cancel", "", NULL },
    { "shape", "6iff", t_wl_touch_events_shape },
    { "orientation", "6if", t_wl_touch_events_orientation },
};
const struct wl_interface zlx_wl_touch = { "wl_touch", 9, 1, m_wl_touch_requests, 7, m_wl_touch_events };
static const struct wl_interface *t_wl_data_device_manager_requests_create_data_source[] = { &zlx_wl_data_source };
static const struct wl_interface *t_wl_data_device_manager_requests_get_data_device[] = { &zlx_wl_data_device, &zlx_wl_seat };
static const struct wl_message m_wl_data_device_manager_requests[] = {
    { "create_data_source", "n", t_wl_data_device_manager_requests_create_data_source },
    { "get_data_device", "no", t_wl_data_device_manager_requests_get_data_device },
};
const struct wl_interface zlx_wl_data_device_manager = { "wl_data_device_manager", 3, 2, m_wl_data_device_manager_requests, 0, NULL };
static const struct wl_interface *t_wl_data_device_requests_start_drag[] = { &zlx_wl_data_source, &zlx_wl_surface, &zlx_wl_surface, NULL };
static const struct wl_interface *t_wl_data_device_requests_set_selection[] = { &zlx_wl_data_source, NULL };
static const struct wl_message m_wl_data_device_requests[] = {
    { "start_drag", "?oo?ou", t_wl_data_device_requests_start_drag },
    { "set_selection", "?ou", t_wl_data_device_requests_set_selection },
    { "release", "2", NULL },
};
static const struct wl_interface *t_wl_data_device_events_data_offer[] = { &zlx_wl_data_offer };
static const struct wl_interface *t_wl_data_device_events_enter[] = { NULL, &zlx_wl_surface, NULL, NULL, &zlx_wl_data_offer };
static const struct wl_interface *t_wl_data_device_events_motion[] = { NULL, NULL, NULL };
static const struct wl_interface *t_wl_data_device_events_selection[] = { &zlx_wl_data_offer };
static const struct wl_message m_wl_data_device_events[] = {
    { "data_offer", "n", t_wl_data_device_events_data_offer },
    { "enter", "uoff?o", t_wl_data_device_events_enter },
    { "leave", "", NULL },
    { "motion", "uff", t_wl_data_device_events_motion },
    { "drop", "", NULL },
    { "selection", "?o", t_wl_data_device_events_selection },
};
const struct wl_interface zlx_wl_data_device = { "wl_data_device", 3, 3, m_wl_data_device_requests, 6, m_wl_data_device_events };
static const struct wl_interface *t_wl_data_source_requests_offer[] = { NULL };
static const struct wl_interface *t_wl_data_source_requests_set_actions[] = { NULL };
static const struct wl_message m_wl_data_source_requests[] = {
    { "offer", "s", t_wl_data_source_requests_offer },
    { "destroy", "", NULL },
    { "set_actions", "3u", t_wl_data_source_requests_set_actions },
};
static const struct wl_interface *t_wl_data_source_events_target[] = { NULL };
static const struct wl_interface *t_wl_data_source_events_send[] = { NULL, NULL };
static const struct wl_interface *t_wl_data_source_events_action[] = { NULL };
static const struct wl_message m_wl_data_source_events[] = {
    { "target", "?s", t_wl_data_source_events_target },
    { "send", "sh", t_wl_data_source_events_send },
    { "cancelled", "", NULL },
    { "dnd_drop_performed", "3", NULL },
    { "dnd_finished", "3", NULL },
    { "action", "3u", t_wl_data_source_events_action },
};
const struct wl_interface zlx_wl_data_source = { "wl_data_source", 3, 3, m_wl_data_source_requests, 6, m_wl_data_source_events };
static const struct wl_interface *t_wl_data_offer_requests_accept[] = { NULL, NULL };
static const struct wl_interface *t_wl_data_offer_requests_receive[] = { NULL, NULL };
static const struct wl_interface *t_wl_data_offer_requests_set_actions[] = { NULL, NULL };
static const struct wl_message m_wl_data_offer_requests[] = {
    { "accept", "u?s", t_wl_data_offer_requests_accept },
    { "receive", "sh", t_wl_data_offer_requests_receive },
    { "destroy", "", NULL },
    { "finish", "3", NULL },
    { "set_actions", "3uu", t_wl_data_offer_requests_set_actions },
};
static const struct wl_interface *t_wl_data_offer_events_offer[] = { NULL };
static const struct wl_interface *t_wl_data_offer_events_source_actions[] = { NULL };
static const struct wl_interface *t_wl_data_offer_events_action[] = { NULL };
static const struct wl_message m_wl_data_offer_events[] = {
    { "offer", "s", t_wl_data_offer_events_offer },
    { "source_actions", "3u", t_wl_data_offer_events_source_actions },
    { "action", "3u", t_wl_data_offer_events_action },
};
const struct wl_interface zlx_wl_data_offer = { "wl_data_offer", 3, 5, m_wl_data_offer_requests, 3, m_wl_data_offer_events };
static const struct wl_interface *t_xdg_wm_base_requests_create_positioner[] = { NULL };
static const struct wl_interface *t_xdg_wm_base_requests_get_xdg_surface[] = { &zlx_xdg_surface, &zlx_wl_surface };
static const struct wl_interface *t_xdg_wm_base_requests_pong[] = { NULL };
static const struct wl_message m_xdg_wm_base_requests[] = {
    { "destroy", "", NULL },
    { "create_positioner", "n", t_xdg_wm_base_requests_create_positioner },
    { "get_xdg_surface", "no", t_xdg_wm_base_requests_get_xdg_surface },
    { "pong", "u", t_xdg_wm_base_requests_pong },
};
static const struct wl_interface *t_xdg_wm_base_events_ping[] = { NULL };
static const struct wl_message m_xdg_wm_base_events[] = {
    { "ping", "u", t_xdg_wm_base_events_ping },
};
const struct wl_interface zlx_xdg_wm_base = { "xdg_wm_base", 7, 4, m_xdg_wm_base_requests, 1, m_xdg_wm_base_events };
static const struct wl_interface *t_xdg_surface_requests_get_toplevel[] = { &zlx_xdg_toplevel };
static const struct wl_interface *t_xdg_surface_requests_get_popup[] = { NULL, &zlx_xdg_surface, NULL };
static const struct wl_interface *t_xdg_surface_requests_set_window_geometry[] = { NULL, NULL, NULL, NULL };
static const struct wl_interface *t_xdg_surface_requests_ack_configure[] = { NULL };
static const struct wl_message m_xdg_surface_requests[] = {
    { "destroy", "", NULL },
    { "get_toplevel", "n", t_xdg_surface_requests_get_toplevel },
    { "get_popup", "n?oo", t_xdg_surface_requests_get_popup },
    { "set_window_geometry", "iiii", t_xdg_surface_requests_set_window_geometry },
    { "ack_configure", "u", t_xdg_surface_requests_ack_configure },
};
static const struct wl_interface *t_xdg_surface_events_configure[] = { NULL };
static const struct wl_message m_xdg_surface_events[] = {
    { "configure", "u", t_xdg_surface_events_configure },
};
const struct wl_interface zlx_xdg_surface = { "xdg_surface", 7, 5, m_xdg_surface_requests, 1, m_xdg_surface_events };
static const struct wl_interface *t_xdg_toplevel_requests_set_parent[] = { &zlx_xdg_toplevel };
static const struct wl_interface *t_xdg_toplevel_requests_set_title[] = { NULL };
static const struct wl_interface *t_xdg_toplevel_requests_set_app_id[] = { NULL };
static const struct wl_interface *t_xdg_toplevel_requests_show_window_menu[] = { &zlx_wl_seat, NULL, NULL, NULL };
static const struct wl_interface *t_xdg_toplevel_requests_move[] = { &zlx_wl_seat, NULL };
static const struct wl_interface *t_xdg_toplevel_requests_resize[] = { &zlx_wl_seat, NULL, NULL };
static const struct wl_interface *t_xdg_toplevel_requests_set_max_size[] = { NULL, NULL };
static const struct wl_interface *t_xdg_toplevel_requests_set_min_size[] = { NULL, NULL };
static const struct wl_interface *t_xdg_toplevel_requests_set_fullscreen[] = { &zlx_wl_output };
static const struct wl_message m_xdg_toplevel_requests[] = {
    { "destroy", "", NULL },
    { "set_parent", "?o", t_xdg_toplevel_requests_set_parent },
    { "set_title", "s", t_xdg_toplevel_requests_set_title },
    { "set_app_id", "s", t_xdg_toplevel_requests_set_app_id },
    { "show_window_menu", "ouii", t_xdg_toplevel_requests_show_window_menu },
    { "move", "ou", t_xdg_toplevel_requests_move },
    { "resize", "ouu", t_xdg_toplevel_requests_resize },
    { "set_max_size", "ii", t_xdg_toplevel_requests_set_max_size },
    { "set_min_size", "ii", t_xdg_toplevel_requests_set_min_size },
    { "set_maximized", "", NULL },
    { "unset_maximized", "", NULL },
    { "set_fullscreen", "?o", t_xdg_toplevel_requests_set_fullscreen },
    { "unset_fullscreen", "", NULL },
    { "set_minimized", "", NULL },
};
static const struct wl_interface *t_xdg_toplevel_events_configure[] = { NULL, NULL, NULL };
static const struct wl_interface *t_xdg_toplevel_events_configure_bounds[] = { NULL, NULL };
static const struct wl_interface *t_xdg_toplevel_events_wm_capabilities[] = { NULL };
static const struct wl_message m_xdg_toplevel_events[] = {
    { "configure", "iia", t_xdg_toplevel_events_configure },
    { "close", "", NULL },
    { "configure_bounds", "4ii", t_xdg_toplevel_events_configure_bounds },
    { "wm_capabilities", "5a", t_xdg_toplevel_events_wm_capabilities },
};
const struct wl_interface zlx_xdg_toplevel = { "xdg_toplevel", 7, 14, m_xdg_toplevel_requests, 4, m_xdg_toplevel_events };
static const struct wl_interface *t_wp_viewporter_requests_get_viewport[] = { &zlx_wp_viewport, &zlx_wl_surface };
static const struct wl_message m_wp_viewporter_requests[] = {
    { "destroy", "", NULL },
    { "get_viewport", "no", t_wp_viewporter_requests_get_viewport },
};
const struct wl_interface zlx_wp_viewporter = { "wp_viewporter", 1, 2, m_wp_viewporter_requests, 0, NULL };
static const struct wl_interface *t_wp_viewport_requests_set_source[] = { NULL, NULL, NULL, NULL };
static const struct wl_interface *t_wp_viewport_requests_set_destination[] = { NULL, NULL };
static const struct wl_message m_wp_viewport_requests[] = {
    { "destroy", "", NULL },
    { "set_source", "ffff", t_wp_viewport_requests_set_source },
    { "set_destination", "ii", t_wp_viewport_requests_set_destination },
};
const struct wl_interface zlx_wp_viewport = { "wp_viewport", 1, 3, m_wp_viewport_requests, 0, NULL };
static const struct wl_interface *t_wp_fractional_scale_manager_v1_requests_get_fractional_scale[] = { &zlx_wp_fractional_scale_v1, &zlx_wl_surface };
static const struct wl_message m_wp_fractional_scale_manager_v1_requests[] = {
    { "destroy", "", NULL },
    { "get_fractional_scale", "no", t_wp_fractional_scale_manager_v1_requests_get_fractional_scale },
};
const struct wl_interface zlx_wp_fractional_scale_manager_v1 = { "wp_fractional_scale_manager_v1", 1, 2, m_wp_fractional_scale_manager_v1_requests, 0, NULL };
static const struct wl_message m_wp_fractional_scale_v1_requests[] = {
    { "destroy", "", NULL },
};
static const struct wl_interface *t_wp_fractional_scale_v1_events_preferred_scale[] = { NULL };
static const struct wl_message m_wp_fractional_scale_v1_events[] = {
    { "preferred_scale", "u", t_wp_fractional_scale_v1_events_preferred_scale },
};
const struct wl_interface zlx_wp_fractional_scale_v1 = { "wp_fractional_scale_v1", 1, 1, m_wp_fractional_scale_v1_requests, 1, m_wp_fractional_scale_v1_events };
static const struct wl_interface *t_wp_cursor_shape_manager_v1_requests_get_pointer[] = { &zlx_wp_cursor_shape_device_v1, &zlx_wl_pointer };
static const struct wl_interface *t_wp_cursor_shape_manager_v1_requests_get_tablet_tool_v2[] = { &zlx_wp_cursor_shape_device_v1, NULL };
static const struct wl_message m_wp_cursor_shape_manager_v1_requests[] = {
    { "destroy", "", NULL },
    { "get_pointer", "no", t_wp_cursor_shape_manager_v1_requests_get_pointer },
    { "get_tablet_tool_v2", "no", t_wp_cursor_shape_manager_v1_requests_get_tablet_tool_v2 },
};
const struct wl_interface zlx_wp_cursor_shape_manager_v1 = { "wp_cursor_shape_manager_v1", 2, 3, m_wp_cursor_shape_manager_v1_requests, 0, NULL };
static const struct wl_interface *t_wp_cursor_shape_device_v1_requests_set_shape[] = { NULL, NULL };
static const struct wl_message m_wp_cursor_shape_device_v1_requests[] = {
    { "destroy", "", NULL },
    { "set_shape", "uu", t_wp_cursor_shape_device_v1_requests_set_shape },
};
const struct wl_interface zlx_wp_cursor_shape_device_v1 = { "wp_cursor_shape_device_v1", 2, 2, m_wp_cursor_shape_device_v1_requests, 0, NULL };
static const struct wl_interface *t_zxdg_decoration_manager_v1_requests_get_toplevel_decoration[] = { &zlx_zxdg_toplevel_decoration_v1, &zlx_xdg_toplevel };
static const struct wl_message m_zxdg_decoration_manager_v1_requests[] = {
    { "destroy", "", NULL },
    { "get_toplevel_decoration", "no", t_zxdg_decoration_manager_v1_requests_get_toplevel_decoration },
};
const struct wl_interface zlx_zxdg_decoration_manager_v1 = { "zxdg_decoration_manager_v1", 1, 2, m_zxdg_decoration_manager_v1_requests, 0, NULL };
static const struct wl_interface *t_zxdg_toplevel_decoration_v1_requests_set_mode[] = { NULL };
static const struct wl_message m_zxdg_toplevel_decoration_v1_requests[] = {
    { "destroy", "", NULL },
    { "set_mode", "u", t_zxdg_toplevel_decoration_v1_requests_set_mode },
    { "unset_mode", "", NULL },
};
static const struct wl_interface *t_zxdg_toplevel_decoration_v1_events_configure[] = { NULL };
static const struct wl_message m_zxdg_toplevel_decoration_v1_events[] = {
    { "configure", "u", t_zxdg_toplevel_decoration_v1_events_configure },
};
const struct wl_interface zlx_zxdg_toplevel_decoration_v1 = { "zxdg_toplevel_decoration_v1", 1, 3, m_zxdg_toplevel_decoration_v1_requests, 1, m_zxdg_toplevel_decoration_v1_events };
static const struct wl_interface *t_zwp_text_input_manager_v3_requests_get_text_input[] = { &zlx_zwp_text_input_v3, &zlx_wl_seat };
static const struct wl_message m_zwp_text_input_manager_v3_requests[] = {
    { "destroy", "", NULL },
    { "get_text_input", "no", t_zwp_text_input_manager_v3_requests_get_text_input },
};
const struct wl_interface zlx_zwp_text_input_manager_v3 = { "zwp_text_input_manager_v3", 1, 2, m_zwp_text_input_manager_v3_requests, 0, NULL };
static const struct wl_interface *t_zwp_text_input_v3_requests_set_surrounding_text[] = { NULL, NULL, NULL };
static const struct wl_interface *t_zwp_text_input_v3_requests_set_text_change_cause[] = { NULL };
static const struct wl_interface *t_zwp_text_input_v3_requests_set_content_type[] = { NULL, NULL };
static const struct wl_interface *t_zwp_text_input_v3_requests_set_cursor_rectangle[] = { NULL, NULL, NULL, NULL };
static const struct wl_message m_zwp_text_input_v3_requests[] = {
    { "destroy", "", NULL },
    { "enable", "", NULL },
    { "disable", "", NULL },
    { "set_surrounding_text", "sii", t_zwp_text_input_v3_requests_set_surrounding_text },
    { "set_text_change_cause", "u", t_zwp_text_input_v3_requests_set_text_change_cause },
    { "set_content_type", "uu", t_zwp_text_input_v3_requests_set_content_type },
    { "set_cursor_rectangle", "iiii", t_zwp_text_input_v3_requests_set_cursor_rectangle },
    { "commit", "", NULL },
};
static const struct wl_interface *t_zwp_text_input_v3_events_enter[] = { &zlx_wl_surface };
static const struct wl_interface *t_zwp_text_input_v3_events_leave[] = { &zlx_wl_surface };
static const struct wl_interface *t_zwp_text_input_v3_events_preedit_string[] = { NULL, NULL, NULL };
static const struct wl_interface *t_zwp_text_input_v3_events_commit_string[] = { NULL };
static const struct wl_interface *t_zwp_text_input_v3_events_delete_surrounding_text[] = { NULL, NULL };
static const struct wl_interface *t_zwp_text_input_v3_events_done[] = { NULL };
static const struct wl_message m_zwp_text_input_v3_events[] = {
    { "enter", "o", t_zwp_text_input_v3_events_enter },
    { "leave", "o", t_zwp_text_input_v3_events_leave },
    { "preedit_string", "?sii", t_zwp_text_input_v3_events_preedit_string },
    { "commit_string", "?s", t_zwp_text_input_v3_events_commit_string },
    { "delete_surrounding_text", "uu", t_zwp_text_input_v3_events_delete_surrounding_text },
    { "done", "u", t_zwp_text_input_v3_events_done },
};
const struct wl_interface zlx_zwp_text_input_v3 = { "zwp_text_input_v3", 1, 8, m_zwp_text_input_v3_requests, 6, m_zwp_text_input_v3_events };
static const struct wl_interface *t_xdg_activation_v1_requests_get_activation_token[] = { &zlx_xdg_activation_token_v1 };
static const struct wl_interface *t_xdg_activation_v1_requests_activate[] = { NULL, &zlx_wl_surface };
static const struct wl_message m_xdg_activation_v1_requests[] = {
    { "destroy", "", NULL },
    { "get_activation_token", "n", t_xdg_activation_v1_requests_get_activation_token },
    { "activate", "so", t_xdg_activation_v1_requests_activate },
};
const struct wl_interface zlx_xdg_activation_v1 = { "xdg_activation_v1", 1, 3, m_xdg_activation_v1_requests, 0, NULL };
static const struct wl_interface *t_xdg_activation_token_v1_requests_set_serial[] = { NULL, &zlx_wl_seat };
static const struct wl_interface *t_xdg_activation_token_v1_requests_set_app_id[] = { NULL };
static const struct wl_interface *t_xdg_activation_token_v1_requests_set_surface[] = { &zlx_wl_surface };
static const struct wl_message m_xdg_activation_token_v1_requests[] = {
    { "set_serial", "uo", t_xdg_activation_token_v1_requests_set_serial },
    { "set_app_id", "s", t_xdg_activation_token_v1_requests_set_app_id },
    { "set_surface", "o", t_xdg_activation_token_v1_requests_set_surface },
    { "commit", "", NULL },
    { "destroy", "", NULL },
};
static const struct wl_interface *t_xdg_activation_token_v1_events_done[] = { NULL };
static const struct wl_message m_xdg_activation_token_v1_events[] = {
    { "done", "s", t_xdg_activation_token_v1_events_done },
};
const struct wl_interface zlx_xdg_activation_token_v1 = { "xdg_activation_token_v1", 1, 5, m_xdg_activation_token_v1_requests, 1, m_xdg_activation_token_v1_events };
#endif

#endif
