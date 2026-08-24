/*
 * eggy-shot - Egg Party editor viewport capture tool.
 *
 * This source was reconstructed from the preserved eggy-shot executable and
 * the documented CLI behavior after the original Git history was lost.
 *
 * License: MIT
 */

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#ifndef WINVER
#define WINVER 0x0601
#endif

#define WIN32_LEAN_AND_MEAN
#define _CRT_SECURE_NO_WARNINGS

#include <windows.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <conio.h>
#include <io.h>
#include <fcntl.h>
#include <wctype.h>
#include <wchar.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../third_party/stb_image_write.h"

#define EGGY_SHOT_VERSION "1.1.0"
#define EGGY_SHOT_MAX_WAIT_MS 60000
#define EGGY_SHOT_MAX_CAPTURE_DIM 16384
#define EGGY_SHOT_MIN_POLL_MS 1000   /* 轮询等待渲染的最短总时长 */
#define EGGY_SHOT_POLL_INTERVAL_MS 100 /* 两次捕获尝试之间的间隔 */

#ifndef PW_RENDERFULLCONTENT
#define PW_RENDERFULLCONTENT 0x00000002
#endif

typedef enum {
    MIN_AUTO = 0,
    MIN_RESTORE = 1,
    MIN_SKIP = 2
} MinimizedPolicy;

static void *xmalloc(size_t size) {
    void *p = malloc(size ? size : 1);
    if (!p) {
        fputs("eggy-shot: out of memory\n", stderr);
        exit(5);
    }
    return p;
}

static void *xrealloc(void *p, size_t size) {
    void *q = realloc(p, size ? size : 1);
    if (!q) {
        fputs("eggy-shot: out of memory\n", stderr);
        exit(5);
    }
    return q;
}

static BOOL stdout_is_console(void) {
    DWORD mode;
    return GetConsoleMode(GetStdHandle(STD_OUTPUT_HANDLE), &mode) != 0;
}

static BOOL stdin_is_console(void) {
    DWORD mode;
    return GetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), &mode) != 0;
}

static void init_console(void) {
    if (stdout_is_console()) {
        SetConsoleOutputCP(CP_UTF8);
        SetConsoleCP(CP_UTF8);
    }
}

static void fprint_w(FILE *stream, const WCHAR *text) {
    if (!text) return;
    int needed = WideCharToMultiByte(CP_UTF8, 0, text, -1, NULL, 0, NULL, NULL);
    if (needed <= 0) return;
    char *utf8 = (char *)xmalloc((size_t)needed);
    if (WideCharToMultiByte(CP_UTF8, 0, text, -1, utf8, needed, NULL, NULL))
        fputs(utf8, stream);
    free(utf8);
}

static BOOL wstr_icontains(const WCHAR *haystack, const WCHAR *needle) {
    if (!needle || !needle[0]) return TRUE;
    if (!haystack) return FALSE;
    size_t nl = wcslen(needle);
    size_t hl = wcslen(haystack);
    if (nl > hl) return FALSE;
    for (size_t i = 0; i + nl <= hl; ++i) {
        size_t j = 0;
        while (j < nl && towlower(haystack[i + j]) == towlower(needle[j])) ++j;
        if (j == nl) return TRUE;
    }
    return FALSE;
}

static BOOL rect_is_valid(const RECT *rect) {
    return rect && rect->right > rect->left && rect->bottom > rect->top;
}

static BOOL rect_size_is_safe(const RECT *rect) {
    if (!rect_is_valid(rect)) return FALSE;
    return rect->right - rect->left <= EGGY_SHOT_MAX_CAPTURE_DIM &&
           rect->bottom - rect->top <= EGGY_SHOT_MAX_CAPTURE_DIM;
}

static BOOL get_physical_window_rect(HWND hwnd, RECT *rect) {
    if (!hwnd || !IsWindow(hwnd) || !rect) return FALSE;
    memset(rect, 0, sizeof(*rect));
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS,
                                        rect, sizeof(*rect))) &&
        rect_is_valid(rect)) {
        return TRUE;
    }
    return GetWindowRect(hwnd, rect) && rect_is_valid(rect);
}

typedef struct {
    HWND hwnd;
    HWND restore_hwnd;
    DWORD pid;
    WCHAR process[260];
    WCHAR title[512];
    WCHAR parent_title[512];
    BOOL visible;
    BOOL iconic;
    BOOL cloaked;
    BOOL is_viewport;
    RECT rect;
} WinInfo;

typedef struct {
    WinInfo *items;
    size_t count;
    size_t capacity;
} WinList;

static void winlist_push(WinList *list, const WinInfo *item) {
    if (list->count == list->capacity) {
        list->capacity = list->capacity ? list->capacity * 2 : 16;
        list->items = (WinInfo *)xrealloc(list->items,
                                          list->capacity * sizeof(WinInfo));
    }
    list->items[list->count++] = *item;
}

static void winlist_free(WinList *list) {
    free(list->items);
    list->items = NULL;
    list->count = 0;
    list->capacity = 0;
}

static BOOL get_process_name(DWORD pid, WCHAR *out, size_t out_count) {
    HANDLE process;
    WCHAR path[MAX_PATH];
    DWORD size = MAX_PATH;
    WCHAR *base;

    if (!pid || !out || out_count < 2) return FALSE;
    out[0] = 0;
    process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return FALSE;
    if (!QueryFullProcessImageNameW(process, 0, path, &size)) {
        CloseHandle(process);
        return FALSE;
    }
    CloseHandle(process);
    base = wcsrchr(path, L'\\');
    base = base ? base + 1 : path;
    wcsncpy(out, base, out_count - 1);
    out[out_count - 1] = 0;
    size_t length = wcslen(out);
    if (length > 4 && _wcsicmp(out + length - 4, L".exe") == 0)
        out[length - 4] = 0;
    return TRUE;
}

typedef struct {
    const WCHAR *process;
    DWORD pid;
    const WCHAR *title;
    BOOL all;
    BOOL pick_viewport;
    BOOL filter_to_viewport;
    WinList *list;
} EnumContext;

static BOOL CALLBACK find_viewport_proc(HWND hwnd, LPARAM param) {
    HWND *found = (HWND *)param;
    WCHAR class_name[256] = {0};
    GetClassNameW(hwnd, class_name, 256);
    if (_wcsicmp(class_name, L"Win32Window") == 0) {
        *found = hwnd;
        return FALSE;
    }
    return TRUE;
}

static HWND find_viewport_child(HWND parent) {
    HWND found = NULL;
    EnumChildWindows(parent, find_viewport_proc, (LPARAM)&found);
    return found;
}

static BOOL default_window_filter_active(const EnumContext *context) {
    /* --pid/--title 只缩小候选集合，不应改变默认的中央视窗筛选；
       只有显式 --all 才列出同进程的辅助窗口。 */
    return context->filter_to_viewport && !context->all;
}

static BOOL CALLBACK enum_window_proc(HWND hwnd, LPARAM param) {
    EnumContext *context = (EnumContext *)param;
    DWORD pid = 0;
    WCHAR process[260] = {0};
    WCHAR main_title[512] = {0};
    WCHAR class_name[256] = {0};
    HWND target = hwnd;
    HWND restore_hwnd = hwnd;
    BOOL is_viewport = FALSE;
    RECT rect;
    WinInfo info;

    GetWindowThreadProcessId(hwnd, &pid);
    if (!pid || (context->pid && context->pid != pid)) return TRUE;
    if (context->process) {
        if (!get_process_name(pid, process, sizeof(process) / sizeof(process[0])))
            return TRUE;
        if (_wcsicmp(process, context->process) != 0) return TRUE;
    } else {
        get_process_name(pid, process, sizeof(process) / sizeof(process[0]));
    }

    GetWindowTextW(hwnd, main_title, sizeof(main_title) / sizeof(main_title[0]));
    if (context->title && !wstr_icontains(main_title, context->title)) return TRUE;
    if (!context->all && !context->process && !main_title[0]) return TRUE;

    GetClassNameW(hwnd, class_name, sizeof(class_name) / sizeof(class_name[0]));
    if (context->pick_viewport && _wcsicmp(class_name, L"Qt5QWindowIcon") == 0) {
        HWND viewport = find_viewport_child(hwnd);
        if (viewport) {
            target = viewport;
            is_viewport = TRUE;
        }
    }

    memset(&info, 0, sizeof(info));
    info.hwnd = target;
    info.restore_hwnd = restore_hwnd;
    info.pid = pid;
    info.is_viewport = is_viewport;
    info.visible = IsWindowVisible(target);
    info.iconic = IsIconic(restore_hwnd);
    wcscpy(info.process, process);
    wcsncpy(info.parent_title, main_title, 511);
    info.parent_title[511] = 0;
    GetWindowTextW(target, info.title, 512);
    if (!info.title[0]) {
        wcsncpy(info.title, main_title, 511);
        info.title[511] = 0;
    }
    DwmGetWindowAttribute(restore_hwnd, DWMWA_CLOAKED, &info.cloaked,
                          sizeof(info.cloaked));
    if (!get_physical_window_rect(target, &rect)) return TRUE;
    info.rect = rect;
    if (default_window_filter_active(context) && !info.is_viewport) return TRUE;
    winlist_push(context->list, &info);
    return TRUE;
}

static long long window_area(const WinInfo *item) {
    long long width = item->rect.right - item->rect.left;
    long long height = item->rect.bottom - item->rect.top;
    return width > 0 && height > 0 ? width * height : 0;
}

static int compare_windows(const void *left_ptr, const void *right_ptr) {
    const WinInfo *left = (const WinInfo *)left_ptr;
    const WinInfo *right = (const WinInfo *)right_ptr;
    if (left->is_viewport != right->is_viewport)
        return left->is_viewport ? -1 : 1;
    if (left->visible != right->visible) return left->visible ? -1 : 1;
    if (left->iconic != right->iconic) return left->iconic ? 1 : -1;
    if (window_area(left) != window_area(right))
        return window_area(left) < window_area(right) ? 1 : -1;
    return 0;
}

static void find_windows(const WCHAR *process, DWORD pid, const WCHAR *title,
                         BOOL all, BOOL pick_viewport, BOOL filter_to_viewport,
                         WinList *list) {
    EnumContext context;
    memset(&context, 0, sizeof(context));
    context.process = process;
    context.pid = pid;
    context.title = title;
    context.all = all;
    context.pick_viewport = pick_viewport;
    context.filter_to_viewport = filter_to_viewport;
    context.list = list;
    EnumWindows(enum_window_proc, (LPARAM)&context);
    if (list->count > 1)
        qsort(list->items, list->count, sizeof(WinInfo), compare_windows);
}

typedef struct {
    DWORD nonblack;   /* RGB 任一通道 > 8 的像素数（排除全黑） */
    DWORD white;      /* RGB 全部 > 245 的近白像素数 */
} FrameStats;

/* 单遍统计一帧：非黑像素与近白像素。近白像素用于识别"白屏"——加载中
   视窗常呈现纯黑或纯白，二者都应视为"画面未就绪"，不能当作有效截图。 */
static void frame_stats(const unsigned char *buffer, int width, int height,
                        FrameStats *stats) {
    size_t pixels = (size_t)width * (size_t)height;
    DWORD nonblack = 0, white = 0;
    for (size_t i = 0; i < pixels; ++i) {
        const unsigned char *p = buffer + i * 4;
        if (p[0] > 8 || p[1] > 8 || p[2] > 8) ++nonblack;
        if (p[0] > 245 && p[1] > 245 && p[2] > 245) ++white;
    }
    stats->nonblack = nonblack;
    stats->white = white;
}

/* 帧可用性：既不能是几乎全黑，也不能是几乎全白。
   纯黑帧：nonblack 接近 0；纯白帧：nonwhite 接近 0。 */
static BOOL frame_is_usable(DWORD total, const FrameStats *stats) {
    DWORD minimum = total / 1000;
    if (minimum < 1) minimum = 1;
    if (total == 0) return FALSE;
    if (stats->nonblack < minimum) return FALSE;
    if (total - stats->white < minimum) return FALSE;
    return TRUE;
}

static unsigned char *create_dib(int width, int height, HDC *dc_out,
                                 HBITMAP *bitmap_out) {
    BITMAPINFO info;
    void *bits = NULL;
    HDC dc;
    HBITMAP bitmap;

    memset(&info, 0, sizeof(info));
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    dc = CreateCompatibleDC(NULL);
    if (!dc) return NULL;
    bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!bitmap || !bits) {
        if (bitmap) DeleteObject(bitmap);
        DeleteDC(dc);
        return NULL;
    }
    SelectObject(dc, bitmap);
    *dc_out = dc;
    *bitmap_out = bitmap;
    return (unsigned char *)bits;
}

typedef struct {
    unsigned char *bgra;
    FrameStats stats;
    DWORD total;
} CaptureFrame;

static void capture_frame_free(CaptureFrame *frame) {
    if (!frame) return;
    free(frame->bgra);
    free(frame);
}

/* 主路径：PrintWindow(PW_RENDERFULLCONTENT)。只负责抓取原始帧与统计，
   是否"可用"（非黑非白）由调用方统一判断。硬失败（PrintWindow 返回失败）
   时返回 NULL。 */
static CaptureFrame *capture_print_window(HWND hwnd, int width, int height) {
    HDC dc = NULL;
    HBITMAP bitmap = NULL;
    unsigned char *bits;
    CaptureFrame *out;
    size_t size = (size_t)width * (size_t)height * 4;

    bits = create_dib(width, height, &dc, &bitmap);
    if (!bits) return NULL;
    memset(bits, 0, size);
    if (!PrintWindow(hwnd, dc, PW_RENDERFULLCONTENT)) {
        DeleteObject(bitmap);
        DeleteDC(dc);
        return NULL;
    }
    out = (CaptureFrame *)xmalloc(sizeof(*out));
    memset(out, 0, sizeof(*out));
    out->bgra = (unsigned char *)xmalloc(size);
    memcpy(out->bgra, bits, size);
    frame_stats(out->bgra, width, height, &out->stats);
    out->total = (DWORD)((size_t)width * (size_t)height);
    DeleteObject(bitmap);
    DeleteDC(dc);
    return out;
}

static LRESULT CALLBACK thumbnail_host_proc(HWND hwnd, UINT message,
                                            WPARAM wparam, LPARAM lparam) {
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

/* 创建用于 DWM 缩略图合成的隐藏 host 窗口。
   - 尺寸必须能容纳缩略图 destination，否则 PrintWindow 只拿到 1x1 空白
   - 位置放屏幕外（-32000），避免出现在桌面上
   - SW_SHOWNOACTIVATE：DWM 只在 host 可见时才合成缩略图内容，
     同时 WS_EX_NOACTIVATE + WS_EX_TOOLWINDOW 保证不抢焦点、不进任务栏 */
static HWND create_thumbnail_host(int width, int height) {
    static const WCHAR class_name[] = L"EggyShotThumbnailHost";
    static BOOL registered = FALSE;
    WNDCLASSW wc;
    HWND host;
    if (!registered) {
        memset(&wc, 0, sizeof(wc));
        wc.lpfnWndProc = thumbnail_host_proc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.lpszClassName = class_name;
        if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
            return NULL;
        registered = TRUE;
    }
    if (width < 1) width = 1;
    if (height < 1) height = 1;
    host = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, class_name, L"",
                           WS_POPUP, -32000, -32000, width, height,
                           NULL, NULL, GetModuleHandleW(NULL), NULL);
    if (host) ShowWindow(host, SW_SHOWNOACTIVATE);
    return host;
}

/* DWM 缩略图离屏合成：把 source 窗口（通常是主窗口）作为 DWM 缩略图
   源，渲染到屏幕外的隐藏 host 窗口上，再用 PrintWindow(host) 抓取。
   当 target（视窗子窗口）相对 source 的位置可通过 MapWindowPoints 获得时，
   用 rcSource 精确裁剪出 target 区域——这样即使窗口最小化（DWM 保留最近
   一次合成帧），也能不恢复窗口拿到视窗画面，做到绝对无感截图。 */
static CaptureFrame *capture_dwm_thumbnail(HWND target, HWND source,
                                           int width, int height) {
    HWND host = create_thumbnail_host(width, height);
    HTHUMBNAIL thumbnail = NULL;
    DWM_THUMBNAIL_PROPERTIES props;
    RECT destination = {0, 0, width, height};
    RECT source_rect = {0, 0, 0, 0};
    HRESULT hr;
    CaptureFrame *result = NULL;
    HDC dc = NULL;
    HBITMAP bitmap = NULL;
    unsigned char *bits;
    size_t size = (size_t)width * (size_t)height * 4;

    if (!host) return NULL;
    hr = DwmRegisterThumbnail(host, source, &thumbnail);
    if (FAILED(hr)) {
        DestroyWindow(host);
        return NULL;
    }
    /* 计算 target 相对 source 的位置（最小化窗口下 MapWindowPoints 仍可用） */
    if (target && source && target != source) {
        POINT points[2] = {{0, 0}, {width, height}};
        /* MapWindowPoints 返回的是坐标位移，位移为零仍可能是成功结果，
           因此一次映射两个点并只检查结果坐标，避免漏掉零偏移子窗口。 */
        MapWindowPoints(target, source, points, 2);
        if (points[1].x > points[0].x && points[1].y > points[0].y) {
            source_rect.left = points[0].x;
            source_rect.top = points[0].y;
            source_rect.right = points[1].x;
            source_rect.bottom = points[1].y;
        }
    }
    memset(&props, 0, sizeof(props));
    props.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_VISIBLE | DWM_TNP_OPACITY;
    if (source_rect.right > source_rect.left) {
        props.dwFlags |= DWM_TNP_RECTSOURCE;
        props.rcSource = source_rect;
    }
    props.rcDestination = destination;
    props.fVisible = TRUE;
    props.opacity = 255;
    hr = DwmUpdateThumbnailProperties(thumbnail, &props);
    if (SUCCEEDED(hr)) {
        bits = create_dib(width, height, &dc, &bitmap);
        if (bits) {
            memset(bits, 0, size);
            UpdateWindow(host);
            /* DwmFlush 让缩略图属性尽快进入合成队列；短暂让步给消息循环，
               避免固定长等待拖慢每一次重试。 */
            DwmFlush();
            Sleep(16);
            if (PrintWindow(host, dc, PW_RENDERFULLCONTENT)) {
                result = (CaptureFrame *)xmalloc(sizeof(*result));
                memset(result, 0, sizeof(*result));
                result->bgra = (unsigned char *)xmalloc(size);
                memcpy(result->bgra, bits, size);
                frame_stats(result->bgra, width, height, &result->stats);
                result->total = (DWORD)((size_t)width * (size_t)height);
            }
            DeleteObject(bitmap);
            DeleteDC(dc);
        }
    }
    DwmUnregisterThumbnail(thumbnail);
    DestroyWindow(host);
    return result;
}

static CaptureFrame *crop_bgra(const unsigned char *source, int source_width,
                               int source_height, int x, int y, int width,
                               int height) {
    size_t row_size;
    unsigned char *result;
    CaptureFrame *out;
    if (!source || x < 0 || y < 0 || width <= 0 || height <= 0 ||
        x + width > source_width || y + height > source_height) return NULL;
    row_size = (size_t)width * 4;
    result = (unsigned char *)xmalloc(row_size * (size_t)height);
    for (int row = 0; row < height; ++row) {
        memcpy(result + (size_t)row * row_size,
               source + ((size_t)(y + row) * (size_t)source_width + x) * 4,
               row_size);
    }
    out = (CaptureFrame *)xmalloc(sizeof(*out));
    memset(out, 0, sizeof(*out));
    out->bgra = result;
    frame_stats(result, width, height, &out->stats);
    out->total = (DWORD)((size_t)width * (size_t)height);
    return out;
}

typedef struct {
    const char *method;
    BOOL restored;
    BOOL cloaked;   /* 兼容字段；默认 skip 路径不改变 DWM 隐身状态 */
    DWORD nonblack;
    DWORD white;
    DWORD total;
    BOOL unstable;   /* 最终帧始终为黑/白屏等未加载画面，返回的是最近一次原始帧 */
    int width;
    int height;
    RECT rect;
} CaptureMeta;

/* 截图收尾：恢复窗口原始放置状态，并把前台焦点归还给截图前的窗口，
   尽量做到窗口状态与截图前一致。 */
static void restore_window_state(HWND hwnd, BOOL was_restored,
                                 const WINDOWPLACEMENT *saved_placement,
                                 BOOL has_placement, HWND prev_foreground) {
    if (was_restored && has_placement && saved_placement)
        SetWindowPlacement(hwnd, saved_placement);
    if (was_restored && !IsIconic(hwnd))
        ShowWindow(hwnd, SW_MINIMIZE);
    if (prev_foreground && IsWindow(prev_foreground) &&
        prev_foreground != hwnd && GetForegroundWindow() == hwnd)
        SetForegroundWindow(prev_foreground);
}

/* 顶层捕获入口：
   - 窗口最小化时，默认（--minimized skip）只走"DWM 缩略图离屏合成"与
     PrintWindow 缓存帧：
     不恢复窗口，直接取 DWM 保留的最近合成帧截取视窗画面，对用户绝对无感
     （桌面/任务栏/Alt-Tab 全程无痕迹）。若预算内只有黑/白屏，返回最近帧
     并标记 unstable，不以隐式恢复换取一张可能打扰用户的截图。
   - 显式 --minimized auto/restore 时，最小化窗口在屏幕内恢复->截图->还原
     （传统行为，会短暂呼出窗口）。
   - 在超时预算内轮询捕获，直到出现"非黑且非白"的有效画面；
     视窗加载中（黑屏/白屏）会持续重试，避免一次抓帧截到未就绪的画面；
     预算耗尽仍未就绪时，返回最近一次原始帧并在 meta->unstable 标记。 */
static unsigned char *capture_window(HWND target, HWND restore_hwnd,
                                     MinimizedPolicy policy, DWORD wait_ms,
                                     CaptureMeta *meta) {
    RECT target_rect;
    RECT parent_rect;
    BOOL restored = FALSE;
    BOOL was_iconic = IsIconic(restore_hwnd);
    HWND prev_foreground = NULL;
    WINDOWPLACEMENT saved_placement;
    BOOL has_placement = FALSE;
    int width = 0, height = 0;
    DWORD poll_budget_ms;
    DWORD poll_started;
    CaptureFrame *last_frame = NULL;
    const char *last_method = NULL;
    unsigned char *result_bgra = NULL;

    memset(meta, 0, sizeof(*meta));
    if (was_iconic) {
        prev_foreground = GetForegroundWindow(); /* 截图后归还焦点 */
        if (policy != MIN_SKIP) {
            /* auto/restore：屏幕内恢复（用户显式选择，可能短暂呼出窗口）。 */
            saved_placement.length = sizeof(saved_placement);
            has_placement = GetWindowPlacement(restore_hwnd, &saved_placement);
            ShowWindow(restore_hwnd, SW_RESTORE);
            restored = TRUE;
        }
        /* MIN_SKIP：不立即恢复，先在轮询循环中尝试无感的 DWM 缩略图路径 */
    }
    if (!get_physical_window_rect(target, &target_rect) ||
        !rect_size_is_safe(&target_rect))
        goto done;
    width = target_rect.right - target_rect.left;
    height = target_rect.bottom - target_rect.top;
    meta->total = (DWORD)((size_t)width * (size_t)height);
    meta->width = width;
    meta->height = height;
    meta->rect = target_rect;

    poll_budget_ms = wait_ms > EGGY_SHOT_MIN_POLL_MS ? wait_ms
                                                     : EGGY_SHOT_MIN_POLL_MS;
    poll_started = GetTickCount();

    for (;;) {
        const char *method;
        CaptureFrame *frame;
        if (!restored && was_iconic) {
            /* 最小化且未恢复：只走不改变窗口状态的缓存捕获路径。 */
            frame = capture_dwm_thumbnail(target, restore_hwnd, width, height);
            if (frame) {
                method = "dwm-thumbnail";
                if (frame_is_usable(meta->total, &frame->stats)) {
                    meta->method = method;
                    meta->nonblack = frame->stats.nonblack;
                    meta->white = frame->stats.white;
                    result_bgra = frame->bgra;
                    frame->bgra = NULL; /* 所有权转移给调用方 */
                    capture_frame_free(frame);
                    capture_frame_free(last_frame);
                    goto success;
                }
                capture_frame_free(last_frame);
                last_frame = frame;
                last_method = method;
            }
            /* skip 策略不恢复窗口；继续轮询 DWM 缓存，最后返回最近帧并
               标记 unstable。这样即使缩略图不可用，也不会抢焦点或闪屏。 */
            frame = capture_print_window(target, width, height);
            if (frame) {
                method = "minimized-printwindow";
                if (frame_is_usable(meta->total, &frame->stats)) {
                    meta->method = method;
                    meta->nonblack = frame->stats.nonblack;
                    meta->white = frame->stats.white;
                    result_bgra = frame->bgra;
                    frame->bgra = NULL;
                    capture_frame_free(frame);
                    capture_frame_free(last_frame);
                    goto success;
                }
                capture_frame_free(last_frame);
                last_frame = frame;
                last_method = method;
            }
            if ((DWORD)(GetTickCount() - poll_started) >= poll_budget_ms) break;
            Sleep(EGGY_SHOT_POLL_INTERVAL_MS);
            continue;
        }
        frame = capture_print_window(target, width, height);
        if (frame) {
            method = restored ? "restore-printwindow" : "printwindow";
        } else {
            frame = capture_dwm_thumbnail(target, restore_hwnd, width, height);
            if (frame) method = restored ? "restore-dwm-thumbnail"
                                         : "dwm-thumbnail";
        }
        if (frame) {
            if (frame_is_usable(meta->total, &frame->stats)) {
                meta->method = method;
                meta->nonblack = frame->stats.nonblack;
                meta->white = frame->stats.white;
                result_bgra = frame->bgra;
                frame->bgra = NULL; /* 所有权转移给调用方 */
                capture_frame_free(frame);
                capture_frame_free(last_frame);
                goto success;
            }
            /* 画面仍为黑屏/白屏等未加载状态：暂存最近一帧，继续轮询 */
            capture_frame_free(last_frame);
            last_frame = frame;
            last_method = method;
        }
        if ((DWORD)(GetTickCount() - poll_started) >= poll_budget_ms) break;
        Sleep(EGGY_SHOT_POLL_INTERVAL_MS);
    }

    /* 预算耗尽仍未等到有效画面：若曾抓到过原始帧，返回它并标记不稳定，
       让调用方/Agent 通过 nonblack_ratio 等字段自行判断。 */
    if (last_frame) {
        meta->method = last_method ? last_method : "printwindow";
        meta->nonblack = last_frame->stats.nonblack;
        meta->white = last_frame->stats.white;
        meta->unstable = TRUE;
        result_bgra = last_frame->bgra;
        last_frame->bgra = NULL; /* 所有权转移给调用方 */
        capture_frame_free(last_frame);
        goto success;
    }

    /* 直接捕获视窗失败：尝试截父窗口再裁剪出视窗区域 */
    if (target != restore_hwnd && get_physical_window_rect(restore_hwnd, &parent_rect) &&
        rect_size_is_safe(&parent_rect)) {
        int parent_width = parent_rect.right - parent_rect.left;
        int parent_height = parent_rect.bottom - parent_rect.top;
        /* 窗口最小化时父窗口退回图标布局（面积小于目标视窗），
           裁剪坐标必然越界，直接放弃这条路径 */
        if ((long long)parent_width * parent_height >= (long long)width * height) {
            CaptureFrame *parent = capture_print_window(restore_hwnd, parent_width,
                                                         parent_height);
            if (!parent)
                parent = capture_dwm_thumbnail(restore_hwnd, restore_hwnd,
                                               parent_width, parent_height);
            if (parent) {
                CaptureFrame *crop = crop_bgra(parent->bgra, parent_width, parent_height,
                                               target_rect.left - parent_rect.left,
                                               target_rect.top - parent_rect.top,
                                               width, height);
                capture_frame_free(parent);
                if (crop) {
                    meta->method = restored ? "restore-parent-printwindow-crop"
                                             : "parent-printwindow-crop";
                    meta->nonblack = crop->stats.nonblack;
                    meta->white = crop->stats.white;
                    if (!frame_is_usable(meta->total, &crop->stats))
                        meta->unstable = TRUE;
                    result_bgra = crop->bgra;
                    crop->bgra = NULL; /* 所有权转移给调用方 */
                    capture_frame_free(crop);
                    goto success; /* 无论裁剪结果是否纯色，都尽力返回 */
                }
            }
        }
    }

done:
    capture_frame_free(last_frame);
    restore_window_state(restore_hwnd, restored, &saved_placement,
                         has_placement, prev_foreground);
    return NULL;

success:
    meta->restored = restored;
    meta->cloaked = FALSE;
    restore_window_state(restore_hwnd, restored, &saved_placement,
                         has_placement, prev_foreground);
    return result_bgra;
}

typedef struct {
    unsigned char *data;
    size_t length;
    size_t capacity;
} Buffer;

static void buffer_write(void *context, void *data, int size) {
    Buffer *buffer = (Buffer *)context;
    if (size <= 0) return;
    if (buffer->length + (size_t)size > buffer->capacity) {
        size_t capacity = buffer->capacity ? buffer->capacity * 2 : 65536;
        while (capacity < buffer->length + (size_t)size) capacity *= 2;
        buffer->data = (unsigned char *)xrealloc(buffer->data, capacity);
        buffer->capacity = capacity;
    }
    memcpy(buffer->data + buffer->length, data, (size_t)size);
    buffer->length += (size_t)size;
}

static int encode_png(const unsigned char *bgra, int width, int height,
                      Buffer *output) {
    unsigned char *rgba = (unsigned char *)xmalloc((size_t)width * height * 4);
    size_t pixels = (size_t)width * (size_t)height;
    for (size_t i = 0; i < pixels; ++i) {
        rgba[i * 4 + 0] = bgra[i * 4 + 2];
        rgba[i * 4 + 1] = bgra[i * 4 + 1];
        rgba[i * 4 + 2] = bgra[i * 4 + 0];
        rgba[i * 4 + 3] = 255;
    }
    int ok = stbi_write_png_to_func(buffer_write, output, width, height, 4,
                                    rgba, width * 4);
    free(rgba);
    return ok;
}

static int write_all(FILE *stream, const unsigned char *data, size_t length) {
    if (!stream || (!data && length)) return 0;
    if (length && fwrite(data, 1, length, stream) != length) return 0;
    if (fflush(stream) != 0) return 0;
    return ferror(stream) == 0;
}

static void json_string(FILE *stream, const WCHAR *text) {
    int length;
    char *utf8;
    if (!text) text = L"";
    length = WideCharToMultiByte(CP_UTF8, 0, text, -1, NULL, 0, NULL, NULL);
    if (length <= 0) return;
    utf8 = (char *)xmalloc((size_t)length);
    WideCharToMultiByte(CP_UTF8, 0, text, -1, utf8, length, NULL, NULL);
    for (char *p = utf8; *p; ++p) {
        switch (*p) {
            case '"': fputs("\\\"", stream); break;
            case '\\': fputs("\\\\", stream); break;
            case '\n': fputs("\\n", stream); break;
            case '\r': fputs("\\r", stream); break;
            case '\t': fputs("\\t", stream); break;
            default:
                if ((unsigned char)*p < 0x20) fprintf(stream, "\\u%04x", (unsigned char)*p);
                else fputc(*p, stream);
        }
    }
    free(utf8);
}

static void print_window_json(FILE *stream, const WinInfo *window) {
    fprintf(stream, "{\"hwnd\":%llu,\"pid\":%lu,\"process\":\"",
            (unsigned long long)(uintptr_t)window->hwnd,
            (unsigned long)window->pid);
    json_string(stream, window->process);
    fputs("\",\"title\":\"", stream);
    json_string(stream, window->title);
    fputs("\",\"parent\":\"", stream);
    json_string(stream, window->parent_title);
    fprintf(stream, "\",\"viewport\":%s,\"visible\":%s,\"minimized\":%s,\"cloaked\":%s,\"rect\":[%d,%d,%d,%d]}",
            window->is_viewport ? "true" : "false",
            window->visible ? "true" : "false",
            window->iconic ? "true" : "false",
            window->cloaked ? "true" : "false",
            (int)window->rect.left, (int)window->rect.top,
            (int)window->rect.right, (int)window->rect.bottom);
}

static void print_capture_success_json(FILE *stream, const WinInfo *window,
                                       const CaptureMeta *meta, size_t bytes,
                                       const WCHAR *path, BOOL to_stdout,
                                       BOOL ambiguous) {
    double ratio = meta->total ? (double)meta->nonblack / meta->total : 0.0;
    double nonwhite_ratio = meta->total
                                ? (double)(meta->total - meta->white) / meta->total
                                : 0.0;
    fprintf(stream, "{\"tool\":\"eggy-shot\",\"version\":\"%s\",\"command\":\"capture\",\"success\":true,\"window\":",
            EGGY_SHOT_VERSION);
    print_window_json(stream, window);
    fprintf(stream, ",\"capture\":{\"method\":\"%s\",\"width\":%d,\"height\":%d,\"bytes\":%zu,\"restored\":%s,\"cloaked\":%s,\"nonblack_ratio\":%.4f,\"nonwhite_ratio\":%.4f,\"unstable\":%s},\"output\":{\"path\":\"",
            meta->method ? meta->method : "unknown", meta->width, meta->height,
            bytes, meta->restored ? "true" : "false",
            meta->cloaked ? "true" : "false", ratio, nonwhite_ratio,
            meta->unstable ? "true" : "false");
    if (path) json_string(stream, path);
    fprintf(stream, "\",\"format\":\"png\"%s},\"ambiguous\":%s}\n",
            to_stdout ? ",\"stdout\":true" : "",
            ambiguous ? "true" : "false");
}

typedef struct {
    WCHAR process[64];
    WCHAR title[256];
    DWORD pid;
    WCHAR output[MAX_PATH];
    BOOL to_stdout;
    BOOL list;
    BOOL all;
    BOOL json;
    MinimizedPolicy min_policy;
    DWORD wait_ms;
    BOOL help;
    BOOL version;
    BOOL interactive;
    BOOL process_set;
} Options;

static void print_help(void) {
    printf("eggy-shot v%s - Egg Party editor viewport capture tool\n\n", EGGY_SHOT_VERSION);
    puts("用法: eggy-shot [选项]\n");
    puts("窗口匹配（默认按进程名 client，三者可组合取交集）:");
    puts("  -p, --process <name>   进程名（不含 .exe），默认 client");
    puts("      --pid <pid>        精确进程 PID（多实例时最可靠）");
    puts("  -t, --title <substr>   窗口标题子串（大小写不敏感）");
    puts("      --list             仅列出下钻到的中央视窗，不截图（可加 --all 排查全部窗口）\n");
    puts("输出:");
    puts("  -o, --output <path>    输出 PNG 路径（默认 eggy-shot-<时间戳>.png）");
    puts("      --stdout           把 PNG 字节直接写 stdout（配合 --json 时 JSON 走 stderr）");
    puts("      --json             输出机器可读 JSON（便于 Agent 解析）\n");
    puts("最小化窗口策略:");
    puts("      --minimized <skip|auto|restore>");
    puts("        skip     （默认）最小化窗口用 DWM 缩略图离屏合成截图，");
    puts("                          不恢复窗口、不碰窗口状态，对用户绝对无感；");
    puts("                          另尝试 PrintWindow 缓存帧；超时返回最近帧并标记 unstable");
    puts("        auto     最小化窗口在屏幕内恢复->截图->还原（会呼出窗口）");
    puts("        restore         同 auto");
    puts("      --wait-ms <ms>     等待渲染的超时（默认 300；工具会轮询捕获直至画面");
    puts("                         就绪或超时，实际至少等待 1000ms，避免截到加载中的");
    puts("                         黑屏/白屏）");
    puts("其他:");
    puts("  -i, --interactive     交互菜单模式（双击 exe 或直接运行无参数时自动进入）");
    puts("  -h, --help             显示本帮助");
    puts("  -v, -V, --version      显示版本\n");
    puts("退出码: 0 成功 / 1 参数错误 / 2 未找到窗口 / 3 截图失败 / 4 写出失败\n");
    puts("示例:");
    puts("  eggy-shot                            截取 client 进程中央视窗");
    puts("  eggy-shot --pid 1234 -o shot.png     按 PID 截取（多实例精确指定）");
    puts("  eggy-shot --list                     列出编辑器中央视窗");
    puts("  eggy-shot --list --all               排查模式，列出全部匹配窗口");
    puts("  eggy-shot --title 试玩 --stdout      按标题匹配并输出 PNG 到 stdout");
}

static int parse_int_wide(const WCHAR *text, long *value) {
    WCHAR *end = NULL;
    long parsed;
    if (!text || !text[0]) return -1;
    parsed = wcstol(text, &end, 10);
    if (end == text || *end != 0) return -1;
    *value = parsed;
    return 0;
}

static int require_value(int index, int argc, LPWSTR *argv, const WCHAR **value,
                         const WCHAR *option) {
    if (index + 1 >= argc) {
        fputs("eggy-shot: ", stderr);
        fprint_w(stderr, option);
        fputs(" 需要参数\n", stderr);
        return -1;
    }
    *value = argv[index + 1];
    return 0;
}

static int parse_options(int argc, LPWSTR *argv, Options *options) {
    memset(options, 0, sizeof(*options));
    options->min_policy = MIN_SKIP; /* 默认严格不恢复窗口，保持窗口原状态 */
    options->wait_ms = 300;
    for (int i = 1; i < argc; ++i) {
        const WCHAR *arg = argv[i];
        const WCHAR *value;
        long number;
        if (!wcscmp(arg, L"-h") || !wcscmp(arg, L"--help")) { options->help = TRUE; continue; }
        if (!wcscmp(arg, L"-v") || !wcscmp(arg, L"-V") || !wcscmp(arg, L"--version")) { options->version = TRUE; continue; }
        if (!wcscmp(arg, L"--stdout")) { options->to_stdout = TRUE; continue; }
        if (!wcscmp(arg, L"--list")) { options->list = TRUE; continue; }
        if (!wcscmp(arg, L"--all")) { options->all = TRUE; continue; }
        if (!wcscmp(arg, L"--json")) { options->json = TRUE; continue; }
        if (!wcscmp(arg, L"-i") || !wcscmp(arg, L"--interactive")) { options->interactive = TRUE; continue; }
        if (!wcscmp(arg, L"-p") || !wcscmp(arg, L"--process")) {
            if (require_value(i, argc, argv, &value, arg) != 0) return -1;
            wcsncpy(options->process, value, 63); options->process[63] = 0;
            options->process_set = TRUE; ++i; continue;
        }
        if (!wcscmp(arg, L"--pid")) {
            if (require_value(i, argc, argv, &value, arg) != 0) return -1;
            if (parse_int_wide(value, &number) != 0 || number <= 0 ||
                (unsigned long)number > 0xffffffffUL) {
                fputs("eggy-shot: 非法的 --pid: ", stderr); fprint_w(stderr, value); fputc('\n', stderr); return -1;
            }
            options->pid = (DWORD)number; ++i; continue;
        }
        if (!wcscmp(arg, L"-t") || !wcscmp(arg, L"--title")) {
            if (require_value(i, argc, argv, &value, arg) != 0) return -1;
            wcsncpy(options->title, value, 255); options->title[255] = 0; ++i; continue;
        }
        if (!wcscmp(arg, L"-o") || !wcscmp(arg, L"--output")) {
            if (require_value(i, argc, argv, &value, arg) != 0) return -1;
            wcsncpy(options->output, value, MAX_PATH - 1); options->output[MAX_PATH - 1] = 0; ++i; continue;
        }
        if (!wcscmp(arg, L"--minimized")) {
            if (require_value(i, argc, argv, &value, arg) != 0) return -1;
            if (!_wcsicmp(value, L"auto")) options->min_policy = MIN_AUTO;
            else if (!_wcsicmp(value, L"restore")) options->min_policy = MIN_RESTORE;
            else if (!_wcsicmp(value, L"skip")) options->min_policy = MIN_SKIP;
            else { fputs("eggy-shot: 非法 --minimized 取值: ", stderr); fprint_w(stderr, value); fputc('\n', stderr); return -1; }
            ++i; continue;
        }
        if (!wcscmp(arg, L"--wait-ms")) {
            if (require_value(i, argc, argv, &value, arg) != 0) return -1;
            if (parse_int_wide(value, &number) != 0 || number < 0 || number > EGGY_SHOT_MAX_WAIT_MS) {
                fprintf(stderr, "eggy-shot: 非法的 --wait-ms: "); fprint_w(stderr, value);
                fprintf(stderr, "（范围 0-%d）\n", EGGY_SHOT_MAX_WAIT_MS); return -1;
            }
            options->wait_ms = (DWORD)number; ++i; continue;
        }
        fputs("eggy-shot: 未知参数: ", stderr); fprint_w(stderr, arg); fputc('\n', stderr); return -1;
    }
    return 0;
}

static void make_default_output(WCHAR *output, size_t capacity) {
    SYSTEMTIME now;
    GetLocalTime(&now);
    swprintf(output, capacity, L"eggy-shot-%04d%02d%02d-%02d%02d%02d.png",
             now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond);
}

static const WCHAR *selected_process(const Options *options, WCHAR *buffer,
                                     size_t capacity) {
    if (options->process_set) return options->process;
    if (options->pid || options->title[0] || options->all) return NULL;
    wcsncpy(buffer, L"client", capacity - 1); buffer[capacity - 1] = 0;
    return buffer;
}

static int run_list(const Options *options, const WCHAR *process) {
    WinList list = {0};
    find_windows(process, options->pid, options->title[0] ? options->title : NULL,
                 options->all, TRUE, TRUE, &list);
    if (options->json) {
        printf("{\"tool\":\"eggy-shot\",\"version\":\"%s\",\"command\":\"list\",\"count\":%zu,\"windows\":[", EGGY_SHOT_VERSION, list.count);
        for (size_t i = 0; i < list.count; ++i) {
            if (i) putchar(',');
            print_window_json(stdout, &list.items[i]);
        }
        puts("]}");
    } else {
        printf("%-9s %-12s %-8s %-10s %-12s %-14s %-24s %s\n", "type", "hwnd", "pid", "minimized", "size", "process", "title", "parent");
        for (size_t i = 0; i < list.count; ++i) {
            WinInfo *item = &list.items[i];
            printf("%-9s %-12llu %-8lu %-10s %dx%-8d ", item->is_viewport ? "viewport" : "main", (unsigned long long)(uintptr_t)item->hwnd, (unsigned long)item->pid, item->iconic ? "yes" : "no", (int)(item->rect.right - item->rect.left), (int)(item->rect.bottom - item->rect.top));
            fprint_w(stdout, item->process); fputs("  ", stdout); fprint_w(stdout, item->title); fputs("  ", stdout); fprint_w(stdout, item->parent_title); putchar('\n');
        }
    }
    winlist_free(&list);
    return 0;
}

static int run_capture(const Options *options, const WCHAR *process) {
    FILE *json_out = options->to_stdout ? stderr : stdout;
    WinList list = {0};
    find_windows(process, options->pid, options->title[0] ? options->title : NULL, FALSE, TRUE, TRUE, &list);
    if (!list.count) find_windows(process, options->pid, options->title[0] ? options->title : NULL, FALSE, TRUE, FALSE, &list);
    if (!list.count) {
        if (options->json) fprintf(json_out, "{\"tool\":\"eggy-shot\",\"version\":\"%s\",\"command\":\"capture\",\"success\":false,\"error\":{\"code\":\"NO_MATCH\",\"message\":\"no matching window\"}}\n", EGGY_SHOT_VERSION);
        else fputs("eggy-shot: 未找到匹配窗口，可用 --list 查看候选。\n", stderr);
        winlist_free(&list); return 2;
    }
    WinInfo *target = &list.items[0];
    BOOL ambiguous = list.count > 1;
    CaptureMeta meta;
    unsigned char *bgra;
    Buffer png = {0};
    if (ambiguous && !options->json) fprintf(stderr, "eggy-shot: 匹配到 %zu 个窗口，默认取最优者；可用 --pid 精确指定。\n", list.count);
    if (options->to_stdout) _setmode(_fileno(stdout), _O_BINARY);
    bgra = capture_window(target->hwnd, target->restore_hwnd, options->min_policy, options->wait_ms, &meta);
    if (!bgra) {
        if (options->json)
            fprintf(json_out, "{\"tool\":\"eggy-shot\",\"version\":\"%s\",\"command\":\"capture\",\"success\":false,\"error\":{\"code\":\"CAPTURE_FAILED\",\"message\":\"capture produced no usable frame\"}}\n", EGGY_SHOT_VERSION);
        else
            fputs("eggy-shot: 截图失败：未能捕获有效帧。\n", stderr);
        winlist_free(&list); return 3;
    }
    if (!encode_png(bgra, meta.width, meta.height, &png)) {
        free(bgra); free(png.data); winlist_free(&list); fputs("eggy-shot: PNG 编码失败\n", stderr); return 3;
    }
    free(bgra);
    if (options->to_stdout) {
        int ok = write_all(stdout, png.data, png.length);
        if (!ok) {
            if (options->json) fprintf(json_out, "{\"tool\":\"eggy-shot\",\"version\":\"%s\",\"command\":\"capture\",\"success\":false,\"error\":{\"code\":\"WRITE_FAILED\",\"message\":\"failed to write PNG to stdout\"}}\n", EGGY_SHOT_VERSION);
            free(png.data); winlist_free(&list); return 4;
        }
        if (options->json) print_capture_success_json(json_out, target, &meta, png.length, NULL, TRUE, ambiguous);
    } else {
        WCHAR path[MAX_PATH];
        FILE *file;
        if (options->output[0]) wcsncpy(path, options->output, MAX_PATH - 1);
        else make_default_output(path, MAX_PATH);
        path[MAX_PATH - 1] = 0;
        file = _wfopen(path, L"wb");
        int write_ok = file && write_all(file, png.data, png.length);
        int close_ok = file ? (fclose(file) == 0) : 0;
        if (!write_ok || !close_ok) {
            fputs("eggy-shot: 无法写入 ", stderr); fprint_w(stderr, path); fputc('\n', stderr);
            free(png.data); winlist_free(&list); return 4;
        }
        if (options->json) print_capture_success_json(stdout, target, &meta, png.length, path, FALSE, ambiguous);
        else { fputs("eggy-shot: ok method=", stdout); fputs(meta.method, stdout); printf(" size=%dx%d output=", meta.width, meta.height); fprint_w(stdout, path); putchar('\n'); }
    }
    free(png.data); winlist_free(&list); return 0;
}

static void read_wide_line(WCHAR *buffer, size_t capacity) {
    buffer[0] = 0;
    if (fgetws(buffer, (int)capacity, stdin)) {
        WCHAR *newline = wcschr(buffer, L'\n'); if (newline) *newline = 0;
        newline = wcschr(buffer, L'\r'); if (newline) *newline = 0;
    }
}

static int run_interactive(const Options *options) {
    WCHAR process[64];
    WinList list = {0};
    const WCHAR *name = options->process_set ? options->process : L"client";
    wcsncpy(process, name, 63); process[63] = 0;
    find_windows(process, 0, NULL, FALSE, TRUE, TRUE, &list);
    if (!list.count) find_windows(process, 0, NULL, FALSE, TRUE, FALSE, &list);
    if (!list.count) { fputs("没有找到进程窗口：", stdout); fprint_w(stdout, process); putchar('\n'); winlist_free(&list); return 2; }
    printf("========== eggy-shot v%s 交互截图 ==========\n", EGGY_SHOT_VERSION);
    for (size_t i = 0; i < list.count; ++i) { printf("%zu. ", i + 1); fprint_w(stdout, list.items[i].title); printf(" (pid=%lu, %dx%d)\n", (unsigned long)list.items[i].pid, (int)(list.items[i].rect.right - list.items[i].rect.left), (int)(list.items[i].rect.bottom - list.items[i].rect.top)); }
    size_t choice = 1;
    if (list.count > 1) { WCHAR line[32]; printf("选择窗口 [1-%zu，回车选 1]: ", list.count); fflush(stdout); read_wide_line(line, 32); if (line[0]) { long value; if (parse_int_wide(line, &value) == 0 && value >= 1 && (size_t)value <= list.count) choice = (size_t)value; } }
    if (!CreateDirectoryW(L"shots", NULL) && GetLastError() != ERROR_ALREADY_EXISTS) { winlist_free(&list); return 4; }
    WinInfo *target = &list.items[choice - 1];
    CaptureMeta meta; unsigned char *bgra = capture_window(target->hwnd, target->restore_hwnd, options->min_policy, options->wait_ms, &meta);
    if (!bgra) { winlist_free(&list); puts("截图失败：未能捕获有效帧。"); return 3; }
    Buffer png = {0};
    if (!encode_png(bgra, meta.width, meta.height, &png)) { free(bgra); winlist_free(&list); return 3; }
    free(bgra);
    WCHAR filename[MAX_PATH], path[MAX_PATH * 2]; make_default_output(filename, MAX_PATH); swprintf(path, sizeof(path) / sizeof(path[0]), L"shots\\%ls", filename);
    FILE *file = _wfopen(path, L"wb");
    int write_ok = file && write_all(file, png.data, png.length);
    int close_ok = file ? (fclose(file) == 0) : 0;
    if (!write_ok || !close_ok) { free(png.data); winlist_free(&list); return 4; }
    free(png.data); printf("截图完成："); fprint_w(stdout, path); putchar('\n'); fputs("按任意键退出...", stdout); fflush(stdout); if (stdin_is_console()) _getch(); putchar('\n'); winlist_free(&list); return 0;
}

int main(void) {
    int argc;
    LPWSTR *argv;
    Options options;
    WCHAR process[64];
    const WCHAR *process_filter;
    int result;
    SetProcessDPIAware();
    init_console();
    argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return 1;
    if (parse_options(argc, argv, &options) != 0) { LocalFree(argv); return 1; }
    if (options.help) { print_help(); LocalFree(argv); return 0; }
    if (options.version) { printf("eggy-shot %s\n", EGGY_SHOT_VERSION); LocalFree(argv); return 0; }
    if (options.interactive || (argc == 1 && stdout_is_console())) {
        result = run_interactive(&options); LocalFree(argv); return result;
    }
    process_filter = selected_process(&options, process, sizeof(process) / sizeof(process[0]));
    result = options.list ? run_list(&options, process_filter) : run_capture(&options, process_filter);
    LocalFree(argv);
    return result;
}
