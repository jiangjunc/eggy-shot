/*
 * es_capture_x11.c - X11 capture engine for the Linux editor.
 *
 * Backends (all return BGRA, top-down):
 *   x11-window     XGetImage() straight from the client window / GL child
 *                  (the X server keeps the window's contents, so this still
 *                  works when the editor is covered by other windows)
 *   x11-composite  XCompositeNameWindowPixmap() of the top-level frame, useful
 *                  when a compositor is running (works minimized/occluded)
 *   x11-screen     XGetImage() from the root window, only when unoccluded
 *   x11-restore    map an iconified window, grab, then iconify it again
 */
#include "es.h"

#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xcomposite.h>
#include <string.h>
#include <unistd.h>

static Display *g_dpy;
static Window g_root;
static int g_screen;
static int g_composite_ok = -1;

static int x_error_handler(Display *d, XErrorEvent *e)
{
    (void)d;
    (void)e;
    return 0;
}

static Display *cdpy(void)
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

static BOOL composite_available(void)
{
    int event = 0, error = 0;
    if (g_composite_ok >= 0) return g_composite_ok ? TRUE : FALSE;
    g_composite_ok = 0;
    if (cdpy() && XCompositeQueryExtension(g_dpy, &event, &error)) g_composite_ok = 1;
    return g_composite_ok ? TRUE : FALSE;
}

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

    for (int y = 0; y < height; y += 2) {
        const unsigned char *row = pixels + (size_t)y * width * 4;
        for (int x = 0; x < width; x += 2) {
            const unsigned char *p = row + (size_t)x * 4;
            int dr, dg, db;
            if (x + 2 < width) {
                const unsigned char *q = p + 8;
                dr = abs((int)p[0] - (int)q[0]);
                dg = abs((int)p[1] - (int)q[1]);
                db = abs((int)p[2] - (int)q[2]);
                if (dr > dg) dg = dr;
                if (db > dg) dg = db;
                detail_sum += (double)dg;
                detail_samples++;
            }
            if (y + 2 < height) {
                const unsigned char *q = p + (size_t)width * 8;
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

/* ------------------------------------------------------------ XImage glue */

static unsigned char channel(unsigned long pixel, unsigned long mask)
{
    int shift, bits;
    unsigned long value;
    if (!mask) return 0;
    shift = __builtin_ctzl(mask);
    bits = __builtin_popcountl(mask);
    value = (pixel & mask) >> shift;
    if (bits >= 8) value >>= (bits - 8);
    else value = (value * 255u) / ((1u << bits) - 1u);
    return (unsigned char)(value & 0xFF);
}

static void frame_from_ximage(XImage *im, int dst_x, int dst_y, EsFrame *frame,
                              BOOL premultiply_alpha)
{
    int x, y;
    int out_w = frame->img.w, out_h = frame->img.h;
    BOOL fast = im->bits_per_pixel == 32 && im->byte_order == LSBFirst;
    int step = 1;

    if (im->bits_per_pixel < 24) step = 0; /* unsupported layout */
    if (!step) return;

    for (y = 0; y < im->height; ++y) {
        const unsigned char *row = (const unsigned char *)im->data + (size_t)y * im->bytes_per_line;
        int ty = dst_y + y;
        if (ty < 0 || ty >= out_h) continue;
        for (x = 0; x < im->width; ++x) {
            unsigned long pixel;
            unsigned char b, g, r, a = 255;
            unsigned char *dst;
            int tx = dst_x + x;
            if (tx < 0 || tx >= out_w) continue;
            if (fast)
                pixel = ((const unsigned int *)row)[x];
            else
                pixel = XGetPixel(im, x, y);
            r = channel(pixel, im->red_mask);
            g = channel(pixel, im->green_mask);
            b = channel(pixel, im->blue_mask);
            if (im->depth == 32) {
                unsigned long alpha_mask = 0xFF000000u & ~(im->red_mask |
                                                           im->green_mask |
                                                           im->blue_mask);
                if (alpha_mask) {
                    a = channel(pixel, alpha_mask);
                    if (premultiply_alpha && a > 0) {
                        /* un-premultiply for opaque PNG output */
                        r = (unsigned char)((r * 255u) / a);
                        g = (unsigned char)((g * 255u) / a);
                        b = (unsigned char)((b * 255u) / a);
                    }
                } else if (alpha_mask == 0 && im->depth == 32) {
                    a = (unsigned char)((pixel >> 24) & 0xFF);
                    if (!a) a = 255;
                }
            }
            dst = frame->img.px + ((size_t)ty * out_w + tx) * 4;
            dst[0] = b;
            dst[1] = g;
            dst[2] = r;
            dst[3] = a;
        }
    }
}

static EsFrame *grab(Drawable draw, int sx, int sy, int out_w, int out_h)
{
    XWindowAttributes wa;
    XWindowAttributes *attrs = &wa;
    int gw, gh;
    int x0, y0, x1, y1;
    XImage *im;
    EsFrame *frame;

    if (!cdpy() || out_w <= 0 || out_h <= 0) return NULL;
    if (XGetWindowAttributes(g_dpy, draw, attrs)) {
        gw = wa.width;
        gh = wa.height;
    } else {
        Window root_ret;
        int x_ret, y_ret;
        unsigned int w_ret, h_ret, border, depth;
        if (XGetGeometry(g_dpy, draw, &root_ret, &x_ret, &y_ret, &w_ret, &h_ret,
                         &border, &depth))
            return NULL;
        gw = (int)w_ret;
        gh = (int)h_ret;
    }
    if (gw <= 0 || gh <= 0) return NULL;
    x0 = sx < 0 ? 0 : sx;
    y0 = sy < 0 ? 0 : sy;
    x1 = sx + out_w > gw ? gw : sx + out_w;
    y1 = sy + out_h > gh ? gh : sy + out_h;
    if (x1 <= x0 || y1 <= y0) return NULL;

    im = XGetImage(g_dpy, draw, x0, y0, x1 - x0, y1 - y0, AllPlanes, ZPixmap);
    if (!im) return NULL;
    frame = frame_alloc(out_w, out_h);
    if (frame) frame_from_ximage(im, x0 - sx, y0 - sy, frame, TRUE);
    XDestroyImage(im);
    return frame;
}

/* --------------------------------------------------------- occlusion test */

static BOOL cap_window_pid(Window w, DWORD *pid)
{
    Atom actual = None;
    int fmt = 0;
    unsigned long count = 0, after = 0;
    unsigned char *data = NULL;
    BOOL ok = FALSE;
    if (XGetWindowProperty(g_dpy, w, XInternAtom(g_dpy, "_NET_WM_PID", False),
                           0, 1, False, XA_CARDINAL, &actual, &fmt, &count,
                           &after, &data) == Success &&
        data && count >= 1) {
        *pid = (DWORD)((unsigned long *)data)[0];
        ok = TRUE;
    }
    if (data) XFree(data);
    return ok;
}

static Window root_ancestor(Window w)
{
    Window cur = w, prev = w;
    int i;
    for (i = 0; i < 24; ++i) {
        Window root_ret, parent = None, *kids = NULL;
        unsigned int n = 0;
        if (!XQueryTree(g_dpy, cur, &root_ret, &parent, &kids, &n)) break;
        if (kids) XFree(kids);
        if (parent == None || parent == g_root) break;
        prev = parent;
        cur = parent;
    }
    return prev;
}

static BOOL window_unoccluded(const EsWindow *w)
{
    Window frame = root_ancestor(w->top);
    Window root_ret, parent, *kids = NULL;
    unsigned int n = 0, i;
    int idx = -1;
    RECT client;

    if (!cdpy()) return FALSE;
    client = w->client;
    if (!XQueryTree(g_dpy, g_root, &root_ret, &parent, &kids, &n))
        return FALSE;
    for (i = 0; i < n; ++i) {
        if (kids[i] == frame) { idx = (int)i; break; }
    }
    if (idx >= 0) {
        for (i = (unsigned int)idx + 1; i < n; ++i) {
            XWindowAttributes wa;
            Window child;
            int x = 0, y = 0;
            DWORD pid = 0;
            RECT r;
            if (kids[i] == w->top || kids[i] == w->surface) continue;
            if (!cdpy()) continue;
            if (!XGetWindowAttributes(g_dpy, kids[i], &wa)) continue;
            if (wa.map_state != IsViewable || wa.class != InputOutput) continue;
            if (wa.width < 40 || wa.height < 30) continue;
            if (cap_window_pid(kids[i], &pid) && pid == w->pid) continue;
            if (!XTranslateCoordinates(g_dpy, kids[i], g_root, 0, 0, &x, &y, &child))
                continue;
            r.left = x;
            r.top = y;
            r.right = x + wa.width;
            r.bottom = y + wa.height;
            {
                RECT out;
                if (rect_intersect(&r, &client, &out)) {
                    if (kids) XFree(kids);
                    return FALSE;
                }
            }
        }
    }
    if (kids) XFree(kids);
    return TRUE;
}

/* ---------------------------------------------------------------- backends */

enum { OP_WINDOW = 0, OP_SCREEN = 1, OP_COMPOSITE = 2 };

typedef struct {
    int kind;
    Window draw;
    Window win;
    int sx, sy;
    int out_w, out_h;
} EsXJob;

static const char *job_name(int kind)
{
    switch (kind) {
    case OP_WINDOW: return "x11-window";
    case OP_SCREEN: return "x11-screen";
    case OP_COMPOSITE: return "x11-composite";
    default: return "unknown";
    }
}

static EsFrame *composite_grab(Window win, int sx, int sy, int out_w, int out_h)
{
    Pixmap pixmap;
    EsFrame *frame;
    if (!composite_available()) return NULL;
    pixmap = XCompositeNameWindowPixmap(g_dpy, win);
    if (!pixmap) return NULL;
    frame = grab(pixmap, sx, sy, out_w, out_h);
    XFreePixmap(g_dpy, pixmap);
    return frame;
}

static EsFrame *run_job(const EsXJob *job)
{
    if (!cdpy()) return NULL;
    switch (job->kind) {
    case OP_WINDOW:
    case OP_SCREEN:
        return grab((Drawable)job->draw, job->sx, job->sy, job->out_w, job->out_h);
    case OP_COMPOSITE: {
        EsFrame *frame = composite_grab(job->win, job->sx, job->sy, job->out_w,
                                        job->out_h);
        if (!frame && job->win != job->draw)
            frame = composite_grab(job->draw, job->sx, job->sy, job->out_w,
                                   job->out_h);
        return frame;
    }
    default:
        return NULL;
    }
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

void es_capture_cleanup(void)
{
    if (g_dpy) {
        XCloseDisplay(g_dpy);
        g_dpy = NULL;
    }
}

EsFrame *es_capture(const EsWindow *w, const EsRequest *req, EsResult *res)
{
    RECT region, client_rect, vp_rect;
    BOOL use_child = FALSE;
    BOOL iconic, restored = FALSE;
    BOOL unoccluded = FALSE;
    BOOL screen_first = FALSE;
    EsXJob jobs[4];
    int job_count = 0, i, pass;
    int out_w, out_h;
    int client_w, client_h;
    int client_off_x, client_off_y;
    unsigned long long started, deadline;
    EsFrame *best = NULL;
    double best_score = -1.0;

    memset(res, 0, sizeof(*res));
    res->error = 0;
    if (!cdpy()) {
        res->error = ES_ERR_NO_WINDOW;
        snprintf(res->error_msg, sizeof(res->error_msg), "cannot open X display");
        return NULL;
    }

    iconic = w->iconic;
    client_w = w->client.right - w->client.left;
    client_h = w->client.bottom - w->client.top;
    if (client_w <= 0 || client_h <= 0) {
        client_w = w->surface_rect.right - w->surface_rect.left;
        client_h = w->surface_rect.bottom - w->surface_rect.top;
    }
    client_rect = rect_make(0, 0, client_w, client_h);
    if (client_w <= 0 || client_h <= 0) {
        res->error = ES_ERR_CAPTURE;
        snprintf(res->error_msg, sizeof(res->error_msg),
                 "window geometry unavailable");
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

    if (w->has_viewport && rect_contains(&vp_rect, &region) &&
        rect_valid(&vp_rect))
        use_child = TRUE;

    client_off_x = w->client.left - w->frame.left;
    client_off_y = w->client.top - w->frame.top;
    unoccluded = w->visible && !iconic && window_unoccluded(w);
    screen_first = req->prefer_screen && unoccluded;

    res->cloaked = w->cloaked;

    /* Iconified: only restore when explicitly asked to. */
    if (iconic && req->min_policy == ES_MIN_RESTORE) {
        XMapWindow(g_dpy, (Window)w->top);
        XSync(g_dpy, False);
        es_sleep_ms(180);
        restored = TRUE;
        res->restored = TRUE;
    }

    if (screen_first) {
        jobs[job_count].kind = OP_SCREEN;
        jobs[job_count].draw = g_root;
        jobs[job_count].win = None;
        jobs[job_count].sx = w->client.left + region.left;
        jobs[job_count].sy = w->client.top + region.top;
        jobs[job_count].out_w = out_w;
        jobs[job_count].out_h = out_h;
        job_count++;
    }

    if (!req->no_print) {
        EsXJob *job = &jobs[job_count++];
        job->kind = OP_WINDOW;
        job->out_w = out_w;
        job->out_h = out_h;
        if (use_child) {
            job->draw = (Window)w->surface;
            job->win = (Window)w->surface;
            job->sx = region.left - vp_rect.left;
            job->sy = region.top - vp_rect.top;
        } else {
            job->draw = (Window)w->top;
            job->win = (Window)w->top;
            job->sx = region.left;
            job->sy = region.top;
        }
    }

    if (!req->no_thumb && composite_available()) {
        EsXJob *job = &jobs[job_count++];
        Window frame = root_ancestor((Window)w->top);
        job->kind = OP_COMPOSITE;
        job->draw = frame;
        job->win = frame;
        job->sx = client_off_x + region.left;
        job->sy = client_off_y + region.top;
        job->out_w = out_w;
        job->out_h = out_h;
    }

    if (!screen_first && unoccluded) {
        EsXJob *job = &jobs[job_count++];
        job->kind = OP_SCREEN;
        job->draw = g_root;
        job->win = None;
        job->sx = w->client.left + region.left;
        job->sy = w->client.top + region.top;
        job->out_w = out_w;
        job->out_h = out_h;
    }

    started = es_now_ms();
    deadline = started + (req->single_shot ? 0
                          : (req->wait_ms > ES_MIN_POLL_MS ? req->wait_ms
                                                           : ES_MIN_POLL_MS));

    for (pass = 0; pass < 8 && job_count > 0; ++pass) {
        for (i = 0; i < job_count; ++i) {
            EsFrame *frame;
            res->attempts++;
            frame = run_job(&jobs[i]);
            if (!frame) {
                res->failures++;
                continue;
            }
            {
                double score;
                frame_analyze(frame);
                score = frame_score(frame);
                if (frame->q.usable || req->no_verify) {
                    es_frame_free(best);
                    best = frame;
                    snprintf(res->method, sizeof(res->method), "%s",
                             job_name(jobs[i].kind));
                    res->error = 0;
                    goto finish;
                }
                if (score > best_score) {
                    best_score = score;
                    es_frame_free(best);
                    best = frame;
                    snprintf(res->method, sizeof(res->method), "%s",
                             job_name(jobs[i].kind));
                } else {
                    es_frame_free(frame);
                }
            }
        }
        if (best && best->q.usable) goto finish;
        if (es_now_ms() >= deadline) break;
        es_sleep_ms(ES_POLL_INTERVAL_MS);
    }

finish:
    if (best) {
        if (!best->q.usable && !req->no_verify) res->unstable = TRUE;
        res->error = 0;
    } else if (res->error == 0) {
        res->error = ES_ERR_CAPTURE;
        if (iconic && !restored)
            snprintf(res->error_msg, sizeof(res->error_msg),
                     "window is iconified and no compositor cached frame is "
                     "available; retry with --minimized restore");
        else
            snprintf(res->error_msg, sizeof(res->error_msg),
                     "no backend produced a frame");
    }
    res->elapsed_ms = (DWORD)(es_now_ms() - started);

    if (restored)
        XIconifyWindow(g_dpy, (Window)w->top, g_screen);
    XSync(g_dpy, False);

    if (!best) return NULL;
    return best;
}
