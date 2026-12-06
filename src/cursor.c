/*
 * cursor.c - Virtual pointer based cursor mode
 */

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/timerfd.h>
#include <time.h>
#include <unistd.h>

#include "cursor.h"

/* Linux input event button codes (avoid a kernel header dependency). */
#define CURSOR_BTN_LEFT   0x110
#define CURSOR_BTN_RIGHT  0x111
#define CURSOR_BTN_MIDDLE 0x112

enum cursor_action {
    CURSOR_ACTION_NONE = 0,
    CURSOR_ACTION_UP,
    CURSOR_ACTION_DOWN,
    CURSOR_ACTION_LEFT,
    CURSOR_ACTION_RIGHT,
    CURSOR_ACTION_SCROLL_UP,
    CURSOR_ACTION_SCROLL_DOWN,
    CURSOR_ACTION_CLICK_LEFT,
    CURSOR_ACTION_CLICK_MIDDLE,
    CURSOR_ACTION_CLICK_RIGHT,
    CURSOR_ACTION_DRAG
};

static uint32_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

static int is_repeatable(int action)
{
    return action == CURSOR_ACTION_UP || action == CURSOR_ACTION_DOWN ||
           action == CURSOR_ACTION_LEFT || action == CURSOR_ACTION_RIGHT ||
           action == CURSOR_ACTION_SCROLL_UP || action == CURSOR_ACTION_SCROLL_DOWN;
}

static int is_button_action(int action)
{
    return action == CURSOR_ACTION_CLICK_LEFT ||
           action == CURSOR_ACTION_CLICK_MIDDLE ||
           action == CURSOR_ACTION_CLICK_RIGHT ||
           action == CURSOR_ACTION_DRAG;
}

static int action_for_key(const struct cursor_state *c, const char *key_name)
{
    const struct hyprwarp_config *cfg = c->cfg;

    if (config_key_matches(cfg->move_up_key, key_name)) return CURSOR_ACTION_UP;
    if (config_key_matches(cfg->move_down_key, key_name)) return CURSOR_ACTION_DOWN;
    if (config_key_matches(cfg->move_left_key, key_name)) return CURSOR_ACTION_LEFT;
    if (config_key_matches(cfg->move_right_key, key_name)) return CURSOR_ACTION_RIGHT;
    if (config_key_matches(cfg->scroll_up_key, key_name)) return CURSOR_ACTION_SCROLL_UP;
    if (config_key_matches(cfg->scroll_down_key, key_name)) return CURSOR_ACTION_SCROLL_DOWN;
    if (config_key_matches(cfg->click_left_key, key_name)) return CURSOR_ACTION_CLICK_LEFT;
    if (config_key_matches(cfg->click_middle_key, key_name)) return CURSOR_ACTION_CLICK_MIDDLE;
    if (config_key_matches(cfg->click_right_key, key_name)) return CURSOR_ACTION_CLICK_RIGHT;
    if (config_key_matches(cfg->drag_key, key_name)) return CURSOR_ACTION_DRAG;
    return CURSOR_ACTION_NONE;
}

int cursor_key_is_button(const struct cursor_state *c, const char *key_name)
{
    int action = action_for_key(c, key_name);

    /* A drag toggle cannot work without a held button, which requires evdev. */
    if (action == CURSOR_ACTION_DRAG && !c->hold_buttons)
        return 0;
    return is_button_action(action);
}

static void cursor_frame(struct cursor_state *c)
{
    zwlr_virtual_pointer_v1_frame(c->ptr);
}

static void cursor_button(struct cursor_state *c, uint32_t button,
                          int pressed, uint32_t time)
{
    zwlr_virtual_pointer_v1_button(c->ptr, time, button,
        pressed ? WL_POINTER_BUTTON_STATE_PRESSED
                : WL_POINTER_BUTTON_STATE_RELEASED);
    cursor_frame(c);
}

static void set_button_state(struct cursor_state *c, uint32_t button,
                             int *state, int pressed, uint32_t time)
{
    if (*state == pressed)
        return;
    *state = pressed;
    cursor_button(c, button, pressed, time);
}

/* Drag (v) and click-left share the left button; either source keeps it down. */
static void update_left_button(struct cursor_state *c, uint32_t time)
{
    set_button_state(c, CURSOR_BTN_LEFT, &c->left_down,
                     c->left_key_down || c->dragging, time);
}

static void update_middle_button(struct cursor_state *c, uint32_t time)
{
    set_button_state(c, CURSOR_BTN_MIDDLE, &c->middle_down,
                     c->middle_key_down, time);
}

static void update_right_button(struct cursor_state *c, uint32_t time)
{
    set_button_state(c, CURSOR_BTN_RIGHT, &c->right_down,
                     c->right_key_down, time);
}

static void cursor_scroll(struct cursor_state *c, int value, uint32_t time)
{
    zwlr_virtual_pointer_v1_axis_source(c->ptr, WL_POINTER_AXIS_SOURCE_WHEEL);
    zwlr_virtual_pointer_v1_axis(c->ptr, time, WL_POINTER_AXIS_VERTICAL_SCROLL,
                                 wl_fixed_from_int(value));
    cursor_frame(c);
}

static void cursor_move_relative(struct cursor_state *c, int dx, int dy,
                                 uint32_t time)
{
    zwlr_virtual_pointer_v1_motion(c->ptr, time,
                                   wl_fixed_from_int(dx),
                                   wl_fixed_from_int(dy));
    cursor_frame(c);
}

static void cursor_do_action(struct cursor_state *c, int action,
                             int pressed, uint32_t time)
{
    int step = c->fine ? c->cfg->fine_move_step : c->cfg->move_step;

    switch (action) {
    case CURSOR_ACTION_UP:
        if (pressed) cursor_move_relative(c, 0, -step, time);
        break;
    case CURSOR_ACTION_DOWN:
        if (pressed) cursor_move_relative(c, 0, step, time);
        break;
    case CURSOR_ACTION_LEFT:
        if (pressed) cursor_move_relative(c, -step, 0, time);
        break;
    case CURSOR_ACTION_RIGHT:
        if (pressed) cursor_move_relative(c, step, 0, time);
        break;
    case CURSOR_ACTION_SCROLL_UP:
        /* Wayland axis values are positive downwards. */
        if (pressed) cursor_scroll(c, -c->cfg->scroll_step, time);
        break;
    case CURSOR_ACTION_SCROLL_DOWN:
        if (pressed) cursor_scroll(c, c->cfg->scroll_step, time);
        break;
    case CURSOR_ACTION_CLICK_LEFT:
        c->left_key_down = pressed;
        update_left_button(c, time);
        if (pressed && !c->hold_buttons) {
            c->left_key_down = 0;
            update_left_button(c, time);
        }
        break;
    case CURSOR_ACTION_CLICK_MIDDLE:
        c->middle_key_down = pressed;
        update_middle_button(c, time);
        if (pressed && !c->hold_buttons) {
            c->middle_key_down = 0;
            update_middle_button(c, time);
        }
        break;
    case CURSOR_ACTION_CLICK_RIGHT:
        c->right_key_down = pressed;
        update_right_button(c, time);
        if (pressed && !c->hold_buttons) {
            c->right_key_down = 0;
            update_right_button(c, time);
        }
        break;
    case CURSOR_ACTION_DRAG:
        if (!c->hold_buttons)
            break;
        if (!pressed) {
            c->drag_held = 0;
            break;
        }
        if (c->drag_held)
            break;
        c->drag_held = 1;
        c->dragging = !c->dragging;
        update_left_button(c, time);
        break;
    default:
        break;
    }
}

static void repeat_disarm(struct cursor_state *c)
{
    if (c->repeat_timer_fd < 0) return;

    struct itimerspec its;
    memset(&its, 0, sizeof(its));
    timerfd_settime(c->repeat_timer_fd, 0, &its, NULL);
}

static void repeat_arm(struct cursor_state *c, int first)
{
    if (c->repeat_timer_fd < 0 || c->repeat_action == CURSOR_ACTION_NONE)
        return;
    if (c->repeat_rate <= 0)
        return;

    int ms = first ? c->repeat_delay : 1000 / c->repeat_rate;
    if (ms <= 0) ms = 1;

    struct itimerspec its;
    memset(&its, 0, sizeof(its));
    its.it_value.tv_sec = ms / 1000;
    its.it_value.tv_nsec = (long)(ms % 1000) * 1000000L;
    timerfd_settime(c->repeat_timer_fd, 0, &its, NULL);
}

int cursor_init(struct cursor_state *c, struct zwlr_virtual_pointer_v1 *ptr,
                const struct hyprwarp_config *cfg,
                int origin_x, int origin_y, int layout_w, int layout_h)
{
    memset(c, 0, sizeof(*c));
    c->ptr = ptr;
    c->cfg = cfg;
    c->origin_x = origin_x;
    c->origin_y = origin_y;
    c->layout_w = layout_w;
    c->layout_h = layout_h;
    c->repeat_action = CURSOR_ACTION_NONE;
    c->repeat_rate = 25;
    c->repeat_delay = 600;
    c->repeat_timer_fd = timerfd_create(CLOCK_MONOTONIC,
                                        TFD_NONBLOCK | TFD_CLOEXEC);
    if (c->repeat_timer_fd < 0)
        return -1;
    return 0;
}

void cursor_destroy(struct cursor_state *c)
{
    cursor_deactivate(c);
    if (c->repeat_timer_fd >= 0) {
        close(c->repeat_timer_fd);
        c->repeat_timer_fd = -1;
    }
}

void cursor_set_screen(struct cursor_state *c, int x, int y, int w, int h)
{
    c->screen_x = x;
    c->screen_y = y;
    c->screen_w = w;
    c->screen_h = h;
}

void cursor_set_fine(struct cursor_state *c, int fine)
{
    c->fine = fine;
}

void cursor_set_repeat(struct cursor_state *c, int rate, int delay)
{
    if (rate < 0) rate = 0;
    if (rate > 1000) rate = 1000;
    if (delay < 0) delay = 0;
    if (delay > 10000) delay = 10000;
    c->repeat_rate = rate;
    c->repeat_delay = delay;
}

void cursor_set_hold_buttons(struct cursor_state *c, int hold)
{
    c->hold_buttons = hold;
}

void cursor_activate(struct cursor_state *c, int x, int y)
{
    if (!c->ptr || c->layout_w <= 0 || c->layout_h <= 0)
        return;

    c->active = 1;
    c->dragging = 0;
    c->drag_held = 0;
    c->left_key_down = c->middle_key_down = c->right_key_down = 0;
    c->left_down = c->middle_down = c->right_down = 0;
    c->repeat_action = CURSOR_ACTION_NONE;
    repeat_disarm(c);

    uint32_t gx = (uint32_t)(c->screen_x - c->origin_x + x);
    uint32_t gy = (uint32_t)(c->screen_y - c->origin_y + y);

    zwlr_virtual_pointer_v1_motion_absolute(c->ptr, now_ms(), gx, gy,
                                            (uint32_t)c->layout_w,
                                            (uint32_t)c->layout_h);
    cursor_frame(c);
}

int cursor_is_active(const struct cursor_state *c)
{
    return c->active;
}

int cursor_handle_key(struct cursor_state *c, const char *key_name,
                      int pressed, uint32_t time)
{
    if (!c->active)
        return 0;

    int action = action_for_key(c, key_name);
    if (action == CURSOR_ACTION_NONE)
        return 0;

    uint32_t t = time ? time : now_ms();

    if (!pressed) {
        if (is_button_action(action))
            cursor_do_action(c, action, 0, t);
        if (action == c->repeat_action) {
            c->repeat_action = CURSOR_ACTION_NONE;
            repeat_disarm(c);
        }
        return 1;
    }

    /* Compositors may repeat pressed events; a held drag key must toggle once. */
    if (action == CURSOR_ACTION_DRAG && c->drag_held)
        return 1;

    cursor_do_action(c, action, 1, t);

    if (is_repeatable(action)) {
        c->repeat_action = action;
        repeat_arm(c, 1);
    } else {
        c->repeat_action = CURSOR_ACTION_NONE;
        repeat_disarm(c);
    }

    return 1;
}

int cursor_has_button_down(const struct cursor_state *c)
{
    return c->left_down || c->middle_down || c->right_down;
}

int cursor_timer_fd(const struct cursor_state *c)
{
    return c->repeat_timer_fd;
}

void cursor_handle_timer(struct cursor_state *c)
{
    if (c->repeat_timer_fd < 0)
        return;

    uint64_t expirations = 0;
    ssize_t n = read(c->repeat_timer_fd, &expirations, sizeof(expirations));
    if (n != (ssize_t)sizeof(expirations)) {
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
            return;
        return;
    }

    if (!c->active || c->repeat_action == CURSOR_ACTION_NONE) {
        repeat_disarm(c);
        return;
    }

    cursor_do_action(c, c->repeat_action, 1, now_ms());
    repeat_arm(c, 0);
}

void cursor_deactivate(struct cursor_state *c)
{
    if (c->ptr && c->active) {
        uint32_t t = now_ms();
        if (c->left_down) {
            cursor_button(c, CURSOR_BTN_LEFT, 0, t);
            c->left_down = 0;
        }
        if (c->middle_down) {
            cursor_button(c, CURSOR_BTN_MIDDLE, 0, t);
            c->middle_down = 0;
        }
        if (c->right_down) {
            cursor_button(c, CURSOR_BTN_RIGHT, 0, t);
            c->right_down = 0;
        }
    }

    c->active = 0;
    c->dragging = 0;
    c->drag_held = 0;
    c->left_key_down = c->middle_key_down = c->right_key_down = 0;
    c->repeat_action = CURSOR_ACTION_NONE;
    repeat_disarm(c);
}
