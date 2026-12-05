# Changelog

## v2.1.0

跨平台：同一份源码，Windows 走 GDI/DWM，Linux 走 X11；CLI、模块、录屏、JSON 契约两端完全一致。

### 新增

- **Linux X11 原生支持**：`bash build.sh` 在 Linux 上直接产出 `build/eggy-shot`，不再需要 Wine/MinGW 交叉编译。
- `src/es_plat.h` + `src/es_compat_linux.c`：把便携模块用到的 Win32 类型与宏映射到 POSIX，补齐 UTF-8↔宽字符、`_wfopen`、文件属性、临时目录、`/proc/self/exe`、时钟与 argv；Windows 分支保持原样（`es.h` 按 `_WIN32` 分流）。
- `src/es_window_x11.c`：基于 `_NET_CLIENT_LIST` / `_NET_WM_PID` / `WM_CLASS` / `_NET_WM_NAME` 的窗口枚举；自动把编辑器主窗内最大的 GL 子窗口（`u5_online_*`）识别为 `viewport`；内置模块拆解与 `eggy-modules.ini` 语义和 Windows 版一致。
- `src/es_capture_x11.c`：四级后端链 —— `XGetImage` 直读客户窗/GL 子窗（**被别的窗口压住也能取到内容**）→ `XCompositeNameWindowPixmap`（有合成器时）→ root 屏幕抓取（按堆叠序判定遮挡）→ `XMapWindow`→抓帧→`XIconifyWindow` 的最小化恢复；沿用同一套画面就绪判定（非黑/非白比例 + 局部对比度 + 颜色分集度）。
- 多屏与 DPI：按 `XRRGetMonitors` 归显示器，DPI 读根窗口 `Xft.dpi`（缺省 96），所有矩形均为物理像素。
- `build.sh` 支持 `--linux` / `--win` 显式选择目标，Linux 分支自动检测系统 gcc 与 X11 库。
- CI 增加 Ubuntu 构建与 Linux 发行包，Release 同时产出 Windows 与 Linux 两个压缩包及 SHA256 校验。

### 变更

- 进程名默认值 `client` 两端通用（Linux 取 `/proc/<pid>/exe` 的 basename 并去掉 `.exe`）。
- 最小化策略在 Linux 上的语义：`skip` 仅在存在合成器缓存帧时有效；无合成器时会明确提示改用 `--minimized restore`。

### 已知限制

- Linux 仅支持 X11 会话（Xorg / KWin X11）；原生 Wayland 不支持。
- Windows 侧行为与 v2.0.0 保持不变，本次未在该平台上做回归构建验证（CI 会构建并在 Release 中产出 exe）。

## v2.0.0

从"能截一张图"升级为"任意窗口状态下可截任意模块、可录屏、可批量、永不卡死"的完整工具。

### 一、稳定性

- 单文件 1151 行拆成 7 个模块（`es_window` / `es_capture` / `es_image` / `es_record` / `es_util` / `es_main` + `es.h`），职责边界清晰，便于定位问题。
- **看门狗工作线程**：每个采集后端跑在独立线程上，`WaitForSingleObject` 超时即放弃该后端并继续下一个。编辑器假死（`SendMessage` 阻塞）不再把工具拖死，最多放弃 3 个线程后返回 `CAPTURE_TIMEOUT`（退出码 5）。
- **画面就绪判定重做**：由"非黑非白"单指标升级为 非黑比例 + 非白比例 + **局部对比度**（隔像素梯度均值，与 255 归一）+ 颜色分集度（12 位色位图）四重判据；预算内始终不合格则保留最佳帧并标 `capture.unstable`，同时给出各指标数值，供上层决定重试还是接受。局部对比度用无阈值的梯度均值，柔和渐变也能识别，纯色帧恒为 0。
- **后端降级链**：`PrintWindow(视窗子窗口)` → `PrintWindow(主窗)+客户区裁剪` → DWM 缩略图 → 屏幕 BitBlt →（可选）离屏停靠，逐级兜底，任一级成功即交付。
- 退出码细分（0 成功 / 1 参数 / 2 无窗口 / 3 截图失败 / 4 写出失败 / 5 看门狗超时），失败一律带结构化 `error.code` 与可读消息。
- 统一 per-monitor-v2 DPI 感知（动态 `GetDpiForWindow`），副屏、负坐标、混合缩放不再出现半屏/错位。
- 长时间录屏每 15 帧刷新窗口几何，窗口被拖动/缩放不会累积偏移。

### 二、多开

- `--list` 输出实例表：序号、pid、hwnd、进程创建时间、最小化/隐身、显示器序号、DPI、窗口与视窗尺寸。
- 新增 `--pid` 精确锁定、`--index` 按序号选、`--active` 抓前台实例。
- 同进程多窗口排序（有视窗 > 可见 > 未最小化 > 未隐身 > 面积 > pid），不指定时拿到"最像正在用的"那个。
- 新增 `--multi <目录>`：一条命令给每个实例各截一张，文件名带 `instance-N-pid`，不会串号。
- 实例身份用 pid + 进程创建时间，pid 复用也不会认错；多匹配时 JSON 给 `matched` / `ambiguous`，不静默截错。

### 三、模块拆解

- 新增 `--modules`：打印每个模块的 id、`x,y,w,h`、来源（`builtin` / `config`）。
- 新增 `--region <id>`：`viewport`（游戏视窗）、`left`/`right`、`top`/`bottom`、四角、`full`，以及 `game`/`scene`/`3d`/`canvas` 别名；名字不存在会明确提示，不再悄悄退回整窗。
- 没有 `Win32Window` 渲染子窗口时，按客户区比例估算 `viewport` 与四周面板（`--modules` 标为"估算视窗"），普通窗口也能按模块截。
- 新增 `--rect x,y,w,h --anchor client|viewport|frame|screen`：任意矩形。
- 新增 `eggy-modules.ini` 支持：自定义面板（`anchor` + `rect`，四个值都 ≤1 时按比例，自动跟随窗口缩放）。
- 坐标空间统一：所有区域都相对主窗客户区；区域落在视窗内时直接截 `Win32Window` 子窗口并按偏移裁剪，否则截主窗再裁。

### 四、录屏

- 新增 `--record`：原生 MJPEG AVI 写入（RIFF/hdrl/movi/idx1，关闭时回填所有大小与帧数），零依赖，2 GB 上限保护。
- `.mp4` 走 ffmpeg `rawvideo→libx264` 管道（`-preset veryfast -tune zerolatency`，crf 随 `--quality` 反推）；缺 ffmpeg 自动回落 `.avi` 并在 JSON `note` 说明。
- `--format seq` 输出 PNG 序列；`--fps` / `--duration` / `--frames` 控制长度与节奏（QPC 定点 sleep，不漂移）。
- 录制中某帧失败自动复用上一帧（`duplicated` 计数），视频时长不会塌。
- 新增 `--stream`：JPEG 帧流写 stdout，每帧首行 JSON 元信息 + 裸 JPEG，便于逐帧喂给视觉模型。

### 五、系统能力（最小化 / 遮挡 / 置顶 / 副屏 / 虚拟屏）

- **不打断工作**：默认路径不恢复窗口、不改位置、不抢焦点、不进 Alt-Tab。
- **最小化几何**：最小化时 `GetClientRect` 返回 0×0，改用 `GetWindowPlacement` 还原矩形减去 `AdjustWindowRectExForDpi` 的边框厚度反推客户区，尺寸与偏移都能恢复。
- 最小化默认 `--minimized skip`：只用 DWM 保留的最后一帧，全程无感；需要最新帧才 `auto`/`restore`，且用 `SW_SHOWNOACTIVATE` 还原方式，不夺前台焦点。
- DWM 缩略图离屏合成：非最小化时用 `DWM_TNP_SOURCECLIENTAREAONLY` + 客户区坐标；最小化时 DWM 只有整窗缓存帧，改为整窗 1:1 取回、按客户区偏移裁掉标题栏与边框，输出与窗口正常状态对齐。
- 屏幕 BitBlt 前用 9 点 `WindowFromPoint` 判定是否真无遮挡，避免把压在上面的窗口截进来。
- 最后手段 `--park`（显式 opt-in）：窗口临时挪到虚拟屏外截一张再还原，全程不激活。

### 六、体积与编译效率

- **单编译单元（unity build）**：新增 `src/es_build.c` 把 6 个模块顺序 include，一个 gcc 进程编完，省掉 6 次编译器启动与重复预处理；几何小工具移入 `es.h` 的 `static inline`，避免跨文件重名。
- 发布构建 `-Os + LTO + --gc-sections + -fmerge-all-constants + -fno-asynchronous-unwind-tables + strip`：Windows 11 + gcc 16.2.0 下 **89,088 字节（87 KB）**，编译+链接 **5.9 s**；同一产物逐文件编译要 12.4 s。
- 快速构建 `-O2 + strip`（unity）：123 KB / 6.6 s。
- 旧版基线（v1.1.0，`-O2 + strip`）：99 KB / 1.6 s —— 功能翻数倍，体积反而更小。
- 构建脚本重写：`--release` / `--fast` / `--clean` / `--test` / `--split`，自带 gcc 探测（`EGGY_GCC` → 仓库同级 `mingw64/` → PATH → WinGet WinLibs → MSYS2 → Linux 交叉编译器）、计时与体积汇报。
- `.bat` 强制 CRLF（`.gitattributes` 已声明），避免 LF 批处理导致 `goto` 死循环。
- CI 改为发布构建 + 内建自检 + CLI 冒烟 + 体积写入 Job Summary。

### 实机验证（Windows 11 23H2 / gcc 16.2.0 / 单显示器 120 DPI）

| 场景 | 结果 |
| --- | --- |
| `--self-test` | 5/5 PASSED |
| 前台普通窗口（cmd，经典标题栏） | `printwindow-frame`，1200×600，只含客户区、无标题栏，47 ms |
| 被另一窗口完全遮挡 | `printwindow-frame` 仍成功，内容为被遮挡窗口本身，47 ms |
| 最小化（默认 skip） | `dwm-thumbnail`，整窗取回后裁掉标题栏，1221×600，78 ms，`unstable=false` |
| 最小化 + `--minimized auto` | `printwindow-frame`，`restored=true`，63 ms |
| 窗口移到屏幕外（x≈-2400，`monitor=-1`） | `printwindow-frame` 正常出图，63 ms |
| `--region left`（无视窗窗口） | 按比例估算 151×434，尺寸与坐标正确 |
| `--rect 10,10,200,100` | 200×100，`bytes` 字段为真实文件大小 |
| `--multi` 双实例 | 2/2 成功，`instance-0/1-pid-*`，与 `--list` 序号一致 |
| `--record a.avi --fps 5 --duration 2` | AVI 头/`avih`/`idx1` 合法，10 帧，首帧 JPEG SOI，riff 大小自洽 |
| `--record a.mp4`（无 ffmpeg） | 回落 `a.avi`，`video.path` 指向真实文件，`format=avi`，`note` 说明原因 |
| `--stream --frames 4` | 4 帧 JPEG 流，约 78 KB，JSON 走 stderr |

### 兼容性

- 1.x 的全部参数与输出保持不变（`-p/-t/-o/--list/--stdout/--json/--quiet/--wait-ms/--minimized/--park/--fast/--no-thumb/--no-print/--no-verify/-i/--self-test`），旧脚本无需改动。
- JSON 新增 `capture.detail_ratio`、`capture.distinct_colors`、`capture.attempts`、`capture.failures`、`window.instance`、`window.start_time` 等字段，未删改旧字段。

## v1.1.0

- 修正一处文档描述。
