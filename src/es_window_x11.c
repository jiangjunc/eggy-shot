/*
 * es_window_x11.c - X11 window discovery, geometry, module decomposition.
 *
 * The Linux editor draws its UI in one WM-managed client window and renders
 * the 3D scene in a large child window (u5_online_*).  The viewport module is
 * that child; everything else is derived from the client rectangle.
 */
#include "es.h"

#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/Xresource.h>
#include <X11/extensions/Xrandr.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

static Display *g_dpy;
static Window g_root;
static int g_screen;

static int x_error_handler(Display *d, XErrorEvent *e)
{
    (void)d;
    (void)e;
    return 0;
}

static Display *dpy(void)
{
    if (!g_dpy) {
        g_dpy = XOpenDisplay(NULL);
        if (g_dpy) {
            XSetErrorHandler(x_error_handler);
            g_root = DefaultRootWindow(g_dpy);
            g_screen = DefaultScreen(g_dpy);
        }
    }
    return g_dpy;
}

/* ------------------------------------------------------------- processes */

BOOL es_process_name(DWORD pid, WCHAR *out, int cap)
{
    char link[128], path[4096];
    ssize_t n;
    char *base;
    size_t length;

    if (!pid || !out || cap < 2) return FALSE;
    out[0] = 0;
    snprintf(link, sizeof(link), "/proc/%u/exe", (unsigned int)pid);
    n = readlink(link, path, sizeof(path) - 1);
    if (n <= 0) return FALSE;
    path[n] = 0;
    base = strrchr(path, '/');
    base = base ? base + 1 : path;
    length = strlen(base);
    if (length > 4 && strcmp(base + length - 4, ".exe") == 0) base[length - 4] = 0;
    es_utf8_to_wide(CP_UTF8, 0, base, -1, out, cap);
    return out[0] != 0;
}

BOOL es_process_start(DWORD pid, unsigned long long *out)
{
    char path[64], buf[2048], *close, *p;
    ssize_t n;
    int field = 3;

    if (!pid || !out) return FALSE;
    *out = 0;
    snprintf(path, sizeof(path), "/proc/%u/stat", (unsigned int)pid);
    {
        FILE *file = fopen(path, "rb");
        if (!file) return FALSE;
        n = (ssize_t)fread(buf, 1, sizeof(buf) - 1, file);
        fclose(file);
        if (n <= 0) return FALSE;
        buf[n] = 0;
    }
    close = strrchr(buf, ')');
    if (!close) return FALSE;
    p = close + 1;
    while (*p == ' ') ++p;
    /* fields start at 3 (state); starttime is field 22 */
    while (*p && field < 22) {
        while (*p && *p != ' ') ++p;
        while (*p == ' ') ++p;
        field++;
    }
    if (field == 22 && *p) {
        *out = strtoull(p, NULL, 10);
        return TRUE;
    }
    return FALSE;
}

/* --------------------------------------------------------------- X props */

static int get_prop(Window w, Atom prop, Atom type, unsigned char **data,
                    unsigned long *count)
{
    Atom actual = None;
    int fmt = 0;
    unsigned long after = 0;
    *data = NULL;
    *count = 0;
    if (!dpy()) return 0;
    if (XGetWindowProperty(g_dpy, w, prop, 0, 1024, False, type, &actual, &fmt,
                           count, &after, data) != Success)
        return 0;
    if (!*data) return 0;
    return fmt == 32 || fmt == 8 ? 1 : 0;
}

static BOOL window_pid(Window w, DWORD *pid)
{
    unsigned char *data = NULL;
    unsigned long count = 0;
    BOOL ok = FALSE;
    if (get_prop(w, XInternAtom(dpy(), "_NET_WM_PID", False), XA_CARDINAL,
                 &data, &count) &&
        count >= 1) {
        *pid = (DWORD)((unsigned long *)data)[0];
        ok = TRUE;
    }
    if (data) XFree(data);
    return ok;
}

static BOOL active_window(Window *out)
{
    unsigned char *data = NULL;
    unsigned long count = 0;
    BOOL ok = FALSE;
    if (get_prop(g_root, XInternAtom(dpy(), "_NET_ACTIVE_WINDOW", False),
                 XA_WINDOW, &data, &count) &&
        count >= 1) {
        *out = (Window)((unsigned long *)data)[0];
        ok = TRUE;
    }
    if (data) XFree(data);
    return ok;
}

static void window_title(Window w, WCHAR *out, int cap)
{
    Atom utf8 = XInternAtom(dpy(), "UTF8_STRING", False);
    Atom net_name = XInternAtom(dpy(), "_NET_WM_NAME", False);
    unsigned char *data = NULL;
    unsigned long count = 0;
    Atom actual = None;
    int fmt = 0;
    unsigned long after = 0;

    out[0] = 0;
    if (!dpy()) return;
    if (XGetWindowProperty(g_dpy, w, net_name, 0, 1024, False, utf8, &actual,
                           &fmt, &count, &after, &data) == Success &&
        data) {
        es_utf8_to_wide(CP_UTF8, 0, (const char *)data, -1, out, cap);
        XFree(data);
        return;
    }
    data = NULL;
    if (XGetWindowProperty(g_dpy, w, XA_WM_NAME, 0, 1024, False, AnyPropertyType,
                           &actual, &fmt, &count, &after, &data) == Success &&
        data && count > 0) {
        if (actual == XA_STRING) {
            es_utf8_to_wide(CP_UTF8, 0, (const char *)data, -1, out, cap);
        } else {
            XTextProperty tp;
            char **list = NULL;
            int n = 0;
            tp.value = (unsigned char *)data;
            tp.encoding = actual;
            tp.format = fmt;
            tp.nitems = count;
            if (Xutf8TextPropertyToTextList(g_dpy, &tp, &list, &n) >= Success &&
                list && n > 0)
                es_utf8_to_wide(CP_UTF8, 0, list[0], -1, out, cap);
            if (list) XFreeStringList(list);
        }
    }
    if (data) XFree(data);
}

static void window_class(Window w, WCHAR *out, int cap)
{
    unsigned char *data = NULL;
    unsigned long count = 0;
    out[0] = 0;
    if (get_prop(w, XA_WM_CLASS, XA_STRING, &data, &count) && data) {
        size_t len = (size_t)count;
        if (len > strlen((char *)data)) {
            const char *cls = (const char *)data + strlen((char *)data) + 1;
            es_utf8_to_wide(CP_UTF8, 0, cls, -1, out, cap);
        }
    }
    if (data) XFree(data);
}

/* -------------------------------------------------------------- geometry */

static BOOL window_attrs(Window w, XWindowAttributes *out)
{
    if (!dpy() || !w) return FALSE;
    if (!XGetWindowAttributes(g_dpy, w, out)) return FALSE;
    return TRUE;
}

BOOL es_window_frame(HWND hwnd, RECT *out)
{
    XWindowAttributes wa;
    Window child;
    int x = 0, y = 0;
    unsigned char *data = NULL;
    unsigned long count = 0;

    if (!hwnd || !out || !window_attrs((Window)hwnd, &wa)) return FALSE;
    if (!XTranslateCoordinates(g_dpy, (Window)hwnd, g_root, 0, 0, &x, &y, &child))
        return FALSE;
    out->left = x;
    out->top = y;
    out->right = x + wa.width;
    out->bottom = y + wa.height;
    if (get_prop((Window)hwnd, XInternAtom(g_dpy, "_NET_FRAME_EXTENTS", False),
                 XA_CARDINAL, &data, &count) &&
        count >= 4) {
        unsigned long *ext = (unsigned long *)data;
        out->left -= (LONG)ext[0];
        out->right += (LONG)ext[1];
        out->top -= (LONG)ext[2];
        out->bottom += (LONG)ext[3];
    }
    if (data) XFree(data);
    return rect_valid(out);
}

BOOL es_client_bounds(HWND hwnd, RECT *out)
{
    XWindowAttributes wa;
    Window child;
    int x = 0, y = 0;

    if (!hwnd || !out || !window_attrs((Window)hwnd, &wa)) return FALSE;
    if (!XTranslateCoordinates(g_dpy, (Window)hwnd, g_root, 0, 0, &x, &y, &child))
        return FALSE;
    out->left = x;
    out->top = y;
    out->right = x + wa.width;
    out->bottom = y + wa.height;
    return rect_valid(out);
}

BOOL es_is_cloaked(HWND hwnd)
{
    (void)hwnd;
    return FALSE;
}

UINT es_window_dpi(HWND hwnd)
{
    static UINT cached;
    char *resource;
    (void)hwnd;
    if (cached) return cached;
    cached = 96;
    if (!dpy()) return cached;
    resource = XResourceManagerString(g_dpy);
    if (resource) {
        char *line = strstr(resource, "Xft.dpi:");
        if (line) {
            int value = atoi(line + 8);
            if (value >= 48 && value <= 480) cached = (UINT)value;
        }
    }
    return cached;
}

int es_monitor_of(HWND hwnd, RECT *monitor_rect)
{
    XRRMonitorInfo *monitors;
    int count = 0, i, found = -1;
    RECT frame;
    int cx = 0, cy = 0;

    if (!dpy()) return -1;
    if (hwnd && es_window_frame((Window)hwnd, &frame)) {
        cx = (frame.left + frame.right) / 2;
        cy = (frame.top + frame.bottom) / 2;
    }
    monitors = XRRGetMonitors(g_dpy, g_root, True, &count);
    if (monitors && count > 0) {
        for (i = 0; i < count; ++i) {
            RECT r;
            r.left = monitors[i].x;
            r.top = monitors[i].y;
            r.right = r.left + monitors[i].width;
            r.bottom = r.top + monitors[i].height;
            if (found < 0 && cx >= r.left && cx < r.right && cy >= r.top &&
                cy < r.bottom) {
                found = i;
                if (monitor_rect) *monitor_rect = r;
            }
        }
        if (found < 0 && monitor_rect) {
            monitor_rect->left = monitors[0].x;
            monitor_rect->top = monitors[0].y;
            monitor_rect->right = monitors[0].x + monitors[0].width;
            monitor_rect->bottom = monitors[0].y + monitors[0].height;
        }
        XRRFreeMonitors(monitors);
        return found;
    }
    if (monitor_rect) {
        XWindowAttributes wa;
        if (window_attrs(g_root, &wa)) {
            monitor_rect->left = 0;
            monitor_rect->top = 0;
            monitor_rect->right = wa.width;
            monitor_rect->bottom = wa.height;
        }
    }
    return -1;
}

RECT es_virtual_screen(void)
{
    RECT rect = {0, 0, 0, 0};
    XWindowAttributes wa;
    if (dpy() && window_attrs(g_root, &wa)) {
        rect.right = wa.width;
        rect.bottom = wa.height;
    }
    return rect;
}

BOOL es_child_offset(HWND parent, HWND child, POINT *out)
{
    Window ignored;
    int x = 0, y = 0;

    if (!parent || !child || !out) return FALSE;
    out->x = 0;
    out->y = 0;
    if ((Window)parent == (Window)child) return TRUE;
    if (!XTranslateCoordinates(g_dpy, (Window)child, (Window)parent, 0, 0, &x, &y,
                               &ignored))
        return FALSE;
    out->x = x;
    out->y = y;
    return TRUE;
}

BOOL es_surface_in_parent_client(const EsWindow *w, RECT *out)
{
    POINT offset;
    int width, height;

    if (!w || !out) return FALSE;
    {
        XWindowAttributes wa;
        if (!window_attrs((Window)w->top, &wa)) return FALSE;
        width = wa.width;
        height = wa.height;
    }
    if (!w->has_viewport || w->surface == w->top) {
        out->left = 0;
        out->top = 0;
        out->right = width;
        out->bottom = height;
        return width > 0 && height > 0;
    }
    if (!es_child_offset(w->top, w->surface, &offset)) return FALSE;
    {
        XWindowAttributes wa;
        if (!window_attrs((Window)w->surface, &wa)) return FALSE;
        out->left = offset.x;
        out->top = offset.y;
        out->right = offset.x + wa.width;
        out->bottom = offset.y + wa.height;
    }
    return rect_valid(out);
}

/* ---------------------------------------------------------- viewport scan */

typedef struct {
    Window best;
    long long best_area;
} SurfaceSearch;

static void surface_scan(Window parent, SurfaceSearch *search, int depth)
{
    Window r, p, *kids = NULL;
    unsigned int n = 0;
    int i;

    if (depth > 4) return;
    if (!XQueryTree(g_dpy, parent, &r, &p, &kids, &n)) return;
    for (i = 0; (unsigned int)i < n; ++i) {
        XWindowAttributes wa;
        if (!window_attrs(kids[i], &wa)) continue;
        if (wa.class != InputOutput || wa.depth < 24) continue;
        if (wa.width < 96 || wa.height < 72) continue;
        if (wa.override_redirect) continue;
        {
            long long area = (long long)wa.width * wa.height;
            if (area > search->best_area) {
                search->best_area = area;
                search->best = kids[i];
            }
        }
        surface_scan(kids[i], search, depth + 1);
    }
    if (kids) XFree(kids);
}

static Window find_surface(Window top)
{
    SurfaceSearch search;
    XWindowAttributes top_attrs;
    memset(&search, 0, sizeof(search));
    if (!window_attrs(top, &top_attrs)) return None;
    surface_scan(top, &search, 0);
    if (search.best &&
        search.best_area * 20 < (long long)top_attrs.width * top_attrs.height)
        return None; /* too small to be the render surface */
    return search.best;
}

/* ------------------------------------------------------------ enumeration */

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

static BOOL window_is_iconic(Window w)
{
    unsigned char *data = NULL;
    unsigned long count = 0;
    BOOL iconic = FALSE;
    if (get_prop(w, XInternAtom(dpy(), "WM_STATE", False), AnyPropertyType,
                 &data, &count) &&
        count >= 1 && data) {
        long state = ((long *)data)[0];
        iconic = state == IconicState;
    }
    if (data) XFree(data);
    return iconic;
}

static void consider_window(EnumContext *ctx, Window w)
{
    const EsFind *find = ctx->find;
    EsWindow info;
    XWindowAttributes wa;
    DWORD pid = 0;
    WCHAR process[128] = {0};
    WCHAR title[512] = {0};
    WCHAR class_name[128] = {0};
    Window surface;
    RECT frame, client;
    BOOL iconic;

    if (!window_attrs(w, &wa)) return;
    if (wa.override_redirect) return;
    if (wa.width < 48 || wa.height < 36) return;
    if (!window_pid(w, &pid) || !pid) {
        WCHAR instance[128] = {0};
        if (!find->process) return;
        window_class(w, instance, 128);
        if (!es_weq(instance, find->process)) return;
        pid = 0;
    }
    if (find->pid && find->pid != pid) return;
    if (find->foreground_only) {
        Window active = None;
        if (!active_window(&active) || active != w) return;
    }
    if (find->process) {
        if (!process_name_cached(ctx, pid, process, 128)) return;
        if (!es_weq(process, find->process)) return;
    } else {
        process_name_cached(ctx, pid, process, 128);
    }
    window_title(w, title, 512);
    if (find->title && !es_wcontains(title, find->title)) return;
    window_class(w, class_name, 128);

    iconic = window_is_iconic(w);
    if (!find->include_all && !title[0]) return;
    if (!find->include_all && !(wa.map_state == IsViewable) && !iconic) return;

    surface = find_surface(w);
    if (!surface && !iconic && !find->include_all) return;

    if (!es_client_bounds(w, &client)) return;
    if (!es_window_frame(w, &frame)) frame = client;

    memset(&info, 0, sizeof(info));
    info.top = w;
    info.surface = surface ? surface : w;
    info.has_viewport = surface != None;
    info.pid = pid;
    es_process_start(pid, &info.start_time);
    wcsncpy(info.process, process, 127);
    info.process[127] = 0;
    wcsncpy(info.title, title, 511);
    info.title[511] = 0;
    wcsncpy(info.class_name, class_name, 127);
    info.class_name[127] = 0;
    info.visible = wa.map_state == IsViewable;
    info.iconic = iconic;
    info.cloaked = FALSE;
    {
        Window active = None;
        info.foreground = active_window(&active) && active == w;
    }
    info.frame = frame;
    info.client = client;
    if (surface) {
        RECT sr;
        if (es_window_frame(surface, &sr)) info.surface_rect = sr;
        else info.surface_rect = client;
        {
            POINT offset;
            XWindowAttributes swa;
            if (es_child_offset(w, surface, &offset) &&
                window_attrs(surface, &swa)) {
                info.viewport.left = offset.x;
                info.viewport.top = offset.y;
                info.viewport.right = offset.x + swa.width;
                info.viewport.bottom = offset.y + swa.height;
            } else {
                info.viewport.left = info.surface_rect.left - client.left;
                info.viewport.top = info.surface_rect.top - client.top;
                info.viewport.right = info.viewport.left +
                                      (info.surface_rect.right - info.surface_rect.left);
                info.viewport.bottom = info.viewport.top +
                                       (info.surface_rect.bottom - info.surface_rect.top);
            }
        }
    } else {
        info.surface_rect = client;
    }
    info.dpi = es_window_dpi(w);
    info.monitor_index = es_monitor_of(w, &info.monitor);
    info.instance = -1;

    window_list_push(ctx->list, &info);
}

static int read_client_list(Window **out)
{
    unsigned char *data = NULL;
    unsigned long count = 0;
    Window *list = NULL;
    int n = 0;

    if (get_prop(g_root, XInternAtom(dpy(), "_NET_CLIENT_LIST", False),
                 XA_WINDOW, &data, &count) &&
        data && count > 0) {
        list = (Window *)es_xmalloc(count * sizeof(Window));
        memcpy(list, data, count * sizeof(Window));
        n = (int)count;
    }
    if (data) XFree(data);
    if (!n) {
        Window r, p, *kids = NULL;
        unsigned int nk = 0, i;
        if (dpy() && XQueryTree(g_dpy, g_root, &r, &p, &kids, &nk)) {
            list = (Window *)es_xmalloc((nk ? nk : 1) * sizeof(Window));
            for (i = 0; i < nk; ++i) {
                unsigned char *st = NULL;
                unsigned long sc = 0;
                XWindowAttributes wa;
                if (!window_attrs(kids[i], &wa)) continue;
                if (wa.override_redirect || wa.map_state == IsUnmapped) continue;
                if (get_prop(kids[i], XInternAtom(dpy(), "WM_STATE", False),
                             AnyPropertyType, &st, &sc) &&
                    st) {
                    list[n++] = kids[i];
                }
                if (st) XFree(st);
            }
            if (kids) XFree(kids);
        }
    }
    *out = list;
    return n;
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
    Window *windows = NULL;
    int count, i, instance = 0;
    DWORD last_pid = 0;
    BOOL first = TRUE;

    if (!list) return 0;
    memset(list, 0, sizeof(*list));
    if (!dpy()) return 0;

    memset(&ctx, 0, sizeof(ctx));
    ctx.find = find;
    ctx.list = list;
    count = read_client_list(&windows);
    for (i = 0; i < count; ++i) consider_window(&ctx, windows[i]);
    free(windows);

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

void es_window_refresh(EsWindow *w)
{
    RECT frame, client, surface_rect;
    XWindowAttributes wa;
    BOOL iconic;

    if (!w || !w->top || !window_attrs((Window)w->top, &wa)) return;
    if (es_window_frame(w->top, &frame)) w->frame = frame;
    if (es_client_bounds(w->top, &client)) w->client = client;
    w->visible = wa.map_state == IsViewable;
    iconic = window_is_iconic((Window)w->top);
    w->iconic = iconic;
    w->cloaked = FALSE;
    {
        Window active = None;
        w->foreground = active_window(&active) && active == (Window)w->top;
    }
    if (w->has_viewport && w->surface && w->surface != w->top) {
        POINT offset;
        XWindowAttributes swa;
        if (es_window_frame(w->surface, &surface_rect))
            w->surface_rect = surface_rect;
        if (es_child_offset(w->top, w->surface, &offset) &&
            window_attrs((Window)w->surface, &swa)) {
            w->viewport.left = offset.x;
            w->viewport.top = offset.y;
            w->viewport.right = offset.x + swa.width;
            w->viewport.bottom = offset.y + swa.height;
        }
    }
    w->dpi = es_window_dpi(w->top);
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

    if (size >= 2 && (raw[0] == 0xFF || raw[0] == 0xFE)) {
        int chars = (int)((size_t)size / 2) - 1;
        int i;
        out = (WCHAR *)es_xmalloc(((size_t)chars + 1) * sizeof(WCHAR));
        for (i = 0; i < chars; ++i) {
            unsigned int lo = raw[2 + i * 2], hi = raw[3 + i * 2];
            out[i] = (WCHAR)(raw[0] == 0xFF ? (lo | (hi << 8)) : ((lo << 8) | hi));
        }
        out[chars] = 0;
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
                                chars + 1);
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
        WCHAR *slash = wcsrchr(exe_dir, ES_DIRSEP);
        if (slash) *slash = 0;
        _snwprintf(candidate, MAX_PATH * 2, L"%s" ES_DIRSEP_STR L"eggy-modules.ini",
                   exe_dir);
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
        if (list[i].from_config) fputs(" *", stdout);
        fputc('\n', stream);
    }
}
