/* TEST-ONLY stand-in for the vendor's Transit.dll - NEVER shipped.
 *
 * Lets the app be run and screenshotted under Wine with a "rack" that
 * answers, without real hardware. Same export names and shapes as the
 * real DLL (decoded from ECM's Transit.dll build 2026-12-01):
 *
 *   AutoConnectSDR(char *buf, long len)   -> "Connected" / "DisConnected"
 *   CheckConnection(char *buf, long len)  -> same
 *   DisconnectSDR(char *buf, long len)
 *   CommandTokens(char *in, char *out, long len) - 00/0->X#0, 01/1->X#A,
 *       02/2->X#B, 03/3->X#C, anything else "??" (space-separated words)
 *   SendCommandToSDR(char *cmd, long len) -> scripted return code
 *   ValidateDllPassword(const char *pw)   -> 1 if pw matches the scripted
 *       one (left out when built with -DFAKE_NO_PASSWORD_EXPORT, to test
 *       an older DLL build without that export)
 *
 * Behaviour is scripted by fake_transit.ini in the CURRENT directory
 * (re-read on every call, so a test can "unplug" the rack mid-run):
 *
 *   [fake]
 *   present=1        ; 0 = no rack (connect/check answer DisConnected)
 *   send_code=0      ; what SendCommandToSDR returns (e.g. -2)
 *   password=secret  ; what ValidateDllPassword accepts (empty = none)
 *
 * Every SendCommandToSDR token is appended to fake_transit_sent.log, one
 * per line, so a test can check exactly what the app sent.
 *
 * Build (x64, same as the app):
 *   x86_64-w64-mingw32-gcc -shared -O2 -o Transit.dll tests/fake_transit.c
 */
#include <windows.h>
#include <string.h>

#define EXPORT __declspec(dllexport)

static void ini_path(char *out, DWORD size) {
    DWORD n = GetCurrentDirectoryA(size, out);
    if (n == 0 || n + 20 >= size) {
        lstrcpynA(out, "fake_transit.ini", (int)size);
        return;
    }
    lstrcatA(out, "\\fake_transit.ini");
}

static int fake_int(const char *key, int def) {
    char path[MAX_PATH];
    ini_path(path, sizeof(path));
    return (int)GetPrivateProfileIntA("fake", key, def, path);
}

static void reply(char *buf, long len, const char *text) {
    if (buf != NULL && len > 0) {
        lstrcpynA(buf, text, (int)len);
    }
}

static void status_reply(char *buf, long len) {
    reply(buf, len, fake_int("present", 1) ? "Connected" : "DisConnected");
}

EXPORT long AutoConnectSDR(char *buf, long len) {
    status_reply(buf, len);
    return 0;
}

EXPORT long CheckConnection(char *buf, long len) {
    status_reply(buf, len);
    return 0;
}

EXPORT long DisconnectSDR(char *buf, long len) {
    reply(buf, len, "");
    return 0;
}

static const char *token_for(const char *word) {
    static const char *const map[][2] = {
        {"X#0", "00"}, {"X#A", "01"}, {"X#B", "02"}, {"X#C", "03"},
        {"00", "X#0"}, {"0", "X#0"}, {"01", "X#A"}, {"1", "X#A"},
        {"02", "X#B"}, {"2", "X#B"}, {"03", "X#C"}, {"3", "X#C"},
    };
    size_t i;
    for (i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
        if (lstrcmpiA(word, map[i][0]) == 0) {
            return map[i][1];
        }
    }
    return "??";
}

EXPORT long CommandTokens(char *in, char *out, long len) {
    char word[64];
    int wi = 0;
    const char *p;
    if (out == NULL || len <= 0) {
        return 0;
    }
    out[0] = '\0';
    if (in == NULL) {
        return 0;
    }
    for (p = in;; p++) {
        if (*p == ' ' || *p == '\0') {
            if (wi > 0) {
                word[wi] = '\0';
                if (out[0] != '\0' && lstrlenA(out) + 1 < len) {
                    lstrcatA(out, " ");
                }
                if (lstrlenA(out) + lstrlenA(token_for(word)) < len) {
                    lstrcatA(out, token_for(word));
                }
                wi = 0;
            }
            if (*p == '\0') {
                break;
            }
        } else if (wi < (int)sizeof(word) - 1) {
            word[wi++] = *p;
        }
    }
    return 0;
}

EXPORT long SendCommandToSDR(char *cmd, long len) {
    char path[MAX_PATH];
    HANDLE f;
    DWORD n = GetCurrentDirectoryA(sizeof(path), path);
    if (n > 0 && n + 24 < sizeof(path)) {
        DWORD written;
        lstrcatA(path, "\\fake_transit_sent.log");
        f = CreateFileA(path, FILE_APPEND_DATA, FILE_SHARE_READ, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (f != INVALID_HANDLE_VALUE) {
            if (cmd != NULL && len > 0) {
                WriteFile(f, cmd, (DWORD)len, &written, NULL);
            }
            WriteFile(f, "\r\n", 2, &written, NULL);
            CloseHandle(f);
        }
    }
    return fake_int("present", 1) ? fake_int("send_code", 0) : -1;
}

#ifndef FAKE_NO_PASSWORD_EXPORT
EXPORT int ValidateDllPassword(const char *pw) {
    char path[MAX_PATH];
    char expected[128];
    if (pw == NULL) {
        return 0;
    }
    ini_path(path, sizeof(path));
    GetPrivateProfileStringA("fake", "password", "", expected, sizeof(expected), path);
    return expected[0] != '\0' && lstrcmpA(pw, expected) == 0;
}
#endif

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved) {
    (void)inst;
    (void)reason;
    (void)reserved;
    return TRUE;
}
