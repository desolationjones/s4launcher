// Terminal: a root shell on the S-4's screen, typed on a USB keyboard.
// Turn SELECT to scroll back; hold CIRCLE for a second (or type `exit`) to quit.
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <pty.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "Ui.h"
#include "Vt.h"

using namespace s4;
using namespace s4::theme;

namespace {

volatile sig_atomic_t gTerm = 0;
void onTerm(int) { gTerm = 1; }

int64_t nowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

constexpr int kPx = 20;           // font size
constexpr int kBarH = 30;         // status bar
constexpr uint32_t kPalette[16] = {
    rgb(0, 0, 0),       rgb(205, 70, 60),  rgb(80, 190, 90),  rgb(215, 180, 70),
    rgb(80, 130, 230),  rgb(190, 90, 200), rgb(70, 180, 200), rgb(200, 200, 200),
    rgb(100, 100, 100), rgb(255, 110, 100), rgb(120, 230, 130), rgb(250, 220, 110),
    rgb(120, 170, 255), rgb(230, 130, 240), rgb(110, 220, 240), rgb(255, 255, 255),
};

std::string keyBytes(const KeyEvent& k, bool appCursor) {
    const char* ss3 = appCursor ? "\x1bO" : "\x1b[";
    switch (k.code) {
    case KEY_ENTER: case KEY_KPENTER: return "\r";
    case KEY_BACKSPACE: return "\x7f";
    case KEY_TAB: return "\t";
    case KEY_ESC: return "\x1b";
    case KEY_UP: return std::string(ss3) + "A";
    case KEY_DOWN: return std::string(ss3) + "B";
    case KEY_RIGHT: return std::string(ss3) + "C";
    case KEY_LEFT: return std::string(ss3) + "D";
    case KEY_HOME: return "\x1b[1~";
    case KEY_END: return "\x1b[4~";
    case KEY_INSERT: return "\x1b[2~";
    case KEY_DELETE: return "\x1b[3~";
    case KEY_PAGEUP: return "\x1b[5~";
    case KEY_PAGEDOWN: return "\x1b[6~";
    case KEY_F1: return "\x1bOP";
    case KEY_F2: return "\x1bOQ";
    case KEY_F3: return "\x1bOR";
    case KEY_F4: return "\x1bOS";
    case KEY_F5: return "\x1b[15~";
    case KEY_F6: return "\x1b[17~";
    case KEY_F7: return "\x1b[18~";
    case KEY_F8: return "\x1b[19~";
    case KEY_F9: return "\x1b[20~";
    case KEY_F10: return "\x1b[21~";
    default: break;
    }
    if (!k.ch) return "";
    char c = char(k.ch);
    if (k.ctrl) {
        if (c >= 'a' && c <= 'z') c = char(c - 'a' + 1);
        else if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 1);
        else if (c == '[' || c == '{') c = 0x1b;
        else if (c == '\\' || c == '|') c = 0x1c;
        else if (c == ']' || c == '}') c = 0x1d;
        else if (c == ' ' || c == '@' || c == '2') c = 0;
        else if (c == '/' || c == '_' || c == '-') c = 0x1f;
    }
    std::string s(1, c);
    return k.alt ? "\x1b" + s : s;
}

}  // namespace

int main() {
    signal(SIGTERM, onTerm);
    signal(SIGINT, onTerm);
    signal(SIGPIPE, SIG_IGN);
    Screen scr;
    std::string err;
    if (!scr.open(&err)) {
        fprintf(stderr, "terminal: %s\n", err.c_str());
        return 1;
    }
    Font& font = scr.font;
    const int cellW = std::max(font.glyph('M', kPx).advance, font.glyph('0', kPx).advance);
    const int cellH = kPx + 5;
    const int cols = Canvas::kW / cellW, rows = (Canvas::kH - kBarH) / cellH;
    const int gx = (Canvas::kW - cols * cellW) / 2, gy = kBarH;
    const int baseline = kPx - 3;
    Vt vt(cols, rows);

    winsize ws{};
    ws.ws_col = uint16_t(cols);
    ws.ws_row = uint16_t(rows);
    int master = -1;
    const pid_t child = forkpty(&master, nullptr, nullptr, &ws);
    if (child == 0) {
        setenv("TERM", "vt102", 1);
        setenv("HOME", "/root", 1);
        setenv("PATH", "/usr/sbin:/usr/bin:/sbin:/bin", 1);
        if (chdir("/root") != 0) (void)chdir("/");
        execl("/bin/sh", "-sh", static_cast<char*>(nullptr));  // login shell (reads /etc/profile)
        _exit(127);
    }
    if (child < 0) {
        scr.close();
        fprintf(stderr, "terminal: forkpty failed: %s\n", strerror(errno));
        return 1;
    }
    fcntl(master, F_SETFL, O_NONBLOCK);

    int back = 0;  // scrollback offset
    int64_t circleSince = 0;
    bool kbWas = false, alive = true;
    std::vector<KeyEvent> keys;
    int64_t lastDraw = 0;
    while (alive && !gTerm) {
        pollfd p{master, POLLIN, 0};
        if (poll(&p, 1, 8) > 0) {
            char buf[8192];
            for (;;) {
                const ssize_t n = read(master, buf, sizeof buf);
                if (n > 0) {
                    vt.feed(buf, size_t(n));
                    back = 0;
                } else {
                    if (n == 0 || (errno != EAGAIN && errno != EINTR)) alive = false;  // shell exited (EIO)
                    break;
                }
            }
            const std::string r = vt.takeResponse();
            if (!r.empty()) (void)write(master, r.data(), r.size());
        }
        InputEvent e;
        while (scr.panel.poll(e)) {
            if (e.is(InputEvent::Turn, Knob::Select)) {
                back = std::clamp(back - e.delta * 3, 0, vt.scrollbackSize());
                vt.dirty = true;
            } else if (e.is(InputEvent::ButtonDown, Button::Circle)) {
                circleSince = nowMs();
                vt.dirty = true;
            } else if (e.is(InputEvent::ButtonUp, Button::Circle)) {
                circleSince = 0;
                vt.dirty = true;
            }
        }
        if (circleSince && nowMs() - circleSince > 1000) break;
        keys.clear();
        scr.keyboard.poll(keys);
        for (const auto& k : keys) {
            const std::string b = keyBytes(k, vt.appCursorKeys());
            if (!b.empty()) (void)write(master, b.data(), b.size());
        }
        if (scr.keyboard.connected() != kbWas) {
            kbWas = !kbWas;
            vt.dirty = true;
        }
        if (vt.dirty && nowMs() - lastDraw >= 15) {
            vt.dirty = false;
            lastDraw = nowMs();
            Canvas& c = scr.canvas;
            c.clear(kBg);
            // status bar
            c.text(font, 4, 21, "Terminal", kSmallPx - 2, kDim);
            std::string st;
            uint32_t sc = kDim;
            if (circleSince) st = "release CIRCLE to stay";
            else if (!kbWas) st = "connect a USB keyboard", sc = kAmber;
            else if (back) st = "scrolled back " + std::to_string(back) + " lines (turn SELECT)";
            else st = "hold CIRCLE to quit";
            c.text(font, Canvas::kW - 4 - font.width(st, kSmallPx - 4), 21, st, kSmallPx - 4, sc);
            c.hline(0, kBarH - 4, Canvas::kW, kFaint);
            for (int y = 0; y < rows; ++y) {
                const auto& line = vt.line(y, back);
                for (int x = 0; x < cols && x < int(line.size()); ++x) {
                    const Cell& cell = line[size_t(x)];
                    uint8_t fg = cell.fg, bg = cell.bg;
                    if ((cell.attr & Vt::kBold) && fg < 8) fg = uint8_t(fg + 8);
                    bool inv = cell.attr & Vt::kReverse;
                    if (!back && vt.cursorVisible() && x == vt.cursorX() && y == vt.cursorY()) inv = !inv;
                    uint32_t f = kPalette[fg], b = kPalette[bg];
                    if (inv) std::swap(f, b);
                    const int px = gx + x * cellW, py = gy + y * cellH;
                    if (b != kBg) c.fill(px, py, cellW, cellH, b);
                    if (cell.ch != ' ') {
                        const auto& g = font.glyph(cell.ch, kPx);
                        const int off = (cellW - g.advance) / 2;  // centre narrow glyphs in the cell
                        std::string u;
                        uint32_t cp = cell.ch;
                        if (cp < 0x80) u = char(cp);
                        else if (cp < 0x800) u = {char(0xC0 | cp >> 6), char(0x80 | (cp & 0x3F))};
                        else if (cp < 0x10000) u = {char(0xE0 | cp >> 12), char(0x80 | ((cp >> 6) & 0x3F)), char(0x80 | (cp & 0x3F))};
                        else u = "?";
                        c.text(font, px + off, py + baseline + 2, u, kPx, f);
                    }
                    if (cell.attr & Vt::kUnderline) c.hline(px, py + cellH - 2, cellW, f);
                }
            }
            scr.footerLeds({"", "", "", "Quit"}, false);
            scr.present();
        }
    }
    kill(child, SIGHUP);
    kill(child, SIGTERM);
    for (int i = 0; i < 20 && waitpid(child, nullptr, WNOHANG) == 0; ++i) usleep(50000);
    kill(child, SIGKILL);
    waitpid(child, nullptr, 0);
    scr.close();
    return 0;
}
