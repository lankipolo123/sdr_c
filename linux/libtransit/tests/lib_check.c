/* TEST-ONLY: small driver for run_tests.sh.
 *   lib_check <lib> password <pw>   prints ValidateDllPassword's answer
 *   lib_check <lib> connect         prints AutoConnectSDR's answer, then waits
 *                                   for a line on stdin and prints what
 *                                   SendCommandToSDR("7E") and CheckConnection
 *                                   say after it (the cable-pull test) */
#define _DEFAULT_SOURCE
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>

typedef long (*status_fn)(char *, long);
typedef long (*send_fn)(char *, long);
typedef long (*pw_fn)(const char *);

int main(int argc, char **argv) {
    void *h;
    char buf[64], line[16], cmd[] = "7E";
    if (argc < 3 || (h = dlopen(argv[1], RTLD_NOW)) == NULL) {
        return 2;
    }
    if (strcmp(argv[2], "password") == 0 && argc == 4) {
        printf("%ld\n", ((pw_fn)dlsym(h, "ValidateDllPassword"))(argv[3]) & 0xFF);
        return 0;
    }
    ((status_fn)dlsym(h, "AutoConnectSDR"))(buf, sizeof(buf));
    printf("connect %s\n", buf);
    fflush(stdout);
    if (fgets(line, sizeof(line), stdin) != NULL) {
        printf("send %ld\n", ((send_fn)dlsym(h, "SendCommandToSDR"))(cmd, 2));
        ((status_fn)dlsym(h, "CheckConnection"))(buf, sizeof(buf));
        printf("check %s\n", buf);
    }
    ((status_fn)dlsym(h, "DisconnectSDR"))(buf, sizeof(buf));
    return 0;
}
