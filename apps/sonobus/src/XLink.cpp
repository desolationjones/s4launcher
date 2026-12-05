#include "XLink.h"

#include <X11/Xlib.h>
#include <X11/extensions/XTest.h>

namespace xlink {
namespace {
Display* gDpy = nullptr;
bool gLost = false;
}  // namespace

bool open(const char* display) {
    if (gDpy) return true;
    gDpy = XOpenDisplay(display);
    if (!gDpy) return false;
    int ev, err, maj, min;
    if (!XTestQueryExtension(gDpy, &ev, &err, &maj, &min)) {
        XCloseDisplay(gDpy);
        gDpy = nullptr;
        return false;
    }
    gLost = false;
    XSetIOErrorHandler([](Display*) -> int { return 0; });
    XSetIOErrorExitHandler(gDpy, [](Display*, void*) { gLost = true; }, nullptr);  // instead of exit()
    XSetErrorHandler([](Display*, XErrorEvent*) -> int { return 0; });           // e.g. a window that just closed
    return true;
}

void close() {
    if (gDpy && !gLost) XCloseDisplay(gDpy);  // a lost connection is left alone (Xlib can't close it cleanly)
    gDpy = nullptr;
    gLost = false;
}

bool connected() { return gDpy && !gLost; }
bool lost() { return gLost; }

void motion(int x, int y) {
    if (!connected()) return;
    XTestFakeMotionEvent(gDpy, -1, x, y, CurrentTime);
    XFlush(gDpy);
}
void button(int b, bool down) {
    if (!connected()) return;
    XTestFakeButtonEvent(gDpy, unsigned(b), down, CurrentTime);
    XFlush(gDpy);
}
void key(int linuxCode, bool down) {  // Xvfb's default keymap is evdev: X keycode = Linux key code + 8
    if (!connected()) return;
    XTestFakeKeyEvent(gDpy, unsigned(linuxCode + 8), down, CurrentTime);
    XFlush(gDpy);
}

void fitMainWindow(int w, int h) {
    if (!connected()) return;
    Window root = DefaultRootWindow(gDpy), r, parent, *kids = nullptr;
    unsigned n = 0;
    if (!XQueryTree(gDpy, root, &r, &parent, &kids, &n)) return;
    Window best = 0;
    int bestArea = 0;
    XWindowAttributes ba{};
    for (unsigned i = 0; i < n; ++i) {
        XWindowAttributes a;
        if (!XGetWindowAttributes(gDpy, kids[i], &a) || a.map_state != IsViewable || a.override_redirect) continue;
        if (a.width * a.height > bestArea) bestArea = a.width * a.height, best = kids[i], ba = a;
    }
    if (kids) XFree(kids);
    if (best && (ba.x != 0 || ba.y != 0 || ba.width != w || ba.height != h)) {
        XMoveResizeWindow(gDpy, best, 0, 0, unsigned(w), unsigned(h));
        XFlush(gDpy);
    }
}

void drain() {
    if (!connected()) return;
    while (XPending(gDpy)) {
        XEvent ev;
        XNextEvent(gDpy, &ev);
    }
}

}  // namespace xlink
