# Hyprwarp

[中文文档](README_CN.md)

Hyprwarp is a hint mode tool for [Wayland](https://wayland.freedesktop.org/) compositors, inspired by [warpd](https://github.com/rvaiya/warpd).

It overlays a grid of hints on every output. Type a short label to warp the pointer there, then keep using the keyboard to move, click, drag and scroll. Mouse actions are injected directly through the `wlr-virtual-pointer` protocol, so Hyprwarp does **not** need `dotool`, `hyprctl` or a Hyprland submap.

## Features

<p align="center">
<img src="assets/demo.gif" height="500px"/>
</p>

- **Built-in cursor mode**: Warp, move, click, drag and scroll through `wlr-virtual-pointer`
- **Multi-screen support**: Automatically detects multiple outputs, each with a unique hint prefix
- **Grid-based hint tags**: Quickly narrow down a target area
- **Keyboard driven**: Vim-style mouse movement, with Shift for fine movement
- **Customizable appearance**: Customize hint background color, text color, font size and corner radius
- **Minimal configuration**: Key-value config with automatic default file generation
- **No external services**: The core workflow no longer depends on third-party services
- **Single instance**: A per-user runtime lock prevents conflicting Hyprwarp instances

## Supported Compositors

Hyprwarp requires these Wayland protocols:

- `zwlr_layer_shell_v1`
- `zwlr_virtual_pointer_manager_v1`

Tested with Hyprland; Sway, River, Wayfire, labwc and other compositors implementing the same protocols should work. GNOME and KDE are not supported because they do not expose these protocols.

## Dependencies

- `wayland-client`
- `wayland-cursor`
- `xkbcommon`
- `cairo`

`notify-send` is optional. Notifications prefer `hyprctl` when it is available and fall back to `notify-send`; both commands are guarded and silently skip when unavailable.

## User Permissions

Cursor mode reads keyboard events directly from `/dev/input/event*`. The user running Hyprwarp usually needs to join the `input` group, or configure an equivalent udev rule.

### General distributions

```bash
sudo usermod -aG input "$USER"
```

Log out of the current session and log back in for the new supplementary group to take effect.

### Check current user groups and device permissions

```bash
id
# The output should include input

ls -l /dev/input/event*
# Typically root input and crw-rw----
```

If the user is already in `input` but still cannot read the devices, check the udev permissions for those devices; containers, Flatpak, or custom udev rules may override the defaults.

### NixOS

Declare the group in the NixOS configuration:

```nix
# Replace yourname with the actual username
users.users.yourname.extraGroups = [ "input" ];
```

Then rebuild and log back in:

```bash
sudo nixos-rebuild switch
```

Do not rely on a runtime `usermod` as a permanent solution; it may be overwritten by a system rebuild.

### udev rules

If you do not want to add the user to `input`, you can create a dedicated group and use a udev rule to grant that group read access to `/dev/input/event*`. This requires maintaining your own rule; Hyprwarp only reports based on the current user's actual read access.

### Security

The `input` group can read all keyboards, mice, and other input devices. Treat it as a privileged group and only add trusted users.

## Building and Installation

### From Source

```bash
make
sudo make install
```

### Nix / NixOS

```bash
# Run directly
nix run github:bluedeep/hyprwarp

# Install in a NixOS flake configuration
# Add to your flake.nix inputs:
inputs = {
  hyprwarp.url = "github:bluedeep/hyprwarp";
  # ...
};

# Then use in your configuration:
environment.systemPackages = [
  inputs.hyprwarp.packages.${pkgs.system}.default
];
```

## Usage

1. Run `hyprwarp` directly or bind a key in your compositor (see the [Hyprland example](#hyprland-example)). Only one instance can run per user runtime; a second launch exits immediately.
2. A grid of hints appears on every output.
3. **Multi-screen mode**: The first character selects the screen, then type the two-character label. Screen prefixes are the first N unique characters of `hint_chars`.
4. **Single-screen mode**: Type the two-character label directly.
5. When the input uniquely matches a hint, the pointer warps there and Hyprwarp enters cursor mode.
6. In cursor mode:

   | Key | Action |
   | :--- | :--- |
   | `k` / `j` / `h` / `l` | Move up / down / left / right |
   | `fine_move_key` + movement key | Fine movement (default `Shift`) |
   | `q` / `space` | Left click; hold to keep the left button down |
   | `w` | Middle click; hold to keep the middle button down |
   | `e` | Right click; hold to keep the right button down |
   | `[` / `]` | Scroll up / down |
   | `v` | Toggle left-button drag |
   | `Escape` | Release held buttons and exit |

7. `on_select_cmd` runs after selection; `on_exit_cmd` runs when leaving cursor mode. Both are optional and default to sending a system notification.

## Configuration

Configuration file path: `~/.config/hyprwarp/config`

If the file doesn't exist on first run, it will be automatically created with these default values:

| Option | Default | Description |
| :--- | :--- | :--- |
| `hint_bgcolor` | `#ff555560` | Hint background color (`#RRGGBBAA`) |
| `hint_fgcolor` | `#ffffffff` | Hint text color (`#RRGGBBAA`) |
| `hint_size` | `18` | Font size in pixels (range 8-64) |
| `hint_radius` | `25` | Corner radius as percentage of height (0-100) |
| `hint_chars` | `asdfghjklqwertzxv` | Character set for hints; must contain at least one unique character per screen |
| `exit_key` | `Escape` | Key to exit (keysym name) |
| `move_up_key` | `k` | Move pointer up |
| `move_down_key` | `j` | Move pointer down |
| `move_left_key` | `h` | Move pointer left |
| `move_right_key` | `l` | Move pointer right |
| `click_left_key` | `q space` | Left button (hold to drag) |
| `click_middle_key` | `w` | Middle button (hold to drag) |
| `click_right_key` | `e` | Right button (hold to drag) |
| `scroll_up_key` | `bracketleft` | Scroll up |
| `scroll_down_key` | `bracketright` | Scroll down |
| `drag_key` | `v` | Toggle left-button drag |
| `fine_move_key` | `shift` | Modifier for fine movement (`shift`, `ctrl`, `alt`, `super`) |
| `move_step` | `30` | Normal movement step in pixels |
| `fine_move_step` | `10` | Movement step while `fine_move_key` is held |
| `scroll_step` | `15` | Scroll wheel step |
| `on_select_cmd` | notification command | Optional command after selecting a hint |
| `on_exit_cmd` | notification command | Optional command when leaving cursor mode |

Movement, click, scroll, drag and exit keys accept multiple keysym names separated by commas or whitespace. For example, `click_left_key=space q` makes both `space` and `q` press the left button. `fine_move_key` accepts modifier names instead (`shift`, `ctrl`, `alt`, `super`). Holding a click key requires the evdev grab; without `input` permission the fallback sends a quick click instead.

The default notification commands are:

```ini
on_select_cmd=if command -v hyprctl >/dev/null 2>&1; then hyprctl notify 2 3600000 "rgb(ff0000)" "ON MOUSE MODE" >/dev/null 2>&1; elif command -v notify-send >/dev/null 2>&1; then notify-send -a hyprwarp -t 3000 "ON MOUSE MODE" >/dev/null 2>&1; fi
on_exit_cmd=if command -v hyprctl >/dev/null 2>&1; then hyprctl dismissnotify >/dev/null 2>&1; elif command -v notify-send >/dev/null 2>&1; then notify-send -a hyprwarp -t 1500 "OFF MOUSE MODE" >/dev/null 2>&1; fi
```

### Command Variable Substitution

In `on_select_cmd` and `on_exit_cmd`, you can use these placeholders:

- `{screen_w}`, `{screen_h}`: Logical size of the selected screen
- `{x}`, `{y}`: Selected position relative to the selected screen
- `{scale_x}`, `{scale_y}`: Selected position normalized to the selected screen (0.0 to 1.0)
- `{global_x}`, `{global_y}`: Absolute compositor coordinates across all screens
- `{global_scale_x}`, `{global_scale_y}`: Absolute coordinates normalized to the combined layout bounding box (0.0 to 1.0)

`{global_scale_*}` accounts for negative layout origins. The virtual pointer uses the same layout-wide normalization internally.

## Hyprland Example

```ini
$mainMod = SUPER

# Launch hints mode
bind = $mainMod, semicolon, exec, hyprwarp

# Optional: hide the cursor while typing
cursor {
    hide_on_key_press = true
    inactive_timeout = 3
}
```

No `dotoold`, `dotoolc`, submap or `hyprctl` callback is required.

## Support

If you find this project helpful, consider buying me a coffee! ☕

### Donation

**AFDIAN** | **Alipay** | **WeChat Pay**
:---:|:---:|:---:
If you can't use Alipay or WeChat, you can support my work through [AFDIAN](https://afdian.com/a/bluedeep), thank you very much! [https://afdian.com/a/bluedeep](https://afdian.com/a/bluedeep) | ![Alipay QR Code](assets/alipay-qr.png) | ![WeChat Pay QR Code](assets/wechat-qr.png)

## License

Open source under MIT License. See [LICENSE](LICENSE) file for details.
