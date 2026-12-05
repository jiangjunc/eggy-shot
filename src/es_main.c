/*
 * es_main.c - command line surface, output formats, recording loop, interactive
 * menu and the built-in self test.
 */
#include "es.h"
#ifdef _WIN32
#include <conio.h>
#endif
#ifndef _WIN32
#include <locale.h>
#endif

typedef struct {
    WCHAR process[64];
    BOOL process_set;
    DWORD pid;
    WCHAR title[256];
    BOOL title_set;
    int index;
    BOOL all_windows;
    BOOL list;
    BOOL modules;
    BOOL json;
    BOOL to_stdout;
    BOOL interactive;
    BOOL help;
    BOOL version;
    BOOL self_test;
    BOOL active;
    BOOL quiet;
    BOOL multi;
    WCHAR output[MAX_PATH * 2];
    WCHAR out_dir[MAX_PATH * 2];
    WCHAR region[64];
    BOOL region_set;
    RECT rect;
    BOOL rect_set;
    int anchor;
    int min_policy;
    DWORD wait_ms;
    DWORD timeout_ms;
    BOOL allow_park;
    BOOL prefer_screen;
    BOOL no_thumb;
    BOOL no_print;
    BOOL no_verify;
    BOOL record;
    WCHAR record_path[MAX_PATH * 2];
    BOOL stream;
    double fps;
    int seconds;
    int frames;
    int quality;
    int format;
} Options;

/* ---------------------------------------------------------------- console */

static void free_argv(LPWSTR *argv)
{
#ifdef _WIN32
    LocalFree(argv);
#else
    es_argv_free(argv);
#endif
}

static BOOL stdout_is_console(void)
{
#ifdef _WIN32
    DWORD mode;
    return GetConsoleMode(GetStdHandle(STD_OUTPUT_HANDLE), &mode) != 0;
#else
    return es_stdout_is_tty();
#endif
}

static BOOL stdin_is_console(void)
{
#ifdef _WIN32
    DWORD mode;
    return GetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), &mode) != 0;
#else
    return es_stdin_is_tty();
#endif
}

static void init_console(void)
{
#ifdef _WIN32
    if (stdout_is_console()) {
        SetConsoleOutputCP(CP_UTF8);
        SetConsoleCP(CP_UTF8);
    }
#endif
}

static void enable_dpi_awareness(void)
{
#ifdef _WIN32
    typedef BOOL(WINAPI * SetDpiCtxFn)(HANDLE);
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    SetDpiCtxFn set_ctx = NULL;
    if (user32)
        set_ctx = (SetDpiCtxFn)(void *)GetProcAddress(user32,
                                                      "SetProcessDpiAwarenessContext");
    if (set_ctx && set_ctx((HANDLE)(LONG_PTR)-4)) return; /* PMv2 */
    SetProcessDPIAware();
#endif
}

/* ------------------------------------------------------------------- help */

static void print_help(void)
{
    printf("eggy-shot v%s - 蛋仔派对编辑器窗口/模块截图与录屏工具\n\n", ES_VERSION);
    puts("用法: eggy-shot [选项]\n");
    puts("窗口匹配（默认进程名 client）:");
    puts("  -p, --process <name>    进程名（不含 .exe），默认 client");
    puts("      --pid <pid>         精确进程 PID（多开时最可靠）");
    puts("  -t, --title <substr>    窗口标题子串（大小写不敏感）");
    puts("      --index <n>         按 --list 的序号选择窗口（从 0 开始）");
    puts("      --active            只取当前前台窗口（抓正在操作的那个实例）");
    puts("      --list              列出所有实例与窗口（配 --json 可机器解析）");
    puts("      --all               配合 --list，列出同进程的全部顶层窗口\n");
    puts("区域 / 模块:");
    puts("      --modules           打印当前窗口的模块拆解（id / 坐标 / 尺寸）");
    puts("      --region <name>     截取某个模块：viewport|left|right|top|bottom|");
    puts("                          left_top|left_bottom|right_top|right_bottom|full");
    puts("                          也接受 eggy-modules.ini 里的自定义 id");
    puts("      --rect x,y,w,h      自由矩形，配合 --anchor client|viewport|frame|screen");
    puts("      --anchor <name>     矩形参照系，默认 client\n");
    puts("输出:");
    puts("  -o, --output <path>     图片输出（.png/.jpg/.bmp 按扩展名决定格式）");
    puts("      --stdout            图片字节写 stdout（--json 时 JSON 走 stderr）");
    puts("      --json              输出机器可读 JSON");
    puts("      --multi <dir>       每个实例各截一张，落到目录里");
    puts("      --quiet             只输出结果，不打印提示\n");
    puts("录屏:");
    puts("      --record <path>     录到 .avi（原生 MJPEG）或 .mp4（走 ffmpeg，缺失时回落 .avi）");
    puts("      --format <avi|mp4|seq>  覆盖格式；seq = PNG 序列（path 当目录）");
    puts("      --fps <n>           帧率，默认 10");
    puts("      --duration <sec>    时长，默认 5");
    puts("      --frames <n>        总帧数（优先于 --duration）");
    puts("      --quality <1-100>   JPEG 质量，默认 85");
    puts("      --stream            JPEG 帧流写 stdout（每帧首行 JSON + 裸 JPEG）\n");
    puts("稳定性 / 性能:");
    puts("      --minimized <skip|auto|restore>");
    puts("                          skip（默认）最小化时只读 DWM 缓存帧，绝不呼出窗口");
    puts("                          auto/restore 屏幕内恢复→截图→还原（不抢焦点）");
    puts("      --wait-ms <ms>      画面就绪等待预算，默认 900（至少 400）");
    puts("      --timeout <ms>      单后端看门狗超时，默认 2500，超时即放弃该后端");
    puts("      --park              允许最后手段：窗口临时停到屏幕外再截（会短暂移窗）");
    puts("      --fast              可见且无遮挡时优先屏幕 BitBlt（最快）");
    puts("      --no-thumb          禁用 DWM 缩略图后端");
    puts("      --no-print          禁用 PrintWindow 后端");
    puts("      --no-verify         不做画面就绪校验，拿到第一帧就用");
    puts("  -i, --interactive       交互菜单");
    puts("      --self-test         运行内置自检（编码 / 分析 / AVI / 裁剪）");
    puts("  -h, --help              显示本帮助");
    puts("  -v, -V, --version       显示版本\n");
    puts("退出码: 0 成功 / 1 参数错误 / 2 未找到窗口 / 3 截图失败 / 4 写出失败 / 5 看门狗超时\n");
    puts("示例:");
    puts("  eggy-shot --list --json                       多开时先看实例清单");
    puts("  eggy-shot --index 1 -o shot.png               截第 2 个实例的游戏视窗");
    puts("  eggy-shot --pid 1234 --region left -o l.png   只截左侧面板");
    puts("  eggy-shot --region viewport --record a.avi --fps 15 --duration 10");
    puts("  eggy-shot --stdout --json --pid 1234 > s.png 2> s.json");
}

/* -------------------------------------------------------------- arguments */

static int require_value(int index, int argc, LPWSTR *argv, const WCHAR **value,
                         const WCHAR *option)
{
    if (index + 1 >= argc) {
        fputs("eggy-shot: ", stderr);
        es_fprint_w(stderr, option);
        fputs(" 需要一个参数\n", stderr);
        return -1;
    }
    *value = argv[index + 1];
    return 0;
}

static BOOL parse_rect_arg(const WCHAR *text, RECT *out)
{
    const WCHAR *cursor = text;
    long values[4];
    int i;
    for (i = 0; i < 4; ++i) {
        WCHAR *end = NULL;
        values[i] = wcstol(cursor, &end, 10);
        if (end == cursor) return FALSE;
        while (*end == L' ') ++end;
        if (i < 3) {
            if (*end != L',') return FALSE;
            cursor = end + 1;
        }
    }
    out->left = values[0];
    out->top = values[1];
    out->right = values[0] + values[2];
    out->bottom = values[1] + values[3];
    return out->right > out->left && out->bottom > out->top;
}

static BOOL looks_numeric(const WCHAR *text)
{
    int digits = 0, commas = 0;
    for (; text && *text; ++text) {
        if (iswdigit(*text) || *text == L'-') digits++;
        else if (*text == L',') commas++;
        else if (*text != L' ') return FALSE;
    }
    return digits >= 4 && commas == 3;
}

static int parse_options(int argc, LPWSTR *argv, Options *options)
{
    int i;
    memset(options, 0, sizeof(*options));
    options->index = -1;
    options->min_policy = ES_MIN_SKIP;
    options->wait_ms = ES_DEFAULT_WAIT_MS;
    options->timeout_ms = ES_DEFAULT_CAPTURE_TIMEOUT_MS;
    options->fps = 10.0;
    options->seconds = 5;
    options->quality = 85;
    options->format = -1;
    options->anchor = ES_ANCHOR_CLIENT;

    for (i = 1; i < argc; ++i) {
        const WCHAR *arg = argv[i];
        const WCHAR *value;
        long number;

        if (!wcscmp(arg, L"-h") || !wcscmp(arg, L"--help")) { options->help = TRUE; continue; }
        if (!wcscmp(arg, L"-v") || !wcscmp(arg, L"-V") || !wcscmp(arg, L"--version")) { options->version = TRUE; continue; }
        if (!wcscmp(arg, L"--stdout")) { options->to_stdout = TRUE; continue; }
        if (!wcscmp(arg, L"--list")) { options->list = TRUE; continue; }
        if (!wcscmp(arg, L"--all")) { options->all_windows = TRUE; continue; }
        if (!wcscmp(arg, L"--json")) { options->json = TRUE; continue; }
        if (!wcscmp(arg, L"--modules")) { options->modules = TRUE; continue; }
        if (!wcscmp(arg, L"--active")) { options->active = TRUE; continue; }
        if (!wcscmp(arg, L"--quiet")) { options->quiet = TRUE; continue; }
        if (!wcscmp(arg, L"--park")) { options->allow_park = TRUE; continue; }
        if (!wcscmp(arg, L"--fast")) { options->prefer_screen = TRUE; continue; }
        if (!wcscmp(arg, L"--no-thumb")) { options->no_thumb = TRUE; continue; }
        if (!wcscmp(arg, L"--no-print")) { options->no_print = TRUE; continue; }
        if (!wcscmp(arg, L"--no-verify")) { options->no_verify = TRUE; continue; }
        if (!wcscmp(arg, L"--stream")) { options->stream = TRUE; continue; }
        if (!wcscmp(arg, L"--self-test")) { options->self_test = TRUE; continue; }
        if (!wcscmp(arg, L"-i") || !wcscmp(arg, L"--interactive")) { options->interactive = TRUE; continue; }

        if (!wcscmp(arg, L"-p") || !wcscmp(arg, L"--process")) {
            if (require_value(i, argc, argv, &value, arg) != 0) return -1;
            wcsncpy(options->process, value, 63);
            options->process[63] = 0;
            options->process_set = TRUE;
            ++i;
            continue;
        }
        if (!wcscmp(arg, L"--pid")) {
            if (require_value(i, argc, argv, &value, arg) != 0) return -1;
            if (es_parse_long(value, &number) != 0 || number <= 0) {
                fputs("eggy-shot: 非法的 --pid: ", stderr);
                es_fprint_w(stderr, value);
                fputc('\n', stderr);
                return -1;
            }
            options->pid = (DWORD)number;
            ++i;
            continue;
        }
        if (!wcscmp(arg, L"-t") || !wcscmp(arg, L"--title")) {
            if (require_value(i, argc, argv, &value, arg) != 0) return -1;
            wcsncpy(options->title, value, 255);
            options->title[255] = 0;
            options->title_set = TRUE;
            ++i;
            continue;
        }
        if (!wcscmp(arg, L"--index")) {
            if (require_value(i, argc, argv, &value, arg) != 0) return -1;
            if (es_parse_long(value, &number) != 0 || number < 0 || number > 4096) {
                fputs("eggy-shot: 非法的 --index\n", stderr);
                return -1;
            }
            options->index = (int)number;
            ++i;
            continue;
        }
        if (!wcscmp(arg, L"-o") || !wcscmp(arg, L"--output")) {
            if (require_value(i, argc, argv, &value, arg) != 0) return -1;
            wcsncpy(options->output, value, MAX_PATH * 2 - 1);
            options->output[MAX_PATH * 2 - 1] = 0;
            ++i;
            continue;
        }
        if (!wcscmp(arg, L"--multi") || !wcscmp(arg, L"--all-instances")) {
            if (require_value(i, argc, argv, &value, arg) != 0) return -1;
            wcsncpy(options->out_dir, value, MAX_PATH * 2 - 1);
            options->out_dir[MAX_PATH * 2 - 1] = 0;
            options->multi = TRUE;
            ++i;
            continue;
        }
        if (!wcscmp(arg, L"--region") || !wcscmp(arg, L"--module")) {
            if (require_value(i, argc, argv, &value, arg) != 0) return -1;
            if (looks_numeric(value)) {
                if (!parse_rect_arg(value, &options->rect)) {
                    fputs("eggy-shot: 非法矩形: ", stderr);
                    es_fprint_w(stderr, value);
                    fputc('\n', stderr);
                    return -1;
                }
                options->rect_set = TRUE;
            } else {
                wcsncpy(options->region, value, 63);
                options->region[63] = 0;
                options->region_set = TRUE;
            }
            ++i;
            continue;
        }
        if (!wcscmp(arg, L"--rect")) {
            if (require_value(i, argc, argv, &value, arg) != 0) return -1;
            if (!parse_rect_arg(value, &options->rect)) {
                fputs("eggy-shot: 非法 --rect: ", stderr);
                es_fprint_w(stderr, value);
                fputc('\n', stderr);
                return -1;
            }
            options->rect_set = TRUE;
            ++i;
            continue;
        }
        if (!wcscmp(arg, L"--anchor")) {
            if (require_value(i, argc, argv, &value, arg) != 0) return -1;
            if (!_wcsicmp(value, L"viewport")) options->anchor = ES_ANCHOR_VIEWPORT;
            else if (!_wcsicmp(value, L"frame")) options->anchor = ES_ANCHOR_FRAME;
            else if (!_wcsicmp(value, L"screen")) options->anchor = ES_ANCHOR_SCREEN;
            else options->anchor = ES_ANCHOR_CLIENT;
            ++i;
            continue;
        }
        if (!wcscmp(arg, L"--minimized")) {
            if (require_value(i, argc, argv, &value, arg) != 0) return -1;
            if (!_wcsicmp(value, L"auto") || !_wcsicmp(value, L"restore"))
                options->min_policy = ES_MIN_RESTORE;
            else if (!_wcsicmp(value, L"skip"))
                options->min_policy = ES_MIN_SKIP;
            else {
                fputs("eggy-shot: 非法 --minimized 取值\n", stderr);
                return -1;
            }
            ++i;
            continue;
        }
        if (!wcscmp(arg, L"--wait-ms")) {
            if (require_value(i, argc, argv, &value, arg) != 0) return -1;
            if (es_parse_long(value, &number) != 0 || number < 0 ||
                number > ES_MAX_WAIT_MS) {
                fputs("eggy-shot: 非法 --wait-ms\n", stderr);
                return -1;
            }
            options->wait_ms = (DWORD)number;
            ++i;
            continue;
        }
        if (!wcscmp(arg, L"--timeout")) {
            if (require_value(i, argc, argv, &value, arg) != 0) return -1;
            if (es_parse_long(value, &number) != 0 || number < 50 || number > 30000) {
                fputs("eggy-shot: 非法 --timeout（50-30000）\n", stderr);
                return -1;
            }
            options->timeout_ms = (DWORD)number;
            ++i;
            continue;
        }
        if (!wcscmp(arg, L"--record")) {
            if (require_value(i, argc, argv, &value, arg) != 0) return -1;
            wcsncpy(options->record_path, value, MAX_PATH * 2 - 1);
            options->record_path[MAX_PATH * 2 - 1] = 0;
            options->record = TRUE;
            ++i;
            continue;
        }
        if (!wcscmp(arg, L"--format")) {
            if (require_value(i, argc, argv, &value, arg) != 0) return -1;
            if (!_wcsicmp(value, L"avi")) options->format = ES_REC_AVI;
            else if (!_wcsicmp(value, L"mp4")) options->format = ES_REC_MP4;
            else if (!_wcsicmp(value, L"seq") || !_wcsicmp(value, L"png"))
                options->format = ES_REC_PNG;
            else {
                fputs("eggy-shot: 非法 --format（avi|mp4|seq）\n", stderr);
                return -1;
            }
            ++i;
            continue;
        }
        if (!wcscmp(arg, L"--fps")) {
            if (require_value(i, argc, argv, &value, arg) != 0) return -1;
            if (es_parse_double(value, &options->fps) != 0 || options->fps < 0.2 ||
                options->fps > 60.0) {
                fputs("eggy-shot: 非法 --fps（0.2-60）\n", stderr);
                return -1;
            }
            ++i;
            continue;
        }
        if (!wcscmp(arg, L"--duration")) {
            if (require_value(i, argc, argv, &value, arg) != 0) return -1;
            if (es_parse_long(value, &number) != 0 || number < 1 || number > 3600) {
                fputs("eggy-shot: 非法 --duration（1-3600）\n", stderr);
                return -1;
            }
            options->seconds = (int)number;
            ++i;
            continue;
        }
        if (!wcscmp(arg, L"--frames")) {
            if (require_value(i, argc, argv, &value, arg) != 0) return -1;
            if (es_parse_long(value, &number) != 0 || number < 1 || number > 200000) {
                fputs("eggy-shot: 非法 --frames\n", stderr);
                return -1;
            }
            options->frames = (int)number;
            ++i;
            continue;
        }
        if (!wcscmp(arg, L"--quality")) {
            if (require_value(i, argc, argv, &value, arg) != 0) return -1;
            if (es_parse_long(value, &number) != 0 || number < 1 || number > 100) {
                fputs("eggy-shot: 非法 --quality（1-100）\n", stderr);
                return -1;
            }
            options->quality = (int)number;
            ++i;
            continue;
        }

        fputs("eggy-shot: 未知参数: ", stderr);
        es_fprint_w(stderr, arg);
        fputc('\n', stderr);
        return -1;
    }
    return 0;
}

/* -------------------------------------------------------------- json utils */

static void print_window_json(FILE *out, const EsWindow *w)
{
    fprintf(out, "{\"hwnd\":%llu,\"pid\":%lu,\"instance\":%d,\"process\":\"",
            (unsigned long long)(uintptr_t)w->top, (unsigned long)w->pid,
            w->instance);
    es_json_w(out, w->process);
    fputs("\",\"title\":\"", out);
    es_json_w(out, w->title);
    fputs("\",\"class\":\"", out);
    es_json_w(out, w->class_name);
    fprintf(out,
            "\",\"viewport\":%s,\"visible\":%s,\"minimized\":%s,\"cloaked\":%s,"
            "\"foreground\":%s,\"monitor\":%d,\"dpi\":%u,"
            "\"rect\":[%d,%d,%d,%d],\"client\":[%d,%d,%d,%d],"
            "\"viewport_rect\":[%d,%d,%d,%d],\"start_time\":%llu}",
            w->has_viewport ? "true" : "false", w->visible ? "true" : "false",
            w->iconic ? "true" : "false", w->cloaked ? "true" : "false",
            w->foreground ? "true" : "false", w->monitor_index,
            (unsigned int)w->dpi, (int)w->frame.left, (int)w->frame.top,
            (int)w->frame.right, (int)w->frame.bottom, (int)w->client.left,
            (int)w->client.top, (int)w->client.right, (int)w->client.bottom,
            (int)w->viewport.left, (int)w->viewport.top, (int)w->viewport.right,
            (int)w->viewport.bottom, w->start_time);
}

static FILE *json_stream(const Options *options)
{
    return options->to_stdout ? stderr : stdout;
}

static void print_error_json(FILE *out, const char *command, DWORD code,
                             const char *message)
{
    fprintf(out,
            "{\"tool\":\"eggy-shot\",\"version\":\"%s\",\"command\":\"%s\","
            "\"success\":false,\"error\":{\"code\":\"%s\",\"message\":\"",
            ES_VERSION, command, es_error_code(code));
    es_json_a(out, message);
    fputs("\"}}\n", out);
}

/* ---------------------------------------------------------------- regions */

static RECT client_rect_of(const EsWindow *w)
{
    RECT rect;
    int width = w->client.right - w->client.left;
    int height = w->client.bottom - w->client.top;
    if (width <= 0 || height <= 0) {
        width = w->surface_rect.right - w->surface_rect.left;
        height = w->surface_rect.bottom - w->surface_rect.top;
    }
    rect.left = 0;
    rect.top = 0;
    rect.right = width > 0 ? width : 0;
    rect.bottom = height > 0 ? height : 0;
    return rect;
}

static void resolve_region(const Options *options, const EsWindow *w, RECT *out,
                           EsRegion *detail)
{
    RECT client = client_rect_of(w);
    if (detail) memset(detail, 0, sizeof(*detail));
    if (options->rect_set) {
        *out = options->rect;
        switch (options->anchor) {
        case ES_ANCHOR_VIEWPORT:
            out->left += w->viewport.left;
            out->right += w->viewport.left;
            out->top += w->viewport.top;
            out->bottom += w->viewport.top;
            break;
        case ES_ANCHOR_SCREEN:
            out->left -= w->client.left;
            out->right -= w->client.left;
            out->top -= w->client.top;
            out->bottom -= w->client.top;
            break;
        case ES_ANCHOR_FRAME:
            out->left -= (w->frame.left - w->client.left);
            out->right -= (w->frame.left - w->client.left);
            out->top -= (w->frame.top - w->client.top);
            out->bottom -= (w->frame.top - w->client.top);
            break;
        default:
            break;
        }
        return;
    }
    if (options->region_set && es_region_lookup(w, options->region, out, detail))
        return;
    if (options->region_set && !options->quiet) {
        fputs("eggy-shot: 模块 \"", stderr);
        es_fprint_w(stderr, options->region);
        fputs("\" 不存在，退回视窗/客户区；用 --modules 查看可用模块\n", stderr);
    }
    if (w->has_viewport && w->viewport.right > w->viewport.left &&
        w->viewport.bottom > w->viewport.top) {
        *out = w->viewport;
    } else {
        *out = client;
    }
}

/* ---------------------------------------------------------------- capture */

static void build_request(const Options *options, RECT region, EsRequest *req)
{
    es_default_request(req);
    req->region = region;
    req->region_set = TRUE;
    req->min_policy = options->min_policy;
    req->wait_ms = options->wait_ms;
    req->timeout_ms = options->timeout_ms;
    req->allow_park = options->allow_park;
    req->prefer_screen = options->prefer_screen;
    req->no_thumb = options->no_thumb;
    req->no_print = options->no_print;
    req->no_verify = options->no_verify;
}

static void make_name(WCHAR *out, size_t cap, const EsWindow *w,
                      const Options *options, const WCHAR *extension,
                      BOOL with_instance)
{
    SYSTEMTIME now;
    WCHAR region_part[80] = L"";
    GetLocalTime(&now);
    if (options->region_set) {
        _snwprintf(region_part, 80, L"-%s", options->region);
        region_part[79] = 0;
    }
    if (with_instance) {
        _snwprintf(out, cap, L"instance-%d-pid-%lu%s-%04d%02d%02d-%02d%02d%02d.%ls",
                   w->instance, (unsigned long)w->pid, region_part,
                   now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute,
                   now.wSecond, extension);
    } else {
        _snwprintf(out, cap, L"eggy-shot-%lu%s-%04d%02d%02d-%02d%02d%02d.%ls",
                   (unsigned long)w->pid, region_part, now.wYear, now.wMonth,
                   now.wDay, now.wHour, now.wMinute, now.wSecond, extension);
    }
    out[cap - 1] = 0;
}

static int print_capture_meta(FILE *out, const EsWindow *w,
                              const EsWindowList *list, const EsResult *res,
                              const EsFrame *frame, size_t bytes,
                              const WCHAR *path, int format, BOOL to_stdout,
                              BOOL ambiguous)
{
    fprintf(out,
            "{\"tool\":\"eggy-shot\",\"version\":\"%s\",\"command\":\"capture\","
            "\"success\":%s,\"window\":",
            ES_VERSION, res->error ? "false" : "true");
    print_window_json(out, w);
    if (res->error) {
        fputs(",\"error\":{\"code\":\"", out);
        es_json_a(out, es_error_code(res->error));
        fputs("\",\"message\":\"", out);
        es_json_a(out, res->error_msg);
        fprintf(out,
                "\"},\"capture\":{\"attempts\":%d,\"failures\":%d,"
                "\"elapsed_ms\":%lu}}\n",
                res->attempts, res->failures, (unsigned long)res->elapsed_ms);
        return 0;
    }
    fprintf(out,
            ",\"capture\":{\"method\":\"%s\",\"region\":[%d,%d,%d,%d],"
            "\"width\":%d,\"height\":%d,\"bytes\":%llu,\"restored\":%s,"
            "\"unstable\":%s,\"cloaked\":%s,\"attempts\":%d,\"failures\":%d,"
            "\"elapsed_ms\":%lu,\"nonblack_ratio\":%.4f,\"nonwhite_ratio\":%.4f,"
            "\"detail_ratio\":%.4f,\"distinct_colors\":%d},\"output\":{\"path\":\"",
            res->method, (int)res->region.left, (int)res->region.top,
            (int)res->region.right, (int)res->region.bottom, frame->img.w,
            frame->img.h, (unsigned long long)bytes,
            res->restored ? "true" : "false", res->unstable ? "true" : "false",
            res->cloaked ? "true" : "false", res->attempts, res->failures,
            (unsigned long)res->elapsed_ms, frame->q.nonblack, frame->q.nonwhite,
            frame->q.detail, frame->q.distinct);
    if (path) es_json_w(out, path);
    fprintf(out, "\",\"format\":\"%s\"%s},\"matched\":%d,\"ambiguous\":%s}\n",
            es_format_name(format), to_stdout ? ",\"stdout\":true" : "",
            list ? list->count : 1, ambiguous ? "true" : "false");
    return 0;
}

static int run_capture_one(const Options *options, const EsWindow *w,
                           const EsWindowList *list, BOOL ambiguous)
{
    FILE *out_json = json_stream(options);
    EsRequest req;
    EsResult res;
    EsFrame *frame;
    RECT region;
    EsRegion detail;
    WCHAR path[MAX_PATH * 2];
    int format = 0;

    resolve_region(options, w, &region, &detail);
    build_request(options, region, &req);
    frame = es_capture(w, &req, &res);
    if (!frame) {
        if (options->json)
            print_error_json(out_json, "capture", res.error,
                             res.error_msg[0] ? res.error_msg : "capture failed");
        else {
            fputs("eggy-shot: 截图失败: ", stderr);
            fputs(res.error_msg[0] ? res.error_msg : "no usable frame", stderr);
            fputc('\n', stderr);
        }
        return res.error == ES_ERR_TIMEOUT ? ES_ERR_TIMEOUT
               : res.error == ES_ERR_ARGS ? ES_ERR_ARGS
                                          : ES_ERR_CAPTURE;
    }

    if (options->to_stdout) {
        EsBuffer png = {0};
        int ok;
        _setmode(_fileno(stdout), _O_BINARY);
        ok = es_encode_png(&frame->img, &png) &&
             fwrite(png.data, 1, png.len, stdout) == png.len &&
             fflush(stdout) == 0;
        if (!ok) {
            if (options->json)
                print_error_json(out_json, "capture", ES_ERR_WRITE,
                                 "failed to write PNG to stdout");
            else
                fputs("eggy-shot: 写出 PNG 字节流失败\n", stderr);
            es_buffer_free(&png);
            es_frame_free(frame);
            return ES_ERR_WRITE;
        }
        if (options->json)
            print_capture_meta(out_json, w, list, &res, frame, png.len, NULL, 0,
                               TRUE, ambiguous);
        es_buffer_free(&png);
        es_frame_free(frame);
        return ES_OK;
    }

    if (options->output[0]) {
        wcsncpy(path, options->output, MAX_PATH * 2 - 1);
        path[MAX_PATH * 2 - 1] = 0;
        if (!es_format_from_path(path, &format)) format = 0;
    } else {
        make_name(path, MAX_PATH * 2, w, options, L"png", FALSE);
    }
    if (!es_write_image(&frame->img, path, &format)) {
        if (options->json)
            print_error_json(out_json, "capture", ES_ERR_WRITE,
                             "cannot write output file");
        else {
            fputs("eggy-shot: 写入失败: ", stderr);
            es_fprint_w(stderr, path);
            fputc('\n', stderr);
        }
        es_frame_free(frame);
        return ES_ERR_WRITE;
    }
    if (options->json) {
        unsigned long long written = 0;
        WIN32_FILE_ATTRIBUTE_DATA attrs;
        if (GetFileAttributesExW(path, GetFileExInfoStandard, &attrs))
            written = (unsigned long long)attrs.nFileSizeLow |
                      ((unsigned long long)attrs.nFileSizeHigh << 32);
        print_capture_meta(out_json, w, list, &res, frame, written, path, format,
                           FALSE, ambiguous);
    } else if (!options->quiet) {
        printf("eggy-shot: ok method=%s region=%dx%d%s", res.method, frame->img.w,
               frame->img.h, res.unstable ? " (unstable)" : "");
        fputs(" output=", stdout);
        es_fprint_w(stdout, path);
        putchar('\n');
    }
    es_frame_free(frame);
    return ES_OK;
}

/* ------------------------------------------------------------------- list */

static int run_list(const Options *options, const EsWindowList *list)
{
    int instances = 0, i;
    if (list->count > 0) instances = list->items[list->count - 1].instance + 1;
    if (options->json) {
        printf("{\"tool\":\"eggy-shot\",\"version\":\"%s\",\"command\":\"list\","
               "\"count\":%d,\"instances\":%d,\"windows\":[",
               ES_VERSION, list->count, instances);
        for (i = 0; i < list->count; ++i) {
            if (i) putchar(',');
            print_window_json(stdout, &list->items[i]);
        }
        puts("]}");
        return list->count ? ES_OK : ES_ERR_NO_WINDOW;
    }
    if (!list->count) {
        fputs("eggy-shot: 没有匹配窗口，可用 --process/--pid/--title 排查。\n", stderr);
        return ES_ERR_NO_WINDOW;
    }
    printf("%-4s %-5s %-8s %-10s %-6s %-12s %-12s %-8s %-10s %s\n", "#", "inst",
           "pid", "hwnd", "state", "size", "viewport", "dpi", "monitor", "title");
    for (i = 0; i < list->count; ++i) {
        const EsWindow *w = &list->items[i];
        printf("%-4d %-5d %-8lu %-10llu ", i, w->instance, (unsigned long)w->pid,
               (unsigned long long)(uintptr_t)w->top);
        printf("%-10s %dx%-8d %dx%-8d %-8u %-10d ",
               w->iconic ? "min" : (w->visible ? "show" : "hide"),
               (int)(w->frame.right - w->frame.left),
               (int)(w->frame.bottom - w->frame.top),
               (int)(w->viewport.right - w->viewport.left),
               (int)(w->viewport.bottom - w->viewport.top), (unsigned int)w->dpi,
               w->monitor_index);
        if (w->foreground) fputs("[fg] ", stdout);
        if (w->cloaked) fputs("[cloak] ", stdout);
        es_fprint_w(stdout, w->title);
        putchar('\n');
    }
    return ES_OK;
}

/* ---------------------------------------------------------------- modules */

static int run_modules(const Options *options, const EsWindow *w)
{
    EsRegion list[64];
    WCHAR config_path[MAX_PATH * 2];
    int count;
    count = es_regions_infer(w, list, 64);
    if (es_default_modules_path(config_path, MAX_PATH * 2))
        count = es_regions_load_config(config_path, w, list, 64, count);
    if (options->json) {
        fputs("{\"tool\":\"eggy-shot\",\"version\":\"", stdout);
        es_json_a(stdout, ES_VERSION);
        fputs("\",\"command\":\"modules\",\"window\":", stdout);
        print_window_json(stdout, w);
        fputc(',', stdout);
        es_print_regions(stdout, list, count, TRUE, w);
        fputs("}\n", stdout);
    } else {
        fputs("窗口: ", stdout);
        es_fprint_w(stdout, w->title);
        printf("  pid=%lu  客户区=%dx%d  视窗=%dx%d\n", (unsigned long)w->pid,
               (int)(w->client.right - w->client.left),
               (int)(w->client.bottom - w->client.top),
               (int)(w->viewport.right - w->viewport.left),
               (int)(w->viewport.bottom - w->viewport.top));
        es_print_regions(stdout, list, count, FALSE, w);
        fputs("\n提示: 用 --region <id> 只截某个模块；自定义模块写在 eggy-modules.ini。\n", stdout);
    }
    return ES_OK;
}

/* --------------------------------------------------------------- recording */

static void sleep_until(LARGE_INTEGER start, LARGE_INTEGER freq, double seconds)
{
    LARGE_INTEGER now;
    for (;;) {
        double elapsed, remain;
        QueryPerformanceCounter(&now);
        elapsed = (double)(now.QuadPart - start.QuadPart) / (double)freq.QuadPart;
        if (elapsed >= seconds) return;
        remain = seconds - elapsed;
        if (remain > 0.003) Sleep((DWORD)((remain - 0.002) * 1000.0));
        else SwitchToThread();
    }
}

static int format_for_record(const Options *options)
{
    const WCHAR *dot;
    if (options->format >= 0) return options->format;
    dot = wcsrchr(options->record_path, L'.');
    if (dot) {
        if (!_wcsicmp(dot, L".mp4")) return ES_REC_MP4;
        if (!_wcsicmp(dot, L".avi")) return ES_REC_AVI;
    }
    return ES_REC_AVI;
}

static int run_record(const Options *options, const EsWindow *source, RECT region)
{
    EsWindow w = *source;
    EsRequest req;
    EsRecorder *rec = NULL;
    EsRecordStats stats;
    FILE *out_json = json_stream(options);
    int total, i, fmt = ES_REC_AVI;
    int ok = 1;
    int written = 0;
    LARGE_INTEGER freq, start;
    unsigned long long began = es_now_ms();
    BOOL stream_mode = options->stream;
    int width = region.right - region.left;
    int height = region.bottom - region.top;
    WCHAR rec_path[MAX_PATH * 2];
    int rec_fmt = ES_REC_AVI;

    rec_path[0] = 0;
    wcsncpy(rec_path, options->record_path, MAX_PATH * 2 - 1);
    rec_path[MAX_PATH * 2 - 1] = 0;

    if (width <= 0 || height <= 0) {
        es_log("empty region");
        return ES_ERR_ARGS;
    }
    total = options->frames > 0 ? options->frames
                                : (int)(options->fps * (double)options->seconds);
    if (total < 1) total = 1;

    build_request(options, region, &req);
    req.single_shot = TRUE;
    req.wait_ms = 0;

    if (stream_mode) {
        _setmode(_fileno(stdout), _O_BINARY);
    } else {
        int actual_fmt;
        WCHAR actual_path[MAX_PATH * 2];
        fmt = format_for_record(options);
        rec = es_recorder_open(options->record_path, fmt, width, height,
                               options->fps, options->quality);
        if (!rec) {
            es_log("cannot start recorder");
            return ES_ERR_WRITE;
        }
        /* 实际落盘路径：.mp4 在缺 ffmpeg 时会回落成 .avi */
        actual_fmt = es_recorder_format(rec);
        wcsncpy(actual_path, es_recorder_path(rec), MAX_PATH * 2 - 1);
        actual_path[MAX_PATH * 2 - 1] = 0;
        wcsncpy(rec_path, actual_path, MAX_PATH * 2 - 1);
        rec_path[MAX_PATH * 2 - 1] = 0;
        rec_fmt = actual_fmt;
        if (es_recorder_note(rec)[0] && !options->json && !options->quiet) {
            fprintf(stderr, "eggy-shot: %s\n", es_recorder_note(rec));
        }
    }

    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&start);

    for (i = 0; i < total; ++i) {
        EsFrame *frame;
        EsResult res;
        if ((i % 15) == 0) es_window_refresh(&w);
        frame = es_capture(&w, &req, &res);
        if (frame) {
            if (stream_mode) {
                ok = es_stream_write(stdout, &frame->img, options->quality, i,
                                     es_now_ms()) != 0;
            } else {
                ok = es_recorder_add(rec, &frame->img, es_now_ms()) != 0;
            }
            written++;
            es_frame_free(frame);
        } else if (!stream_mode) {
            ok = es_recorder_add_duplicate(rec) != 0;
        }
        if (!ok) break;
        sleep_until(start, freq, (double)(i + 1) / options->fps);
    }

    if (!stream_mode) {
        const char *note;
        if (rec) {
            note = es_recorder_note(rec);
            es_recorder_close(rec, &stats);
        } else {
            memset(&stats, 0, sizeof(stats));
            note = "";
        }
        if (options->json) {
            fputs("{\"tool\":\"eggy-shot\",\"version\":\"", out_json);
            es_json_a(out_json, ES_VERSION);
            fprintf(out_json, "\",\"command\":\"record\",\"success\":%s,\"window\":",
                    ok ? "true" : "false");
            print_window_json(out_json, &w);
            fprintf(out_json,
                    ",\"capture\":{\"region\":[%d,%d,%d,%d],\"width\":%d,\"height\":%d,"
                    "\"fps\":%.3f},\"video\":{\"path\":\"",
                    (int)region.left, (int)region.top, (int)region.right,
                    (int)region.bottom, width, height, options->fps);
            es_json_w(out_json, rec_path);
            fprintf(out_json,
                    "\",\"format\":\"%s\",\"frames\":%d,\"seconds\":%.3f,"
                    "\"bytes\":%llu,\"dropped\":%d,\"duplicated\":%d,\"note\":\"",
                    rec_fmt == ES_REC_MP4 ? "mp4" : rec_fmt == ES_REC_PNG ? "seq"
                                                                          : "avi",
                    stats.frames, stats.seconds, stats.bytes, stats.dropped,
                    stats.duplicate);
            es_json_a(out_json, note);
            fprintf(out_json, "\"},\"elapsed_ms\":%llu}\n",
                    es_now_ms() - began);
        } else if (!options->quiet) {
            printf("eggy-shot: ok record=");
            es_fprint_w(stdout, rec_path);
            printf(" frames=%d fps=%.1f seconds=%.2f bytes=%llu dropped=%d",
                   stats.frames, options->fps, stats.seconds, stats.bytes,
                   stats.dropped);
            if (note[0]) printf(" note=%s", note);
            putchar('\n');
        }
    } else {
        if (options->json) {
            fprintf(out_json,
                    "{\"tool\":\"eggy-shot\",\"version\":\"%s\",\"command\":\"stream\","
                    "\"success\":%s,\"frames\":%d,\"fps\":%.3f,\"seconds\":%.3f}\n",
                    ES_VERSION, ok ? "true" : "false", written, options->fps,
                    (double)written / options->fps);
        } else if (!options->quiet) {
            fprintf(stderr, "eggy-shot: stream frames=%d fps=%.1f\n", written,
                    options->fps);
        }
    }
    return ok ? ES_OK : ES_ERR_WRITE;
}

/* ------------------------------------------------------------------ multi */

static int run_multi(const Options *options, const EsWindowList *list)
{
    FILE *out_json = json_stream(options);
    int i, last_instance = -1;
    int captured = 0, failed = 0;
    BOOL first_json = TRUE;

    if (!CreateDirectoryW(options->out_dir, NULL) &&
        GetLastError() != ERROR_ALREADY_EXISTS) {
        es_log("cannot create output directory");
        return ES_ERR_WRITE;
    }
    if (options->json) {
        fputs("{\"tool\":\"eggy-shot\",\"version\":\"", out_json);
        es_json_a(out_json, ES_VERSION);
        fputs("\",\"command\":\"capture-all\",\"items\":[", out_json);
    }
    for (i = 0; i < list->count; ++i) {
        const EsWindow *w = &list->items[i];
        EsRequest req;
        EsResult res;
        EsFrame *frame;
        RECT region;
        EsRegion detail;
        WCHAR name[MAX_PATH * 2];
        WCHAR path[MAX_PATH * 3];
        int format = 0;

        if (w->instance == last_instance) continue; /* one shot per instance */
        last_instance = w->instance;

        resolve_region(options, w, &region, &detail);
        build_request(options, region, &req);
        frame = es_capture(w, &req, &res);
        if (!frame) {
            failed++;
            if (options->json) {
                if (!first_json) fputc(',', out_json);
                first_json = FALSE;
                fputs("{\"instance\":", out_json);
                fprintf(out_json, "%d,\"pid\":%lu,\"success\":false,\"error\":\"%s\"}",
                        w->instance, (unsigned long)w->pid,
                        es_error_code(res.error));
            }
            continue;
        }
        make_name(name, MAX_PATH * 2, w, options, L"png", TRUE);
        _snwprintf(path, MAX_PATH * 3, L"%s" ES_DIRSEP_STR L"%s", options->out_dir, name);
        path[MAX_PATH * 3 - 1] = 0;
        if (!es_write_image(&frame->img, path, &format)) {
            failed++;
            es_frame_free(frame);
            continue;
        }
        captured++;
        if (options->json) {
            if (!first_json) fputc(',', out_json);
            first_json = FALSE;
            fprintf(out_json, "{\"instance\":%d,\"pid\":%lu,\"success\":true,"
                              "\"method\":\"%s\",\"width\":%d,\"height\":%d,\"path\":\"",
                    w->instance, (unsigned long)w->pid, res.method, frame->img.w,
                    frame->img.h);
            es_json_w(out_json, path);
            fputs("\"}", out_json);
        } else if (!options->quiet) {
            printf("instance %d pid=%lu -> ", w->instance, (unsigned long)w->pid);
            es_fprint_w(stdout, path);
            putchar('\n');
        }
        es_frame_free(frame);
    }
    if (options->json) {
        fprintf(out_json,
                "],\"captured\":%d,\"failed\":%d,\"directory\":\"", captured,
                failed);
        es_json_w(out_json, options->out_dir);
        fputs("\"}\n", out_json);
    } else if (!options->quiet) {
        printf("eggy-shot: %d 个实例成功，%d 个失败 -> ", captured, failed);
        es_fprint_w(stdout, options->out_dir);
        putchar('\n');
    }
    return captured ? ES_OK : ES_ERR_CAPTURE;
}

/* ------------------------------------------------------------ interactive */

static void read_wide_line(WCHAR *buffer, size_t capacity)
{
    buffer[0] = 0;
    if (fgetws(buffer, (int)capacity, stdin)) {
        WCHAR *newline = wcschr(buffer, L'\n');
        if (newline) *newline = 0;
        newline = wcschr(buffer, L'\r');
        if (newline) *newline = 0;
    }
}

static int run_interactive(const Options *options)
{
    WCHAR process[64];
    EsFind find;
    EsWindowList list;
    EsRegion regions[64];
    int count, choice = 0;
    int result = ES_OK;
    WCHAR line[64];
    Options local = *options;

    wcsncpy(process, options->process_set ? options->process : L"client", 63);
    process[63] = 0;
    memset(&find, 0, sizeof(find));
    find.process = process;
    es_enum_windows(&find, &list);
    if (!list.count) {
        find.include_all = TRUE;
        es_enum_windows(&find, &list);
    }
    if (!list.count) {
        fputs("没有找到进程窗口: ", stdout);
        es_fprint_w(stdout, process);
        putchar('\n');
        es_window_list_free(&list);
        return ES_ERR_NO_WINDOW;
    }
    printf("========== eggy-shot v%s 交互菜单 ==========\n", ES_VERSION);
    for (int i = 0; i < list.count; ++i) {
        printf("%d. inst=%d pid=%lu %s %dx%d ", i, list.items[i].instance,
               (unsigned long)list.items[i].pid,
               list.items[i].iconic ? "[最小化]" : "",
               (int)(list.items[i].frame.right - list.items[i].frame.left),
               (int)(list.items[i].frame.bottom - list.items[i].frame.top));
        es_fprint_w(stdout, list.items[i].title);
        putchar('\n');
    }
    printf("选择窗口 [0-%d，回车选 0]: ", list.count - 1);
    fflush(stdout);
    read_wide_line(line, 64);
    if (line[0]) {
        long value = 0;
        if (es_parse_long(line, &value) == 0 && value >= 0 && value < list.count)
            choice = (int)value;
    }

    count = es_regions_infer(&list.items[choice], regions, 64);
    {
        WCHAR config_path[MAX_PATH * 2];
        if (es_default_modules_path(config_path, MAX_PATH * 2))
            count = es_regions_load_config(config_path, &list.items[choice],
                                           regions, 64, count);
    }
    es_print_regions(stdout, regions, count, FALSE, &list.items[choice]);
    printf("输入模块 id [默认 viewport]: ");
    fflush(stdout);
    read_wide_line(line, 64);
    if (line[0]) {
        wcsncpy(local.region, line, 63);
        local.region[63] = 0;
        local.region_set = TRUE;
    }
    printf("1) 截图   2) 录屏 5 秒\n选择 [1]: ");
    fflush(stdout);
    read_wide_line(line, 64);
    {
        RECT region;
        EsRegion detail;
        resolve_region(&local, &list.items[choice], &region, &detail);
        if (line[0] && line[0] == L'2') {
            local.record = TRUE;
            wcsncpy(local.record_path, L"shots" ES_DIRSEP_STR L"recording.avi", MAX_PATH * 2 - 1);
            local.record_path[MAX_PATH * 2 - 1] = 0;
            CreateDirectoryW(L"shots", NULL);
            result = run_record(&local, &list.items[choice], region);
        } else {
            result = run_capture_one(&local, &list.items[choice], &list, FALSE);
        }
    }
    fputs("按任意键退出...", stdout);
    fflush(stdout);
    if (stdin_is_console()) _getch();
    putchar('\n');
    es_window_list_free(&list);
    return result;
}

/* --------------------------------------------------------------- self test */

static void fill_pattern(EsImage *img, int mode)
{
    int x, y;
    for (y = 0; y < img->h; ++y) {
        for (x = 0; x < img->w; ++x) {
            unsigned char *p = img->px + ((size_t)y * img->w + x) * 4;
            if (mode == 0) {
                p[0] = p[1] = p[2] = 0;
            } else {
                p[0] = (unsigned char)(x * 4);
                p[1] = (unsigned char)(y * 4);
                p[2] = (unsigned char)((x + y) * 2);
            }
            p[3] = 255;
        }
    }
}

static int run_self_test(void)
{
    int failures = 0;
    EsImage solid = {0}, pattern = {0};
    EsQuality q;
    EsBuffer png = {0}, jpeg = {0};
    WCHAR temp_dir[MAX_PATH];
    WCHAR avi_path[MAX_PATH];
    DWORD pid = GetCurrentProcessId();
    EsRecorder *rec;
    EsRecordStats stats;

    solid.w = 32;
    solid.h = 32;
    solid.px = (unsigned char *)es_xmalloc((size_t)solid.w * solid.h * 4);
    pattern.w = 48;
    pattern.h = 32;
    pattern.px = (unsigned char *)es_xmalloc((size_t)pattern.w * pattern.h * 4);
    fill_pattern(&solid, 0);
    fill_pattern(&pattern, 1);

    es_analyze_image(&solid, &q);
    if (q.usable || q.distinct > 2) {
        printf("[fail] solid frame should be unusable (distinct=%d)\n", q.distinct);
        failures++;
    } else {
        printf("[ok]   solid frame rejected (distinct=%d)\n", q.distinct);
    }

    es_analyze_image(&pattern, &q);
    if (!q.usable || q.detail <= 0.0) {
        printf("[fail] gradient frame should be usable (detail=%.3f)\n", q.detail);
        failures++;
    } else {
        printf("[ok]   gradient frame accepted (distinct=%d detail=%.3f)\n",
               q.distinct, q.detail);
    }

    if (!es_encode_png(&pattern, &png) || png.len < 64) {
        printf("[fail] png encoder produced %llu bytes\n",
               (unsigned long long)png.len);
        failures++;
    } else {
        printf("[ok]   png encoder %llu bytes\n", (unsigned long long)png.len);
    }

    if (!es_encode_jpeg(&pattern, 85, &jpeg) || jpeg.len < 64) {
        printf("[fail] jpeg encoder produced %llu bytes\n",
               (unsigned long long)jpeg.len);
        failures++;
    } else {
        printf("[ok]   jpeg encoder %llu bytes\n", (unsigned long long)jpeg.len);
    }

    GetTempPathW(MAX_PATH, temp_dir);
    _snwprintf(avi_path, MAX_PATH, L"%seggy-shot-selftest-%lu.avi", temp_dir,
               (unsigned long)pid);
    avi_path[MAX_PATH - 1] = 0;

    rec = es_recorder_open(avi_path, ES_REC_AVI, pattern.w, pattern.h, 10.0, 85);
    if (!rec) {
        printf("[fail] cannot open AVI recorder\n");
        failures++;
    } else {
        int i;
        for (i = 0; i < 3; ++i) es_recorder_add(rec, &pattern, 0);
        es_recorder_close(rec, &stats);
        {
            FILE *file = _wfopen(avi_path, L"rb");
            unsigned char header[12] = {0};
            long size = 0;
            if (file) {
                if (fread(header, 1, 12, file) != 12) { /* keep going */ }
                fseek(file, 0, SEEK_END);
                size = ftell(file);
                fclose(file);
            }
            if (size <= 0 || memcmp(header, "RIFF", 4) != 0 ||
                memcmp(header + 8, "AVI ", 4) != 0) {
                printf("[fail] AVI header invalid\n");
                failures++;
            } else if (stats.frames != 3) {
                printf("[fail] AVI frames=%d\n", stats.frames);
                failures++;
            } else {
                printf("[ok]   AVI mjpeg %ld bytes, %d frames\n", size,
                       stats.frames);
            }
        }
        DeleteFileW(avi_path);
    }

    es_buffer_free(&png);
    es_buffer_free(&jpeg);
    free(solid.px);
    free(pattern.px);

    printf("\nself-test: %s (%d failure%s)\n", failures ? "FAILED" : "PASSED",
           failures, failures == 1 ? "" : "s");
    return failures ? ES_ERR_CAPTURE : ES_OK;
}

/* -------------------------------------------------------------------- main */

static void print_usage_hint(void)
{
    fputs("用法: eggy-shot [选项]   （--help 查看完整说明）\n", stderr);
}

int main(int argc, char **argv)
{
    LPWSTR *wargv;
    int wargc;
    Options options;
    EsFind find;
    EsWindowList list;
    const EsWindow *pick = NULL;
    WCHAR default_process[64] = L"client";
    int result = ES_OK;

#ifndef _WIN32
    setlocale(LC_ALL, "");
#endif
    enable_dpi_awareness();
    init_console();

#ifdef _WIN32
    wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);
#else
    wargv = es_argv_from_utf8(argc, argv);
    wargc = argc;
#endif
    if (!wargv) {
        print_usage_hint();
        return ES_ERR_ARGS;
    }
    if (parse_options(wargc, wargv, &options) != 0) {
        free_argv(wargv);
        return ES_ERR_ARGS;
    }
    if (options.help) {
        print_help();
        free_argv(wargv);
        return ES_OK;
    }
    if (options.version) {
        printf("eggy-shot %s\n", ES_VERSION);
        free_argv(wargv);
        return ES_OK;
    }
    if (options.self_test) {
        result = run_self_test();
        es_capture_cleanup();
        free_argv(wargv);
        return result;
    }
    if (options.interactive || (wargc == 1 && stdout_is_console())) {
        result = run_interactive(&options);
        es_capture_cleanup();
        free_argv(wargv);
        return result;
    }

    memset(&find, 0, sizeof(find));
    if (options.active) {
        find.foreground_only = TRUE;
        if (!options.process_set && !options.pid && !options.title_set)
            find.process = default_process;
    } else if (options.pid || options.title_set) {
        find.pid = options.pid;
        find.title = options.title_set ? options.title : NULL;
        if (options.process_set) find.process = options.process;
    } else {
        find.process = options.process_set ? options.process : default_process;
    }
    find.include_all = options.all_windows;

    es_enum_windows(&find, &list);
    if (!list.count && !options.all_windows) {
        find.include_all = TRUE;
        es_enum_windows(&find, &list);
    }

    if (options.list) {
        result = run_list(&options, &list);
    } else if (!list.count) {
        if (options.json)
            print_error_json(json_stream(&options), "capture", ES_ERR_NO_WINDOW,
                             "no matching window");
        else
            fputs("eggy-shot: 未找到匹配窗口，可用 --list 查看候选。\n", stderr);
        result = ES_ERR_NO_WINDOW;
    } else {
        pick = es_pick_window(&list, options.index);
        if (!pick) {
            result = ES_ERR_NO_WINDOW;
        } else if (options.modules) {
            result = run_modules(&options, pick);
        } else if (options.multi) {
            result = run_multi(&options, &list);
        } else if (options.record || options.stream) {
            RECT region;
            EsRegion detail;
            resolve_region(&options, pick, &region, &detail);
            if (!options.record && options.stream && !options.record_path[0]) {
                wcsncpy(options.record_path, L"stream", MAX_PATH * 2 - 1);
                options.record_path[MAX_PATH * 2 - 1] = 0;
            }
            result = run_record(&options, pick, region);
        } else {
            BOOL ambiguous = list.count > 1;
            if (ambiguous && !options.json && !options.to_stdout && !options.quiet) {
                fprintf(stderr,
                        "eggy-shot: 匹配到 %d 个窗口/%d 个实例，默认取最优者；"
                        "可用 --pid / --index 精确指定。\n",
                        list.count, list.items[list.count - 1].instance + 1);
            }
            result = run_capture_one(&options, pick, &list, ambiguous);
        }
    }

    es_window_list_free(&list);
    es_capture_cleanup();
    free_argv(wargv);
    return result;
}
