/*
 * es.h - eggy-shot shared declarations.
 *
 * eggy-shot captures the Egg Party (蛋仔派对) editor viewport - and any
 * sub-region (module) of it - straight from the Windows window layer, without
 * disturbing the user: minimized, occluded, covered by always-on-top windows,
 * parked on another monitor or on a disconnected/virtual screen all work.
 *
 * License: MIT
 */
#ifndef ES_H
#define ES_H

#ifdef _WIN32
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef WINVER
#define WINVER 0x0A00
#endif

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif

#include <windows.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <io.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>

#define ES_DIRSEP L'\\'
#define ES_DIRSEP_STR L"\\"
#else
#include "es_plat.h"
#endif

#define ES_VERSION "2.1.0"
#define ES_MAX_DIM 16384
#define ES_MAX_WAIT_MS 60000
#define ES_MIN_POLL_MS 400
#define ES_POLL_INTERVAL_MS 60
#define ES_DEFAULT_WAIT_MS 900
#define ES_DEFAULT_CAPTURE_TIMEOUT_MS 2500
#define ES_MAX_STUCK_WORKERS 3
#define ES_MAX_BUFFERED_FRAMES 2

/* Exit codes (kept compatible with 1.x, 5 is new for watchdog timeouts). */
enum {
    ES_OK = 0,
    ES_ERR_ARGS = 1,
    ES_ERR_NO_WINDOW = 2,
    ES_ERR_CAPTURE = 3,
    ES_ERR_WRITE = 4,
    ES_ERR_TIMEOUT = 5
};

/* ------------------------------------------------------------------ image */

typedef struct {
    int w;
    int h;
    unsigned char *px; /* BGRA, top-down, stride = w * 4 */
} EsImage;

typedef struct {
    double nonblack; /* fraction of pixels with any channel > 8 */
    double nonwhite; /* fraction of pixels not near-white */
    double detail;   /* fraction of sampled pixels that sit on an edge */
    int distinct;    /* distinct quantised colours (12 bit) */
    int usable;      /* frame carries real content (not a solid fill) */
} EsQuality;

typedef struct {
    EsImage img;
    EsQuality q;
} EsFrame;

typedef struct {
    unsigned char *data;
    size_t len;
    size_t cap;
} EsBuffer;

void es_buffer_reset(EsBuffer *b);
void es_buffer_free(EsBuffer *b);
void es_buffer_write(void *ctx, void *data, int size);

/* --------------------------------------------------------------- utilities */

void *es_xmalloc(size_t size);
void *es_xrealloc(void *p, size_t size);
void es_fprint_w(FILE *stream, const WCHAR *text);
BOOL es_wcontains(const WCHAR *haystack, const WCHAR *needle);
BOOL es_weq(const WCHAR *a, const WCHAR *b);
int es_parse_long(const WCHAR *text, long *value);
int es_parse_double(const WCHAR *text, double *value);
unsigned long long es_now_ms(void);
void es_json_w(FILE *stream, const WCHAR *text);
void es_json_a(FILE *stream, const char *text);
void es_json_w_or_empty(FILE *stream, const WCHAR *text);
void es_sanitize_label(WCHAR *text);
const char *es_error_code(DWORD code);
void es_log(const char *fmt, ...);
void es_warn(const char *fmt, ...);

/* ---------------------------------------------------------------- windows */

typedef struct {
    HWND top;
    HWND surface;
    BOOL has_viewport;
    DWORD pid;
    unsigned long long start_time;
    WCHAR process[128];
    WCHAR title[512];
    WCHAR class_name[128];
    BOOL visible;
    BOOL iconic;
    BOOL cloaked;
    BOOL foreground;
    RECT frame;        /* top-level frame bounds, screen coords */
    RECT client;       /* top-level client bounds, screen coords */
    RECT surface_rect; /* surface bounds, screen coords */
    RECT viewport;     /* surface rect expressed in top-level client space */
    int monitor_index;
    RECT monitor;
    UINT dpi;
    int instance;      /* 0-based instance ordinal (grouped by pid) */
} EsWindow;

typedef struct {
    EsWindow *items;
    int count;
    int cap;
} EsWindowList;

typedef struct {
    const WCHAR *process;
    DWORD pid;
    const WCHAR *title;
    BOOL include_all; /* keep windows without a viewport too */
    BOOL foreground_only;
} EsFind;

BOOL es_process_name(DWORD pid, WCHAR *out, int cap);
BOOL es_process_start(DWORD pid, unsigned long long *out);
BOOL es_window_frame(HWND hwnd, RECT *out);
BOOL es_client_bounds(HWND hwnd, RECT *out);
BOOL es_is_cloaked(HWND hwnd);
UINT es_window_dpi(HWND hwnd);
int es_monitor_of(HWND hwnd, RECT *monitor_rect);
RECT es_virtual_screen(void);

int es_enum_windows(const EsFind *find, EsWindowList *list);
void es_window_list_free(EsWindowList *list);
const EsWindow *es_pick_window(const EsWindowList *list, int index);

/* Offsets / conversions that also work while a window is minimized. */
BOOL es_child_offset(HWND parent, HWND child, POINT *out);
BOOL es_surface_in_parent_client(const EsWindow *w, RECT *out);
void es_window_refresh(EsWindow *w);

/* ---------------------------------------------------------------- regions */

enum {
    ES_ANCHOR_CLIENT = 0,
    ES_ANCHOR_VIEWPORT = 1,
    ES_ANCHOR_FRAME = 2,
    ES_ANCHOR_SCREEN = 3
};

typedef struct {
    char id[48];
    WCHAR label[64];
    RECT rect;        /* resolved, in top-level client space */
    int from_config;
} EsRegion;

/* Built-in module decomposition inferred from the live layout. */
int es_regions_infer(const EsWindow *w, EsRegion *out, int cap);
int es_region_lookup(const EsWindow *w, const WCHAR *name, RECT *out,
                     EsRegion *detail);
/* Optional *.ini overlay: [id] label= / rect=x,y,w,h / anchor=client|viewport|frame|screen */
int es_regions_load_config(const WCHAR *path, const EsWindow *w,
                           EsRegion *out, int cap, int start);
BOOL es_default_modules_path(WCHAR *out, size_t cap);
void es_print_regions(FILE *stream, const EsRegion *list, int count, BOOL json,
                      const EsWindow *w);

/* ---------------------------------------------------------------- capture */

enum { ES_MIN_SKIP = 0, ES_MIN_RESTORE = 1 };

typedef struct {
    RECT region;      /* top-level client space; zeroed => viewport */
    BOOL region_set;
    int min_policy;
    DWORD wait_ms;
    DWORD timeout_ms;
    BOOL allow_park;
    BOOL prefer_screen;
    BOOL no_thumb;
    BOOL no_print;
    BOOL no_verify;
    BOOL single_shot;
} EsRequest;

typedef struct {
    char method[48];
    char space[16]; /* "client" | "surface" | "screen" */
    BOOL restored;
    BOOL unstable;
    BOOL cloaked;
    int attempts;
    int failures;
    DWORD elapsed_ms;
    RECT region;
    DWORD error;
    char error_msg[96];
} EsResult;

EsFrame *es_capture(const EsWindow *w, const EsRequest *req, EsResult *res);
void es_frame_free(EsFrame *frame);
void es_default_request(EsRequest *req);
void es_capture_cleanup(void);
void es_analyze_image(const EsImage *img, EsQuality *q);

/* ---------------------------------------------------------------- imaging */

int es_encode_png(const EsImage *img, EsBuffer *out);
int es_encode_jpeg(const EsImage *img, int quality, EsBuffer *out);
int es_write_image(const EsImage *img, const WCHAR *path, int *format_out);
BOOL es_format_from_path(const WCHAR *path, int *format); /* 0 png 1 jpg 2 bmp */
const char *es_format_name(int format);
BOOL es_image_size_ok(int w, int h);

/* ------------------------------------------------------------- geometry */

/* 共享的矩形小工具：放在头里 inline，避免每个 .c 各定义一份
   （单编译单元构建时也不会重复定义）。 */
static inline BOOL rect_valid(const RECT *r)
{
    return r && r->right > r->left && r->bottom > r->top;
}

static inline RECT rect_make(int l, int t, int r, int b)
{
    RECT out;
    out.left = l;
    out.top = t;
    out.right = r;
    out.bottom = b;
    return out;
}

static inline int rect_w(const RECT *r) { return (int)(r->right - r->left); }
static inline int rect_h(const RECT *r) { return (int)(r->bottom - r->top); }

static inline BOOL rect_intersect(const RECT *a, const RECT *b, RECT *out)
{
    out->left = a->left > b->left ? a->left : b->left;
    out->top = a->top > b->top ? a->top : b->top;
    out->right = a->right < b->right ? a->right : b->right;
    out->bottom = a->bottom < b->bottom ? a->bottom : b->bottom;
    return rect_valid(out);
}

static inline BOOL rect_contains(const RECT *outer, const RECT *inner)
{
    return inner->left >= outer->left && inner->top >= outer->top &&
           inner->right <= outer->right && inner->bottom <= outer->bottom;
}

static inline BOOL rect_plausible(const RECT *r)
{
    if (!rect_valid(r)) return FALSE;
    /* 最小化窗口会报告 -32000 的假原点，视为无效 */
    if (r->left <= -30000 || r->top <= -30000) return FALSE;
    if (r->right - r->left > ES_MAX_DIM || r->bottom - r->top > ES_MAX_DIM)
        return FALSE;
    return TRUE;
}

/* ---------------------------------------------------------------- record */

enum { ES_REC_AVI = 0, ES_REC_MP4 = 1, ES_REC_PNG = 2, ES_REC_STREAM = 3 };

typedef struct EsRecorder EsRecorder;

typedef struct {
    int frames;
    int dropped;
    int duplicate;
    double seconds;
    unsigned long long bytes;
    DWORD error;
} EsRecordStats;

EsRecorder *es_recorder_open(const WCHAR *path, int format, int w, int h,
                             double fps, int quality);
BOOL es_recorder_add(EsRecorder *r, const EsImage *img, unsigned long long t_ms);
BOOL es_recorder_add_duplicate(EsRecorder *r);
BOOL es_recorder_close(EsRecorder *r, EsRecordStats *stats);
const char *es_recorder_note(EsRecorder *r);
const WCHAR *es_recorder_path(EsRecorder *r);
int es_recorder_format(EsRecorder *r);
BOOL es_stream_write(FILE *stream, const EsImage *img, int quality, int index,
                     unsigned long long t_ms);

#endif /* ES_H */
