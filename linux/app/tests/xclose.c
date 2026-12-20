/* test helper: politely ask a window to close (WM_DELETE_WINDOW), like the X button */
#include <X11/Xlib.h>
#include <stdlib.h>
int main(int argc, char **argv) {
    Display *d = XOpenDisplay(NULL);
    XEvent e = {0};
    Window w = (Window)strtoul(argv[1], NULL, 0);
    (void)argc;
    e.xclient.type = ClientMessage;
    e.xclient.window = w;
    e.xclient.message_type = XInternAtom(d, "WM_PROTOCOLS", False);
    e.xclient.format = 32;
    e.xclient.data.l[0] = XInternAtom(d, "WM_DELETE_WINDOW", False);
    e.xclient.data.l[1] = CurrentTime;
    XSendEvent(d, w, False, NoEventMask, &e);
    XFlush(d);
    XCloseDisplay(d);
    return 0;
}
