/*
 * cursor.h - Virtual pointer based cursor mode
 *
 * Handles relative movement, clicks, scrolling and drag toggling after a
 * hint has been selected. All actions are injected through wlr-virtual-pointer.
 */

#ifndef CURSOR_H
#define CURSOR_H

#include <stdint.h>

#include "config.h"
#include "virtual-pointer.h"

struct cursor_state {
    struct zwlr_virtual_pointer_v1 *ptr;
    const struct hyprwarp_config *cfg;

    int origin_x, origin_y;     /* Top-left corner of the layout */
    int layout_w, layout_h;     /* Size of the combined output layout */

    int screen_x, screen_y;     /* Current screen position in the layout */
    int screen_w, screen_h;     /* Current screen logical size */

    int active;
    int dragging;               /* Drag toggle state (v) */
    int drag_held;              /* Drag key currently held, suppress repeats */
    int fine;                   /* A configured fine-move modifier is held */

    /* Click keys and the resulting virtual-pointer button state. */
    int left_key_down;
    int middle_key_down;
    int right_key_down;
    int left_down;
    int middle_down;
    int right_down;
    int hold_buttons;           /* Key press holds the button until release */

    int repeat_action;
    int repeat_timer_fd;
    int repeat_rate;
    int repeat_delay;
};

/* Returns 0 on success, -1 if the repeat timer could not be created. */
int cursor_init(struct cursor_state *c, struct zwlr_virtual_pointer_v1 *ptr,
                const struct hyprwarp_config *cfg,
                int origin_x, int origin_y, int layout_w, int layout_h);
void cursor_destroy(struct cursor_state *c);

void cursor_set_screen(struct cursor_state *c, int x, int y, int w, int h);
void cursor_set_fine(struct cursor_state *c, int fine);
void cursor_set_repeat(struct cursor_state *c, int rate, int delay);

/* Hold click buttons until key release. Only safe when evdev owns the keyboard;
 * the Wayland fallback loses focus when the overlay is unmapped. */
void cursor_set_hold_buttons(struct cursor_state *c, int hold);

/* Warp to a screen-local coordinate and activate cursor mode. */
void cursor_activate(struct cursor_state *c, int x, int y);
int cursor_is_active(const struct cursor_state *c);

/* Handle a key press/release. Returns 1 when the key belongs to cursor mode. */
int cursor_handle_key(struct cursor_state *c, const char *key_name,
                      int pressed, uint32_t time);

/* True when the key resolves to a click or drag action. */
int cursor_key_is_button(const struct cursor_state *c, const char *key_name);

/* True while a virtual-pointer button is held down. */
int cursor_has_button_down(const struct cursor_state *c);

/* Timerfd used for key repeat; -1 when repeat is unavailable. */
int cursor_timer_fd(const struct cursor_state *c);
void cursor_handle_timer(struct cursor_state *c);

/* Release a held drag button and leave cursor mode. */
void cursor_deactivate(struct cursor_state *c);

#endif /* CURSOR_H */
