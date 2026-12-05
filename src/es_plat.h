/*
 * es_plat.h - POSIX/X11 compatibility layer for eggy-shot.
 *
 * Only the small slice of Win32 that the portable modules (main/util/image/
 * record) actually use is emulated here; window discovery and capture live in
 * es_window_x11.c / es_capture_x11.c.
 */
#ifndef ES_PLAT_H
#define ES_PLAT_H

#ifndef _WIN32

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>
#include <unistd.h>
#include <errno.h>
#include <sched.h>
#include <sys/stat.h>
#include <sys/types.h>

typedef int BOOL;
#ifndef TRUE
#define TRUE 1
#endif
#ifndef FALSE
#define FALSE 0
#endif

typedef unsigned int DWORD;
typedef unsigned int UINT;
typedef int LONG;
typedef unsigned long HWND;      /* X11 Window / XID */
typedef wchar_t WCHAR;           /* UTF-32 on Linux */
typedef WCHAR *LPWSTR;
typedef const WCHAR *LPCWSTR;

typedef struct { LONG left, top, right, bottom; } RECT;
typedef struct { LONG x, y; } POINT;

#define MAX_PATH 4096
#define CP_UTF8 65001
#define WINAPI
#define INVALID_FILE_ATTRIBUTES ((DWORD)0xFFFFFFFFu)
#define ERROR_ALREADY_EXISTS EEXIST
#define ERROR_CLASS_ALREADY_EXISTS 1410

typedef struct {
    unsigned short wYear, wMonth, wDayOfWeek, wDay;
    unsigned short wHour, wMinute, wSecond, wMilliseconds;
} SYSTEMTIME;

typedef struct { long long QuadPart; } LARGE_INTEGER;

typedef struct {
    DWORD dwFileAttributes;
    unsigned long long nFileSizeLow;   /* kept as 64-bit for convenience */
    unsigned long long nFileSizeHigh;
} WIN32_FILE_ATTRIBUTE_DATA;

#define GetFileExInfoStandard 0

/* ---- wide string / conversion ---------------------------------------- */

int es_wcsicmp(const WCHAR *a, const WCHAR *b);
int es_wcsnicmp(const WCHAR *a, const WCHAR *b, size_t n);
int es_wide_to_utf8(int codepage, int flags, const WCHAR *src, int src_len,
                    char *dst, int dst_len, const char *def_char, int *used);
int es_utf8_to_wide(int codepage, int flags, const char *src, int src_len,
                    WCHAR *dst, int dst_len);
FILE *es_wfopen(const WCHAR *path, const WCHAR *mode);
int es_snwprintf(WCHAR *buf, size_t cap, const WCHAR *fmt, ...);
FILE *es_wpopen(const WCHAR *command, const WCHAR *mode);
int es_wcsicmp_n(const WCHAR *a, const WCHAR *b, size_t n);

/* ---- files / paths ---------------------------------------------------- */

DWORD GetFileAttributesW(const WCHAR *path);
BOOL GetFileAttributesExW(const WCHAR *path, int level, void *info);
BOOL CreateDirectoryW(const WCHAR *path, void *security);
BOOL DeleteFileW(const WCHAR *path);
DWORD GetTempPathW(DWORD cap, WCHAR *out);
DWORD GetModuleFileNameW(void *module, WCHAR *out, DWORD cap);
DWORD GetCurrentProcessId(void);
DWORD GetLastError(void);

/* ---- time / scheduling ------------------------------------------------ */

void es_sleep_ms(unsigned int ms);
unsigned long long es_clock_ms(void);
void es_local_time(SYSTEMTIME *out);
void es_qpc(LARGE_INTEGER *out);
void es_qpf(LARGE_INTEGER *out);

/* ---- argv / console --------------------------------------------------- */

WCHAR **es_argv_from_utf8(int argc, char **argv);
void es_argv_free(WCHAR **argv);
BOOL es_stdout_is_tty(void);
BOOL es_stdin_is_tty(void);
int es_getch(void);

#define _wcsicmp es_wcsicmp
#define _wcsnicmp es_wcsnicmp
#define WideCharToMultiByte es_wide_to_utf8
#define MultiByteToWideChar es_utf8_to_wide
#define _wfopen es_wfopen
#define _snwprintf es_snwprintf
#define _wpopen es_wpopen
#define _ftelli64 ftello
#define _fseeki64 fseeko
static inline int es_setmode_noop(int fd, int mode)
{
    (void)fd;
    (void)mode;
    return 0;
}
static inline int es_fileno_impl(FILE *stream)
{
    return fileno(stream);
}
#define _setmode es_setmode_noop
#define _O_BINARY 0
#define _fileno es_fileno_impl
#define _pclose pclose
#define Sleep(ms) es_sleep_ms(ms)
#define SwitchToThread() sched_yield()
#define GetTickCount64() es_clock_ms()
#define GetLocalTime(st) es_local_time(st)
#define QueryPerformanceCounter(p) es_qpc(p)
#define QueryPerformanceFrequency(p) es_qpf(p)
#define LocalFree(p) free(p)
#define _getch es_getch

#ifndef ES_DIRSEP
#define ES_DIRSEP L'/'
#endif
#ifndef ES_DIRSEP_STR
#define ES_DIRSEP_STR L"/"
#endif

#endif /* !_WIN32 */
#endif /* ES_PLAT_H */
