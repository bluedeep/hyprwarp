# Hyprwarp

[English Documentation](README.md)

Hyprwarp 是一款面向 [Wayland](https://wayland.freedesktop.org/) 合成器的提示定位（Hint Mode）工具，灵感来源于 [warpd](https://github.com/rvaiya/warpd)。

它会在屏幕上覆盖一层网格提示标签。输入简短标签即可把鼠标指针移动到目标位置，随后继续用键盘模拟鼠标的移动、点击、拖拽和滚动。

## 功能特性

<p align="center">
<img src="assets/demo.gif" height="500px"/>
</p>

- **内置鼠标模式**：通过 `wlr-virtual-pointer` 完成定位、移动、点击、拖拽和滚动
- **多屏幕支持**：自动检测多个屏幕，每块屏幕的hit tag有唯一前缀
- **基于网格的提示标签**：快速缩小目标范围
- **纯键盘操作**：Vim 风格模拟鼠标移动，支持按住 Shift 进行精细移动
- **自定义外观**：自定义hit tag的背景色、文字颜色、字体大小和圆角
- **极简配置**：键值对配置，首次运行时自动生成默认文件
- **不依赖其他服务**：核心流程不再依赖三方服务
- **单实例保护**：通过用户运行时锁避免同时运行多个实例产生冲突

## 支持的合成器

Hyprwarp 需要以下 Wayland 协议：

- `zwlr_layer_shell_v1`
- `zwlr_virtual_pointer_manager_v1`

已在 Hyprland 上测试；Sway、River、Wayfire、labwc 等实现相同协议的合成器理论上可用。GNOME 和 KDE 不暴露这些协议，因此不支持。

## 项目依赖

- `wayland-client`
- `wayland-cursor`
- `xkbcommon`
- `cairo`

`notify-send` 为可选项。通知优先使用 `hyprctl`，不可用时回退到 `notify-send`；两条命令都带可用性检查，缺失时静默跳过。

## 用户权限

鼠标模式需要从 `/dev/input/event*` 直接读取键盘事件。因此，运行 Hyprwarp 的用户通常需要加入 `input` 组，或配置等效的 udev 规则。

### 一般发行版

```bash
sudo usermod -aG input "$USER"
```

修改后必须退出当前登录会话并重新登录，新的附加组才会生效。

### 检查当前用户组和设备权限：

```bash
id
# 输出中应包含 input

ls -l /dev/input/event*
# 通常应看到 root input 和 crw-rw----
```

如果已经在 `input` 组但仍无法读取，请检查对应设备的 udev 权限；容器、Flatpak 或自定义 udev 规则可能覆盖默认权限。

### NixOS

在 NixOS 配置中声明：

```nix
# 将 yourname 替换为实际用户名
users.users.yourname.extraGroups = [ "input" ];
```

然后重建系统并重新登录：

```bash
sudo nixos-rebuild switch
```

不要把运行时 `usermod` 当作长期方案，系统重建后可能被覆盖。

### udev 规则

如果不想把用户加入 `input` 组，也可以创建专用用户组，并让 udev 为 `/dev/input/event*` 授予该组读权限。该方式需要自行维护规则；Hyprwarp 只会根据当前用户的实际读取权限给出提示。

### 安全说明

`input` 组可以读取键盘、鼠标等所有输入设备，权限较高。只应添加可信用户。

## 构建与安装

### 从源码构建

```bash
make
sudo make install
```

### Nix / NixOS

```bash
# 直接运行
nix run github:bluedeep/hyprwarp

# NixOS flake 配置中安装
# 在你的 flake.nix 中添加 input:
inputs = {
  hyprwarp.url = "github:bluedeep/hyprwarp";
  # ...
};

# 然后在配置中使用:
environment.systemPackages = [
  inputs.hyprwarp.packages.${pkgs.system}.default
];
```

## 使用方法

1. 直接运行或通过绑定快捷键启动 `hyprwarp`。同一用户运行时目录只允许一个实例，重复启动会直接退出。
2. 所有屏幕上会显示提示标签网格。
3. **多屏幕模式**：第一个字符选择屏幕，然后输入两位标签。屏幕前缀依次取 `hint_chars` 中前 N 个不重复字符。
4. **单屏幕模式**：直接输入两位标签。
5. 输入唯一匹配某个标签时，鼠标指针移动到该位置，程序进入鼠标模式。
6. 鼠标模式按键：

   | 按键 | 动作 |
   | :--- | :--- |
   | `k` / `j` / `h` / `l` | 上 / 下 / 左 / 右移动 |
   | `fine_move_key` + 移动键 | 精细移动（默认 `Shift`） |
   | `q` / `space` | 左键点击；按住时保持左键按下 |
   | `w` | 中键点击；按住时保持中键按下 |
   | `e` | 右键点击；按住时保持右键按下 |
   | `[` / `]` | 向上 / 向下滚动 |
   | `v` | 切换左键拖拽模式 |
   | `Escape` | 释放按住的按键并退出 |

7. 选中标签后执行 `on_select_cmd`；离开鼠标模式时执行 `on_exit_cmd`。两者都是可选项，默认为发送系统通知。

## 配置文件

配置文件路径：`~/.config/hyprwarp/config`

首次运行时若文件不存在，将自动创建并填充如下默认值：

| 选项 | 默认值 | 描述 |
| :--- | :--- | :--- |
| `hint_bgcolor` | `#ff555560` | 标签背景色（`#RRGGBBAA`） |
| `hint_fgcolor` | `#ffffffff` | 标签文字颜色（`#RRGGBBAA`） |
| `hint_size` | `18` | 字体大小（像素，范围 8-64） |
| `hint_radius` | `25` | 圆角半径（占高度的百分比，0-100） |
| `hint_chars` | `asdfghjklqwertzxv` | 标签字符集；唯一字符数至少等于屏幕数量 |
| `exit_key` | `Escape` | 退出按键（keysym 名称） |
| `move_up_key` | `k` | 鼠标上移 |
| `move_down_key` | `j` | 鼠标下移 |
| `move_left_key` | `h` | 鼠标左移 |
| `move_right_key` | `l` | 鼠标右移 |
| `click_left_key` | `q space` | 左键（按住可拖拽） |
| `click_middle_key` | `w` | 中键（按住可拖拽） |
| `click_right_key` | `e` | 右键（按住可拖拽） |
| `scroll_up_key` | `bracketleft` | 向上滚动 |
| `scroll_down_key` | `bracketright` | 向下滚动 |
| `drag_key` | `v` | 切换左键拖拽 |
| `fine_move_key` | `shift` | 精细移动修饰键（`shift`、`ctrl`、`alt`、`super`） |
| `move_step` | `30` | 普通移动步长（像素） |
| `fine_move_step` | `10` | 按住 `fine_move_key` 时的移动步长 |
| `scroll_step` | `15` | 滚轮步长 |
| `on_select_cmd` | 通知命令 | 选中标签后的可选命令 |
| `on_exit_cmd` | 通知命令 | 离开鼠标模式时的可选命令 |

移动、点击、滚动、拖拽和退出键支持用逗号或空格分隔多个 keysym 名称。例如 `click_left_key=space q` 表示 `space` 和 `q` 都会按下左键。`fine_move_key` 则接受修饰键名称（`shift`、`ctrl`、`alt`、`super`）。按住点击键依赖 evdev grab；没有 `input` 权限时回退路径只发送一次快速点击。

默认通知命令为：

```ini
on_select_cmd=if command -v hyprctl >/dev/null 2>&1; then hyprctl notify 2 3600000 "rgb(ff0000)" "ON MOUSE MODE" >/dev/null 2>&1; elif command -v notify-send >/dev/null 2>&1; then notify-send -a hyprwarp -t 3000 "ON MOUSE MODE" >/dev/null 2>&1; fi
on_exit_cmd=if command -v hyprctl >/dev/null 2>&1; then hyprctl dismissnotify >/dev/null 2>&1; elif command -v notify-send >/dev/null 2>&1; then notify-send -a hyprwarp -t 1500 "OFF MOUSE MODE" >/dev/null 2>&1; fi
```

### 命令变量替换

在 `on_select_cmd` 和 `on_exit_cmd` 中，可以使用以下占位符：

- `{screen_w}`, `{screen_h}`：选中屏幕的逻辑宽高
- `{x}`, `{y}`：选中位置相对当前屏幕的坐标
- `{scale_x}`, `{scale_y}`：选中位置相对当前屏幕的归一化坐标（0.0 到 1.0）
- `{global_x}`, `{global_y}`：跨所有屏幕的绝对合成器坐标
- `{global_scale_x}`, `{global_scale_y}`：相对整个布局包围盒的归一化坐标（0.0 到 1.0）

`{global_scale_*}` 会正确处理负坐标布局。虚拟指针内部使用相同的全布局归一化方式。

## 支持项目

如果您觉得这个项目对您有帮助，欢迎请我喝杯咖啡！☕

### 捐助支持

**支付宝** | **微信**
:---:|:---:
![支付宝二维码](assets/alipay-qr.png) | ![微信二维码](assets/wechat-qr.png)

## 许可证

基于 MIT 许可证开源。详见 [LICENSE](LICENSE) 文件。
