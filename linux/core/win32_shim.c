/* Linux implementations of the Win32 names in win32_shim.h - see there. */
#define _GNU_SOURCE /* on top of the Makefile's _DEFAULT_SOURCE */
#include "win32_shim.h"

#include <ctype.h>
#include <stdarg.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static __thread DWORD t_last_error;
static __thread char t_loader_error[256];

DWORD GetLastError(void) {
    return t_last_error;
}

void SetLastError(DWORD code) {
    t_last_error = code;
}

static void set_loader_error(const char *text) {
    snprintf(t_loader_error, sizeof(t_loader_error), "%s", text ? text : "library could not be loaded");
    t_last_error = SHIM_ERROR_LOADER;
}

/* ------------------------------------------------------------ strings */

char *lstrcpynA(char *dst, const char *src, int n) {
    int i = 0;
    if (n <= 0) {
        return dst;
    }
    while (i < n - 1 && src[i] != '\0') {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
    return dst;
}

int wsprintfA(char *out, const char *fmt, ...) {
    va_list ap;
    int n;
    va_start(ap, fmt);
    n = vsnprintf(out, 1024, fmt, ap);
    va_end(ap);
    return n < 0 ? 0 : (n > 1023 ? 1023 : n);
}

/* --------------------------------------------------------------- time */

ULONGLONG GetTickCount64(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (ULONGLONG)ts.tv_sec * 1000u + (ULONGLONG)(ts.tv_nsec / 1000000);
}

DWORD GetTickCount(void) {
    return (DWORD)GetTickCount64();
}

void Sleep(DWORD ms) {
    struct timespec ts;
    ts.tv_sec = (time_t)(ms / 1000);
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {
    }
}

void GetSystemTimeAsFileTime(FILETIME *ft) {
    /* 100 ns steps since 1601-01-01, like Windows */
    struct timespec ts;
    ULONGLONG v;
    clock_gettime(CLOCK_REALTIME, &ts);
    v = (ULONGLONG)ts.tv_sec * 10000000u + (ULONGLONG)(ts.tv_nsec / 100) + 116444736000000000ULL;
    ft->dwLowDateTime = (DWORD)(v & 0xFFFFFFFFu);
    ft->dwHighDateTime = (DWORD)(v >> 32);
}

void GetLocalTime(SYSTEMTIME *st) {
    struct timespec ts;
    struct tm tm;
    clock_gettime(CLOCK_REALTIME, &ts);
    localtime_r(&ts.tv_sec, &tm);
    st->wYear = (WORD)(tm.tm_year + 1900);
    st->wMonth = (WORD)(tm.tm_mon + 1);
    st->wDayOfWeek = (WORD)tm.tm_wday;
    st->wDay = (WORD)tm.tm_mday;
    st->wHour = (WORD)tm.tm_hour;
    st->wMinute = (WORD)tm.tm_min;
    st->wSecond = (WORD)tm.tm_sec;
    st->wMilliseconds = (WORD)(ts.tv_nsec / 1000000);
}

/* -------------------------------------------------------------- files */

HANDLE CreateFileA(const char *path, DWORD access, DWORD share, void *security, DWORD disposition,
                   DWORD flags, HANDLE template_file) {
    int oflags, fd;
    (void)share;
    (void)security;
    (void)flags;
    (void)template_file;
    if ((access & GENERIC_WRITE) && (access & GENERIC_READ)) {
        oflags = O_RDWR;
    } else if (access & (GENERIC_WRITE | FILE_APPEND_DATA)) {
        oflags = O_WRONLY;
    } else {
        oflags = O_RDONLY;
    }
    if (access == FILE_APPEND_DATA) {
        oflags |= O_APPEND; /* writes always land at the end, as on Windows */
    }
    switch (disposition) {
        case CREATE_ALWAYS: oflags |= O_CREAT | O_TRUNC; break;
        case OPEN_ALWAYS: oflags |= O_CREAT; break;
        default: break; /* OPEN_EXISTING */
    }
    fd = open(path, oflags | O_CLOEXEC, 0644);
    if (fd < 0) {
        t_last_error = (DWORD)errno;
        return INVALID_HANDLE_VALUE;
    }
    return SHIM_HANDLE_FROM_FD(fd);
}

static int valid_fd(HANDLE h) {
    return h != NULL && h != INVALID_HANDLE_VALUE ? SHIM_FD_FROM_HANDLE(h) : -1;
}

BOOL WriteFile(HANDLE h, const void *buf, DWORD len, DWORD *written, void *overlapped) {
    int fd = valid_fd(h);
    DWORD done = 0;
    (void)overlapped;
    while (fd >= 0 && done < len) {
        ssize_t n = write(fd, (const char *)buf + done, len - done);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            t_last_error = (DWORD)errno;
            break;
        }
        done += (DWORD)n;
    }
    if (written) {
        *written = done;
    }
    return fd >= 0 && done == len;
}

BOOL ReadFile(HANDLE h, void *buf, DWORD len, DWORD *got, void *overlapped) {
    int fd = valid_fd(h);
    ssize_t n = -1;
    (void)overlapped;
    if (fd >= 0) {
        do {
            n = read(fd, buf, len);
        } while (n < 0 && errno == EINTR);
    }
    if (got) {
        *got = n > 0 ? (DWORD)n : 0;
    }
    if (n < 0) {
        t_last_error = (DWORD)errno;
        return FALSE;
    }
    return TRUE;
}

BOOL CloseHandle(HANDLE h) {
    int fd = valid_fd(h);
    return fd >= 0 && close(fd) == 0;
}

void shim_exe_dir(char *out, size_t size) {
    char path[MAX_PATH];
    ssize_t n = readlink("/proc/self/exe", path, sizeof(path) - 1);
    char *slash;
    if (n <= 0) {
        snprintf(out, size, "./");
        return;
    }
    path[n] = '\0';
    slash = strrchr(path, '/');
    if (slash) {
        slash[1] = '\0';
    }
    snprintf(out, size, "%s", path);
}

DWORD GetModuleFileNameA(HMODULE module, char *out, DWORD size) {
    char exe[MAX_PATH];
    const char *data_dir = getenv("ECM_DATA_DIR");
    ssize_t n;
    int len;
    (void)module;
    if (size == 0) {
        return 0;
    }
    n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (n <= 0) {
        out[0] = '\0';
        t_last_error = (DWORD)errno;
        return 0;
    }
    exe[n] = '\0';
    if (data_dir != NULL && data_dir[0] != '\0') {
        const char *base = strrchr(exe, '/');
        size_t dl = strlen(data_dir);
        len = snprintf(out, size, "%s%s%s", data_dir, (dl > 0 && data_dir[dl - 1] == '/') ? "" : "/",
                       base ? base + 1 : exe);
    } else {
        len = snprintf(out, size, "%s", exe);
    }
    if (len < 0 || (DWORD)len >= size) {
        return size;
    }
    return (DWORD)len;
}

/* ---------------------------------------------------------- libraries */

HMODULE LoadLibraryA(const char *path) {
    char full[MAX_PATH * 2];
    char *p;
    void *h;
    if (path[0] == '/') {
        snprintf(full, sizeof(full), "%s", path);
    } else {
        char dir[MAX_PATH];
        shim_exe_dir(dir, sizeof(dir));
        snprintf(full, sizeof(full), "%s%s", dir, path);
    }
    for (p = full; *p; p++) {
        if (*p == '\\') {
            *p = '/';
        }
    }
    h = dlopen(full, RTLD_NOW | RTLD_LOCAL);
    if (h == NULL) {
        set_loader_error(dlerror());
    }
    return h;
}

FARPROC GetProcAddress(HMODULE module, const char *name) {
    void *sym;
    FARPROC fn = NULL;
    dlerror();
    sym = dlsym(module, name);
    if (sym == NULL) {
        set_loader_error(dlerror());
        return NULL;
    }
    /* object pointer -> function pointer without breaking ISO C rules */
    memcpy(&fn, &sym, sizeof(fn));
    return fn;
}

BOOL FreeLibrary(HMODULE module) {
    return module != NULL && dlclose(module) == 0;
}

DWORD FormatMessageA(DWORD flags, const void *source, DWORD code, DWORD lang, char *out, DWORD size, void *args) {
    const char *text;
    int n;
    (void)flags;
    (void)source;
    (void)lang;
    (void)args;
    if (size == 0) {
        return 0;
    }
    text = code == SHIM_ERROR_LOADER ? t_loader_error : strerror((int)code);
    n = snprintf(out, size, "%s", text);
    if (n < 0) {
        return 0;
    }
    return (DWORD)((DWORD)n < size ? (DWORD)n : size - 1);
}

/* ---------------------------------------------------------- INI files */

/* Whole-file read into a malloc'd, NUL-terminated buffer (NULL if missing). */
static char *read_all(const char *file) {
    FILE *f = fopen(file, "rb");
    char *buf;
    long len;
    if (f == NULL) {
        return NULL;
    }
    if (fseek(f, 0, SEEK_END) != 0 || (len = ftell(f)) < 0 || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return NULL;
    }
    buf = malloc((size_t)len + 1);
    if (buf != NULL) {
        size_t got = fread(buf, 1, (size_t)len, f);
        buf[got] = '\0';
    }
    fclose(f);
    return buf;
}

/* Trimmed copy of [b, e) into out. */
static void trimmed(const char *b, const char *e, char *out, size_t size) {
    size_t n;
    while (b < e && isspace((unsigned char)*b)) b++;
    while (e > b && isspace((unsigned char)e[-1])) e--;
    n = (size_t)(e - b);
    if (n >= size) n = size - 1;
    memcpy(out, b, n);
    out[n] = '\0';
}

/* Walks the file line by line. For each line, kind is 's' (section, name
 * = section), 'k' (key, name = key, value = value) or 'o' (other). */
typedef struct {
    const char *line;     /* start of the line */
    const char *next;     /* start of the next line */
    char kind;
    char name[256];
    char value[4096];
} IniLine;

static int ini_next(const char **pos, IniLine *l) {
    const char *p = *pos, *end, *eq;
    if (*p == '\0') {
        return 0;
    }
    l->line = p;
    end = strchr(p, '\n');
    l->next = end ? end + 1 : p + strlen(p);
    if (!end) end = l->next;
    trimmed(p, end, l->value, sizeof(l->value)); /* scratch: the whole line */
    l->kind = 'o';
    l->name[0] = '\0';
    if (l->value[0] == '[') {
        char *close = strchr(l->value, ']');
        if (close) {
            trimmed(l->value + 1, close, l->name, sizeof(l->name));
            l->kind = 's';
        }
    } else if (l->value[0] != ';' && (eq = memchr(p, '=', (size_t)(end - p))) != NULL) {
        trimmed(p, eq, l->name, sizeof(l->name));
        trimmed(eq + 1, end, l->value, sizeof(l->value));
        l->kind = 'k';
    }
    *pos = l->next;
    return 1;
}

DWORD GetPrivateProfileStringA(const char *section, const char *key, const char *def, char *out, DWORD size,
                               const char *file) {
    char *text;
    const char *pos;
    IniLine l;
    int in_section = 0;
    const char *found = NULL;
    size_t n;
    if (size == 0) {
        return 0;
    }
    text = read_all(file);
    pos = text ? text : "";
    while (ini_next(&pos, &l)) {
        if (l.kind == 's') {
            in_section = strcasecmp(l.name, section) == 0;
        } else if (l.kind == 'k' && in_section && strcasecmp(l.name, key) == 0) {
            found = l.value;
            break;
        }
    }
    if (found == NULL) {
        found = def ? def : "";
    }
    n = strlen(found);
    /* Windows drops one pair of surrounding quotes */
    if (found != def && n >= 2 && (found[0] == '"' || found[0] == '\'') && found[n - 1] == found[0]) {
        found++;
        n -= 2;
    }
    if (n >= size) {
        n = size - 1;
    }
    memcpy(out, found, n);
    out[n] = '\0';
    free(text);
    return (DWORD)n;
}

UINT GetPrivateProfileIntA(const char *section, const char *key, int def, const char *file) {
    char buf[64], *end;
    long v;
    if (GetPrivateProfileStringA(section, key, "", buf, sizeof(buf), file) == 0) {
        return (UINT)def;
    }
    v = strtol(buf, &end, 10);
    if (end == buf) {
        return 0; /* Windows: a value that isn't a number reads as 0 */
    }
    if (v > 0xFFFFFFFFL) {
        v = (long)strtoul(buf, NULL, 10);
    }
    return (UINT)v;
}

/* Rewrites the file with the key set (value != NULL), removed
 * (value == NULL) or the whole section removed (key == NULL). Written to
 * a temporary file and renamed, so a crash never leaves half a file. */
BOOL WritePrivateProfileStringA(const char *section, const char *key, const char *value, const char *file) {
    char *text = read_all(file);
    const char *pos = text ? text : "";
    char tmp[MAX_PATH + 16];
    FILE *f;
    IniLine l;
    int in_section = 0, section_seen = 0, done = 0, ok;
    if (section == NULL) {
        free(text);
        return FALSE;
    }
    snprintf(tmp, sizeof(tmp), "%s.tmp%ld", file, (long)getpid());
    f = fopen(tmp, "wb");
    if (f == NULL) {
        t_last_error = (DWORD)errno;
        free(text);
        return FALSE;
    }
    while (ini_next(&pos, &l)) {
        if (l.kind == 's') {
            if (in_section && !done && key != NULL && value != NULL) {
                fprintf(f, "%s=%s\n", key, value); /* key wasn't there: add at the end of its section */
                done = 1;
            }
            in_section = strcasecmp(l.name, section) == 0;
            if (in_section) section_seen = 1;
            if (in_section && key == NULL) continue; /* deleting the section */
        } else if (in_section) {
            if (key == NULL) continue;
            if (l.kind == 'k' && strcasecmp(l.name, key) == 0) {
                if (value != NULL && !done) {
                    fprintf(f, "%s=%s\n", key, value);
                }
                done = 1;
                continue;
            }
        }
        /* written back tidied, the way Windows/Wine rewrite the file */
        if (l.kind == 's') {
            fprintf(f, "[%s]\n", l.name);
        } else if (l.kind == 'k') {
            fprintf(f, "%s=%s\n", l.name, l.value);
        } else if (l.value[0] != '\0') {
            fprintf(f, "%s\n", l.value);
        }
    }
    if (!done && key != NULL && value != NULL) {
        if (!section_seen) {
            fprintf(f, "[%s]\n", section);
        }
        fprintf(f, "%s=%s\n", key, value);
    }
    ok = fflush(f) == 0;
    ok = (fclose(f) == 0) && ok;
    if (ok && rename(tmp, file) != 0) {
        t_last_error = (DWORD)errno;
        ok = 0;
    }
    if (!ok) {
        unlink(tmp);
    }
    free(text);
    return ok;
}
