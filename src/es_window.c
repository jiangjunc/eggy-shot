/*
 * es_window.c - window discovery, multi-instance grouping, DPI/monitor
 * geometry and the module (region) decomposition of an editor window.
 */
#include "es.h"

#ifndef DWMWA_EXTENDED_FRAME_BOUNDS
#define DWMWA_EXTENDED_FRAME_BOUNDS 9
#endif
#ifndef DWMWA_CLOAKED
#define DWMWA_CLOAKED 14
#endif
#ifndef PW_RENDERFULLCONTENT
#define PW_RENDERFULLCONTENT 0x00000002
#endif

typedef BOOL(WINAPI *GetDpiForWindowFn)(HWND);

static GetDpiForWindowFn g_get_dpi_for_window;
static BOOL g_dpi_api_probed;

static void ensure_dpi_api(void)
{
    if (g_dpi_api_probed) return;
    g_dpi_api_probed = TRUE;
    g_get_dpi_for_window = (GetDpiForWindowFn)(void *)GetProcAddress(
        GetModuleHandleW(L"user32.dll"), "GetDpiForWindow");
}

BOOL es_process_name(DWORD pid, WCHAR *out, int cap)
{
    HANDLE process;
    WCHAR path[MAX_PATH];
    DWORD size = MAX_PATH;
    WCHAR *base;
    size_t length;

    if (!pid || !out || cap < 2) return FALSE;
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
    wcsncpy(out, base, (size_t)cap - 1);
    out[cap - 1] = 0;
    length = wcslen(out);
    if (length > 4 && _wcsicmp(out + length - 4, L".exe") == 0) out[length - 4] = 0;
    return TRUE;
}

BOOL es_process_start(DWORD pid, unsigned long long *out)
{
    HANDLE process;
    FILETIME creation, exit_time, kernel, user;
    ULARGE_INTEGER value;

    if (!pid || !out) return FALSE;
    *out = 0;
    process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return FALSE;
    if (!GetProcessTimes(process, &creation, &exit_time, &kernel, &user)) {
        CloseHandle(process);
        return FALSE;
    }
    CloseHandle(process);
    value.LowPart = creation.dwLowDateTime;
    value.HighPart = creation.dwHighDateTime;
    *out = value.QuadPart;
    return TRUE;
}

BOOL es_window_frame(HWND hwnd, RECT *out)
{
    RECT rect;
    WINDOWPLACEMENT placement;

    if (!hwnd || !out) return FALSE;
    memset(&rect, 0, sizeof(rect));
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &rect,
                                        sizeof(rect))) &&
        rect_plausible(&rect)) {
        *out = rect;
        return TRUE;
    }
    if (GetWindowRect(hwnd, &rect) && rect_plausible(&rect)) {
        *out = rect;
        return TRUE;
    }
    memset(&placement, 0, sizeof(placement));
    placement.length = sizeof(placement);
    if (GetWindowPlacement(hwnd, &placement) &&
        rect_plausible(&placement.rcNormalPosition)) {
        *out = placement.rcNormalPosition;
        return TRUE;
    }
    return FALSE;
}

BOOL es_client_bounds(HWND hwnd, RECT *out)
{
    RECT client;
    POINT origin = {0, 0};

    if (!hwnd || !out) return FALSE;
    if (!GetClientRect(hwnd, &client) || !rect_valid(&client)) return FALSE;
    if (!ClientToScreen(hwnd, &origin)) return FALSE;
    if (origin.x <= -30000 || origin.y <= -30000) return FALSE;
    out->left = origin.x;
    out->top = origin.y;
    out->right = origin.x + (client.right - client.left);
    out->bottom = origin.y + (client.bottom - client.top);
    return TRUE;
}

BOOL es_is_cloaked(HWND hwnd)
{
    DWORD cloaked = 0;
    if (!hwnd) return FALSE;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked,
                                        sizeof(cloaked))))
        return cloaked != 0;
    return FALSE;
}

UINT es_window_dpi(HWND hwnd)
{
    ensure_dpi_api();
    if (g_get_dpi_for_window && hwnd) {
        UINT dpi = g_get_dpi_for_window(hwnd);
        if (dpi >= 48) return dpi;
    }
    return 96;
}

typedef BOOL (WINAPI *AdjustWindowRectExForDpiFn)(LPRECT, DWORD, BOOL, DWORD,
                                                  UINT);

/* 最小化窗口的 GetClientRect 返回 0x0，用“还原后的窗口矩形 − 边框厚度”反推客户区。
   这样最小化截图不会把标题栏、边框算进画面，客户区偏移也和正常状态一致。 */
static BOOL client_from_restored(HWND hwnd, const RECT *normal, RECT *out)
{
    static AdjustWindowRectExForDpiFn fn;
    static BOOL probed;
    RECT adj = {0, 0, 0, 0};
    DWORD style, ex;
    int cw, ch;

    if (!hwnd || !normal || !out) return FALSE;
    if (!probed) {
        fn = (AdjustWindowRectExForDpiFn)(void *)GetProcAddress(
            GetModuleHandleW(L"user32.dll"), "AdjustWindowRectExForDpi");
        probed = TRUE;
    }
    style = (DWORD)GetWindowLongPtrW(hwnd, GWL_STYLE);
    ex = (DWORD)GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if (fn) {
        if (!fn(&adj, style, FALSE, ex, es_window_dpi(hwnd))) return FALSE;
    } else if (!AdjustWindowRectEx(&adj, style, FALSE, ex)) {
        return FALSE;
    }
    cw = (int)(normal->right - normal->left) - (int)(adj.right - adj.left);
    ch = (int)(normal->bottom - normal->top) - (int)(adj.bottom - adj.top);
    if (cw <= 0 || ch <= 0) return FALSE;
    out->left = normal->left - adj.left;
    out->top = normal->top - adj.top;
    out->right = out->left + cw;
    out->bottom = out->top + ch;
    return TRUE;
}

/* 客户区：能直接问到就用问到的；最小化时按还原矩形反推；都不行退回窗口矩形。 */
static BOOL client_of(HWND hwnd, const RECT *frame, RECT *out)
{
    WINDOWPLACEMENT placement;

    if (es_client_bounds(hwnd, out)) return TRUE;
    memset(&placement, 0, sizeof(placement));
    placement.length = sizeof(placement);
    if (GetWindowPlacement(hwnd, &placement) &&
        rect_plausible(&placement.rcNormalPosition) &&
        client_from_restored(hwnd, &placement.rcNormalPosition, out))
        return TRUE;
    *out = *frame;
    return FALSE;
}

typedef struct {
    RECT rect;
    POINT probe;
    int index;
    int count;
    int found;
} MonitorSearch;


static BOOL CALLBACK monitor_proc(HMONITOR monitor, HDC dc, LPRECT clip,
                                  LPARAM param)
{
    MonitorSearch *search = (MonitorSearch *)param;
    MONITORINFO info;
    (void)dc;
    (void)clip;

    memset(&info, 0, sizeof(info));
    info.cbSize = sizeof(info);
    if (GetMonitorInfoW(monitor, &info)) {
        if (search->found < 0 && PtInRect(&info.rcMonitor, search->probe)) {
            search->found = search->count;
            search->rect = info.rcMonitor;
        }
        search->count++;
    }
    return TRUE;
}

int es_monitor_of(HWND hwnd, RECT *monitor_rect)
{
    MonitorSearch search;
    RECT frame;
    HMONITOR monitor;
    MONITORINFO info;

    memset(&search, 0, sizeof(search));
    search.found = -1;
    if (hwnd && es_window_frame(hwnd, &frame)) {
        search.probe.x = (frame.left + frame.right) / 2;
        search.probe.y = (frame.top + frame.bottom) / 2;
    }
    EnumDisplayMonitors(NULL, NULL, monitor_proc, (LPARAM)&search);

    if (search.found < 0) {
        /* Off every monitor (parked off-screen, unplugged display, ...). */
        monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        memset(&info, 0, sizeof(info));
        info.cbSize = sizeof(info);
        if (monitor && GetMonitorInfoW(monitor, &info)) {
            if (monitor_rect) *monitor_rect = info.rcMonitor;
        } else if (monitor_rect) {
            *monitor_rect = es_virtual_screen();
        }
        return -1;
    }
    if (monitor_rect) *monitor_rect = search.rect;
    return search.found;
}

RECT es_virtual_screen(void)
{
    RECT rect;
    rect.left = GetSystemMetrics(SM_XVIRTUALSCREEN);
    rect.top = GetSystemMetrics(SM_YVIRTUALSCREEN);
    rect.right = rect.left + GetSystemMetrics(SM_CXVIRTUALSCREEN);
    rect.bottom = rect.top + GetSystemMetrics(SM_CYVIRTUALSCREEN);
    return rect;
}

typedef struct {
    HWND best;
    long long best_area;
} ViewportSearch;

static BOOL CALLBACK viewport_proc(HWND hwnd, LPARAM param)
{
    ViewportSearch *search = (ViewportSearch *)param;
    WCHAR class_name[256];
    RECT rect;
    long long area;

    class_name[0] = 0;
    GetClassNameW(hwnd, class_name, 256);
    if (_wcsicmp(class_name, L"Win32Window") != 0) return TRUE;
    if (!es_window_frame(hwnd, &rect)) return TRUE;
    area = (long long)(rect.right - rect.left) * (rect.bottom - rect.top);
    if (area > search->best_area) {
        search->best_area = area;
        search->best = hwnd;
    }
    return TRUE;
}

static HWND find_viewport(HWND parent)
{
    ViewportSearch search;
    memset(&search, 0, sizeof(search));
    EnumChildWindows(parent, viewport_proc, (LPARAM)&search);
    return search.best;
}

BOOL es_child_offset(HWND parent, HWND child, POINT *out)
{
    POINT child_origin = {0, 0};
    POINT parent_origin = {0, 0};
    POINT mapped = {0, 0};
    RECT parent_frame, child_frame;
    RECT parent_client;
    int width = 0, height = 0;

    if (!parent || !child || !out) return FALSE;
    out->x = 0;
    out->y = 0;
    if (GetClientRect(parent, &parent_client)) {
        width = parent_client.right - parent_client.left;
        height = parent_client.bottom - parent_client.top;
    }
    if (child == parent) return TRUE;

    if (ClientToScreen(child, &child_origin) &&
        ClientToScreen(parent, &parent_origin)) {
        int x = child_origin.x - parent_origin.x;
        int y = child_origin.y - parent_origin.y;
        if (x > -16 && y > -16 && (width <= 0 || x < width) &&
            (height <= 0 || y < height)) {
            out->x = x;
            out->y = y;
            return TRUE;
        }
    }

    /* Relative geometry survives minimization even though absolute
       coordinates collapse to -32000. */
    if (es_window_frame(parent, &parent_frame) &&
        es_window_frame(child, &child_frame)) {
        int x = child_frame.left - parent_frame.left;
        int y = child_frame.top - parent_frame.top;
        if (x >= -16 && y >= -16 && (width <= 0 || x < width) &&
            (height <= 0 || y < height)) {
            out->x = x > 0 ? x : 0;
            out->y = y > 0 ? y : 0;
            return TRUE;
        }
    }

    MapWindowPoints(child, parent, &mapped, 1);
    if (mapped.x >= 0 && mapped.y >= 0) {
        out->x = mapped.x;
        out->y = mapped.y;
        return TRUE;
    }
    return FALSE;
}

BOOL es_surface_in_parent_client(const EsWindow *w, RECT *out)
{
    POINT offset;
    RECT client;

    if (!w || !out) return FALSE;
    if (!w->has_viewport || w->surface == w->top) {
        if (!GetClientRect(w->top, &client)) return FALSE;
        out->left = 0;
        out->top = 0;
        out->right = client.right - client.left;
        out->bottom = client.bottom - client.top;
        return out->right > 0 && out->bottom > 0;
    }
    if (!es_child_offset(w->top, w->surface, &offset)) return FALSE;
    if (!GetClientRect(w->surface, &client)) return FALSE;
    out->left = offset.x;
    out->top = offset.y;
    out->right = offset.x + (client.right - client.left);
    out->bottom = offset.y + (client.bottom - client.top);
    return out->right > out->left && out->bottom > out->top;
}

typedef struct {
    const EsFind *find;
    EsWindowList *list;
    DWORD cached_pid;
    WCHAR cached_process[128];
    BOOL cached_valid;
} EnumContext;

static BOOL process_name_cached(EnumContext *ctx, DWORD pid, WCHAR *out, int cap)
{
    if (ctx->cached_valid && ctx->cached_pid == pid) {
        wcsncpy(out, ctx->cached_process, (size_t)cap - 1);
        out[cap - 1] = 0;
        return TRUE;
    }
    if (!es_process_name(pid, out, cap)) return FALSE;
    ctx->cached_pid = pid;
    ctx->cached_valid = TRUE;
    wcsncpy(ctx->cached_process, out, 127);
    ctx->cached_process[127] = 0;
    return TRUE;
}

static void window_list_push(EsWindowList *list, const EsWindow *item)
{
    if (list->count == list->cap) {
        list->cap = list->cap ? list->cap * 2 : 16;
        list->items = (EsWindow *)es_xrealloc(
            list->items, (size_t)list->cap * sizeof(EsWindow));
    }
    list->items[list->count++] = *item;
}

static BOOL CALLBACK enum_proc(HWND hwnd, LPARAM param)
{
    EnumContext *ctx = (EnumContext *)param;
    const EsFind *find = ctx->find;
    EsWindow info;
    DWORD pid = 0;
    WCHAR process[128] = {0};
    WCHAR title[512] = {0};
    WCHAR class_name[128] = {0};
    HWND viewport;
    RECT frame, client;

    GetWindowThreadProcessId(hwnd, &pid);
    if (!pid) return TRUE;
    if (find->pid && find->pid != pid) return TRUE;
    if (find->foreground_only && GetForegroundWindow() != hwnd) return TRUE;

    if (find->process) {
        if (!process_name_cached(ctx, pid, process, 128)) return TRUE;
        if (!es_weq(process, find->process)) return TRUE;
    } else {
        process_name_cached(ctx, pid, process, 128);
    }

    GetWindowTextW(hwnd, title, 512);
    if (find->title && !es_wcontains(title, find->title)) return TRUE;
    GetClassNameW(hwnd, class_name, 128);

    if (!find->title && !title[0] && !find->include_all) return TRUE;

    viewport = find_viewport(hwnd);
    if (!viewport && !find->include_all) {
        /* Some builds render the scene in an unnamed child; accept a Qt
           window whose title is present so a fallback capture can still work. */
        if (!es_wcontains(class_name, L"QWindow") || !title[0]) return TRUE;
    }
    if (find->include_all && !title[0] && !IsWindowVisible(hwnd)) return TRUE;
    if (!es_window_frame(hwnd, &frame)) return TRUE;

    memset(&client, 0, sizeof(client));
    if (!client_of(hwnd, &frame, &client)) {
        client = frame; /* iconic / off-screen: frame offset is still the best guess */
    }

    memset(&info, 0, sizeof(info));
    info.top = hwnd;
    info.surface = viewport ? viewport : hwnd;
    info.has_viewport = viewport != NULL;
    info.pid = pid;
    es_process_start(pid, &info.start_time);
    wcsncpy(info.process, process, 127);
    info.process[127] = 0;
    wcsncpy(info.title, title, 511);
    info.title[511] = 0;
    wcsncpy(info.class_name, class_name, 127);
    info.class_name[127] = 0;
    info.visible = IsWindowVisible(hwnd);
    info.iconic = IsIconic(hwnd) != 0;
    info.cloaked = es_is_cloaked(hwnd);
    info.foreground = GetForegroundWindow() == hwnd;
    info.frame = frame;
    info.client = client;
    if (viewport) {
        RECT surface_rect;
        if (!es_window_frame(viewport, &surface_rect)) surface_rect = frame;
        info.surface_rect = surface_rect;
    } else {
        info.surface_rect = client;
    }
    memset(&info.viewport, 0, sizeof(info.viewport));
    if (viewport) {
        POINT offset;
        RECT surface_client;
        if (es_child_offset(hwnd, viewport, &offset) &&
            GetClientRect(viewport, &surface_client)) {
            info.viewport.left = offset.x;
            info.viewport.top = offset.y;
            info.viewport.right = offset.x + (surface_client.right - surface_client.left);
            info.viewport.bottom = offset.y + (surface_client.bottom - surface_client.top);
        } else if (rect_valid(&client)) {
            info.viewport.left = info.surface_rect.left - client.left;
            info.viewport.top = info.surface_rect.top - client.top;
            info.viewport.right = info.viewport.left +
                                  (info.surface_rect.right - info.surface_rect.left);
            info.viewport.bottom = info.viewport.top +
                                   (info.surface_rect.bottom - info.surface_rect.top);
        }
    }
    info.dpi = es_window_dpi(hwnd);
    info.monitor_index = es_monitor_of(hwnd, &info.monitor);
    info.instance = -1;

    window_list_push(ctx->list, &info);
    return TRUE;
}

static long long window_area(const EsWindow *w)
{
    long long width = w->frame.right - w->frame.left;
    long long height = w->frame.bottom - w->frame.top;
    return width > 0 && height > 0 ? width * height : 0;
}

static int compare_windows(const void *a, const void *b)
{
    const EsWindow *left = (const EsWindow *)a;
    const EsWindow *right = (const EsWindow *)b;

    if (left->has_viewport != right->has_viewport)
        return left->has_viewport ? -1 : 1;
    if (left->visible != right->visible) return left->visible ? -1 : 1;
    if (left->iconic != right->iconic) return left->iconic ? 1 : -1;
    if (left->cloaked != right->cloaked) return left->cloaked ? 1 : -1;
    if (window_area(left) != window_area(right))
        return window_area(left) < window_area(right) ? 1 : -1;
    if (left->pid != right->pid) return left->pid < right->pid ? -1 : 1;
    return 0;
}

int es_enum_windows(const EsFind *find, EsWindowList *list)
{
    EnumContext ctx;
    int i, instance = 0;
    DWORD last_pid = 0;
    BOOL first = TRUE;

    if (!list) return 0;
    memset(&ctx, 0, sizeof(ctx));
    ctx.find = find;
    ctx.list = list;
    memset(list, 0, sizeof(*list));
    EnumWindows(enum_proc, (LPARAM)&ctx);
    if (list->count > 1)
        qsort(list->items, (size_t)list->count, sizeof(EsWindow), compare_windows);

    for (i = 0; i < list->count; ++i) {
        if (first || list->items[i].pid != last_pid) {
            if (!first) instance++;
            last_pid = list->items[i].pid;
            first = FALSE;
        }
        list->items[i].instance = instance;
    }
    return list->count;
}

void es_window_list_free(EsWindowList *list)
{
    if (!list) return;
    free(list->items);
    list->items = NULL;
    list->count = 0;
    list->cap = 0;
}

const EsWindow *es_pick_window(const EsWindowList *list, int index)
{
    if (!list || !list->count) return NULL;
    if (index >= 0 && index < list->count) return &list->items[index];
    return &list->items[0];
}

/* --------------------------------------------------------------- regions */

static void region_add(EsRegion *list, int cap, int *count, const char *id,
                       const WCHAR *label, int l, int t, int r, int b)
{
    if (*count >= cap) return;
    if (r <= l || b <= t) return;
    memset(&list[*count], 0, sizeof(EsRegion));
    snprintf(list[*count].id, sizeof(list[*count].id), "%s", id);
    wcsncpy(list[*count].label, label, 63);
    list[*count].label[63] = 0;
    list[*count].rect.left = l;
    list[*count].rect.top = t;
    list[*count].rect.right = r;
    list[*count].rect.bottom = b;
    list[*count].from_config = 0;
    (*count)++;
}

/* 没有 Win32Window 渲染子窗口时，用客户区比例估算"四周面板"，
   保证非编辑器窗口也能按 left/right/top/bottom 自由截取。 */
static void estimate_viewport(int width, int height, RECT *vp)
{
    vp->left = (LONG)(width * 18 / 100);
    vp->top = (LONG)(height * 14 / 100);
    vp->right = (LONG)(width - width * 18 / 100);
    vp->bottom = (LONG)(height - height * 14 / 100);
}

int es_regions_infer(const EsWindow *w, EsRegion *out, int cap)
{
    RECT vp;
    int width, height, count = 0;
    BOOL estimated = FALSE;

    if (!w || !out || cap <= 0) return 0;
    width = w->client.right - w->client.left;
    height = w->client.bottom - w->client.top;
    if (width <= 0 || height <= 0) {
        width = w->surface_rect.right - w->surface_rect.left;
        height = w->surface_rect.bottom - w->surface_rect.top;
    }
    if (width <= 0 || height <= 0) return 0;

    vp = w->viewport;
    if (!w->has_viewport || vp.right <= vp.left || vp.bottom <= vp.top) {
        estimate_viewport(width, height, &vp);
        estimated = TRUE;
    }
    if (vp.left < 0) vp.left = 0;
    if (vp.top < 0) vp.top = 0;
    if (vp.right > width) vp.right = width;
    if (vp.bottom > height) vp.bottom = height;

    region_add(out, cap, &count, "full", L"整个窗口", 0, 0, width, height);
    region_add(out, cap, &count, "client", L"客户区", 0, 0, width, height);
    region_add(out, cap, &count, "viewport",
               estimated ? L"估算视窗" : L"游戏视窗", vp.left, vp.top, vp.right,
               vp.bottom);
    region_add(out, cap, &count, "center",
               estimated ? L"估算视窗" : L"视窗中心", vp.left, vp.top, vp.right,
               vp.bottom);
    region_add(out, cap, &count, "left", L"左侧面板", 0, vp.top, vp.left,
               vp.bottom);
    region_add(out, cap, &count, "right", L"右侧面板", vp.right, vp.top, width,
               vp.bottom);
    region_add(out, cap, &count, "top", L"顶部工具栏", 0, 0, width, vp.top);
    region_add(out, cap, &count, "bottom", L"底部面板", 0, vp.bottom, width,
               height);
    region_add(out, cap, &count, "left_top", L"左上角", 0, 0, vp.left, vp.top);
    region_add(out, cap, &count, "left_bottom", L"左下角", 0, vp.bottom, vp.left,
               height);
    region_add(out, cap, &count, "right_top", L"右上角", vp.right, 0, width,
               vp.top);
    region_add(out, cap, &count, "right_bottom", L"右下角", vp.right, vp.bottom,
               width, height);
    return count;
}

/* ------------------------------------------------------- config overlay */

static WCHAR *read_text_file(const WCHAR *path)
{
    FILE *file;
    long size;
    unsigned char *raw;
    WCHAR *out = NULL;

    file = _wfopen(path, L"rb");
    if (!file) return NULL;
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return NULL;
    }
    size = ftell(file);
    if (size <= 0 || size > (1 << 20)) {
        fclose(file);
        return NULL;
    }
    rewind(file);
    raw = (unsigned char *)es_xmalloc((size_t)size);
    if (fread(raw, 1, (size_t)size, file) != (size_t)size) {
        free(raw);
        fclose(file);
        return NULL;
    }
    fclose(file);

    if (size >= 2 && raw[0] == 0xFF && raw[1] == 0xFE) {
        int chars = (int)((size_t)size / 2);
        out = (WCHAR *)es_xmalloc(((size_t)chars + 1) * sizeof(WCHAR));
        memcpy(out, raw + 2, ((size_t)chars - 1) * sizeof(WCHAR));
        out[chars - 1] = 0;
    } else {
        const unsigned char *body = raw;
        int body_size = (int)size;
        int chars;
        if (size >= 3 && raw[0] == 0xEF && raw[1] == 0xBB && raw[2] == 0xBF) {
            body += 3;
            body_size -= 3;
        }
        chars = MultiByteToWideChar(CP_UTF8, 0, (const char *)body, body_size,
                                    NULL, 0);
        if (chars > 0) {
            out = (WCHAR *)es_xmalloc(((size_t)chars + 1) * sizeof(WCHAR));
            MultiByteToWideChar(CP_UTF8, 0, (const char *)body, body_size, out,
                                chars);
            out[chars] = 0;
        }
    }
    free(raw);
    return out;
}

BOOL es_default_modules_path(WCHAR *out, size_t cap)
{
    WCHAR exe_dir[MAX_PATH];
    WCHAR candidate[MAX_PATH * 2];
    DWORD length;

    if (!out || cap < 8) return FALSE;
    length = GetModuleFileNameW(NULL, exe_dir, MAX_PATH);
    if (length && length < MAX_PATH) {
        WCHAR *slash = wcsrchr(exe_dir, L'\\');
        if (slash) *slash = 0;
        _snwprintf(candidate, MAX_PATH * 2, L"%s\\eggy-modules.ini", exe_dir);
        candidate[MAX_PATH * 2 - 1] = 0;
        if (GetFileAttributesW(candidate) != INVALID_FILE_ATTRIBUTES) {
            wcsncpy(out, candidate, cap - 1);
            out[cap - 1] = 0;
            return TRUE;
        }
    }
    wcsncpy(out, L"eggy-modules.ini", cap - 1);
    out[cap - 1] = 0;
    return GetFileAttributesW(out) != INVALID_FILE_ATTRIBUTES;
}

static BOOL parse_rect_spec(const WCHAR *spec, double *values)
{
    const WCHAR *cursor = spec;
    int i;
    for (i = 0; i < 4; ++i) {
        WCHAR *end = NULL;
        values[i] = wcstod(cursor, &end);
        if (end == cursor) return FALSE;
        while (*end == L' ' || *end == L'\t') ++end;
        if (i < 3) {
            if (*end != L',') return FALSE;
            cursor = end + 1;
        }
    }
    return TRUE;
}

static void resolve_spec(const EsWindow *w, int anchor, const double *values,
                         RECT *out, BOOL *flipped)
{
    int width = w->client.right - w->client.left;
    int height = w->client.bottom - w->client.top;
    int fractional = 1;
    int i;
    RECT area;

    if (width <= 0 || height <= 0) {
        width = w->surface_rect.right - w->surface_rect.left;
        height = w->surface_rect.bottom - w->surface_rect.top;
    }
    for (i = 0; i < 4; ++i) {
        if (values[i] > 1.0 || values[i] < -1.0) fractional = 0;
    }

    area.left = 0;
    area.top = 0;
    area.right = width;
    area.bottom = height;
    if (anchor == ES_ANCHOR_VIEWPORT &&
        w->viewport.right > w->viewport.left && w->viewport.bottom > w->viewport.top)
        area = w->viewport;
    else if (anchor == ES_ANCHOR_FRAME) {
        area.left = w->frame.left - w->client.left;
        area.top = w->frame.top - w->client.top;
        area.right = area.left + (w->frame.right - w->frame.left);
        area.bottom = area.top + (w->frame.bottom - w->frame.top);
    }

    if (fractional) {
        int aw = area.right - area.left;
        int ah = area.bottom - area.top;
        out->left = area.left + (int)(values[0] * aw);
        out->top = area.top + (int)(values[1] * ah);
        out->right = area.left + (int)((values[0] + values[2]) * aw);
        out->bottom = area.top + (int)((values[1] + values[3]) * ah);
    } else {
        out->left = area.left + (int)values[0];
        out->top = area.top + (int)values[1];
        out->right = area.left + (int)(values[0] + values[2]);
        out->bottom = area.top + (int)(values[1] + values[3]);
    }
    if (anchor == ES_ANCHOR_SCREEN) {
        out->left -= w->client.left;
        out->right -= w->client.left;
        out->top -= w->client.top;
        out->bottom -= w->client.top;
        if (flipped) *flipped = TRUE;
    }
}

int es_regions_load_config(const WCHAR *path, const EsWindow *w, EsRegion *out,
                           int cap, int start)
{
    WCHAR *text;
    WCHAR *line;
    WCHAR *next;
    EsRegion pending;
    BOOL in_section = FALSE;
    int count = start;
    int anchor = ES_ANCHOR_CLIENT;
    double values[4] = {0, 0, 0, 0};
    BOOL have_rect = FALSE;

    if (!path || !w || !out) return start;
    text = read_text_file(path);
    if (!text) return start;
    memset(&pending, 0, sizeof(pending));

    line = text;
    while (line && *line) {
        WCHAR *trim;
        next = wcschr(line, L'\n');
        if (next) *next++ = 0;
        trim = line;
        while (*trim == L' ' || *trim == L'\t' || *trim == L'\r') ++trim;
        if (!*trim || *trim == L';' || *trim == L'#') {
            line = next;
            continue;
        }
        if (*trim == L'[') {
            WCHAR *close = wcschr(trim, L']');
            if (in_section && have_rect && count < cap) {
                BOOL flipped = FALSE;
                pending.from_config = 1;
                resolve_spec(w, anchor, values, &pending.rect, &flipped);
                if (pending.rect.right > pending.rect.left &&
                    pending.rect.bottom > pending.rect.top) {
                    if (!pending.label[0])
                        MultiByteToWideChar(CP_UTF8, 0, pending.id, -1,
                                            pending.label, 63);
                    out[count++] = pending;
                }
            }
            memset(&pending, 0, sizeof(pending));
            anchor = ES_ANCHOR_CLIENT;
            have_rect = FALSE;
            if (close) {
                *close = 0;
                if (trim[1]) {
                    char id[48];
                    int written = WideCharToMultiByte(CP_UTF8, 0, trim + 1, -1,
                                                      id, 47, NULL, NULL);
                    if (written > 0) {
                        id[written - 1] = 0;
                        snprintf(pending.id, sizeof(pending.id), "%s", id);
                    }
                }
                in_section = TRUE;
            }
            line = next;
            continue;
        }
        if (!in_section) {
            line = next;
            continue;
        }
        {
            WCHAR *equals = wcschr(trim, L'=');
            if (equals) {
                WCHAR *key = trim;
                WCHAR *value;
                WCHAR *key_end = equals - 1;
                *equals = 0;
                value = equals + 1;
                while (*value == L' ' || *value == L'\t') ++value;
                while (key_end > key && (*key_end == L' ' || *key_end == L'\t'))
                    *key_end-- = 0;
                if (_wcsicmp(key, L"label") == 0) {
                    wcsncpy(pending.label, value, 63);
                    pending.label[63] = 0;
                } else if (_wcsicmp(key, L"rect") == 0 ||
                           _wcsicmp(key, L"region") == 0) {
                    have_rect = parse_rect_spec(value, values);
                } else if (_wcsicmp(key, L"anchor") == 0) {
                    if (_wcsicmp(value, L"viewport") == 0)
                        anchor = ES_ANCHOR_VIEWPORT;
                    else if (_wcsicmp(value, L"frame") == 0)
                        anchor = ES_ANCHOR_FRAME;
                    else if (_wcsicmp(value, L"screen") == 0)
                        anchor = ES_ANCHOR_SCREEN;
                    else
                        anchor = ES_ANCHOR_CLIENT;
                }
            }
        }
        line = next;
    }
    if (in_section && have_rect && count < cap) {
        BOOL flipped = FALSE;
        pending.from_config = 1;
        resolve_spec(w, anchor, values, &pending.rect, &flipped);
        if (pending.rect.right > pending.rect.left &&
            pending.rect.bottom > pending.rect.top) {
            if (!pending.label[0])
                MultiByteToWideChar(CP_UTF8, 0, pending.id, -1, pending.label, 63);
            out[count++] = pending;
        }
    }
    free(text);
    return count;
}

int es_region_lookup(const EsWindow *w, const WCHAR *name, RECT *out,
                     EsRegion *detail)
{
    EsRegion list[64];
    WCHAR config_path[MAX_PATH * 2];
    int count, i;

    if (!w || !name || !out) return 0;
    count = es_regions_infer(w, list, 64);
    if (es_default_modules_path(config_path, MAX_PATH * 2))
        count = es_regions_load_config(config_path, w, list, 64, count);

    if (_wcsicmp(name, L"game") == 0 || _wcsicmp(name, L"scene") == 0 ||
        _wcsicmp(name, L"3d") == 0 || _wcsicmp(name, L"canvas") == 0)
        name = L"viewport";
    if (_wcsicmp(name, L"all") == 0 || _wcsicmp(name, L"window") == 0 ||
        _wcsicmp(name, L"app") == 0)
        name = L"full";

    for (i = 0; i < count; ++i) {
        WCHAR id_wide[48];
        int written = MultiByteToWideChar(CP_UTF8, 0, list[i].id, -1, id_wide,
                                          48);
        if (written <= 0) continue;
        if (es_weq(id_wide, name) || es_weq(list[i].label, name)) {
            *out = list[i].rect;
            if (detail) *detail = list[i];
            return 1;
        }
    }
    return 0;
}

static const char *rd_rect_text(const RECT *r)
{
    static char buf[48];
    snprintf(buf, sizeof(buf), "%d,%d,%d,%d", (int)r->left, (int)r->top,
             (int)(r->right - r->left), (int)(r->bottom - r->top));
    return buf;
}

void es_print_regions(FILE *stream, const EsRegion *list, int count, BOOL json,
                      const EsWindow *w)
{
    int i;
    (void)w;
    if (json) {
        fputs("\"modules\":[", stream);
        for (i = 0; i < count; ++i) {
            if (i) fputc(',', stream);
            fputs("{\"id\":\"", stream);
            es_json_a(stream, list[i].id);
            fputs("\",\"label\":\"", stream);
            es_json_w(stream, list[i].label);
            fprintf(stream,
                    "\",\"rect\":[%d,%d,%d,%d],\"w\":%d,\"h\":%d,\"source\":\"%s\"}",
                    (int)list[i].rect.left, (int)list[i].rect.top,
                    (int)list[i].rect.right, (int)list[i].rect.bottom,
                    (int)(list[i].rect.right - list[i].rect.left),
                    (int)(list[i].rect.bottom - list[i].rect.top),
                    list[i].from_config ? "config" : "builtin");
        }
        fputc(']', stream);
        return;
    }
    fprintf(stream, "%-14s %-20s %s\n", "id", "rect(x,y,w,h)", "label");
    for (i = 0; i < count; ++i) {
        fprintf(stream, "%-14s %-20s ", list[i].id,
                rd_rect_text(&list[i].rect));
        es_fprint_w(stream, list[i].label);
        if (list[i].from_config) fputs(" *", stream);
        fputc('\n', stream);
    }
}

void es_window_refresh(EsWindow *w)
{
    RECT frame, client;
    RECT surface_rect;

    if (!w || !w->top) return;
    if (es_window_frame(w->top, &frame)) w->frame = frame;
    if (!client_of(w->top, &w->frame, &client)) client = w->frame;
    w->client = client;
    w->visible = IsWindowVisible(w->top);
    w->iconic = IsIconic(w->top) != 0;
    w->cloaked = es_is_cloaked(w->top);
    w->foreground = GetForegroundWindow() == w->top;
    if (w->has_viewport && w->surface && IsWindow(w->surface)) {
        POINT offset;
        if (es_window_frame(w->surface, &surface_rect)) w->surface_rect = surface_rect;
        if (es_child_offset(w->top, w->surface, &offset) &&
            GetClientRect(w->surface, &client)) {
            w->viewport.left = offset.x;
            w->viewport.top = offset.y;
            w->viewport.right = offset.x + (client.right - client.left);
            w->viewport.bottom = offset.y + (client.bottom - client.top);
        }
    }
    w->dpi = es_window_dpi(w->top);
}
