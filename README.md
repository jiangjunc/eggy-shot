<h1 align="center">eggy-shot</h1>

<p align="center"><b>蛋仔派对编辑器 · AI 跑测流程专用的窗口截图 / 模块截图 / 录屏工具（Windows + Linux X11）</b></p>

<p align="center">
  <img src="cover.webp" alt="eggy-shot 封面" width="100%">
</p>

<p align="center">
  <img src="https://img.shields.io/badge/version-v2.0.0-FFB6C1?logo=git&logoColor=white" alt="v2.0.0">
  <a href=".github/workflows/build.yml"><img src="https://img.shields.io/badge/CI-GitHub%20Actions-2088FF?logo=githubactions&logoColor=white" alt="GitHub Actions"></a>
  <a href="#环境要求"><img src="https://img.shields.io/badge/platform-Windows%2010%2F11%20%7C%20Linux%20X11-0078D6" alt="Windows 10/11 | Linux X11"></a>
  <a href="#构建"><img src="https://img.shields.io/badge/language-C11-A8B9CC?logo=c&logoColor=white" alt="C11"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-2ea44f" alt="MIT License"></a>
  <a href="#构建"><img src="https://img.shields.io/badge/exe-%E7%BA%A687KB-6f42c1" alt="about 87 KB"></a>
</p>

> 直接在窗口层取画面：编辑器最小化、被别的窗口压住、被置顶工具挡住、放在副屏/虚拟屏上，都能**不打断你当前工作**地拿到干净截图；也能只截"左侧面板""属性面板""底部时间轴"这类单个模块，还能把这些模块录成视频。Windows 走 GDI/DWM，Linux 走 X11（XGetImage / XComposite）。

<details>
<summary><b>目录</b>（点击展开 / 收起）</summary>

- [特性](#特性)
- [环境要求](#环境要求)
- [构建](#构建)
- [集成到 AI Agent](#集成到-ai-agent)
- [快速上手](#快速上手)
- [命令行参考](#命令行参考)
- [模块拆解](#模块拆解)
- [多开实例](#多开实例)
- [录屏与帧流](#录屏与帧流)
- [AI Agent 集成](#ai-agent-集成)
- [与官方工具的对比](#与官方工具的对比)
- [原理与设计](#原理与设计)
- [故障排查](#故障排查)
- [项目结构](#项目结构)
- [许可、致谢与免责声明](#许可致谢与免责声明)

</details>

## 特性

**1. 任意窗口状态都能截，且全程无感**

- 前台、被普通窗口遮挡、被"始终置顶"窗口压住、最小化、放在另一块显示器上、显示器已拔掉的虚拟座标区，都有对应后端；
- 默认策略下**绝不恢复窗口、绝不改窗口位置、绝不抢焦点、绝不进 Alt-Tab**，桌面和任务栏全程没有痕迹；
- 需要最新帧时，可选 `--minimized auto/restore` 在屏幕内"恢复→截图→还原"，且用 `SW_SHOWNOACTIVATE` 还原方式，不夺走你的前台焦点。

**2. 按模块拆解，任意区域自由截**

- 自动从实时布局推断模块：`viewport`（游戏视窗）、`left`/`right`（左右栏）、`top`/`bottom`（上下栏）、四角、`full`；
- 没有 `Win32Window` 渲染子窗口的普通窗口，`viewport` 与四周面板按客户区比例估算（`--modules` 里标为"估算视窗"），仍然可以按模块截；
- `--modules` 打印每个模块的 id、`x,y,w,h` 与来源（`builtin` / `config`）；
- `--region <id>` 只截某个模块（名字不存在会明确提示，不会悄悄退回整窗）；`--rect x,y,w,h --anchor client|viewport|frame|screen` 截任意矩形；
- 自定义模块写进 `eggy-modules.ini`（比例写法自动跟随窗口缩放），见 [eggy-modules.ini.example](eggy-modules.ini.example)。

**3. 多开实例精确绑定**

- `--list` 一次看清所有 `client.exe` 实例：pid、hwnd、实例序号、最小化/隐身状态、所在显示器、DPI、视窗尺寸；
- `--pid` 精确锁定、`--index` 按序号选、`--active` 抓当前正在操作的那个；
- `--multi <目录>` 一条命令给每个实例各截一张，文件按 `instance-N-pid-XXX-时间戳` 命名，不会串号；
- 实例身份用 `pid + 进程创建时间` 记录，pid 复用也不会认错。

**4. 录屏**

- `--record out.avi` 原生写 MJPEG AVI（零依赖，播放器/剪辑软件直接可用）；
- `--record out.mp4` 若环境有 ffmpeg 就走 x264 管道，没有就自动回落成 `.avi`；JSON 里 `video.path` 给的是**真实落盘文件**（如 `out.avi`），`note` 说明回落原因；
- `--format seq` 输出 PNG 序列；`--stream` 把 JPEG 帧流打给 stdout（每帧首行 JSON + 裸 JPEG），方便 Agent 实时看画面；
- 录制中可以只录某个模块，也可以按帧率/时长/总帧数控制。

**5. 稳定性**

- 每个后端跑在**看门狗工作线程**上：编辑器假死（`SendMessage` 卡住）时只是超时丢掉该后端，工具本身不会被它拖死；
- 画面就绪校验用**非黑比例 + 非白比例 + 局部对比度 + 颜色分集度**四重指标，纯色/半成品加载帧会被识别为 `unstable` 并继续轮询其它后端；
- 后端失败自动降级链：`PrintWindow(视窗)` → `PrintWindow(主窗)+客户区裁剪` → DWM 缩略图 → 屏幕 BitBlt →（可选）离屏停靠；
- 最小化窗口 `GetClientRect` 返回 0×0，改用"还原矩形 − 边框厚度"反推客户区，DWM 缓存帧按整窗 1:1 取回后再裁掉标题栏/边框，画面与窗口正常状态对齐；
- 每 15 帧刷新一次窗口几何，长时间录制时窗口被拖动/缩放也不会错位；
- 统一 per-monitor DPI 感知，副屏、负坐标、已拔掉的显示器、混合缩放都不会出现坐标漂移；
- 退出码细分（`0/1/2/3/4/5`），所有失败都有结构化 `error.code` 与可读 `error.message`。

**6. 体积与编译效率**

- 单文件 exe，零运行时依赖（MinGW 静态链接到系统 DLL，不额外带 CRT）；
- **单编译单元（unity build）默认开启**：一个 gcc 进程编完 7 个模块，省掉 6 次编译器启动与重复预处理；`--split` 可切回逐文件编译，方便看单文件警告；
- 发布构建 `-Os + LTO + --gc-sections + strip`：**89,088 字节（87 KB）**，Windows 本机 5.9 s（逐文件模式 12.4 s，同一产物）；
- 快速构建 `-O2 + strip`：**约 6.6 s / 123 KB**，迭代够快；
- 旧版基线（v1.1.0，`-O2 + strip`）99 KB / 1.6 s：功能少得多，体积却更大。

## 环境要求

- **Windows 10 / 11**（依赖 DWM 合成；Windows 8.1 理论可用但未测试）或 **Linux（X11 会话）**
- **编辑器进程**：Windows 默认 `client.exe`，Linux 默认 `client`
- **Linux 运行依赖**：X11 会话（Xorg / KWin X11；原生 Wayland 暂不支持）、`libX11`、`libXcomposite`、`libXrandr`
- **构建**（仅源码构建需要）：Windows 用 MinGW-w64 GCC；Linux 用系统 gcc + X11 开发包
- **录屏 mp4**（可选）：`ffmpeg` 在 PATH 中；没有则自动回落原生 MJPEG `.avi`

## 构建

```bash
bash build.sh              # 本机原生构建（Linux 产出 build/eggy-shot）
bash build.sh --release    # 发布构建（最小体积）
bash build.sh --linux      # 强制 Linux 原生构建
bash build.sh --win        # 强制 Windows（MinGW）构建
bash build.sh --split      # 逐文件编译（仅 Windows，查单文件警告）
bash build.sh --clean      # 清理
bash build.sh --test       # 构建后自检
```

Linux 依赖（Debian/Ubuntu）：

```bash
sudo apt install build-essential libx11-dev libxcomposite-dev libxext-dev libxrandr-dev
```

Linux 上 `build.sh` 默认做原生 X11 构建；检测到 `x86_64-w64-mingw32-gcc` 时也会自动走 Windows 交叉编译，可用 `--linux` / `--win` 显式指定。

```bat
build.bat
build.bat --release --test
build.bat --split
build.bat --clean
```

产物：Windows 为 `build/eggy-shot.exe`，Linux 为 `build/eggy-shot`；脚本会打印**编译耗时与体积**。

`gcc` 探测顺序：`EGGY_GCC` 环境变量 → 仓库同级的 `mingw64/bin` → PATH → WinGet/WinLibs → MSYS2。所以把便携工具链解压到 `F:\mingw64`（与 `F:\eggy-shot` 同级）就能直接编译，不必改 PATH：

```bat
set EGGY_GCC=F:\mingw64\bin\gcc.exe   & rem 也可以显式指定
```

没有 MinGW 时可以这样装：

```bat
winget install BrechtSanders.WinLibs.POSIX.MSVCRT -e --accept-source-agreements --accept-package-agreements
```

实测（Windows 11 + MinGW-w64 gcc 16.2.0 UCRT，F 盘本地盘）：

| 构建 | 编译+链接 | exe |
| --- | --- | --- |
| 快速 `-O2+strip`（unity） | 6.6 s | 123 KB |
| 发布 `-Os+LTO+gc-sections+strip`（unity） | **5.9 s** | **87 KB**（89,088 字节） |
| 发布（`--split` 逐文件） | 12.4 s | 87 KB（产物相同） |
| 旧版 1.1.0 基线 `-O2+strip` | 1.6 s | 99 KB |
| Linux 交叉编译 mingw gcc 10.3，发布 | 4.0 s | 119 KB |

> 单编译单元比逐文件快一倍以上，体积一模一样；日常开发用快速构建，发版用 `--release`。

## 集成到 AI Agent

仓库内附 `skill/eggy-shot/SKILL.md`（工具的权威使用说明）。把它注册进所用 Agent 的 Skills 目录，或把精简指引写进项目指令文件：

```markdown
## 截图工具 eggy-shot

跑测需要视觉验证时：
- `eggy-shot --list --json` 先确认实例（多开时拿 pid / index）
- `eggy-shot --pid <pid> --region viewport --stdout --json > shot.png 2> meta.json`
- 判定：读 `capture.unstable` 与 `capture.nonblack_ratio`；`unstable=true` 视为无效画面，稍后重试
```

## 快速上手

```bash
# 1. 看看有哪些实例
eggy-shot --list

# 2. 截游戏视窗
eggy-shot -o shot.png

# 3. 多开：按 PID 精确截
eggy-shot --pid 1234 -o shot.png

# 4. 只截某个模块
eggy-shot --modules                 # 先看模块清单
eggy-shot --region left -o left.png

# 5. 任意矩形（相对客户区）
eggy-shot --rect 100,80,640,480 -o crop.png

# 6. 每个实例各截一张
eggy-shot --multi shots

# 7. 录一段 10 秒视频
eggy-shot --region viewport --record run.avi --fps 15 --duration 10

# 8. Agent：PNG 流 + JSON
eggy-shot --stdout --json --pid 1234 > shot.png 2> meta.json

# 9. 环境自检
eggy-shot --self-test
```

## 命令行参考

| 选项 | 说明 |
| --- | --- |
| `-p, --process <name>` | 进程名（不含 `.exe`），默认 `client` |
| `--pid <pid>` | 精确进程 PID（多开最可靠） |
| `-t, --title <substr>` | 窗口标题子串（大小写不敏感） |
| `--index <n>` | 按 `--list` 序号选窗口（从 0 开始） |
| `--active` | 只取前台窗口 |
| `--list` | 列出实例与窗口 |
| `--all` | 配合 `--list`，列出同进程全部顶层窗口 |
| `--modules` | 打印模块拆解（id / 坐标 / 尺寸） |
| `--region <id>` | 截指定模块，也接受 `x,y,w,h` |
| `--rect <x,y,w,h>` | 自由矩形 |
| `--anchor client\|viewport\|frame\|screen` | 矩形参照系，默认 `client` |
| `-o, --output <path>` | 输出 `.png` / `.jpg` / `.bmp`（按扩展名） |
| `--stdout` | 图片字节写 stdout（`--json` 时 JSON 走 stderr） |
| `--json` | 机器可读 JSON |
| `--multi <dir>` | 每个实例各截一张到目录 |
| `--quiet` | 不打印提示 |
| `--record <path>` | 录屏（`.avi` 原生 / `.mp4` 走 ffmpeg） |
| `--format <avi\|mp4\|seq>` | 覆盖录屏格式，`seq` 为 PNG 序列 |
| `--fps <n>` | 帧率，默认 10 |
| `--duration <sec>` | 时长，默认 5 |
| `--frames <n>` | 总帧数（优先于 `--duration`） |
| `--quality <1-100>` | JPEG 质量，默认 85 |
| `--stream` | JPEG 帧流写 stdout |
| `--minimized <skip\|auto\|restore>` | 最小化策略，默认 `skip`（只读缓存帧） |
| `--wait-ms <ms>` | 画面就绪预算，默认 900（至少 400） |
| `--timeout <ms>` | 单后端看门狗，默认 2500 |
| `--park` | 允许最后手段：窗口临时停到屏幕外再截 |
| `--fast` | 可见无遮挡时优先屏幕 BitBlt |
| `--no-thumb` / `--no-print` | 禁用对应后端 |
| `--no-verify` | 不做就绪校验，拿第一帧就用 |
| `-i, --interactive` | 交互菜单 |
| `--self-test` | 内置自检 |
| `-h`, `-v` | 帮助 / 版本 |

**退出码**：`0` 成功 · `1` 参数错误 · `2` 未找到窗口 · `3` 截图失败 · `4` 写出失败 · `5` 看门狗超时

## 模块拆解

内置模块由实时布局推断（客户区为坐标系，模块跟着窗口缩放自动更新）：

| id | 含义 |
| --- | --- |
| `full` / `client` | 整个客户区 |
| `viewport` / `center` | 中央游戏视窗（`Win32Window` 渲染子窗口） |
| `left` / `right` | 视窗左右两侧的纵向面板 |
| `top` / `bottom` | 视窗上下两条横带 |
| `left_top` / `left_bottom` / `right_top` / `right_bottom` | 四角 |
| `game` / `scene` / `3d` / `canvas` | `viewport` 的别名 |

真实布局和推断有偏差时，用 `eggy-modules.ini` 覆盖/补充（`anchor=client|viewport|frame|screen`，`rect=x,y,w,h`，四个值都 ≤1 时按比例）：

```ini
[asset_panel]
label=资源库
anchor=client
rect=0.042,0.08,0.16,0.84
```

`eggy-shot --modules` 的 `source` 字段会标明模块来自 `builtin` 还是 `config`。

## 多开实例

```bash
eggy-shot --list                 # 文本表：inst / pid / hwnd / state / size / viewport / dpi / monitor
eggy-shot --list --json          # 机器可读，含每实例的 start_time
eggy-shot --index 2 -o a.png     # 第 3 个（按列表顺序，0 起）
eggy-shot --active -o fg.png     # 当前正在操作的那个
eggy-shot --multi shots          # 全部实例各一张，文件名 instance-N 与 --index 同一套序号
```

- 排序规则：有视窗 &gt; 可见 &gt; 未最小化 &gt; 未 DWM 隐身 &gt; 面积大 &gt; pid 小，所以不指定时默认拿"最像正在用的"那个；
- 一条命令匹配到多个实例时，JSON 里 `matched`/`ambiguous` 会如实告诉你，避免默默截错。

## 录屏与帧流

```bash
eggy-shot --record run.avi --fps 10 --duration 10
eggy-shot --region viewport --record run.mp4 --fps 15 --duration 8
eggy-shot --region left --format seq --record frames
eggy-shot --stream --frames 60 > frames.bin 2> meta.json
```

- **AVI/MJPEG**：原生 RIFF 写入，带 `idx1` 索引，逐帧 JPEG（默认质量 85）；单文件到 2 GB 会自动停并给出提示。
- **MP4**：检测 PATH 与 exe 同目录的 `ffmpeg.exe`，走 `rawvideo(bgra) → libx264`；找不到就**回落成同名 `.avi`**，`note` 字段说明原因，`video.path` / `format` 给的是真实文件。
- **PNG 序列**：`frames/frame-000001.png`。
- **`--stream`**：每帧输出一行 JSON（`index/t_ms/w/h/bytes`）+ 裸 JPEG，结尾再补 `\n`，方便逐帧消费。
- 录制过程中每 15 帧刷新窗口几何；某帧失败会**复用上一帧**（`duplicated` 计数），不会让视频时长塌掉。

## AI Agent 集成

完整 JSON（截取）：

```json
{
  "tool": "eggy-shot", "version": "2.0.0", "command": "capture", "success": true,
  "window": {
    "hwnd": 107409, "pid": 12345, "instance": 0, "process": "client",
    "title": "蛋仔派对", "class": "Qt5152QWindowIcon",
    "viewport": true, "visible": true, "minimized": false, "cloaked": false,
    "foreground": true, "monitor": 0, "dpi": 120,
    "rect": [0, 0, 1100, 840], "client": [8, 31, 1092, 832],
    "viewport_rect": [270, 70, 1010, 780], "start_time": 133900000000000000
  },
  "capture": {
    "method": "printwindow-client", "region": [270, 70, 1010, 780],
    "width": 740, "height": 710, "bytes": 812345,
    "restored": false, "unstable": false, "cloaked": false,
    "attempts": 1, "failures": 0, "elapsed_ms": 42,
    "nonblack_ratio": 1.0000, "nonwhite_ratio": 0.9971,
    "detail_ratio": 0.4120, "distinct_colors": 1832
  },
  "output": { "path": "shot.png", "format": "png" },
  "matched": 1, "ambiguous": false
}
```

字段要点：

- `capture.method`：实际生效的采集路径（`printwindow-client` / `printwindow-frame` / `dwm-thumbnail` / `screen-blt` / `park-printwindow`），排查时先看它；
- `capture.unstable`：画面在预算内始终像纯色/未就绪，Agent 应当重试；
- `capture.nonblack_ratio` / `nonwhite_ratio` / `detail_ratio` / `distinct_colors`：多重就绪信号；
- `window.instance`：同一进程的第几个实例窗口，`--index` 就按这个序号；
- `window.cloaked`：窗口在别的虚拟桌面/被 DWM 隐身，此时只能尽力取缓存帧。

推荐闭环：

```python
for attempt in range(3):
    run(["eggy-shot", "--stdout", "--json", "--pid", str(pid), "--region", "viewport"])
    meta = json.loads(stderr.read())
    cap = meta.get("capture", {})
    if meta.get("success") and not cap.get("unstable") and cap.get("nonblack_ratio", 0) > 0.1:
        return stdout.read()
    time.sleep(1)
raise RuntimeError("viewport never became usable")
```

## 与官方工具的对比

蛋仔官方 `editor-cli.exe` 自带 `screenshot editor|game`，属于应用内截图（经 MCP 通道），依赖编辑器在线响应。`eggy-shot` 走系统窗口层，两者互补：

| 场景 | 推荐 |
| --- | --- |
| 编辑器在线、只要干净的游戏画面 | `$CLI screenshot game` |
| 任意状态（最小化/遮挡/置顶挡/副屏）都要截图 | `eggy-shot` |
| 只要某个面板（属性、资源、时间轴） | `eggy-shot --region ...` |
| 多实例精确截取、批量截取 | `eggy-shot --pid/--index/--multi` |
| 需要一段操作过程视频 | `eggy-shot --record` |
| AI 视觉验证闭环 | `eggy-shot --stdout --json` |

## 原理与设计

```
EnumWindows（进程名 / PID / 标题 / 前台过滤）
   └─ 找 Win32Window 渲染子窗口 → 视窗矩形（客户区坐标）
        └─ 模块拆解（内置推断 + eggy-modules.ini）
             └─ 选 surface：区域在视窗内 → 直截子窗口；否则截主窗按客户区裁剪
                  └─ 后端链（每个后端都在看门狗线程里跑）
                     1 PrintWindow(surface, PW_RENDERFULLCONTENT)
                     2 PrintWindow(主窗) + 客户区偏移裁剪
                     3 DWM 缩略图离屏合成（最小化/副屏/拔掉的显示器）
                     4 屏幕 BitBlt（可见且 9 点采样无遮挡时，最快）
                     5 离屏停靠后 PrintWindow（--park 显式开启）
                          └─ 判定：非黑/非白比例 + 局部对比度 + 颜色分集度
                               ├─ 合格 → 交付
                               └─ 不合格 → 换下一个后端 / 轮询到预算耗尽 → unstable
```

关键点：

- **坐标系**：进程按 per-monitor-v2 感知 DPI，所有矩形都是物理像素；区域统一用"主窗客户区坐标"，避免标题栏/边框在不同后端之间产生位移；
- **客户区几何**：正常窗口直接问 `GetClientRect`；最小化时它返回 0×0，于是用 `GetWindowPlacement` 的还原矩形减去 `AdjustWindowRectExForDpi` 算出的边框厚度反推，客户区尺寸与偏移都能恢复；
- **裁剪发生在工作线程里**：只把要的那块搬回来，4K 窗口也不会每帧拷 33 MB；
- **DWM 缩略图**默认用 `DWM_TNP_SOURCECLIENTAREAONLY` 让 `rcSource` 直接对客户区坐标；最小化时 DWM 只保留整窗缓存帧，改为按整窗 1:1 取回、再按客户区偏移裁掉标题栏；
- **看门狗**：`PrintWindow` 是同步 `SendMessage`，目标假死会连带卡死调用方；工作线程 + `WaitForSingleObject` 超时把这种卡死限制在"一次尝试"内，最多放弃 3 个线程后直接报 `CAPTURE_TIMEOUT`；
- **最小化**：默认只用 DWM 保留的最后一帧（`--minimized skip`），画面是"最小化前的样子"。要最新帧必须显式 `auto/restore`（`SW_SHOWNOACTIVATE` 方式还原，不抢前台焦点）。

Linux（X11）实现要点：

```
读取 _NET_CLIENT_LIST（_NET_WM_PID / WM_CLASS / _NET_WM_NAME）
   └─ 找主窗内最大的 GL 子窗口（u5_online_* 标题）→ 视窗矩形
        └─ 模块拆解（同一套内置推断 + eggy-modules.ini）
             └─ 后端链（同步执行，无额外线程）
                1 x11-window      XGetImage(客户窗/GL 子窗)；X 服务器保留窗口内容，被遮挡也能取
                2 x11-composite   XCompositeNameWindowPixmap(frame)；有合成器时可用（最小化/离屏）
                3 x11-screen      XGetImage(root)；仅当窗口可见且经堆叠序判定无遮挡
                4 x11-restore     --minimized restore：XMapWindow → 抓帧 → XIconifyWindow 还原
```

- **窗口识别**：Linux 版编辑器把整体 UI 画在 WM 客户窗里，3D 场景是一个独立子窗口（`u5_online_*`，约 1013×867），所以 `viewport` 直接取该子窗矩形，`left/right/top/bottom` 由客户区与视窗差集得出；
- **遮挡**：不依赖合成器。Xorg 会保留每个窗口的内容，`XGetImage` 在别的窗口压住时仍能拿到本窗口画面；`x11-composite` 只在检测到 `_NET_WM_CM_S0`（合成器）或 `XComposite` 可用时才加入候选；
- **最小化**：默认 `skip` 只尝试窗口/合成缓存；`restore` 通过 `XMapWindow` 短暂恢复、截完调用 `XIconifyWindow` 还原（可能与窗口管理器策略相关，不保证不闪一下）；
- **DPR**：优先读根窗口 `Xft.dpi` 资源，缺省 96；所有矩形都是物理像素；
- **进程名**：取 `/proc/<pid>/exe` 的 basename，自动去掉 `.exe`，所以 Windows 的 `client.exe` 与 Linux 的 `client` 共用默认值。

## 故障排查

| 症状 | 排查步骤 |
| --- | --- |
| 全黑/全白 | `--json` 看 `unstable`、`nonblack_ratio`、`detail_ratio`；`--wait-ms 1500` 再试；确认不是独占全屏 |
| 最小化截到旧画面 | 这是 `skip` 的设计（不打扰你）；要新帧用 `--minimized auto` |
| 最小化怎么都截不到 | `--park` 或 `--minimized auto`；也确认编辑器确实渲染过一帧（刚启动就最小化没有缓存帧） |
| 截错实例 | `--list --json` 拿 `pid`/`instance`，改用 `--pid` 或 `--index` |
| 模块坐标不对 | `--modules` 看推断结果；布局特殊就写 `eggy-modules.ini`，或用 `--rect` 硬指定 |
| 副屏/拔掉显示器黑屏 | `PrintWindow` 一般仍可用；不行时 `--park`（会把窗口临时挪到虚拟屏外再挪回） |
| 找不到窗口 | `--list --all`；编辑器以管理员运行时要同权限运行 |
| 中文乱码 | 控制台自动切 UTF-8；重定向时输出本身是 UTF-8 |
| Linux 报 `cannot open X display` | 确认 `DISPLAY`/`XAUTHORITY` 指向当前 X11 会话（`echo $DISPLAY`），不要从纯 SSH 无图形转发环境运行 |
| Linux 窗口列表为空 | 编辑器需在 X11 会话下（原生 Wayland 不支持）；`--list --all` 检查是否有 `_NET_WM_PID`；必要时 `--pid` 精确指定 |
| Linux 截到旧/黑画面 | 先 `--json` 看 `method`：`x11-window` 失败时通常是窗口刚重建；加 `--wait-ms 1500`；最小化窗口请用 `--minimized restore` |
| Linux 缩略/合成后端缺失 | 无合成器（`xprop -root _NET_WM_CM_S0` 为空）时 `x11-composite` 自动跳过，属于预期 |
| 录屏没有 mp4 | 装 ffmpeg 或把 `ffmpeg.exe` 放 exe 同目录；否则自动写 `.avi`，`video.path` 会指向那个 `.avi` |
| `build.bat` 卡住不动 / 报"找不到批处理标签" | 脚本必须用 CRLF 换行（`.gitattributes` 已声明 `*.bat text eol=crlf`）；若被工具改成 LF，用 `cmd` 打开会死循环 |
| `build.sh` 找不到 mingw 目标 | Linux/容器里优先 `x86_64-w64-mingw32-gcc`；Windows 用 `EGGY_GCC` 或把工具链放仓库同级 `mingw64/` |

## 项目结构

```
eggy-shot/
├── src/
│   ├── es.h                 # 公共类型与接口
│   ├── es_main.c            # CLI、输出格式、录屏循环、自检
│   ├── es_capture.c         # Windows 后端链、看门狗、画面质量判定
│   ├── es_window.c          # Windows 枚举/多实例/DPI/显示器/模块拆解/ini
│   ├── es_window_x11.c      # Linux X11 枚举/几何/视窗识别/模块拆解/ini
│   ├── es_capture_x11.c     # Linux X11 后端链（window/composite/screen/restore）
│   ├── es_plat.h            # Linux 侧 Win32 类型与宏的兼容层
│   ├── es_compat_linux.c    # UTF-8/宽字符、文件、时间、argv 等兼容实现
│   ├── es_image.c           # PNG/JPEG/BMP 编码
│   ├── es_record.c          # AVI(MJPEG)、ffmpeg 管道、PNG 序列、帧流
│   ├── es_util.c            # 分配/字符串/JSON/日志
│   ├── es_build.c           # 单编译单元入口（只用于编译，include 上面 7 个）
│   └── stb_image_write.c    # 编码实现单元
├── third_party/stb_image_write.h
├── skill/eggy-shot/SKILL.md # AI 技能说明（跨 Agent 兼容）
├── eggy-modules.ini.example # 自定义模块表示例
├── .github/workflows/build.yml
├── build.bat / build.sh
└── README.md
```

## 许可、致谢与免责声明

本项目采用 [MIT License](LICENSE)。

- `stb_image_write` by Sean Barrett：公共领域 / MIT 双许可（见 [third_party/stb_image_write.h](third_party/stb_image_write.h)）。
- 灵感与需求来自蛋仔派对 UGC 编辑器 AI 跑测流程。

> **免责声明**：`eggy-shot` 是社区维护的第三方工具，与蛋仔派对、网易及相关方无任何隶属、赞助或背书关系。工具调用了非公开文档化的窗口结构（`Win32Window` 子窗口），官方客户端升级后可能需要适配。截图与录屏仅用于开发、测试和个人学习目的，请遵守蛋仔派对的服务条款与相关法律法规。

---

<p align="center">由蛋仔 UGC 社区爱好者维护 · 你的 Star 是最好的支持</p>
