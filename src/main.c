/*
 * hyprwarp - A hint-based window focus/ mouse warp tool for Wayland
 * 
 * Displays a grid of hint tags on all screens, allowing users to quickly
 * move the mouse cursor by typing the corresponding label.
 * 
 * Multi-screen support: Each screen shows hints with a unique prefix character.
 * Single-screen: Uses two-character labels directly.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <signal.h>
#include <math.h>
#include <poll.h>
#include <strings.h>

#include <wayland-client.h>
#include <wayland-client-protocol.h>
#include <xkbcommon/xkbcommon.h>
#include <cairo/cairo.h>

#include "layer-shell.h"
#include "xdg-output.h"
#include "virtual-pointer.h"
#include "config.h"
#include "cursor.h"
#include "evdev_input.h"
#include "instance_lock.h"

#define MAX_HINTS 1024
#define MAX_SCREENS 8

/* Single hint tag structure */
struct hint {
    int x, y;           /* Position on screen */
    int w, h;           /* Width and height */
    char label[8];      /* Label (e.g., "as", "df") */
};

/* Screen/output information from Wayland */
struct screen_info {
    int x, y;                           /* Logical position */
    int w, h;                           /* Width and height in pixels */
    int scale;                          /* Output scale factor */
    struct wl_output *wl_output;       /* Wayland output object */
    struct zxdg_output_v1 *xdg_output;  /* XDG output for logical coords */
    struct wl_surface *wl_surface;     /* Wayland surface for rendering */
    struct zwlr_layer_surface_v1 *layer_surface;  /* Layer shell surface */
    struct wl_shm_pool *wl_pool;       /* Shared memory pool for buffer */
    size_t stride;                      /* Buffer stride (bytes per row) */
    void *data;                        /* Pointer to shared memory data */
    uint32_t output_name;              /* Wayland global name for output */
    int configured;                     /* Whether output is configured */
    struct hint hints[MAX_HINTS];      /* Hints for this screen */
    size_t nr_hints;                    /* Number of hints */
};

/* Wayland global objects */
struct wl_info {
    struct wl_display *dpy;
    struct wl_shm *shm;
    struct wl_seat *seat;
    struct wl_compositor *compositor;
    struct zwlr_virtual_pointer_manager_v1 *ptr_mgr;
    struct zwlr_virtual_pointer_v1 *ptr;
    struct zwlr_layer_shell_v1 *layer_shell;
    struct zxdg_output_manager_v1 *xdg_output_manager;
    struct wl_registry *registry;
};

/* Global state */
static struct wl_info wl = {0};
static struct screen_info screens[MAX_SCREENS];
static int nr_screens = 0;
static struct screen_info *screen = NULL;
static struct xkb_context *xkb_ctx = NULL;
static struct xkb_state *xkb_state = NULL;
static struct xkb_keymap *xkb_keymap = NULL;
static int current_screen_index = -1;
static struct wl_pointer *pointer = NULL;
static struct wl_keyboard *keyboard = NULL;
static int pointer_x = 0;
static int pointer_y = 0;
static int pointer_screen_index = -1;

/* Global surface dimensions (combined area of all screens) */
static int global_surface_w = 0;
static int global_surface_h = 0;
static int global_origin_x = 0;
static int global_origin_y = 0;

/* Configuration */
static struct hyprwarp_config config;

/* Deduplicated hint characters; the first N are also screen prefixes. */
static char unique_chars[32] = {0};
static int unique_len = 0;

/* Hint matching state */
static int match_count = 0;
static int match_screen = -1;
static int match_hint = -1;

/* Input buffer and state */
static char input_buf[32] = {0};
static int layer_configured = 0;
static int running = 1;
static int hints_hidden = 0;
static int selected_x = 0;
static int selected_y = 0;
static int selection_made = 0;
static int evdev_warning_shown = 0;
static int overlay_hidden_for_cursor = 0;

/* Virtual pointer cursor mode */
static struct cursor_state cursor = {0};

/* Forward declarations */
static void expand_cmd(const char *cmd, char *output, size_t size, int x, int y);
static void run_command(const char *cmd, int x, int y);
static void select_hint(int screen_idx, int hint_idx);
static void set_input_region_empty(void);
static int dispatch_events(void);

/* ============================================================================
 * Rendering Functions
 * ============================================================================ */

static void hex_to_rgba(const char *hex, uint8_t *r, uint8_t *g, uint8_t *b, uint8_t *a)
{
    int len = strlen(hex);
    if (len == 7 || len == 9) {
        sscanf(hex+1, "%2hhx%2hhx%2hhx", r, g, b);
        *a = len == 9 ? (uint8_t)strtol(hex+7, NULL, 16) : 255;
    } else {
        *r = *g = *b = 0;
        *a = 255;
    }
}

static void draw_text(cairo_t *cr, const char *s, int x, int y, int w, int h)
{
    cairo_text_extents_t extents;

    cairo_select_font_face(cr, "monospace", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, config.hint_size);
    cairo_text_extents(cr, s, &extents);

    cairo_move_to(cr, x + (w - extents.width) / 2, y - extents.y_bearing + (h - extents.height) / 2);
    cairo_show_text(cr, s);
}

static void render_hints_for_screen(int screen_idx)
{
    if (screen_idx < 0 || screen_idx >= nr_screens) return;
    
    struct screen_info *scr = &screens[screen_idx];
    
    uint8_t r, g, b, a;
    cairo_t *cr;

    if (!scr->data)
        return;

    cairo_surface_t *surface = cairo_image_surface_create_for_data(
        (unsigned char *)scr->data, CAIRO_FORMAT_ARGB32,
        scr->w, scr->h, scr->stride);

    cr = cairo_create(surface);

    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_rgba(cr, 0, 0, 0, 0);
    cairo_paint(cr);
    
    /* Determine screen prefix (used for multi-screen) */
    char screen_prefix = '\0';
    if (nr_screens > 1 && screen_idx < unique_len) {
        screen_prefix = unique_chars[screen_idx];
    }

    /* The overlay is kept mapped for keyboard focus, but is empty in cursor mode. */
    if (hints_hidden) {
        goto done;
    }

    /* Multi-screen with prefix input: render only matching screen */
    if (nr_screens > 1 && input_buf[0] != '\0' && input_buf[0] != screen_prefix) {
        goto done;
    }

    /* Filter and render from current screen's hints */
    int input_len = (int)strlen(input_buf);
    const char *compare = input_buf;
    int compare_len = input_len;

    if (nr_screens > 1) {
        /* Skip the screen prefix. One-character input means "show this screen". */
        compare = input_buf + 1;
        compare_len = input_len > 0 ? input_len - 1 : 0;
    }

    for (size_t i = 0; i < scr->nr_hints; i++) {
        struct hint *h = &scr->hints[i];

        if (compare_len > 0 &&
            strncmp(h->label, compare, (size_t)compare_len) != 0) {
            continue;
        }

        hex_to_rgba(config.bgcolor, &r, &g, &b, &a);
        cairo_set_source_rgba(cr, r/255.0, g/255.0, b/255.0, a/255.0);
        
        int radius = h->h * config.hint_radius / 100;
        int hx= h->x;
        int hy = h->y;
        int hw = h->w;
        int hh = h->h;
        
        if (radius > 0) {
        cairo_move_to(cr, hx + radius, hy);
        cairo_arc(cr, hx + hw - radius, hy + radius, radius, -M_PI_2, 0);
        cairo_arc(cr, hx + hw - radius, hy + hh - radius, radius, 0, M_PI_2);
        cairo_arc(cr, hx + radius, hy + hh - radius, radius, M_PI_2, M_PI);
        cairo_arc(cr, hx + radius, hy + radius, radius, M_PI, 3 * M_PI_2);
        cairo_close_path(cr);
        cairo_fill(cr);
        } else {
            cairo_rectangle(cr, hx, hy, hw, hh);
            cairo_fill(cr);
        }
        hex_to_rgba(config.fgcolor, &r, &g, &b, &a);
        cairo_set_source_rgba(cr, r/255.0, g/255.0, b/255.0, a/255.0);

        /* Build label with screen prefix */
        char full_label[8];
        if (screen_prefix) {
            full_label[0] = screen_prefix;
            strncpy(full_label + 1, h->label, sizeof(full_label) - 2);
            full_label[sizeof(full_label) - 1] = '\0';
        } else {
            strncpy(full_label, h->label, sizeof(full_label) - 1);
            full_label[sizeof(full_label) - 1] = '\0';
        }
        
        draw_text(cr, full_label, hx, hy, hw, hh);
    }

done:
    cairo_destroy(cr);
    cairo_surface_destroy(surface);

    if (scr->wl_surface && scr->wl_pool) {
        struct wl_buffer *buf = wl_shm_pool_create_buffer(scr->wl_pool, 0,
                                                          scr->w, scr->h,
                                                          scr->stride,
                                                          WL_SHM_FORMAT_ARGB8888);
        if (buf) {
            wl_surface_attach(scr->wl_surface, buf, 0, 0);
            wl_surface_damage(scr->wl_surface, 0, 0, scr->w, scr->h);
            wl_surface_commit(scr->wl_surface);
            wl_buffer_destroy(buf);
        }
    }
}

static void render_hints(void)
{
    /* Render all screens */
    for (int i = 0; i < nr_screens; i++) {
        render_hints_for_screen(i);
    }
}

static void filter_hints(void)
{
    match_count = 0;
    match_screen = -1;
    match_hint = -1;

    int input_len = (int)strlen(input_buf);
    if (input_len == 0)
        return;

    int filter_screen = 0;
    const char *compare = input_buf;
    int compare_len = input_len;

    if (nr_screens > 1) {
        /* Multi-screen: first char is the screen prefix. */
        filter_screen = -1;
        for (int s = 0; s < nr_screens && s < unique_len; s++) {
            if (input_buf[0] == unique_chars[s]) {
                filter_screen = s;
                break;
            }
        }
        if (filter_screen < 0)
            return;

        compare = input_buf + 1;
        compare_len = input_len - 1;
    }

    struct screen_info *scr = &screens[filter_screen];
    for (size_t i = 0; i < scr->nr_hints; i++) {
        if (compare_len > 0 &&
            strncmp(scr->hints[i].label, compare, (size_t)compare_len) != 0) {
            continue;
        }

        match_count++;
        match_screen = filter_screen;
        match_hint = (int)i;

        /* More than one match can never be selected; stop early. */
        if (match_count > 1)
            return;
    }
}

/* ============================================================================
 * Hint Generation
 * ============================================================================ */

static void build_unique_chars(void)
{
    memset(unique_chars, 0, sizeof(unique_chars));
    unique_len = 0;

    for (int i = 0; i < (int)strlen(config.hint_chars); i++) {
        int found = 0;
        for (int j = 0; j < unique_len; j++) {
            if (config.hint_chars[i] == unique_chars[j]) {
                found = 1;
                break;
            }
        }
        if (!found)
            unique_chars[unique_len++] = config.hint_chars[i];
    }
}

static void generate_hints(void)
{
    if (unique_len == 0)
        build_unique_chars();

    if (unique_len == 0)
        return;

    int nr = unique_len;
    int nc = unique_len;

    /* Multi-screen uses 3-char labels, need wider hint */
    int hint_w = config.hint_size * (nr_screens > 1 ? 3 : 2);
    int hint_h = (int)(config.hint_size * 1.5);

    /* Generate hints for each screen */
    for (int s = 0; s < nr_screens; s++) {
        struct screen_info *scr = &screens[s];
        
        /* Calculate cell size for even hint distribution */
        int cell_w = scr->w / nc;
        int cell_h = scr->h / nr;
        
        int colgap = cell_w - hint_w;
        int rowgap = cell_h - hint_h;
        
        if (colgap < 0) colgap = 0;
        if (rowgap < 0) rowgap = 0;

        int x_offset = (scr->w - nc * hint_w - (nc - 1) * colgap) / 2;
        int y_offset = (scr->h - nr * hint_h - (nr - 1) * rowgap) / 2;

        scr->nr_hints = 0;
        for (int i = 0; i < nc; i++) {
            for (int j = 0; j < nr; j++) {
                if (scr->nr_hints >= MAX_HINTS) break;

                struct hint *h = &scr->hints[scr->nr_hints++];
                h->x = x_offset + i * (hint_w + colgap);
                h->y = y_offset + j * (hint_h + rowgap);
                h->w = hint_w;
                h->h = hint_h;
                h->label[0] = unique_chars[i];
                h->label[1] = unique_chars[j];
                h->label[2] = 0;
            }
        }
    }
    
    filter_hints();
}

/* ============================================================================
 * Wayland Initialization
 * ============================================================================ */

static int init_shm(void)
{
    char shm_name[256];
    
    /* Create shared memory for each screen */
    for (int i = 0; i < nr_screens; i++) {
        snprintf(shm_name, sizeof(shm_name), "/hyprwarp-%d-%d", getpid(), i);
        
        int fd = shm_open(shm_name, O_CREAT | O_RDWR, 0600);
        if (fd < 0) {
            fprintf(stderr, "shm_open failed for screen %d: %s\n", i, strerror(errno));
            return -1;
        }

        size_t size = screens[i].w * screens[i].h * 4;
        if (ftruncate(fd, size) < 0) {
            fprintf(stderr, "ftruncate failed for screen %d: %s\n", i, strerror(errno));
            close(fd);
            return -1;
        }

        screens[i].data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (screens[i].data == MAP_FAILED) {
            fprintf(stderr, "mmap failed for screen %d: %s\n", i, strerror(errno));
            close(fd);
            return -1;
        }

        screens[i].wl_pool = wl_shm_create_pool(wl.shm, fd, size);
        close(fd);
        shm_unlink(shm_name);

        screens[i].stride = screens[i].w * 4;
    }
    
    return 0;
}

/* ============================================================================
 * Wayland Output Handlers
 * ============================================================================ */

static void output_handle_geometry(void *data, struct wl_output *output,
                                   int32_t x, int32_t y, int32_t physical_width,
                                   int32_t physical_height, int32_t subpixel,
                                   const char *make, const char *model,
                                   int32_t transform)
{
    (void)data; (void)output;
    (void)x; (void)y; (void)physical_width; (void)physical_height; (void)subpixel;
    (void)make; (void)model; (void)transform;
}
static void output_handle_done(void *data, struct wl_output *output)
{
    (void)data; (void)output;
}
static void output_handle_mode(void *data, struct wl_output *output,
                              uint32_t flags, int width, int height, int refresh)
{
    (void)data; (void)output; (void)refresh;
    if (flags & WL_OUTPUT_MODE_CURRENT) {
        struct screen_info *scr = data;
        scr->w = width;
        scr->h = height;
    }
}
static void output_handle_scale(void *data, struct wl_output *output, int32_t factor)
{
    (void)output;
    struct screen_info *scr = data;
    scr->scale = factor;
}

static const struct wl_output_listener output_listener = {
    .geometry = output_handle_geometry,
    .mode = output_handle_mode,
    .done = output_handle_done,
    .scale = output_handle_scale
};

static void xdg_output_handle_logical_position(void *data, struct zxdg_output_v1 *xdg_output, int32_t x, int32_t y) {
    (void)xdg_output;
    struct screen_info *scr = data;
    scr->x = x;
    scr->y = y;
}
static void xdg_output_handle_logical_size(void *data, struct zxdg_output_v1 *xdg_output, int32_t w, int32_t h) {
    (void)xdg_output;
    struct screen_info *scr = data;
    scr->w = w;
    scr->h = h;
}
static void xdg_output_handle_done(void *data, struct zxdg_output_v1 *xdg_output)
{
    (void)data; (void)xdg_output;
}
static void xdg_output_handle_name(void *data, struct zxdg_output_v1 *xdg_output, const char *name)
{
    (void)data; (void)xdg_output; (void)name;
}
static void xdg_output_handle_description(void *data, struct zxdg_output_v1 *xdg_output, const char *description)
{
    (void)data; (void)xdg_output; (void)description;
}

static const struct zxdg_output_v1_listener xdg_output_listener = {
    .logical_position = xdg_output_handle_logical_position,
    .logical_size = xdg_output_handle_logical_size,
    .done = xdg_output_handle_done,
    .name = xdg_output_handle_name,
    .description = xdg_output_handle_description,
};

/* wl_pointer event listeners */

static void pointer_handle_enter(void *data, struct wl_pointer *wl_pointer,
                                 uint32_t serial, struct wl_surface *wl_surface,
                                 wl_fixed_t sx, wl_fixed_t sy)
{
    (void)data; (void)wl_pointer; (void)serial;
    
    int found_screen = -1;
    for (int i = 0; i < nr_screens; i++) {
        if (wl_surface == screens[i].wl_surface) {
            found_screen = i;
            break;
        }
    }
    
    if (found_screen < 0) return;

    pointer_screen_index = found_screen;
    pointer_x = wl_fixed_to_int(sx);
    pointer_y = wl_fixed_to_int(sy);
}

static void pointer_handle_leave(void *data, struct wl_pointer *wl_pointer,
                                 uint32_t serial, struct wl_surface *wl_surface)
{
    (void)data; (void)wl_pointer; (void)serial; (void)wl_surface;
    pointer_screen_index = -1;
}

static void pointer_handle_motion(void *data, struct wl_pointer *wl_pointer,
                                  uint32_t time, wl_fixed_t sx, wl_fixed_t sy)
{
    (void)data; (void)wl_pointer; (void)time;
    pointer_x = wl_fixed_to_int(sx);
    pointer_y = wl_fixed_to_int(sy);

    /* Pointer coordinates are surface-local; translate them to layout space. */
    if (pointer_screen_index < 0 || pointer_screen_index >= nr_screens)
        return;

    int global_x = screens[pointer_screen_index].x + pointer_x;
    int global_y = screens[pointer_screen_index].y + pointer_y;
    for (int i = 0; i < nr_screens; i++) {
        if (global_x >= screens[i].x && global_x < screens[i].x + screens[i].w &&
            global_y >= screens[i].y && global_y < screens[i].y + screens[i].h) {
            if (current_screen_index != i) {
                current_screen_index = i;
                screen = &screens[i];
            }
            break;
        }
    }
}

static void pointer_handle_button(void *data, struct wl_pointer *pointer,
                                  uint32_t serial, uint32_t time, uint32_t button,
                                  uint32_t state)
{
    (void)data; (void)pointer; (void)serial; (void)time; (void)button; (void)state;
}

static void pointer_handle_axis(void *data, struct wl_pointer *pointer,
                                uint32_t time, uint32_t axis, wl_fixed_t value)
{
    (void)data; (void)pointer; (void)time; (void)axis; (void)value;
}

static void pointer_handle_frame(void *data, struct wl_pointer *pointer)
{
    (void)data; (void)pointer;
}

static void pointer_handle_axis_source(void *data, struct wl_pointer *pointer,
                                       uint32_t axis_source)
{
    (void)data; (void)pointer; (void)axis_source;
}

static void pointer_handle_axis_stop(void *data, struct wl_pointer *pointer,
                                      uint32_t time, uint32_t axis)
{
    (void)data; (void)pointer; (void)time; (void)axis;
}

static void pointer_handle_axis_discrete(void *data, struct wl_pointer *pointer,
                                         uint32_t axis, int32_t discrete)
{
    (void)data; (void)pointer; (void)axis; (void)discrete;
}

static const struct wl_pointer_listener pointer_listener = {
    .enter = pointer_handle_enter,
    .leave = pointer_handle_leave,
    .motion = pointer_handle_motion,
    .button = pointer_handle_button,
    .axis = pointer_handle_axis,
    .frame = pointer_handle_frame,
    .axis_source = pointer_handle_axis_source,
    .axis_stop = pointer_handle_axis_stop,
    .axis_discrete = pointer_handle_axis_discrete,
};

static void global_handler(void *data, struct wl_registry *registry,
                          uint32_t name, const char *interface, uint32_t version)
{
    (void)version;
    struct wl_info *wl = data;

    if (strcmp(interface, wl_compositor_interface.name) == 0) {
        wl->compositor = wl_registry_bind(registry, name, &wl_compositor_interface, 1);
    } else if (strcmp(interface, wl_shm_interface.name) == 0) {
        wl->shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
    } else if (strcmp(interface, wl_seat_interface.name) == 0) {
        /* seat v4 provides wl_keyboard.repeat_info */
        uint32_t bind_version = version < 4 ? version : 4;
        wl->seat = wl_registry_bind(registry, name, &wl_seat_interface, bind_version);
    } else if (strcmp(interface, wl_output_interface.name) == 0) {
        /* Add new screen to array */
        if (nr_screens < MAX_SCREENS) {
            struct screen_info *scr = &screens[nr_screens];
            scr->wl_output = wl_registry_bind(registry, name, &wl_output_interface, 2);
            scr->output_name = name;
            scr->scale = 1;
            scr->configured = 0;
            wl_output_add_listener(scr->wl_output, &output_listener, scr);
            nr_screens++;
        }
    } else if (strcmp(interface, zwlr_layer_shell_v1_interface.name) == 0) {
        wl->layer_shell = wl_registry_bind(registry, name, &zwlr_layer_shell_v1_interface, 1);
    } else if (strcmp(interface, zxdg_output_manager_v1_interface.name) == 0) {
        wl->xdg_output_manager = wl_registry_bind(registry, name, &zxdg_output_manager_v1_interface, 1);
    } else if (strcmp(interface, zwlr_virtual_pointer_manager_v1_interface.name) == 0) {
        uint32_t bind_version = version < 2 ? version : 2;
        wl->ptr_mgr = wl_registry_bind(registry, name,
                                       &zwlr_virtual_pointer_manager_v1_interface,
                                       bind_version);
    }
}

static const struct wl_registry_listener registry_listener = {
    .global = global_handler,
    .global_remove = NULL
};

/* ============================================================================
 * Keyboard Input Handling
 * ============================================================================ */

static void keyboard_handle_keymap(void *data, struct wl_keyboard *keyboard,
                                   uint32_t format, int fd, uint32_t size)
{
    (void)data; (void)keyboard;

    if (format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) {
        close(fd);
        return;
    }

    char *keymap_str = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
    if (keymap_str != MAP_FAILED) {
        struct xkb_keymap *keymap = xkb_keymap_new_from_string(xkb_ctx, keymap_str,
                                                        XKB_KEYMAP_FORMAT_TEXT_V1,
                                                        XKB_KEYMAP_COMPILE_NO_FLAGS);
        if (keymap) {
            if (xkb_state)
                xkb_state_unref(xkb_state);
            if (xkb_keymap)
                xkb_keymap_unref(xkb_keymap);
            xkb_keymap = keymap;
            xkb_state = xkb_state_new(keymap);
            evdev_input_set_keymap(xkb_keymap);
        }
        munmap(keymap_str, size);
    }
    close(fd);
}

static void keyboard_handle_enter(void *data, struct wl_keyboard *keyboard, uint32_t serial, struct wl_surface *surface, struct wl_array *keys) {
    (void)data; (void)keyboard; (void)serial; (void)keys;
    for (int i = 0; i < nr_screens; i++) {
        if (surface == screens[i].wl_surface) {
            if (current_screen_index != i) {
                current_screen_index = i;
                screen = &screens[i];
                if (!cursor_is_active(&cursor)) {
                    generate_hints();
                    render_hints();
                }
            }
            break;
        }
    }
}

static void keyboard_handle_leave(void *data, struct wl_keyboard *keyboard, uint32_t serial, struct wl_surface *surface) {
    (void)data; (void)keyboard; (void)serial; (void)surface;
}

static uint32_t current_modifier_mask(void)
{
    uint32_t mods = 0;
    if (!xkb_state)
        return 0;

    if (xkb_state_mod_name_is_active(xkb_state, XKB_MOD_NAME_SHIFT,
                                     XKB_STATE_MODS_EFFECTIVE) > 0)
        mods |= EVDEV_MOD_SHIFT;
    if (xkb_state_mod_name_is_active(xkb_state, XKB_MOD_NAME_CTRL,
                                     XKB_STATE_MODS_EFFECTIVE) > 0)
        mods |= EVDEV_MOD_CTRL;
    if (xkb_state_mod_name_is_active(xkb_state, XKB_MOD_NAME_ALT,
                                     XKB_STATE_MODS_EFFECTIVE) > 0)
        mods |= EVDEV_MOD_ALT;
    if (xkb_state_mod_name_is_active(xkb_state, XKB_MOD_NAME_LOGO,
                                     XKB_STATE_MODS_EFFECTIVE) > 0)
        mods |= EVDEV_MOD_SUPER;
    return mods;
}

static int fine_modifier_active(uint32_t mods)
{
    if (config_key_matches(config.fine_move_key, "shift") &&
        (mods & EVDEV_MOD_SHIFT))
        return 1;
    if ((config_key_matches(config.fine_move_key, "ctrl") ||
         config_key_matches(config.fine_move_key, "control")) &&
        (mods & EVDEV_MOD_CTRL))
        return 1;
    if ((config_key_matches(config.fine_move_key, "alt") ||
         config_key_matches(config.fine_move_key, "mod1")) &&
        (mods & EVDEV_MOD_ALT))
        return 1;
    if ((config_key_matches(config.fine_move_key, "super") ||
         config_key_matches(config.fine_move_key, "logo") ||
         config_key_matches(config.fine_move_key, "mod4")) &&
        (mods & EVDEV_MOD_SUPER))
        return 1;
    return 0;
}

static void update_cursor_fine(uint32_t mods)
{
    cursor_set_fine(&cursor, fine_modifier_active(mods));
}

static void keyboard_handle_modifiers(void *data, struct wl_keyboard *keyboard, uint32_t serial, uint32_t mods_depressed, uint32_t mods_latched, uint32_t mods_locked, uint32_t group) {
    (void)data; (void)keyboard; (void)serial;

    if (!xkb_state)
        return;

    xkb_state_update_mask(xkb_state, mods_depressed, mods_latched,
                          mods_locked, 0, 0, group);
    update_cursor_fine(current_modifier_mask());
}

static void keyboard_handle_repeat_info(void *data, struct wl_keyboard *keyboard,
                                       int32_t rate, int32_t delay)
{
    (void)data; (void)keyboard;
    cursor_set_repeat(&cursor, rate, delay);
}

/* An exclusive-keyboard layer surface prevents the compositor from activating
 * the window under the pointer on click. Temporarily unmap the overlays before
 * injecting a click so focus can move, then map them again to keep cursor-mode
 * keys working. Remapping needs a fresh configure before attaching a buffer. */
static int overlay_resume_pending;

static void suspend_overlay(void)
{
    overlay_resume_pending = 0;
    for (int i = 0; i < nr_screens; i++) {
        if (!screens[i].wl_surface)
            continue;
        screens[i].configured = 0;
        wl_surface_attach(screens[i].wl_surface, NULL, 0, 0);
        wl_surface_commit(screens[i].wl_surface);
    }
    if (wl.dpy)
        wl_display_flush(wl.dpy);
}

static void resume_overlay(void)
{
    overlay_resume_pending = 1;
    for (int i = 0; i < nr_screens; i++) {
        if (!screens[i].wl_surface)
            continue;
        /* Commit without a buffer to request a new configure event. */
        wl_surface_commit(screens[i].wl_surface);
    }
    if (wl.dpy)
        wl_display_flush(wl.dpy);
}

static int is_click_action(const char *name)
{
    return cursor_key_is_button(&cursor, name);
}

static void exit_cursor_mode(void)
{
    cursor_deactivate(&cursor);
    evdev_input_ungrab();
    if (wl.dpy)
        wl_display_flush(wl.dpy);
    if (selection_made)
        run_command(config.on_exit_cmd, selected_x, selected_y);
    running = 0;
}

static void handle_cursor_key(const char *name, int pressed, uint32_t time)
{
    if (pressed && config_key_matches(config.exit_key, name)) {
        exit_cursor_mode();
        return;
    }

    if (!cursor_is_active(&cursor))
        return;

    int button = is_click_action(name);
    int was_down = cursor_has_button_down(&cursor);
    /* With evdev owning the keyboard the overlay is already unmapped. Without
     * it, keep the overlay unmapped until the last button is released so a
     * held button can drag without the layer surface stealing pointer focus. */
    int manage_overlay = !overlay_hidden_for_cursor && !evdev_input_is_grabbed();
    int suspended = 0;

    if (manage_overlay && button && !was_down) {
        suspend_overlay();
        suspended = 1;
    }

    cursor_handle_key(&cursor, name, pressed, time);

    if (manage_overlay && button) {
        if (wl.dpy)
            wl_display_flush(wl.dpy);
        if (!cursor_has_button_down(&cursor) && (suspended || was_down))
            resume_overlay();
    }
}

static void evdev_key_handler(const char *name, int pressed, uint32_t mods,
                              uint32_t time, void *data)
{
    (void)data;
    update_cursor_fine(mods);
    handle_cursor_key(name, pressed, time);
}

static void keyboard_handle_key(void *data, struct wl_keyboard *keyboard,
                                uint32_t serial, uint32_t time, uint32_t key, uint32_t state)
{
    (void)data; (void)keyboard; (void)serial;

    if (!xkb_state) {
        if (state == WL_KEYBOARD_KEY_STATE_PRESSED && key == 1)
            running = 0;
        return;
    }

    /* While evdev owns the keyboards, Wayland key events are duplicates. */
    if (evdev_input_is_grabbed())
        return;

    xkb_keycode_t keycode = key + 8;
    xkb_keysym_t keysym = xkb_state_key_get_one_sym(xkb_state, keycode);
    if (keysym == XKB_KEY_NoSymbol)
        return;

    /* Config keys are matched against the unshifted keysym. */
    xkb_keysym_t binding_sym = xkb_keysym_to_lower(keysym);
    char name[64];
    xkb_keysym_get_name(binding_sym, name, sizeof(name));

    if (state == WL_KEYBOARD_KEY_STATE_RELEASED) {
        handle_cursor_key(name, 0, time);
        return;
    }

    if (state != WL_KEYBOARD_KEY_STATE_PRESSED)
        return;

    if (cursor_is_active(&cursor)) {
        handle_cursor_key(name, 1, time);
        return;
    }

    if (config_key_matches(config.exit_key, name)) {
        exit_cursor_mode();
        return;
    }

    if (strcasecmp(name, "BackSpace") == 0) {
        size_t len = strlen(input_buf);
        if (len > 0)
            input_buf[len - 1] = '\0';
        filter_hints();
        render_hints();
        return;
    }

    char utf8[8] = {0};
    int utf8_len = xkb_keysym_to_utf8(keysym, utf8, sizeof(utf8));
    if (utf8_len <= 0)
        return;

    if (strchr(config.hint_chars, utf8[0]) == NULL)
        return;

    size_t len = strlen(input_buf);
    if (len >= sizeof(input_buf) - 1)
        return;

    input_buf[len] = utf8[0];
    input_buf[len + 1] = '\0';

    filter_hints();

    if (match_count == 1) {
        select_hint(match_screen, match_hint);
        return;
    }

    if (match_count == 0) {
        /* The character did not extend any label; drop it again. */
        input_buf[len] = '\0';
        filter_hints();
    }

    render_hints();
}

static const struct wl_keyboard_listener keyboard_listener = {
    .keymap = keyboard_handle_keymap,
    .enter = keyboard_handle_enter,
    .leave = keyboard_handle_leave,
    .key = keyboard_handle_key,
    .modifiers = keyboard_handle_modifiers,
    .repeat_info = keyboard_handle_repeat_info,
};

/* ============================================================================
 * Layer Surface Handlers
 * ============================================================================ */

static void layer_surface_handle_configure(void *data, struct zwlr_layer_surface_v1 *layer_surface,
                                           uint32_t serial, uint32_t width, uint32_t height)
{
    (void)width; (void)height;
    zwlr_layer_surface_v1_ack_configure(layer_surface, serial);
    
    struct screen_info *scr = data;
    scr->configured = 1;
    
    int all_configured = 1;
    for (int i = 0; i < nr_screens; i++) {
        if (!screens[i].configured) {
            all_configured = 0;
            break;
        }
    }
    
    if (all_configured) {
        layer_configured = 1;
        if (overlay_resume_pending) {
            overlay_resume_pending = 0;
            render_hints();
            if (wl.dpy)
                wl_display_flush(wl.dpy);
        }
    }
}

static void layer_surface_handle_closed(void *data, struct zwlr_layer_surface_v1 *layer_surface)
{
    (void)data; (void)layer_surface;
    running = 0;
}

static const struct zwlr_layer_surface_v1_listener layer_surface_listener = {
    .configure = layer_surface_handle_configure,
    .closed = layer_surface_handle_closed,
};

static int create_layer_surfaces(void)
{
    if (nr_screens == 0) return -1;
    
    /* Create layer surface for each screen */
    for (int i = 0; i < nr_screens; i++) {
        screens[i].wl_surface = wl_compositor_create_surface(wl.compositor);
        if (!screens[i].wl_surface) return -1;

        screens[i].layer_surface = zwlr_layer_shell_v1_get_layer_surface(
            wl.layer_shell, screens[i].wl_surface,
            screens[i].wl_output,  /* Bind to specific output */
            ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY,
            "hyprwarp");
        
        if (!screens[i].layer_surface) {
            wl_surface_destroy(screens[i].wl_surface);
            return -1;
        }

        zwlr_layer_surface_v1_set_size(screens[i].layer_surface, screens[i].w, screens[i].h);
        zwlr_layer_surface_v1_set_anchor(screens[i].layer_surface,
                                         ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
                                         ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT);
        zwlr_layer_surface_v1_set_exclusive_zone(screens[i].layer_surface, -1);
        zwlr_layer_surface_v1_set_keyboard_interactivity(screens[i].layer_surface, 
                                                         ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE);
        zwlr_layer_surface_v1_add_listener(screens[i].layer_surface, &layer_surface_listener, &screens[i]);

        wl_surface_commit(screens[i].wl_surface);
    }
    
    return 0;
}

/* Let pointer events pass through to the application below the overlay while
 * keeping the layer surface mapped so it retains keyboard focus. */
static void set_input_region_empty(void)
{
    if (!wl.compositor)
        return;

    for (int i = 0; i < nr_screens; i++) {
        if (!screens[i].wl_surface)
            continue;

        struct wl_region *region = wl_compositor_create_region(wl.compositor);
        if (!region)
            continue;

        wl_surface_set_input_region(screens[i].wl_surface, region);
        wl_region_destroy(region);
        wl_surface_commit(screens[i].wl_surface);
    }
}

/* ============================================================================
 * Command Expansion and Mouse Movement
 * ============================================================================ */

static void replace_str(char *str, size_t size, const char *old, const char *replacement)
{
    char buf[512];
    char *p;
    
    while ((p = strstr(str, old)) != NULL) {
        size_t prefix_len = p - str;
        size_t old_len = strlen(old);
        size_t new_len = strlen(replacement);
        size_t suffix_len = strlen(p + old_len);
        
        if (prefix_len + new_len + suffix_len >= size) return;
        
        strncpy(buf, str, prefix_len);
        buf[prefix_len] = '\0';
        strcat(buf, replacement);
        strcat(buf, p + old_len);
        strcpy(str, buf);
    }
}

static void expand_cmd(const char *cmd, char *output, size_t size, int x, int y)
{
    if (!screen || size == 0) {
        if (size > 0) output[0] = '\0';
        return;
    }

    snprintf(output, size, "%s", cmd);

    char buf[64];

    snprintf(buf, sizeof(buf), "%d", screen->w);
    replace_str(output, size, "{screen_w}", buf);

    snprintf(buf, sizeof(buf), "%d", screen->h);
    replace_str(output, size, "{screen_h}", buf);

    snprintf(buf, sizeof(buf), "%d", x);
    replace_str(output, size, "{x}", buf);

    snprintf(buf, sizeof(buf), "%d", y);
    replace_str(output, size, "{y}", buf);

    if (screen->w > 0) {
        snprintf(buf, sizeof(buf), "%.3f", (double)x / screen->w);
        replace_str(output, size, "{scale_x}", buf);
    }
    if (screen->h > 0) {
        snprintf(buf, sizeof(buf), "%.3f", (double)y / screen->h);
        replace_str(output, size, "{scale_y}", buf);
    }

    /* Absolute compositor coordinates and layout-relative normalized values. */
    int global_x = screen->x + x;
    int global_y = screen->y + y;
    snprintf(buf, sizeof(buf), "%d", global_x);
    replace_str(output, size, "{global_x}", buf);

    snprintf(buf, sizeof(buf), "%d", global_y);
    replace_str(output, size, "{global_y}", buf);

    if (global_surface_w > 0) {
        snprintf(buf, sizeof(buf), "%.3f",
                 (double)(global_x - global_origin_x) / global_surface_w);
        replace_str(output, size, "{global_scale_x}", buf);
    }
    if (global_surface_h > 0) {
        snprintf(buf, sizeof(buf), "%.3f",
                 (double)(global_y - global_origin_y) / global_surface_h);
        replace_str(output, size, "{global_scale_y}", buf);
    }
}

static void run_command(const char *cmd, int x, int y)
{
    if (!cmd || cmd[0] == '\0')
        return;

    char expanded[512];
    expand_cmd(cmd, expanded, sizeof(expanded), x, y);
    int __attribute__((unused)) _res = system(expanded);
}

static void select_hint(int screen_idx, int hint_idx)
{
    if (screen_idx < 0 || screen_idx >= nr_screens)
        return;

    struct screen_info *scr = &screens[screen_idx];
    if (hint_idx < 0 || (size_t)hint_idx >= scr->nr_hints)
        return;

    struct hint *h = &scr->hints[hint_idx];
    selected_x = h->x + h->w / 2;
    selected_y = h->y + h->h / 2;
    selection_made = 1;
    screen = scr;
    current_screen_index = screen_idx;

    /* Hide the hints and stop intercepting pointer events. If evdev grabs the
     * keyboard the surfaces are unmapped below; otherwise they stay mapped to
     * keep the Wayland keyboard fallback working. */
    hints_hidden = 1;
    set_input_region_empty();
    render_hints();

    cursor_set_screen(&cursor, scr->x, scr->y, scr->w, scr->h);
    update_cursor_fine(current_modifier_mask());
    cursor_activate(&cursor, selected_x, selected_y);

    /* Popup menus can grab the compositor keyboard focus. Reading the real
     * keyboard devices keeps cursor-mode keys working while a menu is open. */
    if (evdev_input_grab() == 0) {
        /* Keyboard input no longer needs the layer surface. Unmapping it lets
         * the virtual pointer deliver held-button drags straight to the window
         * below without racing a remap. */
        cursor_set_hold_buttons(&cursor, 1);
        overlay_hidden_for_cursor = 1;
        suspend_overlay();
    } else if (!evdev_warning_shown) {
        fprintf(stderr,
                "Warning: cannot grab keyboard devices; popup menus may steal "
                "cursor keys (add your user to the 'input' group)\n");
        evdev_warning_shown = 1;
    }

    /* Make the warp visible before an optional blocking hook runs. */
    if (wl.dpy)
        wl_display_flush(wl.dpy);
    run_command(config.on_select_cmd, selected_x, selected_y);
}

/* ============================================================================
 * Main Function
 * ============================================================================ */

static void print_version(void)
{
#ifndef VERSION
#define VERSION "unknown"
#endif
    printf("hyprwarp v%s\n", VERSION);
}

static void print_help(const char *prog_name)
{
    printf("hyprwarp - A hint-based mouse warp tool for Wayland\n\n");
    printf("Usage: %s [OPTIONS]\n\n", prog_name);
    printf("Options:\n");
    printf("  -h, --help     Show this help message and exit\n");
    printf("  -v, --version  Show version information and exit\n");
    printf("\n");
    printf("After launching, a grid of hint tags appears on screen.\n");
    printf("Only one instance can run at a time.\n");
    printf("Type characters to filter hints. When a hint is uniquely matched,\n");
    printf("the pointer warps there and hyprwarp enters cursor mode.\n");
    printf("Cursor mode: k/j/h/l move, fine_move_key+k/j/h/l move finely,\n");
    printf("q/space/w/e click, [ ] scroll, v toggle drag, Escape exit.\n");
    printf("Cursor mode reads /dev/input/event*; if read permission is missing,\n");
    printf("startup prints a warning and the command to add the user to 'input'.\n");
    printf("\n");
    printf("Multi-screen: First character selects the screen (from hint_chars).\n");
    printf("\n");
    printf("Requires a compositor implementing wlr-layer-shell and\n");
    printf("wlr-virtual-pointer (Hyprland, Sway, River, Wayfire, labwc, ...).\n");
    printf("\n");
    printf("Configuration file: ~/.config/hyprwarp/config\n");
    printf("\n");
    printf("Config options:\n");
    printf("  hint_bgcolor, hint_fgcolor, hint_size, hint_radius, hint_chars\n");
    printf("  exit_key             - key to exit (default: Escape)\n");
    printf("  on_select_cmd        - optional command after hint selection\n");
    printf("  on_exit_cmd          - optional command when leaving cursor mode\n");
    printf("\n");
    printf("Available placeholders:\n");
    printf("  {screen_w}, {screen_h}   - screen dimensions\n");
    printf("  {x}, {y}                 - pixel coordinates (relative to screen)\n");
    printf("  {scale_x}, {scale_y}     - normalized coords (0.0-1.0)\n");
    printf("  {global_x}, {global_y}   - global pixel coordinates\n");
    printf("  {global_scale_x/y}       - global normalized coordinates\n");
    printf("\n");
    printf("Project page: https://github.com/bluedeep/hyprwarp\n");
}

static int dispatch_events(void)
{
    while (wl_display_prepare_read(wl.dpy) != 0) {
        if (wl_display_dispatch_pending(wl.dpy) < 0)
            return 0;
    }

    if (wl_display_flush(wl.dpy) < 0 && errno != EAGAIN)
        return 0;

    struct pollfd fds[2 + EVDEV_MAX_DEVICES];
    int evdev_count = evdev_input_fd_count();
    if (evdev_count > EVDEV_MAX_DEVICES)
        evdev_count = EVDEV_MAX_DEVICES;
    int nfds = 2 + evdev_count;

    fds[0].fd = wl_display_get_fd(wl.dpy);
    fds[0].events = POLLIN;
    fds[0].revents = 0;
    fds[1].fd = cursor_timer_fd(&cursor);
    fds[1].events = POLLIN;
    fds[1].revents = 0;

    for (int i = 0; i < evdev_count; i++) {
        fds[2 + i].fd = evdev_input_fd_at(i);
        fds[2 + i].events = POLLIN;
        fds[2 + i].revents = 0;
    }

    int ret = poll(fds, nfds, -1);
    if (ret < 0) {
        wl_display_cancel_read(wl.dpy);
        return errno == EINTR;
    }

    if (fds[0].revents & POLLIN) {
        if (wl_display_read_events(wl.dpy) < 0)
            return 0;
    } else {
        wl_display_cancel_read(wl.dpy);
        if (fds[0].revents & (POLLERR | POLLHUP))
            return 0;
    }

    if (wl_display_dispatch_pending(wl.dpy) < 0)
        return 0;

    if (fds[1].revents & POLLIN)
        cursor_handle_timer(&cursor);

    for (int i = 0; i < evdev_count; i++) {
        if (fds[2 + i].revents & (POLLIN | POLLERR | POLLHUP))
            evdev_input_handle(i, evdev_key_handler, NULL);
    }

    if (wl_display_flush(wl.dpy) < 0 && errno != EAGAIN)
        return 0;

    return 1;
}

int main(int argc, char **argv)
{
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            print_help(argv[0]);
            return 0;
        }
        if (strcmp(argv[i], "-v") == 0 || strcmp(argv[i], "--version") == 0) {
            print_version();
            return 0;
        }
        if (strcmp(argv[i], "--") == 0) {
            break;
        }
        fprintf(stderr, "Unknown option: %s\n", argv[i]);
        fprintf(stderr, "Try '%s --help' for more information.\n", argv[0]);
        return 1;
    }

    if (instance_lock_acquire() < 0)
        return 1;

    load_config(&config);

    signal(SIGINT, SIG_DFL);
    signal(SIGTERM, SIG_DFL);

    wl.dpy = wl_display_connect(NULL);
    if (!wl.dpy) {
        fprintf(stderr, "Error: cannot connect to a Wayland compositor\n");
        return 1;
    }

    /* Step 1: Collect all global objects */
    wl.registry = wl_display_get_registry(wl.dpy);
    wl_registry_add_listener(wl.registry, &registry_listener, &wl);
    wl_display_roundtrip(wl.dpy);

    if (!wl.compositor || !wl.shm || !wl.layer_shell) {
        fprintf(stderr, "Error: compositor is missing required Wayland globals\n");
        return 1;
    }
    if (!wl.seat || !wl.ptr_mgr) {
        fprintf(stderr, "Error: compositor does not support wlr-virtual-pointer\n");
        return 1;
    }

    /* Error if no screens found */
    if (nr_screens == 0) {
        fprintf(stderr, "Error: No outputs found\n");
        return 1;
    }

    /* Step 2: Create xdg_output for each screen to get logical coords */
    if (wl.xdg_output_manager) {
        for (int i = 0; i < nr_screens; i++) {
            struct zxdg_output_v1 *xdg_output = zxdg_output_manager_v1_get_xdg_output(
                wl.xdg_output_manager, screens[i].wl_output);
            screens[i].xdg_output = xdg_output;
            zxdg_output_v1_add_listener(xdg_output, &xdg_output_listener, &screens[i]);
        }
    }
    wl_display_roundtrip(wl.dpy);

    /* Step 3: Calculate the combined layout bounding box. */
    global_origin_x = screens[0].x;
    global_origin_y = screens[0].y;
    int max_x = screens[0].x + screens[0].w;
    int max_y = screens[0].y + screens[0].h;

    for (int i = 1; i < nr_screens; i++) {
        if (screens[i].x < global_origin_x) global_origin_x = screens[i].x;
        if (screens[i].y < global_origin_y) global_origin_y = screens[i].y;

        int right = screens[i].x + screens[i].w;
        int bottom = screens[i].y + screens[i].h;
        if (right > max_x) max_x = right;
        if (bottom > max_y) max_y = bottom;
    }

    global_surface_w = max_x - global_origin_x;
    global_surface_h = max_y - global_origin_y;
    if (global_surface_w <= 0 || global_surface_h <= 0) {
        fprintf(stderr, "Error: invalid output layout geometry\n");
        return 1;
    }

    screen = &screens[0];
    current_screen_index = 0;

    build_unique_chars();
    if (unique_len < nr_screens) {
        fprintf(stderr, "Error: hint_chars must contain at least %d unique characters\n",
                nr_screens);
        return 1;
    }

    wl.ptr = zwlr_virtual_pointer_manager_v1_create_virtual_pointer(wl.ptr_mgr, wl.seat);
    if (!wl.ptr) {
        fprintf(stderr, "Error: failed to create virtual pointer\n");
        return 1;
    }

    if (cursor_init(&cursor, wl.ptr, &config, global_origin_x, global_origin_y,
                    global_surface_w, global_surface_h) < 0) {
        fprintf(stderr, "Warning: key repeat is unavailable (timerfd failed)\n");
    }

    evdev_input_check_permissions();
    evdev_input_init();

    xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    if (!xkb_ctx) {
        fprintf(stderr, "Error: failed to create xkb context\n");
        return 1;
    }

    pointer = wl_seat_get_pointer(wl.seat);
    if (pointer)
        wl_pointer_add_listener(pointer, &pointer_listener, NULL);

    keyboard = wl_seat_get_keyboard(wl.seat);
    if (keyboard)
        wl_keyboard_add_listener(keyboard, &keyboard_listener, NULL);

    if (init_shm() < 0) return 1;

    if (create_layer_surfaces() < 0) return 1;

    while (!layer_configured && wl_display_dispatch(wl.dpy) != -1) {}
    if (!layer_configured) {
        fprintf(stderr, "Error: layer surfaces were not configured\n");
        return 1;
    }

    generate_hints();
    render_hints();

    fprintf(stderr, "Hint mode started. Type to filter. Press Escape to exit.\n");

    while (running && dispatch_events()) {}

    evdev_input_destroy();
    cursor_destroy(&cursor);
    if (wl.dpy)
        wl_display_flush(wl.dpy);
    if (wl.ptr)
        zwlr_virtual_pointer_v1_destroy(wl.ptr);

    for (int i = 0; i < nr_screens; i++) {
        if (screens[i].layer_surface)
            zwlr_layer_surface_v1_destroy(screens[i].layer_surface);
        if (screens[i].xdg_output)
            zxdg_output_v1_destroy(screens[i].xdg_output);
        if (screens[i].wl_surface)
            wl_surface_destroy(screens[i].wl_surface);
        if (screens[i].wl_pool)
            wl_shm_pool_destroy(screens[i].wl_pool);
        if (screens[i].wl_output)
            wl_output_destroy(screens[i].wl_output);
        if (screens[i].data && screens[i].data != MAP_FAILED) {
            munmap(screens[i].data, screens[i].w * screens[i].h * 4);
        }
    }
    if (keyboard) wl_keyboard_release(keyboard);
    if (pointer) wl_pointer_release(pointer);
    if (wl.ptr_mgr) zwlr_virtual_pointer_manager_v1_destroy(wl.ptr_mgr);
    if (xkb_state) xkb_state_unref(xkb_state);
    if (xkb_keymap) xkb_keymap_unref(xkb_keymap);
    if (xkb_ctx) xkb_context_unref(xkb_ctx);
    wl_display_disconnect(wl.dpy);
    instance_lock_release();

    return 0;
}
