# 贡献指南

感谢你愿意为 `eggy-shot` 做出贡献。本文档覆盖本地开发、测试、提交流程和编码规范。

## 目录

- [行为准则](#行为准则)
- [如何贡献](#如何贡献)
- [本地开发](#本地开发)
- [提交前验证](#提交前验证)
- [编码规范](#编码规范)
- [Skill 维护约定](#skill-维护约定)
- [提交规范](#提交规范)
- [Pull Request 流程](#pull-request-流程)
- [Issue 报告](#issue-报告)
- [发布 GitHub Release](#发布-github-release)
- [许可证](#许可证)

## 行为准则

本项目欢迎任何形式的贡献。无论你是首次提交 Issue 还是资深维护者，我们都希望交流时：

- 友善、有耐心；尊重不同经验水平
- 聚焦问题本身，不针对个人
- 接受建设性反馈
- 关注项目最佳利益

违反上述原则的评论、PR 或 Issue 可能被关闭或锁定。

## 如何贡献

多种方式都可以让项目变得更好：

- **报告 Bug 或提出新功能**：在 [Issues](../../issues) 中提交
- **改进文档**：拼写错误、示例缺失、解释不清楚的地方都可以改
- **修复 Bug**：在 [Issues](../../issues?q=label%3Abug) 中找标记为 `bug` 的
- **实现新功能**：先开 Issue 讨论，避免方向不一致
- **测试**：在不同 Windows / DPI / 编辑器版本上验证，报告结果
- **评审 PR**：分享测试经验或建议

## 本地开发

### 前置条件

- Windows 10 / 11
- MinGW-w64 GCC（推荐 `BrechtSanders.WinLibs.POSIX.MSVCRT`）
- Git
- 蛋仔派对编辑器（用于真实截图验证，可选但强烈推荐）

### 克隆与构建

```bash
git clone https://github.com/<owner>/eggy-shot.git
cd eggy-shot
bash build.sh
```

或 cmd：

```bat
git clone https://github.com/<owner>/eggy-shot.git
cd eggy-shot
build.bat
```

构建产物在 `build/eggy-shot.exe`，该目录已在 `.gitignore` 中。

### 仓库布局

```
src/                 # C 源码
third_party/         # 第三方头文件（仅 stb_image_write）
skill/eggy-shot/     # AI 技能文件（SKILL.md，跨 Agent 兼容）
.github/workflows/   # CI
```

不要提交 `build/`、`shots/`、`*.o`、本地截图或地图文件。

## 提交前验证

### 1. 编译必须干净

```bash
bash build.sh
```

要求：无 GCC 警告（`-Wall -Wextra`）。CI 也会跑同样的检查。

### 2. CLI 自检（不需要编辑器）

```bat
build\eggy-shot.exe --version
build\eggy-shot.exe --help
build\eggy-shot.exe --list --json
build\eggy-shot.exe --wait-ms 60001 --list
build\eggy-shot.exe --process __definitely_not_running__ --json
```

预期：

- `--version` 输出版本号
- `--wait-ms 60001` 报参数错误（退出码 1）
- 不存在的进程返回 `NO_MATCH`（退出码 2）

### 3. 真实环境验证（推荐）

在跑着蛋仔编辑器时：

```bat
build\eggy-shot.exe --list
build\eggy-shot.exe --list --all
build\eggy-shot.exe --pid <pid> --json -o shots\test.png
```

请检查：

- `--list` 能找到中央视窗
- `--list --all` 不会崩溃
- 真实截图能成功（`success: true`），且 `unstable: false`
- **加载地图时**截图也能成功（轮询逻辑应等到画面就绪，而不是返回黑/白屏）
- **最小化窗口时**默认 `skip` 不应改变窗口状态；若 JSON 标记 `unstable=true`，应按文档重试或明确使用 `--minimized auto`

视觉验证相关的改动请附上截图到 PR 描述。

### 4. 提交前清理

```bash
git status                  # 确认没有提交 build/ shots/ 本地截图
git diff --check            # 检查空白错误
```

## 编码规范

- **语言标准**：C11
- **编译器**：`gcc -O2 -std=c11 -Wall -Wextra` 必须无警告
- **依赖**：仅允许 Win32 / DWM API；`stb_image_write` 是唯一第三方依赖，必须以 `STB_IMAGE_WRITE_IMPLEMENTATION` 单元方式编译
- **资源管理**：所有 `HWND` / `HBITMAP` / `HDC` / `HANDLE` / `FILE*` 都必须有显式的释放路径。建议在函数内集中释放，或在出错时跳转到一个 `done:` 标签
- **错误处理**：捕获失败和写出失败要分别用退出码 `3` 和 `4` 反映；JSON 模式下用 `error.code` 标识
- **向后兼容**：不要变更已有 CLI 参数、退出码和 JSON 字段名；新增字段可以
- **中文与编码**：源码 UTF-8（无 BOM），输出经 `fprint_w` / `json_string` 统一 UTF-8 转换
- **注释**：解释"为什么"而非"做了什么"；复杂的回退逻辑加简短注释
- **行宽**：保持在 100 列以内

## Skill 维护约定

`skill/eggy-shot/SKILL.md` 是 `eggy-shot` 的权威使用说明，面向各类 AI Agent。改动时需同时满足：

- **frontmatter 规范**：`name` 必须为 kebab-case（当前 `eggy-shot`）；`description` 必填，用一句话说明工具用途与典型触发场景。在通用字段之外，可按需附带各平台的私有字段（如 `whenToUse`），未知字段会被其他平台安全忽略，可安全共存。
- **内容同步**：修改 CLI 参数、退出码或 JSON 字段时，同步更新两处——SKILL.md 的「快速参考」「JSON 关键字段」与 README 的对应章节，两者不得互相矛盾。
- **示例可信**：「快速参考」的命令与「JSON 关键字段」的字段名必须与真实输出一致；涉及输出格式的改动，先跑一遍[提交前验证](#提交前验证)的自检核对。

## 提交规范

本项目采用线性历史。Commit message 推荐格式：

```
<类型>(<范围>): <简短描述>

<可选正文，说明动机与实现要点>

<可选脚部，引用 Issue>
```

类型：

- `feat`：新功能
- `fix`：Bug 修复
- `refactor`：重构（无功能变化）
- `docs`：仅文档
- `test`：仅测试
- `chore`：构建、CI、杂项

例如：

```
fix(capture): 等待视窗渲染就绪，避免截到白屏/黑屏

主路径只在最小化恢复后 sleep 一次就截图，加载未完成时常截到纯色帧。
增加帧可用性判断（排除全白）和轮询机制，至少 1 秒内反复尝试，
并新增 unstable 标记让 Agent 区分正常截图与未就绪画面。
```

## Pull Request 流程

1. Fork 仓库并新建特性分支（`feature/<name>` 或 `fix/<name>`）
2. 在该分支上提交改动
3. 通过 [提交前验证](#提交前验证) 的所有检查
4. 推送分支并开启 PR
5. 在 PR 描述中说明：
   - 改动目的与动机
   - 影响的 Windows / 编辑器 / DPI 环境
   - 已运行的测试命令与结果
   - 是否改变 CLI、JSON 或截图行为
   - 涉及视觉结果时附上截图

CI 会自动跑构建；维护者会在合理时间内回复。

## 发布 GitHub Release

项目通过 GitHub Actions 自动发布 Windows x64 发行版。发布前请确认版本号在以下位置一致：

- `src/eggy_shot.c` 中的 `EGGY_SHOT_VERSION`
- `README.md` 顶部的版本徽章
- 本次发布使用的 Git tag（例如 `v1.1.0`）

建议按以下顺序发布：

```bash
# 发布前检查
git status
bash build.sh
build/eggy-shot.exe --version
build/eggy-shot.exe --help
git diff --check

# 提交并创建带注释的版本标签
git add src/eggy_shot.c README.md CONTRIBUTING.md .github/workflows/build.yml
git commit -m "chore(release): prepare v1.1.0"
git tag -a v1.1.0 -m "eggy-shot v1.1.0"
git push origin main
git push origin v1.1.0
```

推送 `v*` 标签后，`.github/workflows/build.yml` 会在 Windows runner 上构建并运行冒烟测试，然后生成：

- `eggy-shot-windows-x64.zip`：包含 `eggy-shot.exe`、`README.md` 和 `LICENSE`
- `SHA256SUMS.txt`：ZIP 文件的 SHA-256 校验值

工作流会自动创建 GitHub Release 并生成变更说明。发布完成后，请在 Releases 页面确认工作流成功、下载 ZIP 解压后运行 `eggy-shot.exe --version`，并检查校验值：

```bash
sha256sum -c SHA256SUMS.txt
```

版本号变化时，将上面示例中的 `1.1.0` 和 `v1.1.0` 替换为目标版本；推荐使用语义化版本号（如 `v1.2.0` 或 `v1.1.1`）。

## Issue 报告

提交 Bug 报告时，请附上：

- Windows 版本（含版本号，如 23H2）
- 蛋仔编辑器版本
- 完整命令行
- `eggy-shot --list --json` 的输出
- 错误消息与退出码
- 期望行为 vs 实际行为

> 不要上传地图文件、账号信息、Token、IMEI 等敏感内容。

## 许可证

向本项目提交代码即表示你同意该贡献按项目的 [MIT License](LICENSE) 发布。
