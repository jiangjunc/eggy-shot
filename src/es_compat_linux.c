/*
 * es_compat_linux.c - Win32-subset shims used by the portable modules.
 */
#include "es.h"
#include <stdarg.h>
#include <time.h>
#include <locale.h>

/* ------------------------------------------------------------ UTF-8 glue */

static int utf8_encode(wchar_t c, char *out)
{
    unsigned int u = (unsigned int)c;
    if (u <= 0x7F) {
        out[0] = (char)u;
        return 1;
    }
    if (u <= 0x7FF) {
        out[0] = (char)(0xC0 | (u >> 6));
        out[1] = (char)(0x80 | (u & 0x3F));
        return 2;
    }
    if (u <= 0xFFFF) {
        out[0] = (char)(0xE0 | (u >> 12));
        out[1] = (char)(0x80 | ((u >> 6) & 0x3F));
        out[2] = (char)(0x80 | (u & 0x3F));
        return 3;
    }
    out[0] = (char)(0xF0 | (u >> 18));
    out[1] = (char)(0x80 | ((u >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((u >> 6) & 0x3F));
    out[3] = (char)(0x80 | (u & 0x3F));
    return 4;
}

static int utf8_decode(const unsigned char *s, size_t len, wchar_t *out)
{
    unsigned int u;
    int need, i;
    if (len == 0) return -1;
    if (s[0] < 0x80) { *out = (wchar_t)s[0]; return 1; }
    if ((s[0] & 0xE0) == 0xC0) { u = s[0] & 0x1F; need = 1; }
    else if ((s[0] & 0xF0) == 0xE0) { u = s[0] & 0x0F; need = 2; }
    else if ((s[0] & 0xF8) == 0xF0) { u = s[0] & 0x07; need = 3; }
    else return -1;
    if (len < (size_t)(need + 1)) return -1;
    for (i = 1; i <= need; ++i) {
        if ((s[i] & 0xC0) != 0x80) return -1;
        u = (u << 6) | (unsigned int)(s[i] & 0x3F);
    }
    *out = (wchar_t)u;
    return need + 1;
}

int es_wide_to_utf8(int codepage, int flags, const WCHAR *src, int src_len,
                    char *dst, int dst_len, const char *def_char, int *used)
{
    size_t i, len, need = 0;
    (void)codepage; (void)flags; (void)def_char;
    if (used) *used = 0;
    if (!src) return 0;
    len = src_len < 0 ? wcslen(src) + 1 : (size_t)src_len;
    for (i = 0; i < len; ++i) {
        char tmp[4];
        wchar_t c = src[i];
        if (c < 0 || c > 0x10FFFF) c = 0xFFFD;
        need += (size_t)utf8_encode(c, tmp);
    }
    if (!dst || dst_len <= 0) return (int)need;
    {
        size_t written = 0;
        for (i = 0; i < len; ++i) {
            char tmp[4];
            int n;
            wchar_t c = src[i];
            if (c < 0 || c > 0x10FFFF) c = 0xFFFD;
            n = utf8_encode(c, tmp);
            if (written + (size_t)n > (size_t)dst_len) break;
            memcpy(dst + written, tmp, (size_t)n);
            written += (size_t)n;
        }
        if (used) *used = (int)written;
    }
    return (int)need;
}

int es_utf8_to_wide(int codepage, int flags, const char *src, int src_len,
                    WCHAR *dst, int dst_len)
{
    size_t i, len, need = 0;
    (void)codepage; (void)flags;
    if (!src) return 0;
    len = src_len < 0 ? strlen(src) + 1 : (size_t)src_len;
    for (i = 0; i < len;) {
        wchar_t c;
        int n = utf8_decode((const unsigned char *)src + i, len - i, &c);
        if (n <= 0) { c = 0xFFFD; n = 1; }
        if (c == 0 && n == 1) break;      /* NUL terminates even with len */
        i += (size_t)n;
        need++;
    }
    if (src_len < 0) need++;              /* trailing NUL */
    if (!dst || dst_len <= 0) return (int)need;
    {
        size_t w = 0;
        for (i = 0; i < len && w + 1 < (size_t)dst_len;) {
            wchar_t c;
            int n = utf8_decode((const unsigned char *)src + i, len - i, &c);
            if (n <= 0) { c = 0xFFFD; n = 1; }
            if (c == 0 && n == 1) break;
            dst[w++] = c;
            i += (size_t)n;
        }
        dst[w] = 0;
    }
    return (int)need;
}

int es_wcsicmp(const WCHAR *a, const WCHAR *b)
{
    if (!a) a = L"";
    if (!b) b = L"";
    while (*a && *b) {
        wint_t la = towlower((wint_t)*a), lb = towlower((wint_t)*b);
        if (la != lb) return (int)la - (int)lb;
        ++a; ++b;
    }
    return (int)towlower((wint_t)*a) - (int)towlower((wint_t)*b);
}

int es_wcsnicmp(const WCHAR *a, const WCHAR *b, size_t n)
{
    size_t i;
    for (i = 0; i < n; ++i) {
        wint_t la = towlower((wint_t)a[i]), lb = towlower((wint_t)b[i]);
        if (la != lb) return (int)la - (int)lb;
        if (!a[i]) break;
    }
    return 0;
}

int es_wcsicmp_n(const WCHAR *a, const WCHAR *b, size_t n)
{
    return es_wcsnicmp(a, b, n);
}

FILE *es_wfopen(const WCHAR *path, const WCHAR *mode)
{
    char p[4096], m[8];
    if (!path || !mode) return NULL;
    if (es_wide_to_utf8(CP_UTF8, 0, path, -1, p, sizeof(p), NULL, NULL) <= 0)
        return NULL;
    if (es_wide_to_utf8(CP_UTF8, 0, mode, -1, m, sizeof(m), NULL, NULL) <= 0)
        return NULL;
    return fopen(p, m);
}

int es_snwprintf(WCHAR *buf, size_t cap, const WCHAR *fmt, ...)
{
    va_list args;
    int written;
    WCHAR *fixed;
    size_t i = 0, o = 0, len;

    if (!buf || cap == 0 || !fmt) return -1;
    len = wcslen(fmt);
    fixed = (WCHAR *)malloc((len * 2 + 1) * sizeof(WCHAR));
    if (!fixed) return -1;
    /* Windows wprintf treats %s as a wide string; glibc treats %s as a
       narrow string and needs %ls. Rewrite the conversion specifiers. */
    while (i < len) {
        WCHAR c = fmt[i];
        if (c != L'%') {
            fixed[o++] = c;
            i++;
            continue;
        }
        fixed[o++] = c;
        i++;
        if (i >= len) break;
        if (fmt[i] == L'%') {
            fixed[o++] = fmt[i++];
            continue;
        }
        while (i < len && wcschr(L"-+ #0", fmt[i])) fixed[o++] = fmt[i++];
        while (i < len && fmt[i] >= L'0' && fmt[i] <= L'9') fixed[o++] = fmt[i++];
        if (i < len && fmt[i] == L'.') {
            fixed[o++] = fmt[i++];
            while (i < len && fmt[i] >= L'0' && fmt[i] <= L'9') fixed[o++] = fmt[i++];
        }
        if (i < len && fmt[i] == L's') {
            fixed[o++] = L'l';
            fixed[o++] = fmt[i++];
        } else if (i < len && fmt[i] == L'c') {
            fixed[o++] = L'l';
            fixed[o++] = fmt[i++];
        } else if (i < len) {
            fixed[o++] = fmt[i++];
        }
    }
    fixed[o] = 0;

    va_start(args, fmt);
    written = vswprintf(buf, cap, fixed, args);
    va_end(args);
    free(fixed);
    if (written < 0) buf[cap - 1] = 0;
    return written;
}

FILE *es_wpopen(const WCHAR *command, const WCHAR *mode)
{
    char cmd[4096], m[8];
    if (!command || !mode) return NULL;
    if (es_wide_to_utf8(CP_UTF8, 0, command, -1, cmd, sizeof(cmd), NULL, NULL) <= 0)
        return NULL;
    if (es_wide_to_utf8(CP_UTF8, 0, mode, -1, m, sizeof(m), NULL, NULL) <= 0)
        return NULL;
    return popen(cmd, m);
}

/* ------------------------------------------------------------- filesystem */

DWORD GetFileAttributesW(const WCHAR *path)
{
    struct stat st;
    char p[4096];
    if (!path) return INVALID_FILE_ATTRIBUTES;
    if (es_wide_to_utf8(CP_UTF8, 0, path, -1, p, sizeof(p), NULL, NULL) <= 0)
        return INVALID_FILE_ATTRIBUTES;
    if (stat(p, &st) != 0) return INVALID_FILE_ATTRIBUTES;
    return 0;
}

BOOL GetFileAttributesExW(const WCHAR *path, int level, void *info)
{
    struct stat st;
    char p[4096];
    (void)level;
    if (!path || !info) return FALSE;
    if (es_wide_to_utf8(CP_UTF8, 0, path, -1, p, sizeof(p), NULL, NULL) <= 0)
        return FALSE;
    if (stat(p, &st) != 0) return FALSE;
    ((WIN32_FILE_ATTRIBUTE_DATA *)info)->dwFileAttributes = 0;
    ((WIN32_FILE_ATTRIBUTE_DATA *)info)->nFileSizeLow = (unsigned long long)st.st_size;
    ((WIN32_FILE_ATTRIBUTE_DATA *)info)->nFileSizeHigh = 0;
    return TRUE;
}

BOOL CreateDirectoryW(const WCHAR *path, void *security)
{
    char p[4096];
    (void)security;
    if (!path) return FALSE;
    if (es_wide_to_utf8(CP_UTF8, 0, path, -1, p, sizeof(p), NULL, NULL) <= 0)
        return FALSE;
    if (mkdir(p, 0777) == 0) return TRUE;
    errno = EEXIST;
    return FALSE;
}

BOOL DeleteFileW(const WCHAR *path)
{
    char p[4096];
    if (!path) return FALSE;
    if (es_wide_to_utf8(CP_UTF8, 0, path, -1, p, sizeof(p), NULL, NULL) <= 0)
        return FALSE;
    return unlink(p) == 0;
}

DWORD GetTempPathW(DWORD cap, WCHAR *out)
{
    const char *tmp = getenv("TMPDIR");
    char path[4096];
    if (!tmp || !tmp[0]) tmp = "/tmp";
    snprintf(path, sizeof(path), "%s%s", tmp, tmp[strlen(tmp) - 1] == '/' ? "" : "/");
    if (!out || cap == 0) return (DWORD)strlen(path) + 1;
    es_utf8_to_wide(CP_UTF8, 0, path, -1, out, (int)cap);
    return (DWORD)wcslen(out) + 1;
}

DWORD GetModuleFileNameW(void *module, WCHAR *out, DWORD cap)
{
    char path[4096];
    ssize_t n;
    (void)module;
    if (!out || cap == 0) return 0;
    n = readlink("/proc/self/exe", path, sizeof(path) - 1);
    if (n <= 0) {
        out[0] = 0;
        return 0;
    }
    path[n] = 0;
    es_utf8_to_wide(CP_UTF8, 0, path, -1, out, (int)cap);
    return (DWORD)wcslen(out);
}

DWORD GetCurrentProcessId(void)
{
    return (DWORD)getpid();
}

DWORD GetLastError(void)
{
    return (DWORD)errno;
}

/* ------------------------------------------------------------------ time */

void es_sleep_ms(unsigned int ms)
{
    struct timespec ts;
    ts.tv_sec = (time_t)(ms / 1000);
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {}
}

unsigned long long es_clock_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (unsigned long long)ts.tv_sec * 1000ULL +
           (unsigned long long)ts.tv_nsec / 1000000ULL;
}

void es_local_time(SYSTEMTIME *out)
{
    time_t now = time(NULL);
    struct tm tm;
    if (!out) return;
    localtime_r(&now, &tm);
    out->wYear = (unsigned short)(tm.tm_year + 1900);
    out->wMonth = (unsigned short)(tm.tm_mon + 1);
    out->wDayOfWeek = (unsigned short)tm.tm_wday;
    out->wDay = (unsigned short)tm.tm_mday;
    out->wHour = (unsigned short)tm.tm_hour;
    out->wMinute = (unsigned short)tm.tm_min;
    out->wSecond = (unsigned short)tm.tm_sec;
    out->wMilliseconds = 0;
}

void es_qpc(LARGE_INTEGER *out)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    if (out)
        out->QuadPart = (long long)ts.tv_sec * 1000000000LL + (long long)ts.tv_nsec;
}

void es_qpf(LARGE_INTEGER *out)
{
    if (out) out->QuadPart = 1000000000LL;
}

/* ----------------------------------------------------------- argv / tty */

WCHAR **es_argv_from_utf8(int argc, char **argv)
{
    WCHAR **list;
    int i;
    list = (WCHAR **)calloc((size_t)argc + 1, sizeof(WCHAR *));
    if (!list) return NULL;
    for (i = 0; i < argc; ++i) {
        int need = es_utf8_to_wide(CP_UTF8, 0, argv[i], -1, NULL, 0);
        list[i] = (WCHAR *)malloc(((size_t)need + 1) * sizeof(WCHAR));
        if (!list[i]) { es_argv_free(list); return NULL; }
        es_utf8_to_wide(CP_UTF8, 0, argv[i], -1, list[i], need + 1);
    }
    list[argc] = NULL;
    return list;
}

void es_argv_free(WCHAR **argv)
{
    int i;
    if (!argv) return;
    for (i = 0; argv[i]; ++i) free(argv[i]);
    free(argv);
}

BOOL es_stdout_is_tty(void)
{
    return isatty(fileno(stdout)) ? TRUE : FALSE;
}

BOOL es_stdin_is_tty(void)
{
    return isatty(fileno(stdin)) ? TRUE : FALSE;
}

int es_getch(void)
{
    return getchar();
}
