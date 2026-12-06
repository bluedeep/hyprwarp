#ifndef HYPRWARP_EVDEV_INPUT_H
#define HYPRWARP_EVDEV_INPUT_H

#include <stdint.h>
#include <xkbcommon/xkbcommon.h>

#define EVDEV_MAX_DEVICES 16

/* Modifier state delivered with each key event. */
#define EVDEV_MOD_SHIFT (1u << 0)
#define EVDEV_MOD_CTRL  (1u << 1)
#define EVDEV_MOD_ALT   (1u << 2)
#define EVDEV_MOD_SUPER (1u << 3)

typedef void (*evdev_key_cb)(const char *name, int pressed, uint32_t mods,
                             uint32_t time_ms, void *data);

int evdev_input_init(void);
void evdev_input_destroy(void);
void evdev_input_set_keymap(struct xkb_keymap *keymap);

/* 检查 /dev/input/event* 权限；无权限时只输出警告和建议命令。 */
void evdev_input_check_permissions(void);

/* 在光标模式期间独占键盘设备，避免右键菜单等 popup 抢走按键。 */
int evdev_input_grab(void);
void evdev_input_ungrab(void);
int evdev_input_is_grabbed(void);

int evdev_input_fd_count(void);
int evdev_input_fd_at(int index);
int evdev_input_handle(int index, evdev_key_cb cb, void *data);

#endif
