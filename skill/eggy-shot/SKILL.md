---
name: eggy-shot
description: 蛋仔派对编辑器窗口/模块截图与录屏工具。当 AI 在跑测与视觉验证流程中需要拿到编辑器画面时使用：支持最小化、被遮挡、被置顶窗口挡住、在副屏/虚拟屏上的窗口；可按模块（游戏视窗/左侧面板/属性面板/底部时间轴）或任意矩形截取；多开环境可按 PID/序号精确锁定并批量截图；支持 AVI/MP4 录屏与 JPEG 帧流；以「PNG 字节流 + JSON 元信息」输出，供视觉模型依据 capture.unstable / nonblack_ratio / detail_ratio 判定画面是否就绪。
whenToUse: 在蛋仔派对编辑器的跑测与视觉验证流程中需要截图或录屏时使用：编辑器最小化或被遮挡也要能取到画面；只想要某个面板而不是整窗；多开环境需按 PID 精确锁定；需要把操作过程录成视频或逐帧喂给视觉模型。
---

# eggy-shot

`eggy-shot` 是系统窗口层截图/录屏工具。Windows 下优先捕获 `client.exe` Qt 主窗口中的 `Win32Window` 中央渲染子窗口；Linux（X11）下捕获编辑器主窗内最大的 GL 子窗口（标题 `u5_online_*`）。也支持按模块、按任意矩形取画面，适合 AI 开发和自动跑测。

## 快速参考

```text
eggy-shot [选项]
  -p, --process <name>   进程名（不含 .exe），默认 client
      --pid <pid>        精确进程 PID（多开最可靠）
  -t, --title <substr>   窗口标题子串
      --index <n>        按 --list 序号选（从 0 开始）
      --active           只取前台窗口
      --list             列出实例与窗口
      --all              配合 --list 列出全部顶层窗口
      --modules          打印模块拆解（id / 坐标 / 尺寸）
      --region <id>      截某个模块：viewport|left|right|top|bottom|
                         left_top|left_bottom|right_top|right_bottom|full
                         也接受 eggy-modules.ini 自定义 id，或 x,y,w,h
      --rect x,y,w,h     自由矩形
      --anchor <name>    矩形参照系 client（默认）|viewport|frame|screen
  -o, --output <path>    输出 .png/.jpg/.bmp
      --stdout           PNG 字节写 stdout（--json 时 JSON 走 stderr）
      --json             机器可读 JSON
      --multi <dir>      每个实例各截一张到目录
      --quiet            不打印提示
      --record <path>    录屏（.avi 原生 MJPEG；.mp4 走 ffmpeg，缺失回落 .avi）
      --format <avi|mp4|seq>  覆盖录屏格式，seq = PNG 序列
      --fps <n>          默认 10
      --duration <sec>   默认 5
      --frames <n>       总帧数（优先于 --duration）
      --quality <1-100>  JPEG 质量，默认 85
      --stream           JPEG 帧流写 stdout（每帧首行 JSON + 裸 JPEG）
      --minimized <skip|auto|restore>   默认 skip：只读缓存帧，不呼出窗口
      --wait-ms <ms>     画面就绪预算，默认 900
      --timeout <ms>     单后端看门狗，默认 2500
      --park             允许窗口临时停到屏幕外再截（会短暂移窗）
      --fast             可见无遮挡时优先屏幕 BitBlt
      --no-thumb/--no-print/--no-verify   关闭对应能力
  -i, --interactive      交互菜单
      --self-test        内置自检
  -h, --help             帮助
  -v, -V, --version      版本
```

退出码：`0` 成功，`1` 参数错误，`2` 无窗口，`3` 截图失败，`4` 写出失败，`5` 看门狗超时。

## 行为要点

- **无感**：默认路径不恢复窗口、不改位置、不抢焦点；Windows 最小化时只读 DWM 保留的缓存帧（整窗取回后裁掉标题栏，画面与正常状态对齐）。
- **Linux（X11）**：不依赖合成器，`XGetImage` 直接读客户窗/GL 子窗（被别的窗口压住也能取到内容）；检测到合成器时追加 `x11-composite` 后端。窗口最小化时默认 `skip` 只试缓存，`--minimized restore` 才会 `XMapWindow` 恢复、截完 `XIconifyWindow` 还原。原生 Wayland 会话不支持。
- **模块化**：区域统一用主窗客户区坐标；区域落在游戏视窗内时直截渲染子窗口（Windows `Win32Window` / Linux `u5_online_*`），否则截主窗再裁剪。没有渲染子窗口的普通窗口按客户区比例估算 `viewport` 与四周面板（`--modules` 标为"估算视窗"，`source` 仍为 `builtin`）。
- **多实例**：`--list` 拿 `pid` 与 `instance`（0 起，与 `--index`、`--multi` 文件名同一套序号）；`--index`/`--pid`/`--active` 精确指定；`--multi` 批量。
- **就绪判定**：颜色分布 + 边缘密度 + 非黑/非白比例，纯色加载帧会标 `unstable`。
- **看门狗**：Windows 每个后端独立线程 + 超时，编辑器假死不会把工具拖死；Linux 的 X11 请求由 X 服务器独立响应，后端同步执行、按 `--wait-ms` 预算轮询。
- **进程名**：Linux 取 `/proc/<pid>/exe` 的 basename 并去掉 `.exe`，默认 `client` 同时适配两端。

## 建议工作流

```bash
# 1. 确认实例
eggy-shot --list --json

# 2. 看模块
eggy-shot --modules

# 3. 截游戏视窗（最小化也 OK，默认不改变窗口状态）
eggy-shot --pid 1234 --region viewport -o shot.png

# 4. Agent 模式：字节流 + JSON
eggy-shot --stdout --json --pid 1234 --region viewport > shot.png 2> meta.json

# 5. 录一段操作过程
eggy-shot --pid 1234 --region viewport --record run.avi --fps 10 --duration 10
```

## JSON 关键字段

- `capture.method`：`printwindow-client` / `printwindow-frame` / `dwm-thumbnail` / `screen-blt` / `park-printwindow`
- `capture.unstable`：预算内始终像纯色/未就绪，应重试
- `capture.nonblack_ratio` / `nonwhite_ratio` / `detail_ratio` / `distinct_colors`：就绪信号
- `capture.attempts` / `failures` / `elapsed_ms`：稳定性诊断
- `window.instance`：实例序号；`window.cloaked`：在别的虚拟桌面
- `window.viewport_rect`：视窗在客户区中的位置（就是 `--region viewport` 的来源）

## 故障排查

- **全黑/全白**：看 `unstable` 与三个 ratio；`--wait-ms 1500`；确认不是独占全屏。
- **最小化截到旧画面**：`skip` 取的是最小化前最后一帧；要新帧用 `--minimized auto`（会短暂呼出，但不抢焦点）。
- **模块不对**：`--modules` 核对（`rect` 列为 `x,y,w,h`）；`--region` 名字不存在会提示并退回整窗；特殊布局写 `eggy-modules.ini`（比例写法），或用 `--rect` 硬指定。
- **多开截错**：用 `--pid` 或 `--index`，别只靠 `--process`；JSON 里 `matched>1` 且 `ambiguous=true` 说明命令有歧义。
- **录屏想拿 mp4 却得到 avi**：环境没有 ffmpeg，`note` 会说明；`video.path`/`format` 给的是真实落盘文件。
- **副屏/拔显示器黑屏**：先 `--park`。
- **权限**：编辑器以管理员运行时，工具也要同权限。

## 与官方 `editor-cli` 的关系

官方 `editor-cli screenshot editor|game` 是应用内截图，依赖编辑器在线响应；`eggy-shot` 是系统窗口层截图/录屏，两者互补。

## 构建

```bash
bash build.sh --release
```

或：

```bat
build.bat --release --test
```

默认单编译单元（约 6 s / 87 KB）；要看单文件警告用 `--split`。工具链可用 `EGGY_GCC` 指定，或放在仓库同级 `mingw64/`。

预编译二进制在 [Releases](../../releases) 下载。
