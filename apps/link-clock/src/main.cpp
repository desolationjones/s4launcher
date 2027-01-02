// Link Clock: the screen. The work is done by link-clock (the Link service, GPL) and link-clock-ctl (also used by
// Hotkeys and the boot service); this screen only reads the service's status file and runs the ctl script.
#include <linux/input.h>
#include <signal.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <map>
#include <thread>

#include "Ui.h"

using namespace s4;
using namespace s4::theme;

namespace {

volatile sig_atomic_t gTerm = 0;
void onTerm(int) { gTerm = 1; }

int64_t nowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

std::map<std::string, std::string> readKv(const std::string& path) {
    std::map<std::string, std::string> kv;
    std::ifstream f(path);
    std::string l;
    while (std::getline(f, l))
        if (auto eq = l.find('='); eq != std::string::npos) kv[l.substr(0, eq)] = l.substr(eq + 1);
    return kv;
}

std::string dataDir() {
    const char* d = getenv("APP_DATA");
    return d && *d ? d : "/opt/launcher/data/link-clock";
}

bool serviceRunning() {
    std::ifstream f("/var/run/link-clock.pid");
    int pid = 0;
    return f >> pid && pid > 0 && kill(pid, 0) == 0;
}

std::string midiInput() {  // where MIDI Routing feeds the S-4 app: din or usb
    std::ifstream f("/opt/launcher/data/midi-routing/s4-input");
    std::string s;
    f >> s;
    return s == "usb" ? "USB" : "DIN";
}

bool otherLink() {  // LINK AUDIO BRIDGE, another app that syncs the S-4 to Link, with its tempo sync on
    return access("/opt/launcher/apps/link/app.sh", F_OK) == 0 && access("/opt/launcher/data/link/midi.enabled", F_OK) == 0;
}

class App {
public:
    int run();

private:
    enum Row { Head, Enabled, Follow, Count };
    Screen scr_;
    int sel_ = Enabled;
    bool dirty_ = true, quit_ = false;
    bool running_ = false;
    std::map<std::string, std::string> conf_, status_;
    std::string toast_;
    int64_t toastUntil_ = 0;
    std::atomic<bool> busy_{false}, done_{false};
    std::string jobFail_;

    void refresh() {
        conf_ = readKv(dataDir() + "/link.conf");
        status_ = readKv("/tmp/link-clock.status");
        const bool r = serviceRunning();
        if (r != running_) running_ = r, dirty_ = true;
        dirty_ = true;
    }
    bool on(const char* k) const { return conf_.count(k) && conf_.at(k) == "1"; }
    std::string st(const char* k) const { return status_.count(k) ? status_.at(k) : ""; }
    void toast(const std::string& s) {
        toast_ = s;
        toastUntil_ = nowMs() + 2500;
        dirty_ = true;
    }
    // link-clock-ctl runs on a worker thread (starting the service takes a second)
    void job(const std::string& args, const std::string& fail) {
        if (busy_.exchange(true)) return toast("Busy, try again in a moment");
        std::thread([this, args, fail] {
            const int st = system(("LINK_QUIET=1 sh ./link-clock-ctl " + args + " >/dev/null 2>&1").c_str());
            jobFail_ = st == 0 ? "" : fail;
            done_ = true;
            busy_ = false;
        }).detach();
        dirty_ = true;
    }
    void activate() {
        if (sel_ == Enabled) job(running_ ? "off" : "on", otherLink() ? "The Link app already syncs the S-4" : "Could not start: see /tmp/link-clock.log");
        else if (sel_ == Follow) job(std::string("follow ") + (on("follow") ? "off" : "on"), "Could not change it");
    }
    Labels labels() const { return {"Up", "Down", "Change", "Exit"}; }
    void move(int d) {
        const int s = sel_ + d;
        if (s >= Enabled && s < Count) sel_ = s;
        dirty_ = true;
    }
    void onInput(const InputEvent& e) {
        dirty_ = true;
        if (e.is(InputEvent::Turn, Knob::Select)) move(e.delta);
        else if (e.is(InputEvent::KnobDown, Knob::Select)) activate();
        else if (e.type == InputEvent::ButtonDown) {
            const Button b = Button(e.id);
            if (b == Button::Triangle) move(-1);
            else if (b == Button::Square) move(+1);
            else if (b == Button::Hexagon) activate();
            else if (b == Button::Circle) quit_ = true;
        }
    }
    void onKey(const KeyEvent& k) {
        auto press = [&](Button b) { onInput({InputEvent::ButtonDown, uint8_t(b), 0}); };
        if (k.code >= KEY_F1 && k.code <= KEY_F4) return press(Button(uint8_t(Button::Triangle) + (k.code - KEY_F1)));
        switch (k.code) {
        case KEY_UP: press(Button::Triangle); break;
        case KEY_DOWN: press(Button::Square); break;
        case KEY_ENTER: case KEY_KPENTER: press(Button::Hexagon); break;
        case KEY_ESC: press(Button::Circle); break;
        default: break;
        }
    }
    void draw() {
        Canvas& c = scr_.canvas;
        Font& f = scr_.font;
        c.clear(kBg);
        const bool hub = st("hub") != "0";
        const bool waiting = running_ && st("blocked") == "1" && !st("owner").empty();
        const std::string peers = st("peers").empty() ? "0" : st("peers");
        std::string right = busy_ ? "..." : !running_ ? "off" : waiting ? "waiting" : peers == "0" ? "on, no peers" : "on, " + peers + (peers == "1" ? " peer" : " peers");
        uint32_t rc = busy_ || !running_ ? kDim : waiting || peers == "0" || !hub ? kAmber : kGreen;
        if (nowMs() < toastUntil_) right = toast_, rc = kFg;
        drawHeader(c, f, "Link Clock", right, rc);
        const char* titles[Count] = {"ABLETON LINK", "Link Clock", "S-4 Start/Stop starts Link"};
        constexpr int rowH = 50, y0 = kHeaderH;
        for (int i = 0; i < Count; ++i) {
            const int y = y0 + i * rowH;
            if (i == Head) {
                c.text(f, 12, y + 34, titles[i], kSmallPx - 2, kDim);
                continue;
            }
            const bool sel = i == sel_;
            if (sel) c.fillRounded(0, y + 3, Canvas::kW, rowH - 6, 4, kHiBg);
            const bool v = i == Enabled ? running_ : on("follow");
            const std::string vs = v ? "on" : "off";
            const int vw = f.width(vs, kSmallPx + 2);
            c.text(f, 16, y + 35, titles[i], kItemPx - 2, sel ? kHiFg : kFg);
            c.text(f, Canvas::kW - 16 - vw, y + 34, vs, kSmallPx + 2, sel ? rgb(60, 60, 60) : v ? kFg : kDim);
        }
        std::vector<std::string> info;
        if (otherLink()) {
            info = {"The Link app already syncs the S-4 to Link, so Link Clock sends nothing.",
                    "To use Link Clock instead, turn off LINK Tempo Sync in the Link app."};
        } else if (!running_) {
            info = {"Turn on Link Clock to sync the S-4 with Link apps on the same Wi-Fi network.",
                    "It stays on after a restart until you turn it off here."};
        } else if (waiting) {
            info = {"The S-4's clock and Play button are in use by: " + st("owner") + ". Link Clock sends nothing until they are free, then goes on by itself."};
        } else {
            info.push_back("Tempo " + (st("tempo").empty() ? std::string("?") : st("tempo")) + " BPM, " +
                           (st("playing") == "1" ? "playing" : "stopped") + ".");
            if (!hub) info.push_back("The S-4 app can't receive the clock yet: open it from the Launcher again (it loads MIDI Routing's hub when it starts).");
            if (peers == "0") info.push_back("No Link peers found. Both devices must be on the same network. Some routers block the multicast Link uses, some only on 5 GHz: try 2.4 GHz only in Wireless Setup (MOD + SQUARE), or a phone hotspot.");
            info.push_back("On the S-4, set the clock source to MIDI " + midiInput() + " (the input MIDI Routing uses). Clock on the physical MIDI inputs is ignored while Link Clock is on.");
        }
        int y = y0 + Count * rowH + 26;
        for (const auto& line : info) {
            for (const auto& w : wrap(f, line, kSmallPx, Canvas::kW - 32)) {
                c.text(f, 16, y, w, kSmallPx, kFg);
                y += 28;
            }
            y += 6;
        }
        const char* desc = sel_ == Enabled ? "Follows the Link session's tempo; Start/Stop follow Link's start/stop sync."
                                           : "When the S-4 starts or stops, start/stop the Link session.";
        c.text(f, 8, kFooterY - 16, f.fit(desc, kSmallPx - 2, Canvas::kW - 16), kSmallPx - 2, kDim);
        drawFooter(c, f, labels());
        scr_.footerLeds(labels(), false);
        scr_.present();
    }
};

int App::run() {
    std::string err;
    if (!scr_.open(&err)) {
        fprintf(stderr, "link-clock-ui: %s\n", err.c_str());
        return 1;
    }
    refresh();
    std::vector<KeyEvent> keys;
    int64_t last = nowMs();
    while (!quit_ && !gTerm) {
        InputEvent e;
        while (scr_.panel.poll(e)) onInput(e);
        keys.clear();
        scr_.keyboard.poll(keys);
        for (auto& k : keys) onKey(k);
        if (done_.exchange(false)) {
            refresh();
            if (!jobFail_.empty()) toast(jobFail_);
        }
        if (nowMs() - last > 1000) {
            last = nowMs();
            refresh();
        }
        if (toastUntil_ && nowMs() > toastUntil_) toastUntil_ = 0, dirty_ = true;
        if (dirty_) {
            dirty_ = false;
            draw();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    scr_.close();
    return 0;
}

}  // namespace

int main() {
    signal(SIGTERM, onTerm);
    signal(SIGINT, onTerm);
    return App().run();
}
