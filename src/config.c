/*
 * config.c - Configuration loading and saving
 */

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "config.h"

/* Default configuration values */
const struct hyprwarp_config default_config = {
    .bgcolor = "#ff555560",
    .fgcolor = "#ffffffff",
    .hint_size = 18,
    .hint_radius = 25,
    .hint_chars = "asdfghjklqwertzxv",
    .exit_key = "Escape",
    .move_up_key = "k",
    .move_down_key = "j",
    .move_left_key = "h",
    .move_right_key = "l",
    .click_left_key = "q space",
    .click_middle_key = "w",
    .click_right_key = "e",
    .scroll_up_key = "bracketleft",
    .scroll_down_key = "bracketright",
    .drag_key = "v",
    .fine_move_key = "shift",
    .move_step = 30,
    .fine_move_step = 10,
    .scroll_step = 15,
    .on_select_cmd = "if command -v hyprctl >/dev/null 2>&1; then hyprctl notify 2 3600000 \"rgb(ff0000)\" \"ON MOUSE MODE\" >/dev/null 2>&1; elif command -v notify-send >/dev/null 2>&1; then notify-send -a hyprwarp -t 3000 \"ON MOUSE MODE\" >/dev/null 2>&1; fi",
    .on_exit_cmd = "if command -v hyprctl >/dev/null 2>&1; then hyprctl dismissnotify >/dev/null 2>&1; elif command -v notify-send >/dev/null 2>&1; then notify-send -a hyprwarp -t 1500 \"OFF MOUSE MODE\" >/dev/null 2>&1; fi"
};

static void copy_value(char *dst, size_t size, const char *src)
{
    if (size == 0) return;
    strncpy(dst, src, size - 1);
    dst[size - 1] = '\0';
}

int config_key_matches(const char *binding, const char *key_name)
{
    if (!binding || !key_name || !*binding || !*key_name)
        return 0;

    size_t key_len = strlen(key_name);
    const char *p = binding;

    while (*p) {
        while (*p && (*p == ',' || isspace((unsigned char)*p)))
            p++;
        if (!*p)
            break;

        const char *start = p;
        while (*p && *p != ',' && !isspace((unsigned char)*p))
            p++;

        if ((size_t)(p - start) == key_len &&
            strncasecmp(start, key_name, key_len) == 0)
            return 1;
    }

    return 0;
}

int save_default_config(const char *path)
{
    FILE *f = fopen(path, "w");
    if (!f) return -1;
    
    fprintf(f, "# hyprwarp config\n");
    fprintf(f, "hint_bgcolor=%s\n", default_config.bgcolor);
    fprintf(f, "hint_fgcolor=%s\n", default_config.fgcolor);
    fprintf(f, "hint_size=%d\n", default_config.hint_size);
    fprintf(f, "hint_radius=%d\n", default_config.hint_radius);
    fprintf(f, "hint_chars=%s\n", default_config.hint_chars);
    fprintf(f, "exit_key=%s\n", default_config.exit_key);
    fprintf(f, "# Mouse movement keys (after hint selection)\n");
    fprintf(f, "move_up_key=%s\n", default_config.move_up_key);
    fprintf(f, "move_down_key=%s\n", default_config.move_down_key);
    fprintf(f, "move_left_key=%s\n", default_config.move_left_key);
    fprintf(f, "move_right_key=%s\n", default_config.move_right_key);
    fprintf(f, "# Mouse click keys (hold to drag)\n");
    fprintf(f, "click_left_key=%s\n", default_config.click_left_key);
    fprintf(f, "click_middle_key=%s\n", default_config.click_middle_key);
    fprintf(f, "click_right_key=%s\n", default_config.click_right_key);
    fprintf(f, "# Scroll wheel keys\n");
    fprintf(f, "scroll_up_key=%s\n", default_config.scroll_up_key);
    fprintf(f, "scroll_down_key=%s\n", default_config.scroll_down_key);
    fprintf(f, "# Drag toggle key\n");
    fprintf(f, "drag_key=%s\n", default_config.drag_key);
    fprintf(f, "# Fine movement modifier (shift, ctrl, alt or super)\n");
    fprintf(f, "fine_move_key=%s\n", default_config.fine_move_key);
    fprintf(f, "# Movement and scroll step sizes\n");
    fprintf(f, "move_step=%d\n", default_config.move_step);
    fprintf(f, "fine_move_step=%d\n", default_config.fine_move_step);
    fprintf(f, "scroll_step=%d\n", default_config.scroll_step);
    fprintf(f, "on_select_cmd=%s\n", default_config.on_select_cmd);
    fprintf(f, "on_exit_cmd=%s\n", default_config.on_exit_cmd);
    
    fclose(f);
    return 0;
}

int load_config(struct hyprwarp_config *cfg)
{
    char config_path[512];
    snprintf(config_path, sizeof(config_path), "%s/.config/hyprwarp/config", getenv("HOME"));
    
    FILE *f = fopen(config_path, "r");
    if (!f) {
        char dir_path[512];
        snprintf(dir_path, sizeof(dir_path), "%s/.config/hyprwarp", getenv("HOME"));
        mkdir(dir_path, 0755);
        
        if (save_default_config(config_path) < 0) {
            *cfg = default_config;
            return 0;
        }
        
        memcpy(cfg, &default_config, sizeof(*cfg));
        return 0;
    }
    
    *cfg = default_config;
    
    char line[512];
    while (fgets(line, sizeof(line), f)) {
        if (line[0] == '#' || line[0] == '\n') continue;
        
        line[strcspn(line, "\n")] = 0;
        
        char *eq = strchr(line, '=');
        if (!eq) continue;
        
        *eq = '\0';
        char *key = line;
        char *value = eq + 1;
        
        if (strcmp(key, "hint_bgcolor") == 0) {
            copy_value(cfg->bgcolor, sizeof(cfg->bgcolor), value);
        } else if (strcmp(key, "hint_fgcolor") == 0) {
            copy_value(cfg->fgcolor, sizeof(cfg->fgcolor), value);
        } else if (strcmp(key, "hint_size") == 0) {
            cfg->hint_size = atoi(value);
            if (cfg->hint_size < 8) cfg->hint_size = 8;
            if (cfg->hint_size > 64) cfg->hint_size = 64;
        } else if (strcmp(key, "hint_radius") == 0) {
            cfg->hint_radius = atoi(value);
            if (cfg->hint_radius < 0) cfg->hint_radius = 0;
            if (cfg->hint_radius > 100) cfg->hint_radius = 100;
        } else if (strcmp(key, "hint_chars") == 0) {
            copy_value(cfg->hint_chars, sizeof(cfg->hint_chars), value);
        } else if (strcmp(key, "exit_key") == 0) {
            copy_value(cfg->exit_key, sizeof(cfg->exit_key), value);
        } else if (strcmp(key, "move_up_key") == 0) {
            copy_value(cfg->move_up_key, sizeof(cfg->move_up_key), value);
        } else if (strcmp(key, "move_down_key") == 0) {
            copy_value(cfg->move_down_key, sizeof(cfg->move_down_key), value);
        } else if (strcmp(key, "move_left_key") == 0) {
            copy_value(cfg->move_left_key, sizeof(cfg->move_left_key), value);
        } else if (strcmp(key, "move_right_key") == 0) {
            copy_value(cfg->move_right_key, sizeof(cfg->move_right_key), value);
        } else if (strcmp(key, "click_left_key") == 0) {
            copy_value(cfg->click_left_key, sizeof(cfg->click_left_key), value);
        } else if (strcmp(key, "click_middle_key") == 0) {
            copy_value(cfg->click_middle_key, sizeof(cfg->click_middle_key), value);
        } else if (strcmp(key, "click_right_key") == 0) {
            copy_value(cfg->click_right_key, sizeof(cfg->click_right_key), value);
        } else if (strcmp(key, "scroll_up_key") == 0) {
            copy_value(cfg->scroll_up_key, sizeof(cfg->scroll_up_key), value);
        } else if (strcmp(key, "scroll_down_key") == 0) {
            copy_value(cfg->scroll_down_key, sizeof(cfg->scroll_down_key), value);
        } else if (strcmp(key, "drag_key") == 0) {
            copy_value(cfg->drag_key, sizeof(cfg->drag_key), value);
        } else if (strcmp(key, "fine_move_key") == 0) {
            copy_value(cfg->fine_move_key, sizeof(cfg->fine_move_key), value);
        } else if (strcmp(key, "move_step") == 0) {
            cfg->move_step = atoi(value);
            if (cfg->move_step < 1) cfg->move_step = 1;
            if (cfg->move_step > 1000) cfg->move_step = 1000;
        } else if (strcmp(key, "fine_move_step") == 0) {
            cfg->fine_move_step = atoi(value);
            if (cfg->fine_move_step < 1) cfg->fine_move_step = 1;
            if (cfg->fine_move_step > 1000) cfg->fine_move_step = 1000;
        } else if (strcmp(key, "scroll_step") == 0) {
            cfg->scroll_step = atoi(value);
            if (cfg->scroll_step < 1) cfg->scroll_step = 1;
            if (cfg->scroll_step > 100) cfg->scroll_step = 100;
        } else if (strcmp(key, "on_select_cmd") == 0) {
            copy_value(cfg->on_select_cmd, sizeof(cfg->on_select_cmd), value);
        } else if (strcmp(key, "on_exit_cmd") == 0) {
            copy_value(cfg->on_exit_cmd, sizeof(cfg->on_exit_cmd), value);
        }
    }
    fclose(f);
    return 0;
}