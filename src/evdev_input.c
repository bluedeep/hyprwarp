/*
 * Raw evdev keyboard reader.
 *
 * Hyprland's layer-shell exclusive keyboard focus is not enough to keep keys
 * away from xdg_popup keyboard grabs (for example an application context
 * menu). During cursor mode we therefore EVIOCGRAB the real keyboard devices
 * and read their events directly. The virtual pointer is still used to inject
 * mouse actions, so the compositor sees only pointer events while a menu is
 * open.
 */

#include "evdev_input.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/types.h>
#include <unistd.h>

#include <linux/input.h>

struct evdev_device {
    int fd;
    int grabbed;
    char path[280];
    char name[128];
};

static struct evdev_device devices[EVDEV_MAX_DEVICES];
static int device_count;
static int any_grabbed;
static struct xkb_keymap *keymap;
static struct xkb_state *state;

/* Return 1 if at least one event device is readable, 0 if devices exist but
 * cannot be opened, and -1 if there are no event devices at all. */
static int input_event_access(void)
{
    DIR *dir = opendir("/dev/input");
    if (!dir)
        return -1;

    int exists = 0;
    int readable = 0;
    struct dirent *entry;

    while ((entry = readdir(dir)) != NULL) {
        if (strncmp(entry->d_name, "event", 5) != 0)
            continue;

        exists = 1;
        char path[280];
        snprintf(path, sizeof(path), "/dev/input/%s", entry->d_name);

        int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd >= 0) {
            close(fd);
            readable = 1;
            break;
        }
    }

    closedir(dir);
    if (readable)
        return 1;
    return exists ? 0 : -1;
}

static int user_has_gid(gid_t gid)
{
    if (getgid() == gid || getegid() == gid)
        return 1;

    int count = getgroups(0, NULL);
    if (count <= 0)
        return 0;

    gid_t *groups = malloc((size_t)count * sizeof(*groups));
    if (!groups)
        return 0;

    int actual = getgroups(count, groups);
    int found = 0;
    for (int i = 0; i < actual; i++) {
        if (groups[i] == gid) {
            found = 1;
            break;
        }
    }

    free(groups);
    return found;
}

static int running_on_nixos(void)
{
    return access("/etc/NIXOS", F_OK) == 0;
}

void evdev_input_check_permissions(void)
{
    if (geteuid() == 0)
        return;

    int access = input_event_access();
    if (access < 0)
        return;
    if (access > 0)
        return;

    struct passwd *pw = getpwuid(getuid());
    const char *user = pw && pw->pw_name ? pw->pw_name : getenv("USER");
    if (!user || !*user)
        return;

    struct group *input_group = getgrnam("input");
    if (!input_group) {
        fprintf(stderr,
                "Warning: cannot read /dev/input/event*, and the 'input' "
                "group does not exist; configure a udev rule instead.\n");
        return;
    }

    if (user_has_gid(input_group->gr_gid)) {
        fprintf(stderr,
                "Warning: user '%s' is in the 'input' group but cannot read "
                "/dev/input/event*; check udev permissions.\n", user);
        fprintf(stderr, "Check with:\n  ls -l /dev/input/event*\n");
        return;
    }

    fprintf(stderr,
            "Warning: user '%s' is not in the 'input' group; cursor mode "
            "will fall back to the Wayland keyboard.\n", user);
    fprintf(stderr,
            "Add the user to the group, then log out and back in:\n"
            "  sudo usermod -aG input %s\n", user);

    if (running_on_nixos()) {
        fprintf(stderr,
                "NixOS: make this persistent with\n"
                "  users.users.%s.extraGroups = [ \"input\" ];\n"
                "and run nixos-rebuild switch.\n", user);
    }
}

static int bit_is_set(const unsigned char *bits, int bit)
{
    return (bits[bit / 8] >> (bit % 8)) & 1;
}

static int device_is_keyboard(int fd)
{
    unsigned char ev_bits[(EV_MAX + 7) / 8] = {0};
    unsigned char key_bits[(KEY_MAX + 7) / 8] = {0};

    if (ioctl(fd, EVIOCGBIT(0, sizeof(ev_bits)), ev_bits) < 0)
        return 0;
    if (!bit_is_set(ev_bits, EV_KEY))
        return 0;
    if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(key_bits)), key_bits) < 0)
        return 0;

    /* Filter out power buttons, touchpads and other button-only devices. */
    return bit_is_set(key_bits, KEY_A) &&
           bit_is_set(key_bits, KEY_Z) &&
           bit_is_set(key_bits, KEY_SPACE) &&
           bit_is_set(key_bits, KEY_ENTER);
}

static int device_already_open(const char *path)
{
    for (int i = 0; i < device_count; i++) {
        if (strcmp(devices[i].path, path) == 0)
            return 1;
    }
    return 0;
}

static void scan_devices(void)
{
    DIR *dir = opendir("/dev/input");
    if (!dir)
        return;

    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        if (strncmp(entry->d_name, "event", 5) != 0)
            continue;
        if (device_count >= EVDEV_MAX_DEVICES)
            break;

        char path[280];
        snprintf(path, sizeof(path), "/dev/input/%s", entry->d_name);
        if (device_already_open(path))
            continue;

        int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0)
            continue;

        if (!device_is_keyboard(fd)) {
            close(fd);
            continue;
        }

        struct evdev_device *dev = &devices[device_count];
        memset(dev, 0, sizeof(*dev));
        dev->fd = fd;
        snprintf(dev->path, sizeof(dev->path), "%s", path);
        if (ioctl(fd, EVIOCGNAME(sizeof(dev->name) - 1), dev->name) < 0)
            snprintf(dev->name, sizeof(dev->name), "unknown");
        device_count++;
    }

    closedir(dir);
}

static void reset_xkb_state(void)
{
    if (state) {
        xkb_state_unref(state);
        state = NULL;
    }
    if (keymap)
        state = xkb_state_new(keymap);
}

static void drain_device(int fd)
{
    struct input_event ev[64];
    while (read(fd, ev, sizeof(ev)) > 0)
        ;
}

int evdev_input_init(void)
{
    memset(devices, 0, sizeof(devices));
    device_count = 0;
    any_grabbed = 0;
    keymap = NULL;
    state = NULL;
    scan_devices();
    return 0;
}

void evdev_input_set_keymap(struct xkb_keymap *new_keymap)
{
    if (keymap)
        xkb_keymap_unref(keymap);
    keymap = new_keymap ? xkb_keymap_ref(new_keymap) : NULL;
    reset_xkb_state();
}

int evdev_input_grab(void)
{
    if (any_grabbed)
        return 0;
    if (!keymap)
        return -1;

    /* Pick up keyboards that appeared after startup. */
    scan_devices();
    reset_xkb_state();

    int grabbed_count = 0;
    for (int i = 0; i < device_count; i++) {
        struct evdev_device *dev = &devices[i];
        if (dev->fd < 0)
            continue;

        if (ioctl(dev->fd, EVIOCGRAB, 1) == 0) {
            dev->grabbed = 1;
            grabbed_count++;
            /* Discard events queued before the grab. */
            drain_device(dev->fd);
        } else {
            dev->grabbed = 0;
        }
    }

    any_grabbed = grabbed_count > 0;
    return any_grabbed ? 0 : -1;
}

void evdev_input_ungrab(void)
{
    for (int i = 0; i < device_count; i++) {
        struct evdev_device *dev = &devices[i];
        if (dev->fd >= 0 && dev->grabbed) {
            ioctl(dev->fd, EVIOCGRAB, 0);
            dev->grabbed = 0;
        }
    }
    any_grabbed = 0;
    reset_xkb_state();
}

int evdev_input_is_grabbed(void)
{
    return any_grabbed;
}

int evdev_input_fd_count(void)
{
    return device_count;
}

int evdev_input_fd_at(int index)
{
    if (index < 0 || index >= device_count || !devices[index].grabbed)
        return -1;
    return devices[index].fd;
}

int evdev_input_handle(int index, evdev_key_cb cb, void *data)
{
    if (index < 0 || index >= device_count || !devices[index].grabbed)
        return 0;

    struct evdev_device *dev = &devices[index];
    struct input_event ev[64];
    ssize_t n;

    while ((n = read(dev->fd, ev, sizeof(ev))) > 0) {
        size_t count = (size_t)n / sizeof(ev[0]);
        for (size_t i = 0; i < count; i++) {
            if (ev[i].type != EV_KEY || ev[i].value == 2)
                continue;

            int pressed = ev[i].value != 0;
            xkb_keycode_t keycode = ev[i].code + 8;
            xkb_keysym_t sym = state ? xkb_state_key_get_one_sym(state, keycode)
                                     : XKB_KEY_NoSymbol;

            if (state) {
                enum xkb_key_direction direction =
                    pressed ? XKB_KEY_DOWN : XKB_KEY_UP;
                xkb_state_update_key(state, keycode, direction);
            }

            if (sym == XKB_KEY_NoSymbol)
                continue;

            char name[64];
            xkb_keysym_get_name(xkb_keysym_to_lower(sym), name, sizeof(name));
            uint32_t mods = 0;
            if (state) {
                if (xkb_state_mod_name_is_active(state, XKB_MOD_NAME_SHIFT,
                                                 XKB_STATE_MODS_EFFECTIVE) > 0)
                    mods |= EVDEV_MOD_SHIFT;
                if (xkb_state_mod_name_is_active(state, XKB_MOD_NAME_CTRL,
                                                 XKB_STATE_MODS_EFFECTIVE) > 0)
                    mods |= EVDEV_MOD_CTRL;
                if (xkb_state_mod_name_is_active(state, XKB_MOD_NAME_ALT,
                                                 XKB_STATE_MODS_EFFECTIVE) > 0)
                    mods |= EVDEV_MOD_ALT;
                if (xkb_state_mod_name_is_active(state, XKB_MOD_NAME_LOGO,
                                                 XKB_STATE_MODS_EFFECTIVE) > 0)
                    mods |= EVDEV_MOD_SUPER;
            }
            uint32_t time_ms = (uint32_t)((uint64_t)ev[i].time.tv_sec * 1000 +
                                          (uint64_t)ev[i].time.tv_usec / 1000);
            cb(name, pressed, mods, time_ms, data);
        }
    }

    if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
        close(dev->fd);
        dev->fd = -1;
        dev->grabbed = 0;
        any_grabbed = 0;
        for (int i = 0; i < device_count; i++) {
            if (devices[i].grabbed) {
                any_grabbed = 1;
                break;
            }
        }
    }
    return 0;
}

void evdev_input_destroy(void)
{
    evdev_input_ungrab();
    for (int i = 0; i < device_count; i++) {
        if (devices[i].fd >= 0)
            close(devices[i].fd);
        devices[i].fd = -1;
    }
    device_count = 0;

    if (state)
        xkb_state_unref(state);
    if (keymap)
        xkb_keymap_unref(keymap);
    state = NULL;
    keymap = NULL;
}
