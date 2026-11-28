/*
 * es_util.c - allocation, string, JSON and console helpers.
 */
#include "es.h"
#include <stdarg.h>
#include <ctype.h>

void *es_xmalloc(size_t size)
{
    void *p = malloc(size ? size : 1);
    if (!p) {
        fputs("eggy-shot: out of memory\n", stderr);
        exit(ES_ERR_CAPTURE);
    }
    return p;
}

void *es_xrealloc(void *ptr, size_t size)
{
    void *p = realloc(ptr, size ? size : 1);
    if (!p) {
        fputs("eggy-shot: out of memory\n", stderr);
        exit(ES_ERR_CAPTURE);
    }
    return p;
}

void es_buffer_reset(EsBuffer *b)
{
    if (!b) return;
    free(b->data);
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
}

void es_buffer_free(EsBuffer *b)
{
    es_buffer_reset(b);
}

void es_buffer_write(void *ctx, void *data, int size)
{
    EsBuffer *b = (EsBuffer *)ctx;
    if (!b || size <= 0 || !data) return;
    if (b->len + (size_t)size > b->cap) {
        size_t cap = b->cap ? b->cap : 65536;
        while (cap < b->len + (size_t)size) cap *= 2;
        b->data = (unsigned char *)es_xrealloc(b->data, cap);
        b->cap = cap;
    }
    memcpy(b->data + b->len, data, (size_t)size);
    b->len += (size_t)size;
}

void es_fprint_w(FILE *stream, const WCHAR *text)
{
    int needed;
    char *utf8;
    if (!text) return;
    needed = WideCharToMultiByte(CP_UTF8, 0, text, -1, NULL, 0, NULL, NULL);
    if (needed <= 0) return;
    utf8 = (char *)es_xmalloc((size_t)needed);
    if (WideCharToMultiByte(CP_UTF8, 0, text, -1, utf8, needed, NULL, NULL) > 0)
        fputs(utf8, stream);
    free(utf8);
}

BOOL es_wcontains(const WCHAR *haystack, const WCHAR *needle)
{
    size_t hl, nl, i;
    if (!needle || !needle[0]) return TRUE;
    if (!haystack) return FALSE;
    hl = wcslen(haystack);
    nl = wcslen(needle);
    if (nl > hl) return FALSE;
    for (i = 0; i + nl <= hl; ++i) {
        size_t j = 0;
        while (j < nl && towlower(haystack[i + j]) == towlower(needle[j])) ++j;
        if (j == nl) return TRUE;
    }
    return FALSE;
}

BOOL es_weq(const WCHAR *a, const WCHAR *b)
{
    if (!a || !b) return a == b;
    return _wcsicmp(a, b) == 0;
}

int es_parse_long(const WCHAR *text, long *value)
{
    WCHAR *end = NULL;
    long parsed;
    if (!text || !text[0] || !value) return -1;
    parsed = wcstol(text, &end, 10);
    if (end == text || *end != 0) return -1;
    *value = parsed;
    return 0;
}

int es_parse_double(const WCHAR *text, double *value)
{
    WCHAR *end = NULL;
    double parsed;
    if (!text || !text[0] || !value) return -1;
    parsed = wcstod(text, &end);
    if (end == text || *end != 0) return -1;
    *value = parsed;
    return 0;
}

unsigned long long es_now_ms(void)
{
    return (unsigned long long)GetTickCount64();
}

/* JSON string escaping. Everything below 0x20 becomes \u00XX. */
static void json_escape_bytes(FILE *stream, const unsigned char *p)
{
    for (; *p; ++p) {
        switch (*p) {
        case '"': fputs("\\\"", stream); break;
        case '\\': fputs("\\\\", stream); break;
        case '\n': fputs("\\n", stream); break;
        case '\r': fputs("\\r", stream); break;
        case '\t': fputs("\\t", stream); break;
        default:
            if (*p < 0x20) fprintf(stream, "\\u%04x", (unsigned int)*p);
            else fputc((int)*p, stream);
        }
    }
}

void es_json_w(FILE *stream, const WCHAR *text)
{
    int needed;
    char *utf8;
    if (!text) {
        fputs("", stream);
        return;
    }
    needed = WideCharToMultiByte(CP_UTF8, 0, text, -1, NULL, 0, NULL, NULL);
    if (needed <= 0) return;
    utf8 = (char *)es_xmalloc((size_t)needed);
    if (WideCharToMultiByte(CP_UTF8, 0, text, -1, utf8, needed, NULL, NULL) > 0)
        json_escape_bytes(stream, (const unsigned char *)utf8);
    free(utf8);
}

void es_json_a(FILE *stream, const char *text)
{
    json_escape_bytes(stream, (const unsigned char *)(text ? text : ""));
}

void es_json_w_or_empty(FILE *stream, const WCHAR *text)
{
    if (text) es_json_w(stream, text);
}

/* Replace control characters so a title can be used inside a file name. */
void es_sanitize_label(WCHAR *text)
{
    WCHAR *p;
    for (p = text; p && *p; ++p) {
        if (*p < 0x20 || wcschr(L"\\/:*?\"<>|", *p)) *p = L'_';
    }
}

const char *es_error_code(DWORD code)
{
    switch (code) {
    case 0: return "OK";
    case ES_ERR_ARGS: return "BAD_ARGS";
    case ES_ERR_NO_WINDOW: return "NO_MATCH";
    case ES_ERR_CAPTURE: return "CAPTURE_FAILED";
    case ES_ERR_WRITE: return "WRITE_FAILED";
    case ES_ERR_TIMEOUT: return "CAPTURE_TIMEOUT";
    default: return "CAPTURE_FAILED";
    }
}

void es_log(const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    fputs("eggy-shot: ", stderr);
    vfprintf(stderr, fmt, args);
    fputc('\n', stderr);
    va_end(args);
}

void es_warn(const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    fputs("eggy-shot: ", stderr);
    vfprintf(stderr, fmt, args);
    fputc('\n', stderr);
    va_end(args);
}
