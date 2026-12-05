// The X side of sonobus-view, kept apart from the S-4 UI headers (Xlib's macros clash with them): one connection to
// SonoBus's X server, pointer and key events through XTest, and fitting SonoBus's window to the screen.
#pragma once

namespace xlink {

bool open(const char* display);  // false: not there (yet), or no XTest
void close();
bool connected();                // open and not lost
bool lost();                     // the server went away: call close(), then open() again later
void motion(int x, int y);
void button(int b, bool down);   // 1 left, 2 middle, 3 right, 4 / 5 wheel
void key(int linuxCode, bool down);
void fitMainWindow(int w, int h);  // no window manager: the largest window fills the screen
void drain();                      // read pending X events (none are used)

}  // namespace xlink
