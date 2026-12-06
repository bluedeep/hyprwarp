/*
 * config.h - Configuration management
 * 
 * Handles loading and saving configuration from/to file.
 */

#ifndef CONFIG_H
#define CONFIG_H

/* Configuration structure */
struct hyprwarp_config {
    char bgcolor[16];
    char fgcolor[16];
    int hint_size;
    int hint_radius;
    char hint_chars[32];
    /* Key bindings are lists of keysym names separated by comma or whitespace. */
    char exit_key[128];
    char move_up_key[128];
    char move_down_key[128];
    char move_left_key[128];
    char move_right_key[128];
    char click_left_key[128];
    char click_middle_key[128];
    char click_right_key[128];
    char scroll_up_key[128];
    char scroll_down_key[128];
    char drag_key[128];
    /* Modifier(s) held for fine movement: shift, ctrl, alt or super. */
    char fine_move_key[128];
    int move_step;
    int fine_move_step;
    int scroll_step;
    char on_select_cmd[256];
    char on_exit_cmd[256];
};

/* Default configuration values */
extern const struct hyprwarp_config default_config;

/* Check whether key_name appears in a comma/whitespace separated binding list. */
int config_key_matches(const char *binding, const char *key_name);

/* Load configuration from file, returns 0 on success */
int load_config(struct hyprwarp_config *cfg);

/* Save default configuration to file, returns 0 on success */
int save_default_config(const char *path);

#endif /* CONFIG_H */