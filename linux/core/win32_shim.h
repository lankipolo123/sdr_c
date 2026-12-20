/* Linux stand-ins for the few Win32 names the shared (non-screen) code
 * uses, so protocol/channels/connection/transit_dll/modbus/sensor/
 * sensor_log/sensor_shared compile unchanged on Linux. Included through
 * src/platform.h only - never on Windows.
 *
 * Only what that code needs, with the same meaning:
 *  - DWORD is unsigned long (as on Windows, so "%lu" format strings
 *    stay right). GetTickCount() is milliseconds since boot (64-bit here,
 *    so it never wraps) - the same clock in every process.
 *  - HANDLE holds a file descriptor as fd + 1, so NULL and
 *    INVALID_HANDLE_VALUE both mean "not open", as on Windows.
 *  - GetLastError() is per-thread and set by the shim functions; for OS
 *    failures it's the errno value (FormatMessageA gives its text).
 *  - "Next to the exe" (GetModuleFileNameA): the real exe path, or
 *    $ECM_DATA_DIR/<exe name> when ECM_DATA_DIR is set - so settings and
 *    logs can live in a writable folder when the app is installed
 *    somewhere read-only.
 *  - LoadLibraryA = dlopen; a relative path is taken from the exe's
 *    folder (never the current directory), '\' becomes '/'.
 *  - Private-profile (INI) functions read/write the same file format as
 *    Windows (case-insensitive names, ';' comments). */
#pragma once
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

typedef unsigned long DWORD;
typedef int BOOL;
typedef uint8_t BYTE;
typedef uint16_t WORD;
typedef unsigned int UINT;
typedef uint64_t ULONGLONG;
typedef void *HANDLE;
typedef void *HMODULE;
typedef void (*FARPROC)(void);

#ifndef TRUE
#define TRUE 1
#define FALSE 0
#endif
#define MAX_PATH 1024
#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)

/* fd <-> HANDLE (fd + 1, see above) */
#define SHIM_HANDLE_FROM_FD(fd) ((HANDLE)(intptr_t)((fd) + 1))
#define SHIM_FD_FROM_HANDLE(h) ((int)(intptr_t)(h) - 1)

/* Error codes: errno values, plus one for "the library loader said no"
 * (its text is kept for FormatMessageA). */
#define ERROR_ACCESS_DENIED EACCES
#define SHIM_ERROR_LOADER 0x20000001UL
DWORD GetLastError(void);
void SetLastError(DWORD code);

typedef struct {
    DWORD dwLowDateTime;
    DWORD dwHighDateTime;
} FILETIME;

typedef union {
    __extension__ struct { /* anonymous, as in <windows.h> */
        uint32_t LowPart;
        uint32_t HighPart;
    };
    ULONGLONG QuadPart;
} ULARGE_INTEGER;

typedef struct {
    WORD wYear, wMonth, wDayOfWeek, wDay, wHour, wMinute, wSecond, wMilliseconds;
} SYSTEMTIME;

/* strings */
#define ZeroMemory(p, n) memset((p), 0, (n))
/* Like Windows: not format-checked by the compiler, output capped at 1024 bytes. */
int wsprintfA(char *out, const char *fmt, ...);
#define lstrlenA(s) ((int)strlen(s))
#define lstrcmpA strcmp
#define lstrcmpiA strcasecmp
#define lstrcatA strcat
#define lstrcpyA strcpy
char *lstrcpynA(char *dst, const char *src, int n);

/* time */
DWORD GetTickCount(void);
ULONGLONG GetTickCount64(void);
void Sleep(DWORD ms);
void GetSystemTimeAsFileTime(FILETIME *ft);
void GetLocalTime(SYSTEMTIME *st);

/* files (only the CreateFileA modes the shared code uses) */
#define GENERIC_READ 0x80000000UL
#define GENERIC_WRITE 0x40000000UL
#define FILE_APPEND_DATA 0x0004UL
#define FILE_SHARE_READ 0x1UL
#define FILE_SHARE_WRITE 0x2UL
#define CREATE_ALWAYS 2
#define OPEN_EXISTING 3
#define OPEN_ALWAYS 4
#define FILE_ATTRIBUTE_NORMAL 0x80
HANDLE CreateFileA(const char *path, DWORD access, DWORD share, void *security, DWORD disposition,
                   DWORD flags, HANDLE template_file);
BOOL WriteFile(HANDLE h, const void *buf, DWORD len, DWORD *written, void *overlapped);
BOOL ReadFile(HANDLE h, void *buf, DWORD len, DWORD *got, void *overlapped);
BOOL CloseHandle(HANDLE h);
DWORD GetModuleFileNameA(HMODULE module, char *out, DWORD size);

/* the exe's real folder, with a trailing '/' (for LoadLibraryA and app data) */
void shim_exe_dir(char *out, size_t size);

/* libraries */
HMODULE LoadLibraryA(const char *path);
FARPROC GetProcAddress(HMODULE module, const char *name);
BOOL FreeLibrary(HMODULE module);

#define FORMAT_MESSAGE_IGNORE_INSERTS 0x200
#define FORMAT_MESSAGE_FROM_SYSTEM 0x1000
DWORD FormatMessageA(DWORD flags, const void *source, DWORD code, DWORD lang, char *out, DWORD size, void *args);

/* INI files */
DWORD GetPrivateProfileStringA(const char *section, const char *key, const char *def, char *out, DWORD size,
                               const char *file);
UINT GetPrivateProfileIntA(const char *section, const char *key, int def, const char *file);
BOOL WritePrivateProfileStringA(const char *section, const char *key, const char *value, const char *file);
