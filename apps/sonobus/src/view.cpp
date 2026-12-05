// sonobus-view: SonoBus's own window on the S-4 screen. SonoBus draws into a virtual X server (Xvfb, started by
// sonobus-ctl) that keeps its screen in a file; this app copies that picture to the display and turns the panel, a
// USB mouse and a USB keyboard into pointer and key events for SonoBus (XTest).
//
//   P1 / P2 knobs     move the pointer left-right / up-down (turn faster for bigger steps)
//   HEXAGON, select press   left mouse button (hold HEXAGON and turn P1 / P2 to drag a slider)
//   SQUARE            right mouse button        select turn: scroll wheel
//   TRIANGLE          Esc (closes menus)        CIRCLE: Enter
//   MOD + TRIANGLE    stop SonoBus              MOD + CIRCLE: back to the Launcher (SonoBus keeps running)
//
// Leaving the app leaves SonoBus running in the background; it shows up in Audio Routing.
#include <dirent.h>
#include <fcntl.h>
#include <linux/input.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "Ui.h"
#include "XLink.h"

using namespace s4;
using namespace s4::theme;

namespace {

volatile sig_atomic_t gTerm = 0;
void onTerm(int) { gTerm = 1; }

int64_t nowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

constexpr const char* kDisplay = ":7";
constexpr const char* kFbFile = "/tmp/sonobus/Xvfb_screen0";

bool testBit(const unsigned long* bits, int n) {
    return bits[n / (8 * sizeof(long))] >> (n % (8 * sizeof(long))) & 1;
}

// The Xvfb screen file (XWD format, big-endian header): mapped read-only.
struct FrameFile {
    int fd = -1;
    void* map = nullptr;
    size_t len = 0;
    const uint8_t* px = nullptr;
    int w = 0, h = 0, stride = 0;
    bool open() {
        close();
        fd = ::open(kFbFile, O_RDONLY | O_CLOEXEC);
        if (fd < 0) return false;
        struct stat st{};
        if (fstat(fd, &st) != 0 || st.st_size < 100) return close(), false;
        len = size_t(st.st_size);
        map = mmap(nullptr, len, PROT_READ, MAP_SHARED, fd, 0);
        if (map == MAP_FAILED) return map = nullptr, close(), false;
        auto be = [&](int i) {
            const uint8_t* p = static_cast<const uint8_t*>(map) + i * 4;
            return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
        };
        const uint32_t headerSize = be(0), depth = be(3), bpp = be(11), ncolors = be(19);
        w = int(be(4)), h = int(be(5)), stride = int(be(12));
        const size_t off = headerSize + size_t(ncolors) * 12;
        if (bpp != 32 || depth < 24 || off + size_t(stride) * h > len) return close(), false;
        px = static_cast<const uint8_t*>(map) + off;
        return true;
    }
    void close() {
        if (map) munmap(map, len);
        if (fd >= 0) ::close(fd);
        map = nullptr, px = nullptr, fd = -1;
    }
};

// USB mice and keyboards, read directly (all their events go to SonoBus while this app is open).
struct Device {
    int fd;
    std::string path;
    bool mouse;
};

class App {
public:
    int run();

private:
    Screen scr_;
    FrameFile fb_;
    std::vector<uint32_t> last_;
    int px_ = Canvas::kW / 2, py_ = Canvas::kH / 2;
    bool pointerMoved_ = true, quit_ = false, dirty_ = true;
    int64_t lastTurn_[2] = {0, 0};
    std::vector<Device> devs_;
    int64_t lastScan_ = -100000, lastWin_ = 0, lastTry_ = -100000, startedAt_ = 0, helpUntil_ = 0;
    std::string state_ = "starting";  // starting | running | stopped | failed

    bool running() const { return run_ok("sh ./sonobus-ctl running"); }
    static bool run_ok(const std::string& c) { return system((c + " >/dev/null 2>&1").c_str()) == 0; }

    void connectX() {
        if (xlink::connected() || nowMs() - lastTry_ < 500) return;
        lastTry_ = nowMs();
        if (xlink::open(kDisplay)) warp();
    }
    void dropX() {
        xlink::close();
        fb_.close();
    }
    void fitWindows() {
        if (!xlink::connected() || nowMs() - lastWin_ < 700) return;
        lastWin_ = nowMs();
        xlink::fitMainWindow(fb_.w ? fb_.w : Canvas::kW, fb_.h ? fb_.h : Canvas::kH);
    }
    void warp() {
        xlink::motion(px_, py_);
        pointerMoved_ = true;
    }
    void moveBy(int dx, int dy) {
        px_ = std::clamp(px_ + dx, 0, Canvas::kW - 1);
        py_ = std::clamp(py_ + dy, 0, Canvas::kH - 1);
        warp();
    }
    void button(int b, bool down) { xlink::button(b, down); }
    void key(int linuxCode, bool down) { xlink::key(linuxCode, down); }
    void click(int b) { button(b, true), button(b, false); }
    void tap(int linuxCode) { key(linuxCode, true), key(linuxCode, false); }

    int step(int knob) {  // pointer acceleration: quick turns move further
        const int64_t t = nowMs(), dt = t - lastTurn_[knob];
        lastTurn_[knob] = t;
        return dt < 25 ? 24 : dt < 60 ? 10 : dt < 150 ? 4 : 2;
    }

    void onInput(const InputEvent& e) {
        const bool mod = scr_.panel.held(Button::Mod);
        if (e.type == InputEvent::ButtonDown && e.id == uint8_t(Button::Mod)) dirty_ = true;
        if (e.type == InputEvent::ButtonUp && e.id == uint8_t(Button::Mod)) dirty_ = true;
        if (state_ != "running") {  // the start screen
            if (e.type != InputEvent::ButtonDown && !e.is(InputEvent::KnobDown, Knob::Select)) return;
            if (e.is(InputEvent::ButtonDown, Button::Circle)) quit_ = true;
            else if (e.is(InputEvent::ButtonDown, Button::Hexagon) || e.is(InputEvent::KnobDown, Knob::Select)) start();
            return;
        }
        if (e.type == InputEvent::Turn) {
            if (e.id == uint8_t(Knob::P1)) moveBy(e.delta * step(0), 0);
            else if (e.id == uint8_t(Knob::P2)) moveBy(0, e.delta * step(1));
            else if (e.id == uint8_t(Knob::Select)) click(e.delta < 0 ? 4 : 5);
            return;
        }
        if (e.is(InputEvent::KnobDown, Knob::Select)) button(1, true);
        else if (e.is(InputEvent::KnobUp, Knob::Select)) button(1, false);
        if (e.type != InputEvent::ButtonDown && e.type != InputEvent::ButtonUp) return;
        const bool down = e.type == InputEvent::ButtonDown;
        const Button b = Button(e.id);
        if (mod && down) {
            if (b == Button::Circle) quit_ = true;
            else if (b == Button::Triangle) stop();
            else if (b == Button::Square) px_ = Canvas::kW / 2, py_ = Canvas::kH / 2, warp();
            return;
        }
        switch (b) {
        case Button::Hexagon: button(1, down); break;
        case Button::Square: button(3, down); break;
        case Button::Triangle: if (down) tap(KEY_ESC); break;
        case Button::Circle: if (down) tap(KEY_ENTER); break;
        default: break;
        }
    }

    void scanDevices() {
        if (nowMs() - lastScan_ < 2000) return;
        lastScan_ = nowMs();
        DIR* d = opendir("/dev/input");
        if (!d) return;
        while (dirent* de = readdir(d)) {
            if (strncmp(de->d_name, "event", 5) != 0) continue;
            const std::string path = std::string("/dev/input/") + de->d_name;
            if (std::any_of(devs_.begin(), devs_.end(), [&](const Device& v) { return v.path == path; })) continue;
            const int fd = ::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
            if (fd < 0) continue;
            unsigned long rel[1] = {0}, keys[KEY_MAX / (8 * sizeof(long)) + 1] = {0};
            ioctl(fd, EVIOCGBIT(EV_REL, sizeof rel), rel);
            ioctl(fd, EVIOCGBIT(EV_KEY, sizeof keys), keys);
            const bool mouse = testBit(rel, REL_X) && testBit(keys, BTN_LEFT);
            const bool keyboard = testBit(keys, KEY_A) && testBit(keys, KEY_Z);
            if (mouse || keyboard) devs_.push_back({fd, path, mouse});
            else ::close(fd);
        }
        closedir(d);
    }
    void readDevices() {
        for (size_t i = 0; i < devs_.size();) {
            input_event ev[32];
            const ssize_t n = read(devs_[i].fd, ev, sizeof ev);
            if (n < 0 && errno != EAGAIN) {  // unplugged
                ::close(devs_[i].fd);
                devs_.erase(devs_.begin() + long(i));
                continue;
            }
            for (ssize_t k = 0; k < n / ssize_t(sizeof(input_event)); ++k) {
                const input_event& e = ev[k];
                if (state_ != "running") {
                    if (e.type == EV_KEY && e.value == 1 && e.code == KEY_ESC) quit_ = true;
                    if (e.type == EV_KEY && e.value == 1 && (e.code == KEY_ENTER || e.code == BTN_LEFT)) start();
                    continue;
                }
                if (e.type == EV_REL && e.code == REL_X) moveBy(e.value, 0);
                else if (e.type == EV_REL && e.code == REL_Y) moveBy(0, e.value);
                else if (e.type == EV_REL && e.code == REL_WHEEL) click(e.value > 0 ? 4 : 5);
                else if (e.type == EV_KEY && e.value != 2) {
                    const bool down = e.value == 1;
                    if (e.code == BTN_LEFT) button(1, down);
                    else if (e.code == BTN_RIGHT) button(3, down);
                    else if (e.code == BTN_MIDDLE) button(2, down);
                    else if (e.code < BTN_MISC) key(e.code, down);
                }
            }
            ++i;
        }
    }

    void start() {
        state_ = "starting";
        startedAt_ = nowMs();
        dirty_ = true;
        draw();
        (void)system("sh ./sonobus-ctl start >/dev/null 2>&1");
    }
    void stop() {
        dropX();
        (void)system("sh ./sonobus-ctl stop >/dev/null 2>&1");
        state_ = "stopped";
        dirty_ = true;
    }

    // Copies the X screen to the canvas when it changed; draws the pointer.
    void frame() {
        if (!fb_.px && !fb_.open()) return;
        Canvas& c = scr_.canvas;
        uint32_t* dst = c.pixels();
        const int w = std::min(fb_.w, Canvas::kW), h = std::min(fb_.h, Canvas::kH);
        bool changed = pointerMoved_ || last_.empty();
        if (last_.size() != size_t(Canvas::kW) * Canvas::kH) last_.assign(size_t(Canvas::kW) * Canvas::kH, 0);
        for (int y = 0; y < h; ++y) {
            const uint32_t* src = reinterpret_cast<const uint32_t*>(fb_.px + size_t(y) * fb_.stride);
            uint32_t* prev = &last_[size_t(y) * Canvas::kW];
            if (memcmp(prev, src, size_t(w) * 4) != 0) {
                memcpy(prev, src, size_t(w) * 4);
                changed = true;
            }
        }
        if (!changed && !dirty_) return;
        pointerMoved_ = false;
        dirty_ = false;
        for (int y = 0; y < Canvas::kH; ++y) {
            uint32_t* row = dst + size_t(y) * Canvas::kW;
            if (y < h) {
                const uint32_t* s = &last_[size_t(y) * Canvas::kW];
                for (int x = 0; x < w; ++x) row[x] = s[x] & 0xffffff;
                std::fill(row + w, row + Canvas::kW, 0);
            } else {
                std::fill(row, row + Canvas::kW, 0);
            }
        }
        drawPointer(c);
        if (scr_.panel.held(Button::Mod) || nowMs() < helpUntil_) drawHelp(c);
        scr_.present();
    }
    void drawPointer(Canvas& c) {  // an arrow, white with a dark outline
        static const char* kArrow[] = {
            "X", "XX", "X.X", "X..X", "X...X", "X....X", "X.....X", "X......X", "X.......X", "X........X",
            "X.....XXXX", "X..X..X", "X.X X..X", "XX  X..X", "X    X..X", "     X..X", "      XX",
        };
        for (int y = 0; y < int(sizeof kArrow / sizeof *kArrow); ++y)
            for (int x = 0; kArrow[y][x]; ++x) {
                const char ch = kArrow[y][x];
                if (ch == 'X') c.put(px_ + x, py_ + y, rgb(0, 0, 0));
                else if (ch == '.') c.put(px_ + x, py_ + y, rgb(255, 255, 255));
            }
    }
    void drawHelp(Canvas& c) {
        Font& f = scr_.font;
        const bool mod = scr_.panel.held(Button::Mod);
        const Labels l = mod ? Labels{"Stop SonoBus", "Center pointer", "", "Exit"} : Labels{"Esc", "Right click", "Click", "Enter"};
        if (!mod) {
            c.fillRounded(Canvas::kW / 2 - 300, kFooterY - 60, 600, 46, 6, rgb(30, 30, 30));
            const std::string t = "P1 / P2 move the pointer, select turns scroll";
            c.text(f, Canvas::kW / 2 - f.width(t, kSmallPx) / 2, kFooterY - 29, t, kSmallPx, kFg);
        }
        drawFooter(c, f, l);
    }
    void drawStartScreen() {
        Canvas& c = scr_.canvas;
        Font& f = scr_.font;
        c.clear(kBg);
        const bool starting = state_ == "starting";
        drawHeader(c, f, "SonoBus", starting ? "starting ..." : state_ == "failed" ? "could not start" : "not running",
                   starting ? kAmber : state_ == "failed" ? kRed : kDim);
        std::vector<std::string> body = {
            "Wireless audio with other SonoBus users (sonobus.net), shown with its own controls.",
            "P1 / P2 move the pointer, HEXAGON clicks, SQUARE right-clicks, the select knob scrolls. A USB mouse "
            "and keyboard work too.",
            "SonoBus keeps running when you leave this app. Audio Routing chooses what it sends and where it plays.",
        };
        if (state_ == "failed") body.push_back("See /tmp/sonobus/sonobus.log.");
        int y = kHeaderH + 40;
        for (const auto& para : body) {
            for (const auto& line : wrap(f, para, kSmallPx + 2, Canvas::kW - 40)) {
                c.text(f, 20, y, line, kSmallPx + 2, kFg);
                y += 32;
            }
            y += 14;
        }
        const Labels l = starting ? Labels{"", "", "", "Exit"} : Labels{"", "", "Start", "Exit"};
        drawFooter(c, f, l);
        scr_.footerLeds(l, scr_.panel.held(Button::Mod));
        scr_.present();
    }

    void draw() {
        if (state_ == "running") frame();
        else drawStartScreen();
    }
};

int App::run() {
    std::string err;
    if (!scr_.open(&err)) {
        fprintf(stderr, "sonobus-view: %s\n", err.c_str());
        return 1;
    }
    if (running()) state_ = "running";
    else start();
    helpUntil_ = nowMs() + 4000;
    bool modWas = false;
    int64_t lastCheck = 0;
    while (!quit_ && !gTerm) {
        scanDevices();
        {
            InputEvent e;
            while (scr_.panel.poll(e)) onInput(e);
            readDevices();
            if (nowMs() - lastCheck > 500) {
                lastCheck = nowMs();
                const bool up = running();
                if (state_ == "running" && !up) dropX(), state_ = "stopped", dirty_ = true;
                if (state_ == "starting" && up) state_ = "running", dirty_ = true, helpUntil_ = nowMs() + 4000;
                if (state_ == "starting" && nowMs() - startedAt_ > 30000) state_ = "failed", dirty_ = true;
            }
            if (xlink::lost()) {  // the X server went away (SonoBus stopped)
                dropX();
                state_ = "stopped";
                dirty_ = true;
            }
            if (state_ == "running") {
                connectX();
                fitWindows();
                xlink::drain();
                if (nowMs() > helpUntil_ && helpUntil_) helpUntil_ = 0, dirty_ = true;
                frame();
                scr_.footerLeds({"x", "x", "x", "x"}, scr_.panel.held(Button::Mod));
            } else if (dirty_) {
                dirty_ = false;
                drawStartScreen();
            }
        }
        if (scr_.panel.held(Button::Mod) != modWas) modWas = !modWas, dirty_ = true;
        std::this_thread::sleep_for(std::chrono::milliseconds(state_ == "running" ? 16 : 30));
    }
    for (auto& d : devs_) ::close(d.fd);
    dropX();
    scr_.close();
    return 0;
}

}  // namespace

int main() {
    signal(SIGTERM, onTerm);
    signal(SIGINT, onTerm);
    signal(SIGPIPE, SIG_IGN);
    return App().run();
}
