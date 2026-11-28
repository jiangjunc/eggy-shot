/*
 * es_capture.c - the capture engine.
 *
 * All backends return the requested crop of the editor surface, in BGRA:
 *   print-client : PrintWindow(client area) of the surface itself
 *   print-frame  : PrintWindow of a top-level window, cropped by the
 *                  client-area offset
 *   dwm-thumb    : off-screen DWM thumbnail composition (works minimized,
 *                  occluded, on another monitor, on a disabled display)
 *   screen-blt   : fast GrabBlt for genuinely visible, unoccluded windows
 *   park-print   : temporarily park the window off-screen, print, restore
 *
 * Every backend runs on a watchdog worker thread: an unresponsive editor can
 * never hang the tool, it only burns one attempt.
 */
#include "es.h"

#ifndef PW_RENDERFULLCONTENT
#define PW_RENDERFULLCONTENT 0x00000002
#endif
#ifndef PW_CLIENTONLY
#define PW_CLIENTONLY 0x00000001
#endif
#ifndef DWM_TNP_SOURCECLIENTAREAONLY
#define DWM_TNP_SOURCECLIENTAREAONLY 0x00000010
#endif

enum {
    JOB_PRINT_CLIENT = 0,
    JOB_PRINT_FRAME = 1,
    JOB_THUMB = 2,
    JOB_BLT = 3,
    JOB_PARK = 4
};

typedef struct {
    int kind;
    HWND surface;
    HWND top;
    int img_w;
    int img_h;
    POINT off;
    RECT crop_client;
    int out_w;
    int out_h;
    /* iconic windows: DWM only keeps the whole-window frame, so we ask for it at
       1:1 and crop the client part ourselves */
    int iconic;
    int src_w;
    int src_h;
    POINT src_off;
    EsFrame *out;
    int ok;
    int code;
    char note[40];
} EsJob;

typedef struct EsWorker {
    HANDLE thread;
    HANDLE go;
    HANDLE done;
    EsJob job;
    volatile LONG quit;
    int abandoned;
    HWND host;
    int host_w;
    int host_h;
} EsWorker;

static EsWorker *g_worker;
static int g_stuck;
static BOOL g_class_registered;

/* ------------------------------------------------------------- primitives */

static EsFrame *frame_alloc(int width, int height)
{
    EsFrame *frame;
    if (width <= 0 || height <= 0) return NULL;
    if (width > ES_MAX_DIM || height > ES_MAX_DIM) return NULL;
    frame = (EsFrame *)es_xmalloc(sizeof(EsFrame));
    memset(frame, 0, sizeof(*frame));
    frame->img.w = width;
    frame->img.h = height;
    frame->img.px = (unsigned char *)es_xmalloc((size_t)width * height * 4);
    memset(frame->img.px, 0, (size_t)width * height * 4);
    return frame;
}

void es_frame_free(EsFrame *frame)
{
    if (!frame) return;
    free(frame->img.px);
    free(frame);
}

/* ---------------------------------------------------------------- quality */

static void frame_analyze(EsFrame *frame)
{
    const unsigned char *pixels = frame->img.px;
    int width = frame->img.w;
    int height = frame->img.h;
    size_t total = (size_t)width * height;
    size_t i;
    size_t nonblack = 0, white = 0;
    size_t detail_samples = 0;
    double detail_sum = 0.0;
    unsigned char seen[512];
    int distinct = 0;

    memset(seen, 0, sizeof(seen));
    for (i = 0; i < total; ++i) {
        const unsigned char *p = pixels + i * 4;
        unsigned int key = (unsigned int)((p[2] >> 4) << 8 | (p[1] >> 4) << 4 |
                                          (p[0] >> 4));
        if (p[0] > 8 || p[1] > 8 || p[2] > 8) nonblack++;
        if (p[0] > 245 && p[1] > 245 && p[2] > 245) white++;
        if (!(seen[key >> 3] & (1u << (key & 7)))) {
            seen[key >> 3] |= (unsigned char)(1u << (key & 7));
            distinct++;
        }
    }

    /* Local contrast: sample every other pixel, measure the gradient to the next
       sample on the right and below, then average it. Threshold-free on purpose,
       so a soft gradient still registers while a flat frame stays at zero. */
    for (int y = 0; y < height; y += 2) {
        const unsigned char *row = pixels + (size_t)y * width * 4;
        for (int x = 0; x < width; x += 2) {
            const unsigned char *p = row + (size_t)x * 4;
            int dr, dg, db;
            if (x + 2 < width) {
                const unsigned char *q = p + 8; /* two pixels right */
                dr = abs((int)p[0] - (int)q[0]);
                dg = abs((int)p[1] - (int)q[1]);
                db = abs((int)p[2] - (int)q[2]);
                if (dr > dg) dg = dr;
                if (db > dg) dg = db;
                detail_sum += (double)dg;
                detail_samples++;
            }
            if (y + 2 < height) {
                const unsigned char *q = p + (size_t)width * 8; /* two rows down */
                dr = abs((int)p[0] - (int)q[0]);
                dg = abs((int)p[1] - (int)q[1]);
                db = abs((int)p[2] - (int)q[2]);
                if (dr > dg) dg = dr;
                if (db > dg) dg = db;
                detail_sum += (double)dg;
                detail_samples++;
            }
        }
    }

    frame->q.nonblack = total ? (double)nonblack / (double)total : 0.0;
    frame->q.nonwhite = total ? (double)(total - white) / (double)total : 0.0;
    frame->q.detail = detail_samples ? detail_sum / ((double)detail_samples * 255.0)
                                     : 0.0;
    frame->q.distinct = distinct;

    {
        size_t minimum = total / 2000;
        if (minimum < 1) minimum = 1;
        frame->q.usable = total > 0 && nonblack >= minimum &&
                          (total - white) >= minimum && distinct >= 4;
    }
}

void es_analyze_image(const EsImage *img, EsQuality *q)
{
    EsFrame temp;
    if (!img || !q) return;
    memset(&temp, 0, sizeof(temp));
    temp.img = *img;
    frame_analyze(&temp);
    *q = temp.q;
}

static double frame_score(const EsFrame *frame)
{
    return frame->q.distinct * 0.02 + frame->q.detail * 2.0 +
           frame->q.nonblack * 0.5 + frame->q.nonwhite * 0.5;
}

static const char *job_method_name(int kind)
{
    switch (kind) {
    case JOB_PRINT_CLIENT: return "printwindow-client";
    case JOB_PRINT_FRAME: return "printwindow-frame";
    case JOB_THUMB: return "dwm-thumbnail";
    case JOB_BLT: return "screen-blt";
    case JOB_PARK: return "park-printwindow";
    default: return "unknown";
    }
}

/* ------------------------------------------------------ GDI / bitmap glue */

static unsigned char *create_dib(int width, int height, HDC *dc_out,
                                 HBITMAP *bitmap_out)
{
    BITMAPINFO info;
    void *bits = NULL;
    HDC dc;
    HBITMAP bitmap;

    memset(&info, 0, sizeof(info));
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height; /* top-down */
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
    SetBkMode(dc, TRANSPARENT);
    *dc_out = dc;
    *bitmap_out = bitmap;
    return (unsigned char *)bits;
}

static void release_dib(HDC dc, HBITMAP bitmap)
{
    if (bitmap) DeleteObject(bitmap);
    if (dc) DeleteDC(dc);
}

static EsFrame *crop_from_bitmap(const unsigned char *bits, int image_w,
                                 int image_h, POINT origin, int out_w,
                                 int out_h)
{
    EsFrame *frame;
    int x = origin.x;
    int y = origin.y;
    int x0, y0, x1, y1;

    if (!bits || out_w <= 0 || out_h <= 0) return NULL;
    x0 = x < 0 ? 0 : x;
    y0 = y < 0 ? 0 : y;
    x1 = x + out_w > image_w ? image_w : x + out_w;
    y1 = y + out_h > image_h ? image_h : y + out_h;
    if (x1 <= x0 || y1 <= y0) return NULL;

    frame = frame_alloc(out_w, out_h);
    if (!frame) return NULL;
    {
        int copy_w = x1 - x0;
        int copy_h = y1 - y0;
        int dst_x = x0 - x;
        int dst_y = y0 - y;
        for (int row = 0; row < copy_h; ++row) {
            memcpy(frame->img.px + ((size_t)(dst_y + row) * out_w + dst_x) * 4,
                   bits + ((size_t)(y0 + row) * image_w + x0) * 4,
                   (size_t)copy_w * 4);
        }
    }
    frame_analyze(frame);
    return frame;
}

/* --------------------------------------------------------------- backends */

static EsFrame *backend_print(EsJob *job)
{
    HDC dc = NULL;
    HBITMAP bitmap = NULL;
    unsigned char *bits;
    UINT flags = PW_RENDERFULLCONTENT |
                 (job->kind == JOB_PRINT_CLIENT ? PW_CLIENTONLY : 0u);
    BOOL ok;
    EsFrame *frame = NULL;

    bits = create_dib(job->img_w, job->img_h, &dc, &bitmap);
    if (!bits) return NULL;
    memset(bits, 0, (size_t)job->img_w * job->img_h * 4);
    ok = PrintWindow(job->surface, dc, flags);
    if (ok) frame = crop_from_bitmap(bits, job->img_w, job->img_h, job->off,
                                     job->out_w, job->out_h);
    release_dib(dc, bitmap);
    if (!ok) return NULL;
    return frame;
}

static LRESULT CALLBACK host_proc(HWND hwnd, UINT message, WPARAM wparam,
                                  LPARAM lparam)
{
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

static BOOL ensure_host_class(void)
{
    WNDCLASSEXW wc;
    if (g_class_registered) return TRUE;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = host_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"EggyShotCompositeHost";
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return FALSE;
    g_class_registered = TRUE;
    return TRUE;
}

static BOOL ensure_host(EsWorker *worker, int width, int height)
{
    if (width < 1) width = 1;
    if (height < 1) height = 1;
    if (!ensure_host_class()) return FALSE;
    if (!worker->host) {
        worker->host = CreateWindowExW(
            WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
            L"EggyShotCompositeHost", L"", WS_POPUP, -32000, -32000, width,
            height, NULL, NULL, GetModuleHandleW(NULL), NULL);
        if (!worker->host) return FALSE;
        worker->host_w = width;
        worker->host_h = height;
    }
    if (width != worker->host_w || height != worker->host_h) {
        SetWindowPos(worker->host, NULL, -32000, -32000, width, height,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        worker->host_w = width;
        worker->host_h = height;
    }
    if (!IsWindowVisible(worker->host)) ShowWindow(worker->host, SW_SHOWNOACTIVATE);
    return TRUE;
}

static EsFrame *backend_thumb(EsJob *job, EsWorker *worker)
{
    HTHUMBNAIL thumbnail = NULL;
    DWM_THUMBNAIL_PROPERTIES props;
    HDC dc = NULL;
    HBITMAP bitmap = NULL;
    unsigned char *bits;
    EsFrame *frame = NULL;
    RECT source = job->crop_client;
    POINT zero = {0, 0};
    /* Iconic windows report no client area, so DWM only keeps the last *whole
       window* frame for them. Ask for that frame at 1:1 and crop the client part
       ourselves; otherwise the caption would end up inside the picture and the
       module coordinates would be scaled off. */
    int buf_w = job->iconic ? job->src_w : job->out_w;
    int buf_h = job->iconic ? job->src_h : job->out_h;
    POINT crop = job->iconic ? job->src_off : zero;
    HRESULT hr;

    if (buf_w <= 0 || buf_h <= 0) return NULL;
    if (!ensure_host(worker, buf_w, buf_h)) return NULL;
    hr = DwmRegisterThumbnail(worker->host, job->top, &thumbnail);
    if (FAILED(hr)) return NULL;

    memset(&props, 0, sizeof(props));
    props.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_RECTSOURCE |
                    DWM_TNP_VISIBLE | DWM_TNP_OPACITY;
    if (job->iconic) {
        source = rect_make(0, 0, job->src_w, job->src_h);
    } else {
        props.dwFlags |= DWM_TNP_SOURCECLIENTAREAONLY;
    }
    props.rcSource = source;
    props.rcDestination = rect_make(0, 0, buf_w, buf_h);
    props.fVisible = TRUE;
    props.opacity = 255;
    hr = DwmUpdateThumbnailProperties(thumbnail, &props);
    if (SUCCEEDED(hr)) {
        bits = create_dib(buf_w, buf_h, &dc, &bitmap);
        if (bits) {
            for (int attempt = 0; attempt < 2 && !frame; ++attempt) {
                memset(bits, 0, (size_t)buf_w * buf_h * 4);
                UpdateWindow(worker->host);
                DwmFlush();
                if (attempt == 0) Sleep(18);
                else Sleep(24);
                if (PrintWindow(worker->host, dc, PW_RENDERFULLCONTENT)) {
                    EsFrame *candidate =
                        crop_from_bitmap(bits, buf_w, buf_h, crop, job->out_w,
                                         job->out_h);
                    if (candidate && candidate->q.usable) {
                        frame = candidate;
                        break;
                    }
                    es_frame_free(candidate);
                }
            }
            release_dib(dc, bitmap);
        }
    }
    DwmUnregisterThumbnail(thumbnail);
    return frame;
}

static EsFrame *backend_blt(EsJob *job, const RECT *client_origin)
{
    HDC screen = NULL, mem = NULL;
    HBITMAP bitmap = NULL;
    unsigned char *bits;
    EsFrame *frame = NULL;
    int sx = client_origin->left + job->crop_client.left;
    int sy = client_origin->top + job->crop_client.top;
    POINT zero = {0, 0};

    bits = create_dib(job->out_w, job->out_h, &mem, &bitmap);
    if (!bits) return NULL;
    memset(bits, 0, (size_t)job->out_w * job->out_h * 4);
    screen = GetDC(NULL);
    if (screen) {
        if (BitBlt(mem, 0, 0, job->out_w, job->out_h, screen, sx, sy,
                   SRCCOPY | CAPTUREBLT))
            frame = crop_from_bitmap(bits, job->out_w, job->out_h, zero,
                                     job->out_w, job->out_h);
        ReleaseDC(NULL, screen);
    }
    release_dib(mem, bitmap);
    return frame;
}

static EsFrame *backend_park(EsJob *job)
{
    WINDOWPLACEMENT saved;
    EsFrame *frame = NULL;
    RECT virtual_rect;
    int park_x, park_y;

    if (!job->top || job->top != job->surface) return NULL;
    memset(&saved, 0, sizeof(saved));
    saved.length = sizeof(saved);
    if (!GetWindowPlacement(job->top, &saved)) return NULL;

    virtual_rect = es_virtual_screen();
    park_x = virtual_rect.right + 48;
    park_y = virtual_rect.top + 8;
    if (!SetWindowPos(job->top, NULL, park_x, park_y, 0, 0,
                      SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE))
        return NULL;
    Sleep(10);
    {
        EsJob print_job = *job;
        print_job.kind = JOB_PRINT_CLIENT;
        frame = backend_print(&print_job);
    }
    SetWindowPlacement(job->top, &saved);
    return frame;
}

static BOOL window_is_unoccluded(HWND top)
{
    RECT frame;
    POINT probes[9];
    int i;

    if (!top || !es_window_frame(top, &frame)) return FALSE;
    for (i = 0; i < 9; ++i) {
        int cx = i % 3, cy = i / 3;
        probes[i].x = frame.left + (frame.right - frame.left) * (1 + 2 * cx) / 6;
        probes[i].y = frame.top + (frame.bottom - frame.top) * (1 + 2 * cy) / 6;
    }
    for (i = 0; i < 9; ++i) {
        HWND at = WindowFromPoint(probes[i]);
        if (!at) return FALSE;
        if (GetAncestor(at, GA_ROOT) != top) return FALSE;
    }
    return TRUE;
}

/* ---------------------------------------------------------------- workers */

static int run_job(EsJob *job, EsWorker *worker)
{
    EsFrame *frame = NULL;

    switch (job->kind) {
    case JOB_PRINT_CLIENT:
    case JOB_PRINT_FRAME:
        frame = backend_print(job);
        break;
    case JOB_THUMB:
        frame = backend_thumb(job, worker);
        break;
    case JOB_BLT: {
        RECT client;
        if (!es_client_bounds(job->top, &client)) return 0;
        frame = backend_blt(job, &client);
        break;
    }
    case JOB_PARK:
        frame = backend_park(job);
        break;
    default:
        return 0;
    }
    if (!frame) return 0;
    job->out = frame;
    job->ok = 1;
    return 1;
}

static DWORD WINAPI worker_main(void *param)
{
    EsWorker *worker = (EsWorker *)param;
    for (;;) {
        WaitForSingleObject(worker->go, INFINITE);
        if (InterlockedCompareExchange(&worker->quit, 0, 0)) break;
        worker->job.out = NULL;
        worker->job.ok = 0;
        run_job(&worker->job, worker);
        SetEvent(worker->done);
    }
    return 0;
}

static EsWorker *worker_spawn(void)
{
    EsWorker *worker = (EsWorker *)es_xmalloc(sizeof(EsWorker));
    memset(worker, 0, sizeof(*worker));
    worker->go = CreateEventW(NULL, FALSE, FALSE, NULL);
    worker->done = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!worker->go || !worker->done) {
        es_log("failed to create capture worker events");
        exit(ES_ERR_CAPTURE);
    }
    worker->thread = CreateThread(NULL, 0, worker_main, worker, 0, NULL);
    if (!worker->thread) {
        es_log("failed to start capture worker");
        exit(ES_ERR_CAPTURE);
    }
    return worker;
}

static EsWorker *worker_get(void)
{
    if (g_worker && g_worker->abandoned) g_worker = NULL; /* leaked on purpose */
    if (!g_worker) g_worker = worker_spawn();
    return g_worker;
}

/* Returns 1 on completion (job->ok tells success), 0 on timeout. */
static int worker_call(EsWorker *worker, EsJob *job, DWORD timeout_ms)
{
    DWORD wait;
    if (!worker) return 0;
    memset(&worker->job, 0, sizeof(worker->job));
    worker->job = *job;
    worker->job.out = NULL;
    worker->job.ok = 0;
    ResetEvent(worker->done);
    SetEvent(worker->go);
    wait = WaitForSingleObject(worker->done, timeout_ms);
    if (wait == WAIT_OBJECT_0) {
        if (worker->job.out) {
            job->out = worker->job.out;
            job->ok = 1;
            worker->job.out = NULL;
        } else {
            job->ok = 0;
        }
        if (worker->job.note[0]) memcpy(job->note, worker->job.note, sizeof(job->note));
        return 1;
    }
    worker->abandoned = 1;
    return 0;
}

void es_capture_cleanup(void)
{
    EsWorker *worker = g_worker;
    g_worker = NULL;
    if (!worker) return;
    if (worker->abandoned) return; /* thread is stuck inside the target app */
    InterlockedExchange(&worker->quit, 1);
    SetEvent(worker->go);
    WaitForSingleObject(worker->thread, 200);
    if (worker->host) DestroyWindow(worker->host);
    CloseHandle(worker->thread);
    CloseHandle(worker->go);
    CloseHandle(worker->done);
    free(worker);
}

/* ---------------------------------------------------------- orchestration */

void es_default_request(EsRequest *req)
{
    if (!req) return;
    memset(req, 0, sizeof(*req));
    req->min_policy = ES_MIN_SKIP;
    req->wait_ms = ES_DEFAULT_WAIT_MS;
    req->timeout_ms = ES_DEFAULT_CAPTURE_TIMEOUT_MS;
}

static BOOL restore_window(HWND top, const WINDOWPLACEMENT *saved, BOOL was_iconic,
                           HWND previous_foreground)
{
    if (!top) return FALSE;
    if (saved) SetWindowPlacement(top, saved);
    else if (was_iconic) ShowWindow(top, SW_MINIMIZE);
    if (previous_foreground && IsWindow(previous_foreground) &&
        previous_foreground != top && GetForegroundWindow() == top)
        SetForegroundWindow(previous_foreground);
    return TRUE;
}

static BOOL bring_window_up(HWND top, HWND *previous_foreground)
{
    WINDOWPLACEMENT placement;
    *previous_foreground = GetForegroundWindow();
    memset(&placement, 0, sizeof(placement));
    placement.length = sizeof(placement);
    if (GetWindowPlacement(top, &placement)) {
        placement.showCmd = SW_SHOWNOACTIVATE;
        if (SetWindowPlacement(top, &placement) && !IsIconic(top)) return TRUE;
    }
    ShowWindow(top, SW_RESTORE);
    return !IsIconic(top);
}

typedef struct {
    EsJob jobs[6];
    int count;
} EsPlan;

static void plan_add(EsPlan *plan, const EsJob *job)
{
    if (plan->count >= (int)(sizeof(plan->jobs) / sizeof(plan->jobs[0]))) return;
    plan->jobs[plan->count++] = *job;
}

static void plan_common(EsJob *job, const EsWindow *w, HWND surface, int kind,
                        int out_w, int out_h, RECT crop_local,
                        RECT crop_client, POINT off, int img_w, int img_h)
{
    (void)crop_local;
    memset(job, 0, sizeof(*job));
    job->kind = kind;
    job->surface = surface;
    job->top = w->top;
    job->out_w = out_w;
    job->out_h = out_h;
    job->crop_client = crop_client;
    job->off = off;
    job->img_w = img_w;
    job->img_h = img_h;
}

EsFrame *es_capture(const EsWindow *w, const EsRequest *req, EsResult *res)
{
    RECT region;
    RECT client_rect, vp_rect, surface_client;
    RECT crop_local, crop_client;
    BOOL use_child = FALSE;
    BOOL restored = FALSE;
    BOOL was_iconic;
    WINDOWPLACEMENT saved;
    BOOL has_saved = FALSE;
    HWND previous_foreground = NULL;
    EsPlan plan;
    unsigned long long started = es_now_ms();
    unsigned long long deadline;
    EsFrame *best = NULL;
    double best_score = -1.0;
    int pass;
    int out_w, out_h;
    int client_w, client_h;
    int frame_w = 0, frame_h = 0;
    BOOL unoccluded = FALSE;
    POINT zero = {0, 0};

    memset(res, 0, sizeof(*res));
    res->error = 0;
    was_iconic = w->iconic;

    client_w = w->client.right - w->client.left;
    client_h = w->client.bottom - w->client.top;
    if (client_w <= 0 || client_h <= 0) {
        client_w = w->surface_rect.right - w->surface_rect.left;
        client_h = w->surface_rect.bottom - w->surface_rect.top;
    }
    client_rect = rect_make(0, 0, client_w, client_h);
    if (client_w <= 0 || client_h <= 0) {
        res->error = ES_ERR_CAPTURE;
        snprintf(res->error_msg, sizeof(res->error_msg), "window geometry unavailable");
        return NULL;
    }

    vp_rect = w->viewport;
    if (!w->has_viewport || !rect_valid(&vp_rect)) vp_rect = client_rect;
    if (!rect_intersect(&vp_rect, &client_rect, &vp_rect)) vp_rect = client_rect;

    if (req->region_set && rect_valid(&req->region)) {
        region = req->region;
        if (!rect_intersect(&region, &client_rect, &region)) {
            res->error = ES_ERR_ARGS;
            snprintf(res->error_msg, sizeof(res->error_msg),
                     "region outside the client area");
            return NULL;
        }
    } else {
        region = vp_rect;
    }
    res->region = region;
    if (!rect_valid(&region)) {
        res->error = ES_ERR_CAPTURE;
        snprintf(res->error_msg, sizeof(res->error_msg), "empty region");
        return NULL;
    }

    out_w = rect_w(&region);
    out_h = rect_h(&region);

    /* Which surface do we need? The child viewport whenever the region is
       inside it, otherwise the top-level window itself. */
    if (w->has_viewport && rect_contains(&vp_rect, &region) &&
        rect_valid(&vp_rect)) {
        use_child = TRUE;
    }
    if (use_child) {
        crop_local = rect_make(region.left - vp_rect.left, region.top - vp_rect.top,
                               region.right - vp_rect.left,
                               region.bottom - vp_rect.top);
        crop_client = region;
        if (!GetClientRect(w->surface, &surface_client) ||
            !rect_valid(&surface_client)) {
            use_child = FALSE;
        }
    }
    if (!use_child) {
        crop_local = region;
        crop_client = region;
        surface_client = rect_make(0, 0, client_w, client_h);
    }
    if (w->top) {
        RECT frame;
        if (es_window_frame(w->top, &frame)) {
            frame_w = rect_w(&frame);
            frame_h = rect_h(&frame);
        }
    }

    if (req->min_policy != ES_MIN_SKIP && was_iconic) {
        memset(&saved, 0, sizeof(saved));
        saved.length = sizeof(saved);
        has_saved = GetWindowPlacement(w->top, &saved) != 0;
        if (bring_window_up(w->top, &previous_foreground)) restored = TRUE;
        res->restored = restored;
    }

    memset(&plan, 0, sizeof(plan));

    if (!restored && was_iconic) {
        EsJob job;
        /* Minimized: cache-only paths first, never touch window state. */
        if (!req->no_thumb) {
            plan_common(&job, w, w->surface, JOB_THUMB, out_w, out_h, crop_local,
                        crop_client, zero, 0, 0);
            if (frame_w > 0 && frame_h > 0 && w->surface == w->top) {
                /* DWM 对最小化窗口只保留整窗缓存帧：按整窗 1:1 取回，再裁掉客户区之外的框 */
                job.iconic = 1;
                job.src_w = frame_w;
                job.src_h = frame_h;
                job.src_off.x = (w->client.left - w->frame.left) + crop_local.left;
                job.src_off.y = (w->client.top - w->frame.top) + crop_local.top;
            }
            plan_add(&plan, &job);
        }
        if (!req->no_print && (use_child || (frame_w > 0 && frame_h > 0))) {
            int img_w = use_child ? rect_w(&surface_client) : frame_w;
            int img_h = use_child ? rect_h(&surface_client) : frame_h;
            POINT off;
            if (use_child) {
                off.x = crop_local.left;
                off.y = crop_local.top;
                plan_common(&job, w, w->surface, JOB_PRINT_CLIENT, out_w, out_h,
                            crop_local, crop_client, off, img_w, img_h);
            } else {
                off.x = (w->client.left - w->frame.left) + crop_local.left;
                off.y = (w->client.top - w->frame.top) + crop_local.top;
                plan_common(&job, w, w->top, JOB_PRINT_FRAME, out_w, out_h,
                            crop_local, crop_client, off, img_w, img_h);
            }
            plan_add(&plan, &job);
        }
        if (req->allow_park) {
            EsJob job2;
            plan_common(&job2, w, w->top, JOB_PARK, out_w, out_h, crop_local,
                        crop_client, zero, 0, 0);
            plan_add(&plan, &job2);
        }
    } else {
        EsJob job;
        unoccluded = w->visible && !w->cloaked && window_is_unoccluded(w->top);
        if (req->prefer_screen && unoccluded) {
            plan_common(&job, w, w->surface, JOB_BLT, out_w, out_h, crop_local,
                        crop_client, zero, 0, 0);
            plan_add(&plan, &job);
        }
        if (!req->no_print && (use_child || (frame_w > 0 && frame_h > 0))) {
            if (use_child) {
                POINT off;
                off.x = crop_local.left;
                off.y = crop_local.top;
                plan_common(&job, w, w->surface, JOB_PRINT_CLIENT, out_w, out_h,
                            crop_local, crop_client, off,
                            rect_w(&surface_client), rect_h(&surface_client));
            } else {
                POINT off;
                off.x = (w->client.left - w->frame.left) + crop_local.left;
                off.y = (w->client.top - w->frame.top) + crop_local.top;
                plan_common(&job, w, w->top, JOB_PRINT_FRAME, out_w, out_h,
                            crop_local, crop_client, off, frame_w, frame_h);
            }
            plan_add(&plan, &job);
        }
        if (!req->no_thumb) {
            plan_common(&job, w, w->surface, JOB_THUMB, out_w, out_h, crop_local,
                        crop_client, zero, 0, 0);
            plan_add(&plan, &job);
        }
        if (!req->prefer_screen && unoccluded) {
            plan_common(&job, w, w->surface, JOB_BLT, out_w, out_h, crop_local,
                        crop_client, zero, 0, 0);
            plan_add(&plan, &job);
        }
        if (req->allow_park) {
            plan_common(&job, w, w->top, JOB_PARK, out_w, out_h, crop_local,
                        crop_client, zero, 0, 0);
            plan_add(&plan, &job);
        }
    }
    res->cloaked = w->cloaked;

    deadline = started + (req->single_shot ? 0
                          : (req->wait_ms > ES_MIN_POLL_MS ? req->wait_ms
                                                           : ES_MIN_POLL_MS));

    for (pass = 0; pass < 8; ++pass) {
        int i;
        for (i = 0; i < plan.count; ++i) {
            DWORD budget = req->timeout_ms;
            unsigned long long now = es_now_ms();
            EsJob job = plan.jobs[i];
            job.out = NULL;
            job.ok = 0;

            if (g_stuck >= ES_MAX_STUCK_WORKERS) {
                res->error = ES_ERR_TIMEOUT;
                snprintf(res->error_msg, sizeof(res->error_msg),
                         "capture watchdogs exhausted (editor unresponsive)");
                goto finish;
            }
            if (budget == 0) budget = ES_DEFAULT_CAPTURE_TIMEOUT_MS;
            if (now > deadline) budget = 220;
            {
                EsWorker *worker = worker_get();
                res->attempts++;
                if (!worker_call(worker, &job, budget)) {
                    res->failures++;
                    g_stuck++;
                    continue;
                }
            }
            if (job.ok && job.out) {
                double score = frame_score(job.out);
                if (job.out->q.usable || req->no_verify) {
                    es_frame_free(best);
                    best = job.out;
                    snprintf(res->method, sizeof(res->method), "%s",
                             job_method_name(job.kind));
                    res->error = 0;
                    goto finish;
                }
                if (score > best_score) {
                    best_score = score;
                    es_frame_free(best);
                    best = job.out;
                    snprintf(res->method, sizeof(res->method), "%s",
                             job_method_name(job.kind));
                } else {
                    es_frame_free(job.out);
                }
            } else {
                res->failures++;
            }
            if (best && best->q.usable) goto finish;
        }
        if (es_now_ms() >= deadline) break;
        Sleep(ES_POLL_INTERVAL_MS);
    }

finish:
    if (best) {
        /* A frame exists: hand it over, let the caller judge readiness through
           `unstable` instead of failing outright. */
        if (!best->q.usable && !req->no_verify) res->unstable = TRUE;
        res->error = 0;
    } else if (res->error == 0) {
        res->error = ES_ERR_CAPTURE;
        snprintf(res->error_msg, sizeof(res->error_msg),
                 "no backend produced a frame");
    }
    res->elapsed_ms = (DWORD)(es_now_ms() - started);
    if (res->restored || restored)
        restore_window(w->top, has_saved ? &saved : NULL, was_iconic,
                       previous_foreground);
    if (!best) return NULL;
    return best;
}
