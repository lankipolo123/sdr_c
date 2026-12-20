/* TEST-ONLY: drives a Transit library exactly like the apps do and prints
 * what it returns and what bytes it puts on the serial line, so the real
 * Windows Transit.dll and our Linux libtransit.so can be fed the same
 * commands and compared line for line (see run_compat.sh).
 *
 *   probe <library> <case> [<case> ...]      each case = one command string
 *
 * Windows (run the real DLL under Wine): the DLL's own kernel32 serial
 * imports (CreateFileA, WriteFile, ReadFile, ...) are redirected inside
 * this process to an in-memory fake rack on COM3 - the DLL code itself
 * runs unmodified, we just see every byte it writes. (Wine's COM ports
 * don't pass data through a pty pair reliably, so no real cable there.)
 * Linux: the library talks to a real pty pair; a thread here plays the
 * rack on the far end (RACK_PTY = the rack-side pty; point the library
 * at the app-side one with TRANSIT_PORTS). */
#ifndef _WIN32
#define _DEFAULT_SOURCE
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned char g_wrote[4096];
static size_t g_wrote_len;
static const unsigned char HELLO[7] = {0x7E, 0x7E, 0xBF, 0xFF, 0x00, 0x0A, 0x0D};

/* Bytes the library wrote since the last report, hellos left out. */
static void note_written(const unsigned char *p, size_t n) {
    if (n == sizeof(HELLO) && memcmp(p, HELLO, n) == 0) {
        return;
    }
    if (g_wrote_len + n < sizeof(g_wrote)) {
        memcpy(g_wrote + g_wrote_len, p, n);
        g_wrote_len += n;
    }
}

#ifdef _WIN32
#include <windows.h>

#define FAKE_PORT ((HANDLE)(ULONG_PTR)0x5EED)
static int g_reply_pending;
static int g_rack_present = 1;

static HANDLE WINAPI f_CreateFileA(LPCSTR name, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD c, DWORD f, HANDLE t) {
    if (strncmp(name, "\\\\.\\COM", 7) == 0) {
        /* The rack sits on COM3; every other COM port doesn't exist. */
        if (strcmp(name, "\\\\.\\COM3") == 0) return FAKE_PORT;
        SetLastError(ERROR_FILE_NOT_FOUND);
        return INVALID_HANDLE_VALUE;
    }
    return CreateFileA(name, a, s, sa, c, f, t);
}
static BOOL WINAPI f_GetCommState(HANDLE h, LPDCB d) { if (h == FAKE_PORT) { memset(d, 0, sizeof(*d)); d->DCBlength = sizeof(*d); return TRUE; } return GetCommState(h, d); }
static BOOL WINAPI f_SetCommState(HANDLE h, LPDCB d) {
    if (h == FAKE_PORT) {
        printf("port-settings baud=%lu bits=%d parity=%d stop=%d\n", (unsigned long)d->BaudRate, d->ByteSize, d->Parity, d->StopBits);
        return TRUE;
    }
    return SetCommState(h, d);
}
static BOOL WINAPI f_SetCommTimeouts(HANDLE h, LPCOMMTIMEOUTS t) { if (h == FAKE_PORT) return TRUE; return SetCommTimeouts(h, t); }
static BOOL WINAPI f_PurgeComm(HANDLE h, DWORD fl) { if (h == FAKE_PORT) return TRUE; return PurgeComm(h, fl); }
static BOOL WINAPI f_GetCommModemStatus(HANDLE h, LPDWORD st) { if (h == FAKE_PORT) { *st = 0; return TRUE; } return GetCommModemStatus(h, st); }
static BOOL WINAPI f_WriteFile(HANDLE h, LPCVOID b, DWORD n, LPDWORD w, LPOVERLAPPED o) {
    if (h == FAKE_PORT) {
        if (n == sizeof(HELLO) && memcmp(b, HELLO, n) == 0) g_reply_pending = g_rack_present;
        note_written((const unsigned char *)b, n);
        if (w) *w = n;
        return TRUE;
    }
    return WriteFile(h, b, n, w, o);
}
static BOOL WINAPI f_ReadFile(HANDLE h, LPVOID b, DWORD n, LPDWORD r, LPOVERLAPPED o) {
    if (h == FAKE_PORT) {
        DWORD k = 0;
        if (g_reply_pending && n >= 4) {
            k = n < sizeof(HELLO) ? n : (DWORD)sizeof(HELLO);
            memcpy(b, HELLO, k);
            g_reply_pending = 0;
        }
        if (r) *r = k;
        return TRUE;
    }
    return ReadFile(h, b, n, r, o);
}
static BOOL WINAPI f_CloseHandle(HANDLE h) { if (h == FAKE_PORT) return TRUE; return CloseHandle(h); }
static void WINAPI f_Sleep(DWORD ms) { (void)ms; }

static void hook(HMODULE mod, const char *func, void *repl) {
    BYTE *base = (BYTE *)mod;
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    IMAGE_DATA_DIRECTORY dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    IMAGE_IMPORT_DESCRIPTOR *imp = (IMAGE_IMPORT_DESCRIPTOR *)(base + dir.VirtualAddress);
    for (; imp->Name; imp++) {
        IMAGE_THUNK_DATA *orig, *thunk;
        if (lstrcmpiA((const char *)(base + imp->Name), "KERNEL32.dll") != 0) continue;
        orig = (IMAGE_THUNK_DATA *)(base + imp->OriginalFirstThunk);
        thunk = (IMAGE_THUNK_DATA *)(base + imp->FirstThunk);
        for (; orig->u1.AddressOfData; orig++, thunk++) {
            IMAGE_IMPORT_BY_NAME *ibn;
            DWORD old;
            if (IMAGE_SNAP_BY_ORDINAL(orig->u1.Ordinal)) continue;
            ibn = (IMAGE_IMPORT_BY_NAME *)(base + orig->u1.AddressOfData);
            if (strcmp((const char *)ibn->Name, func) != 0) continue;
            VirtualProtect(&thunk->u1.Function, sizeof(void *), PAGE_READWRITE, &old);
            thunk->u1.Function = (ULONG_PTR)repl;
            VirtualProtect(&thunk->u1.Function, sizeof(void *), old, &old);
        }
    }
}
static void *load(const char *path) {
    HMODULE h = LoadLibraryA(path);
    if (!h) return NULL;
    hook(h, "CreateFileA", (void *)f_CreateFileA);
    hook(h, "GetCommState", (void *)f_GetCommState);
    hook(h, "SetCommState", (void *)f_SetCommState);
    hook(h, "SetCommTimeouts", (void *)f_SetCommTimeouts);
    hook(h, "PurgeComm", (void *)f_PurgeComm);
    hook(h, "GetCommModemStatus", (void *)f_GetCommModemStatus);
    hook(h, "WriteFile", (void *)f_WriteFile);
    hook(h, "ReadFile", (void *)f_ReadFile);
    hook(h, "CloseHandle", (void *)f_CloseHandle);
    hook(h, "Sleep", (void *)f_Sleep);
    return (void *)h;
}
#define GETSYM(h, n) (void *)GetProcAddress((HMODULE)(h), n)
static void settle(void) {}
static void set_rack_present(int on) { g_rack_present = on; }

#else /* Linux: real pty pair, a thread here plays the rack */
#include <dlfcn.h>
#include <fcntl.h>
#include <pthread.h>
#include <termios.h>
#include <unistd.h>

static int g_rack_fd = -1;
static volatile int g_rack_present = 1;
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static unsigned char pend[16]; /* bytes that might still turn into a hello */
static size_t plen;

static void *rack_thread(void *arg) {
    unsigned char buf[256];
    (void)arg;
    for (;;) {
        ssize_t n = read(g_rack_fd, buf, sizeof(buf));
        ssize_t i;
        if (n <= 0) { usleep(1000); continue; }
        pthread_mutex_lock(&g_mu);
        for (i = 0; i < n; i++) {
            pend[plen++] = buf[i];
            if (memcmp(pend, HELLO, plen) == 0) {
                if (plen == sizeof(HELLO)) {
                    if (g_rack_present) { ssize_t w = write(g_rack_fd, HELLO, sizeof(HELLO)); (void)w; }
                    plen = 0;
                }
                continue;
            }
            note_written(pend, plen);
            plen = 0;
        }
        pthread_mutex_unlock(&g_mu);
    }
    return NULL;
}
static void *load(const char *path) {
    const char *dev = getenv("RACK_PTY");
    pthread_t t;
    struct termios tio;
    if (dev) {
        g_rack_fd = open(dev, O_RDWR | O_NOCTTY);
        tcgetattr(g_rack_fd, &tio);
        cfmakeraw(&tio);
        tcsetattr(g_rack_fd, TCSANOW, &tio);
        pthread_create(&t, NULL, rack_thread, NULL);
    }
    return dlopen(path, RTLD_NOW);
}
#define GETSYM(h, n) dlsym(h, n)
/* Let the rack thread catch up, then count anything it held back as
 * written (a lone 7E can't be the start of a hello any more). */
static void settle(void) {
    usleep(150000);
    pthread_mutex_lock(&g_mu);
    if (plen) {
        note_written(pend, plen);
        plen = 0;
    }
    pthread_mutex_unlock(&g_mu);
}
static void set_rack_present(int on) { g_rack_present = on; }
#endif

typedef long (*status_fn)(char *, long);
typedef long (*tokens_fn)(char *, char *, long);
typedef long (*send_fn)(char *, long);
typedef long (*pw_fn)(const char *);

static void print_written(void) {
    size_t i;
    if (g_wrote_len == 0) {
        printf("-");
    }
    for (i = 0; i < g_wrote_len; i++) {
        printf("%s%02X", i ? " " : "", g_wrote[i]);
    }
    g_wrote_len = 0;
}

int main(int argc, char **argv) {
    char buf[256], out[512], cmd[512];
    void *h;
    status_fn connect, check, disconnect;
    tokens_fn tokens;
    send_fn send;
    pw_fn pw;
    int i;

    if (argc < 2) {
        fprintf(stderr, "usage: probe <library> <case> [<case> ...]\n");
        return 2;
    }
    h = load(argv[1]);
    if (!h) {
        printf("load: FAILED\n");
        return 1;
    }
    connect = (status_fn)GETSYM(h, "AutoConnectSDR");
    check = (status_fn)GETSYM(h, "CheckConnection");
    disconnect = (status_fn)GETSYM(h, "DisconnectSDR");
    tokens = (tokens_fn)GETSYM(h, "CommandTokens");
    send = (send_fn)GETSYM(h, "SendCommandToSDR");
    pw = (pw_fn)GETSYM(h, "ValidateDllPassword");

    strcpy(cmd, "7E");
    printf("send-before-connect [7E] -> %ld wrote ", send(cmd, 2));
    settle();
    print_written();
    printf("\n");

    memset(buf, 0, sizeof(buf));
    connect(buf, (long)sizeof(buf));
    settle();
    printf("connect -> %s\n", buf);
    g_wrote_len = 0;

    for (i = 2; i < argc; i++) {
        long r;
        strncpy(cmd, argv[i], sizeof(cmd) - 1);
        cmd[sizeof(cmd) - 1] = '\0';
        memset(out, 0, sizeof(out));
        tokens(cmd, out, (long)sizeof(out));
        r = send(cmd, (long)strlen(cmd));
        settle();
        printf("case [%s] tokens [%s] send %ld wrote ", cmd, out, r);
        print_written();
        printf("\n");
    }

    memset(buf, 0, sizeof(buf));
    check(buf, (long)sizeof(buf));
    settle();
    printf("check (rack there) -> %s\n", buf);
    set_rack_present(0);
    memset(buf, 0, sizeof(buf));
    check(buf, (long)sizeof(buf));
    settle();
    printf("check (rack gone) -> %s\n", buf);
    strcpy(cmd, "7E");
    printf("send-after-drop [7E] -> %ld wrote ", send(cmd, 2));
    settle();
    print_written();
    printf("\n");
    if (pw) {
        printf("password(empty) -> %ld\n", pw("") & 0xFF);
        printf("password(wrong) -> %ld\n", pw("definitely-not-it") & 0xFF);
    }
    memset(buf, 0, sizeof(buf));
    disconnect(buf, (long)sizeof(buf));
    return 0;
}
