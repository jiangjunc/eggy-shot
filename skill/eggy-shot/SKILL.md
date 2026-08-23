---
name: eggy-shot
description: 蛋仔派对编辑器窗口截图工具。当 AI 需要在跑测与视觉验证流程中截取编辑器中央游戏视窗时使用：窗口最小化或被遮挡也能截到画面；多实例环境可按 PID/进程名精确定位；能以「PNG 字节流 + JSON 元信息」输出，供视觉模型依据 capture.unstable 与 nonblack_ratio 判定画面是否渲染就绪。
whenToUse: 在蛋仔派对编辑器的跑测与视觉验证流程中需要截图时使用：编辑器窗口最小化或被遮挡也要能截到画面；多实例环境需按 PID/进程名精确定位；需要以「PNG 字节流 + JSON 元信息」把截图交给视觉模型判定画面是否就绪（依据 capture.unstable 与 nonblack_ratio）。
---

# eggy-shot

`eggy-shot` 是系统窗口层截图工具。它优先捕获 `client.exe` Qt 主窗口中的 `Win32Window` 中央渲染子窗口，适合 AI 开发和自动跑测时观察编辑器运行效果。

## 快速参考

```text
eggy-shot [选项]
  -p, --process <name>   进程名（不含 .exe），默认 client
      --pid <pid>        精确进程 PID
  -t, --title <substr>   窗口标题子串
      --list             列出匹配窗口
      --all              配合 --list 排查全部顶层窗口
  -o, --output <path>    输出 PNG 路径
      --stdout           PNG 字节写 stdout
      --json             输出机器可读 JSON
      --minimized <skip|auto|restore>   默认 skip：屏幕外恢复截图（不打开窗口）
      --wait-ms <ms>     等待渲染超时，默认 300；实际至少轮询 1000ms
  -i, --interactive      交互菜单
  -h, --help             帮助
  -v, -V, --version      版本
```

退出码：`0` 成功，`1` 参数错误，`2` 无窗口，`3` 截图失败，`4` 写出失败。

## 行为要点

- **最小化也能不打开窗口截图（默认）**：默认 `--minimized skip` 把最小化窗口临时挪到**屏幕外**恢复渲染再截图，窗口从不出现在屏幕可见区，截图后自动还原最小化与原始位置。
- **轮询等待渲染就绪**：工具在 `--wait-ms` 预算（默认至少 1 秒）内反复捕获，直至画面非黑非白；始终只有纯色帧时，JSON 标 `unstable=true`。
- **屏幕内恢复（opt-in）**：`--minimized auto/restore` 让最小化窗口在屏幕内恢复 → 截图 → 还原（会呼出窗口），仅用于需要窗口真实可见的场景。
- **Agent 模式**：推荐 `eggy-shot --stdout --json --pid <pid> > shot.png 2> meta.json`，然后读取 meta.json 检查 `success`、`unstable`、`nonblack_ratio` 三项。

## 建议工作流

```bash
# 1. 先确认能找到视窗
eggy-shot --list

# 2. 单次截图（窗口最小化也 OK，默认屏幕外恢复不打扰用户）
eggy-shot --pid 1234 -o shot.png

# 3. Agent 模式：拿字节流 + JSON
eggy-shot --stdout --json --pid 1234 > shot.png 2> meta.json
```

## JSON 关键字段

- `capture.method`：捕获路径（`printwindow` / `dwm-thumbnail` / `restore-*` / `*-crop`）
- `capture.nonblack_ratio`：非全黑像素占比
- `capture.nonwhite_ratio`：非全白像素占比
- `capture.unstable`：始终只能截到黑/白屏时为 `true`
- `capture.restored`：`true` 表示曾临时改变窗口状态（最小化窗口做了屏幕外/屏幕内恢复），截图后已还原
- `window.viewport`：`true` 表示下钻到了中央 `Win32Window` 渲染子窗口

## 故障排查

- **全黑/全白**：工具内置白屏检测与轮询；如仍出现，优先检查 JSON `unstable` 与两个 ratio，必要时提高 `--wait-ms`。
- **找不到窗口**：检查编辑器是否启动，使用 `--list --all`，多实例时使用 `--pid`。
- **权限错误**：目标编辑器以管理员权限运行时，工具也应使用相同或更高权限。
- **写入失败**：检查输出路径，或改用 `--stdout` 走管道。

## 构建

```bash
bash build.sh
```

或：

```bat
build.bat
```

预编译二进制在 [Releases](../../releases) 下载。

## 与官方 `editor-cli` 的关系

官方 `editor-cli screenshot editor|game` 是应用内截图，依赖编辑器在线响应；`eggy-shot` 是系统窗口层截图，两者互补。
