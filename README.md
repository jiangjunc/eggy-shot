<h1 align="center">eggy-shot</h1>

<p align="center"><b>蛋仔派对编辑器 · AI 跑测流程专用的 Windows 窗口截图工具</b></p>

<p align="center">
  <img src="cover.png" alt="eggy-shot 封面" width="100%">
</p>

<p align="center">
  <img src="https://img.shields.io/badge/version-v1.1.0-FFB6C1?logo=git&logoColor=white" alt="v1.1.0">
  <a href=".github/workflows/build.yml"><img src="https://img.shields.io/badge/CI-GitHub%20Actions-2088FF?logo=githubactions&logoColor=white" alt="GitHub Actions"></a>
  <a href="#环境要求"><img src="https://img.shields.io/badge/platform-Windows%2010%2F11-0078D6?logo=windows&logoColor=white" alt="Windows 10/11"></a>
  <a href="#安装"><img src="https://img.shields.io/badge/language-C11-A8B9CC?logo=c&logoColor=white" alt="C11"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-2ea44f" alt="MIT License"></a>
</p>

> 通过 Win32 API 在系统窗口层捕获蛋仔派对编辑器的中央游戏视窗。窗口在前台、被遮挡或最小化时都能拿到画面。

<details>
<summary><b>目录</b>（点击展开 / 收起）</summary>

- [特性](#特性)
- [环境要求](#环境要求)
- [安装](#安装)
- [集成 Skill 到 AI Agent](#集成-skill-到-ai-agent)
- [快速上手](#快速上手)
- [命令行参考](#命令行参考)
- [AI Agent 集成](#ai-agent-集成)
- [与官方工具的对比](#与官方工具的对比)
- [原理与设计](#原理与设计)
- [故障排查](#故障排查)
- [项目结构](#项目结构)
- [贡献](#贡献)
- [许可、致谢与免责声明](#许可致谢与免责声明)

</details>

## 特性

- **任意窗口状态可截**：前台、后台被遮挡、最小化均可捕获
  - 主路径 `PrintWindow(PW_RENDERFULLCONTENT)`，读取 DWM 合成的 GPU 内容
  - 备用路径 DWM 缩略图合成（`dwm-thumbnail`）
- **轮询等待渲染就绪**：自动避开"视窗未加载完成"时的黑屏/白屏；始终只能截到纯色帧时，JSON 会以 `unstable=true` 明确标记
- **最小化也能不打开窗口截图**：默认 `--minimized skip` 用 **DWM 缩略图离屏合成**，并在必要时尝试 `PrintWindow` 缓存帧。整个过程不恢复窗口、不改变窗口位置、不抢焦点，桌面、任务栏和 Alt-Tab 状态保持不变。若预算内没有可用帧，工具返回最近帧并将 `unstable` 设为 `true`，不会为了取新帧而隐式呼出窗口。
- **多实例精确指定**：进程名 / PID / 窗口标题可组合取交集
- **零运行时依赖**：C11 + Win32 API，PNG 编码内嵌 `stb_image_write`，构建后仅一个 `eggy-shot.exe`
- **Agent 友好**：`--json` 输出机器可读元信息（含 `nonblack_ratio` / `nonwhite_ratio` / `unstable`），`--stdout` 直接输出 PNG 字节流
- **中文安全**：内部统一 UTF-8，控制台运行自动切到代码页 65001
- **双击即用**：无参数运行进入交互菜单

## 环境要求

- **Windows 10 / 11**：依赖 DWM 合成
- **编辑器进程**：默认 `client.exe`，需处于运行状态
- **构建**（仅源码构建需要）：MinGW-w64 GCC

## 安装

### 方式一：下载预编译二进制（推荐）

从 [Releases](../../releases) 页面下载 `eggy-shot-windows-x64.zip`，解压即用。

### 方式二：从源码构建

Git Bash / MSYS2 MinGW64：

```bash
bash build.sh
```

Windows cmd：

```bat
build.bat
```

产物：`build/eggy-shot.exe`。

没有 MinGW 时一键安装：

```bat
winget install BrechtSanders.WinLibs.POSIX.MSVCRT -e --accept-source-agreements --accept-package-agreements
```

## 集成 Skill 到 AI Agent

`eggy-shot` 是独立命令行工具，任何能执行 shell 命令的 AI 编程助手都可以直接使用。仓库内附 `skill/eggy-shot/SKILL.md`（工具的权威使用说明），把它注册进所用 Agent 的 Skills 目录或项目指令文件，助手即可自动学会在跑测时截图并解析结果。

Skill 的 frontmatter 以各平台通用的 `name` / `description` 字段为主体，并附带部分平台可识别的私有字段（如 `whenToUse`）；未知字段会被对应平台安全忽略，不影响其他平台读取。

接入方式随平台而异，常见有两种：

- **Skills 目录**：把 `skill/eggy-shot/` 复制到所用 Agent 的 Skills 目录（具体路径见其官方文档）；
- **项目指令文件**：把下面的精简指引写进所用 Agent 的项目指令文件（如仓库根指令文件）：

```markdown
## 截图工具 eggy-shot

跑测需要视觉验证时：
- `eggy-shot --pid <pid> -o run.png` 截取编辑器游戏视窗
- `eggy-shot --stdout --json --pid <pid> > shot.png 2> meta.json` 拿 PNG 流与 JSON 元信息
- 判定：读取 `capture.unstable` 与 `capture.nonblack_ratio`；`unstable=true` 视为无效画面，稍后重试
```

> 各平台规则文件的格式与优先级可能随版本变化，请以其官方文档为准；`skill/eggy-shot/SKILL.md` 是以上规则内容的权威来源。

## 快速上手

```bash
# 1. 列出可截取的视窗（编辑器中央游戏窗口）
eggy-shot --list

# 2. 截取到文件
eggy-shot -o shot.png

# 3. 多实例按 PID 精确截图
eggy-shot --list
eggy-shot --pid 1234 -o shot.png

# 4. 按窗口标题匹配（如试玩窗口）
eggy-shot --title 试玩 -o play.png

# 5. Agent 模式：PNG 字节流 + JSON 元信息
eggy-shot --stdout --json --pid 1234 > shot.png 2> meta.json
```

## 命令行参考

```
eggy-shot [选项]
```

| 选项 | 说明 |
| --- | --- |
| `-p, --process <name>` | 进程名（不含 `.exe`），默认 `client` |
| `--pid <pid>` | 精确进程 PID（多实例时最可靠） |
| `-t, --title <substr>` | 窗口标题子串（大小写不敏感） |
| `--list` | 仅列出匹配窗口（可加 `--all` 列出全部顶层窗口） |
| `-o, --output <path>` | 输出 PNG 路径（默认 `eggy-shot-<时间戳>.png`） |
| `--stdout` | 把 PNG 字节直接写 stdout（配合 `--json` 时 JSON 走 stderr） |
| `--json` | 输出机器可读 JSON |
| `--minimized <skip\|auto\|restore>` | 最小化策略。默认 `skip` 只读缓存帧，不恢复窗口；`auto`/`restore` 屏幕内恢复、截图后还原，可能短暂呼出窗口 |
| `--wait-ms <ms>` | 等待渲染的超时（默认 300，范围 0–60000；实际至少轮询 1000ms） |
| `-i, --interactive` | 强制进入交互菜单 |
| `-h, --help` | 显示帮助 |
| `-v, -V, --version` | 显示版本 |

**退出码**：`0` 成功 · `1` 参数错误 · `2` 未找到窗口 · `3` 截图失败 · `4` 写出失败

> **轮询等待渲染**：捕获时工具主动轮询直至画面就绪或超时（实际至少 1 秒）。若始终只能截到黑/白屏，JSON 会将 `unstable` 置为 `true`，并附上 `nonblack_ratio` / `nonwhite_ratio` 供 Agent 判断。

## AI Agent 集成

工具输出包含 Agent 决策所需的所有信号。完整 JSON 示例：

```json
{
  "tool": "eggy-shot",
  "version": "1.1.0",
  "command": "capture",
  "success": true,
  "window": {
    "hwnd": 107409, "pid": 12345, "process": "client",
    "title": "蛋仔派对", "parent": "地图草稿名称",
    "viewport": true, "visible": true, "minimized": false,
    "cloaked": false, "rect": [0, 0, 1096, 839]
  },
  "capture": {
    "method": "dwm-thumbnail",
    "width": 1096, "height": 839, "bytes": 1854726,
    "restored": false,
    "cloaked": false,
    "nonblack_ratio": 1.0000,
    "nonwhite_ratio": 0.9971,
    "unstable": false
  },
  "output": { "path": "shot.png", "format": "png" },
  "ambiguous": false
}
```

字段说明：

- `capture.method`：使用的捕获路径，便于排查（最小化无感路径为 `dwm-thumbnail` 或 `minimized-printwindow`）
- `capture.cloaked`：兼容字段，当前版本的 `skip` 路径不会使用 DWM Cloak，通常为 `false`
- `capture.nonblack_ratio`：非全黑像素占比
- `capture.nonwhite_ratio`：非全白像素占比
- `capture.unstable`：`true` 表示在轮询预算内始终只能截到接近纯色的帧，Agent 应当重试或视为无效画面
- `window.viewport`：`true` 表示下钻到了 `Win32Window` 中央渲染子窗口（即真正想截的那一块）

推荐的"截 → 验 → 重试"伪代码：

```python
for attempt in range(3):
    run(["eggy-shot", "--stdout", "--json", "--pid", str(pid)])
    meta = json.loads(stderr.read())
    capture = meta.get("capture", {})
    if not capture.get("unstable") and capture.get("nonblack_ratio", 0) > 0.1:
        return stdout.read()  # PNG bytes
    time.sleep(1)
raise RuntimeError("viewport never became usable")
```

## 与官方工具的对比

蛋仔官方 `editor-cli.exe` 自带 `screenshot editor|game`，属于应用内截图（经 MCP 通道），依赖编辑器在线响应。`eggy-shot` 走系统窗口层，两者互补：

| 场景 | 推荐 |
| --- | --- |
| 编辑器在线、只要干净的游戏画面 | `$CLI screenshot game` |
| 任意状态（最小化/遮挡/失联）都要截图 | `eggy-shot` |
| 多实例精确截取 | `eggy-shot --pid <pid>` |
| AI 视觉验证闭环 | `eggy-shot --stdout --json` |

## 原理与设计

```
EnumWindows（按进程名 / PID / 标题过滤）
    │
    ▼
Qt 主窗口？ ──── 是 ──── 下钻到 Win32Window 中央视窗
    │                          │
    ▼                          ▼
                          DwmGetWindowAttribute(EXTENDED_FRAME_BOUNDS)
    │
    ▼
窗口最小化时（skip 默认）：
  ├─ DWM 缩略图离屏合成（不恢复窗口，不改变窗口状态）：
  │     DwmRegisterThumbnail(主窗口) → rcSource 裁剪视窗区域
  │     → PrintWindow(隐藏 host) → 取 DWM 保留的最近合成帧
  ├─ 缩略图不可用时尝试 PrintWindow 缓存帧
  └─ 预算耗尽仍不可用：返回最近帧并标记 unstable，不隐式恢复窗口
    │
    ▼
轮询循环（默认至少 1 秒）：
    ├─ PrintWindow(PW_RENDERFULLCONTENT)  ← 主路径
    ├─ DWM 缩略图合成 + PrintWindow       ← 备用 / 最小化无感路径
    └─ 父窗口 PrintWindow / DWM 后裁剪    ← 兜底
    │
    ▼
校验：非黑像素 + 非白像素均需 ≥ 0.1%
    │     失败 → 继续轮询 / 返回 unstable 帧
    ▼
BGRA → RGBA → stbi_write_png
    │
    ▼
还原最小化状态 + 原始窗口位置 + 前台焦点（如曾恢复过）
```

## 故障排查

| 症状 | 排查步骤 |
| --- | --- |
| 截出来全黑 | 1) 提高 `--wait-ms 800`；2) 排除独显独占全屏；3) 检查 JSON 中 `unstable` 与 `nonblack_ratio`。 |
| 最小化截图失败 | 默认 `skip` 只读取 DWM 缓存，不恢复窗口、不打扰用户；若始终黑/白屏（`unstable=true`），说明缓存帧本身未就绪。可先让编辑器完成渲染后再最小化，或明确改用 `--minimized auto` 获取最新帧。 |
| 截出来全白 | 同上，重点看 `nonwhite_ratio`；当前版本理论上几乎不会出现。 |
| 找不到窗口 | `eggy-shot --list --all` 排查进程名/PID/标题；编辑器以管理员运行时同权限运行本工具。 |
| 多实例混淆 | `--list` 拿 PID，再用 `--pid <pid>` 精确指定。 |
| 写入失败 | 检查输出路径可写，或改用 `--stdout` 走管道。 |
| 中文乱码 | 控制台运行是自动切到 UTF-8；重定向时输出本身就是 UTF-8 字节，外部工具需声明编码。 |

## 项目结构

```
eggy-shot/
├── src/
│   ├── eggy_shot.c          # 主程序：Win32 枚举、捕获、轮询、CLI
│   └── stb_image_write.c    # PNG 编码实现单元
├── third_party/
│   └── stb_image_write.h    # stb_image_write v1.16（公共领域 / MIT）
├── skill/eggy-shot/         # AI 技能说明（SKILL.md，跨 Agent 兼容）
├── .github/workflows/
│   └── build.yml            # CI 构建 + Release
├── build.bat / build.sh     # 构建脚本
├── CONTRIBUTING.md          # 贡献指南
├── LICENSE                  # MIT
├── cover.png                # 仓库封面
└── README.md
```

## 贡献

欢迎提交 Issue、文档改进、兼容性修复和测试。请先阅读 [CONTRIBUTING.md](CONTRIBUTING.md)。

- 报告 Bug 或提出新功能 → [Issues](../../issues)
- 提交代码或修复 → [Pull Requests](../../pulls)

## 许可、致谢与免责声明

本项目采用 [MIT License](LICENSE)。

- `stb_image_write` by Sean Barrett：公共领域 / MIT 双许可（见 [third_party/stb_image_write.h](third_party/stb_image_write.h)）。
- 灵感与需求来自蛋仔派对 UGC 编辑器 AI 跑测流程。

> **免责声明**：`eggy-shot` 是社区维护的第三方工具，与蛋仔派对、网易及相关方无任何隶属、赞助或背书关系。工具调用了非公开文档化的窗口结构（`Win32Window` 子窗口），官方客户端升级后可能需要适配。截图功能仅用于开发、测试和个人学习目的，请遵守蛋仔派对的服务条款与相关法律法规。

---

<p align="center">由蛋仔 UGC 社区爱好者维护 · 你的 Star 是最好的支持</p>
