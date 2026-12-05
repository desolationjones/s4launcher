// MIDI Routing settings: Bluetooth, BLE MIDI (which device to connect to), and how BLE MIDI enters the S-4 app.
// The work is done by ble-midid (service S32midi-routing) and libs4midi.so (preloaded into the S-4 app);
// midi-routing-ctl holds the actions shared with Hotkeys.
#include <linux/input.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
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

std::string run(const std::string& cmd) {
    std::string out;
    if (FILE* p = popen((cmd + " 2>&1").c_str(), "r")) {
        char buf[256];
        while (fgets(buf, sizeof buf, p)) out += buf;
        pclose(p);
    }
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
    return out;
}

std::map<std::string, std::string> readKv(const std::string& path, char sep = '=') {
    std::map<std::string, std::string> m;
    std::ifstream f(path);
    std::string l;
    while (std::getline(f, l))
        if (auto eq = l.find(sep); eq != std::string::npos) m[l.substr(0, eq)] = l.substr(eq + 1);
    return m;
}

std::string dataDir() {
    const char* d = getenv("APP_DATA");
    return d && *d ? d : "/opt/launcher/data/midi-routing";
}

class App {
public:
    int run();

private:
    enum Row { HeadBt, Bluetooth, Ble, Target, HeadS4, Input, Count };
    Screen scr_;
    int sel_ = Bluetooth;
    bool dirty_ = true, quit_ = false, kbMod_ = false;
    std::map<std::string, std::string> status_, conf_;
    std::string btConfigured_ = "off", btRunning_ = "off", input_ = "din";
    std::vector<std::pair<std::string, std::string>> devices_;  // address, name
    std::string toast_;
    int64_t toastUntil_ = 0;

    void refresh() {
        status_ = readKv("/tmp/ble-midi.status");
        conf_ = readKv(dataDir() + "/ble.conf");
        devices_.clear();
        for (const auto& [a, n] : readKv("/tmp/ble-midi.devices", '|')) devices_.push_back({a, n});
        std::ifstream(dataDir() + "/s4-input") >> input_;
        if (input_.empty()) input_ = "din";
        dirty_ = true;
    }
    void refreshBt() {
        const std::string s = ::run("sh ./btmode.sh status");
        btConfigured_ = s.find("configured=on") != std::string::npos ? "on" : "off";
        btRunning_ = s.find("running=on") != std::string::npos ? "on" : "off";
    }
    void toast(const std::string& s) {
        toast_ = s;
        toastUntil_ = nowMs() + 2500;
        dirty_ = true;
    }
    std::string targetLabel() const {
        const std::string t = conf_.count("target") ? conf_.at("target") : "auto";
        if (t == "auto") return "first BLE MIDI device found";
        for (const auto& [a, n] : devices_)
            if (a == t) return n.empty() ? a : n;
        return t;
    }
    void cycleTarget() {  // auto -> each device seen -> auto
        std::vector<std::string> opts = {"auto"};
        for (const auto& [a, n] : devices_) opts.push_back(a);
        const std::string t = conf_.count("target") ? conf_["target"] : "auto";
        auto it = std::find(opts.begin(), opts.end(), t);
        const std::string next = it == opts.end() || it + 1 == opts.end() ? opts[0] : *(it + 1);
        std::string conf;
        for (const auto& [k, v] : conf_)
            if (k != "target") conf += k + "=" + v + "\n";
        conf += "target=" + next + "\n";
        if (FILE* f = fopen((dataDir() + "/ble.conf").c_str(), "w")) {
            fputs(conf.c_str(), f);
            fclose(f);
        }
        ::run("[ -f /var/run/ble-midid.pid ] && kill -HUP $(cat /var/run/ble-midid.pid); sh ./midi-routing-ctl reconnect >/dev/null; true");
        refresh();
    }
    std::string value(int r) const {
        switch (r) {
        case Bluetooth: return btConfigured_ == btRunning_ ? btRunning_ : btConfigured_ + " after restart";
        case Ble: return conf_.count("enabled") && conf_.at("enabled") == "0" ? "off" : "on";
        case Target: return targetLabel();
        case Input: return input_ == "usb" ? "as USB MIDI" : input_ == "off" ? "off" : "as DIN MIDI";
        default: return "";
        }
    }
    void activate() {
        switch (sel_) {
        case Bluetooth: {
            // the restart question appears through the overlay, over this screen
            ::run(std::string("sh ./midi-routing-ctl bluetooth ") + (btConfigured_ == "on" ? "off" : "on"));
            refreshBt();
            break;
        }
        case Ble: ::run(std::string("sh ./midi-routing-ctl ble ") + (value(Ble) == "on" ? "off" : "on")); break;
        case Target: cycleTarget(); break;
        case Input: {
            const std::string next = input_ == "din" ? "usb" : input_ == "usb" ? "off" : "din";
            ::run("sh ./midi-routing-ctl input " + next);
            break;
        }
        default: break;
        }
        refresh();
    }
    Labels labels() const {
        if (scr_.panel.held(Button::Mod) || kbMod_) return {"Reconnect", "", "", ""};
        return {"Up", "Down", "Change", "Exit"};
    }
    void move(int d) {
        int s = sel_;
        do s += d;
        while (s > 0 && s < Count && (s == HeadBt || s == HeadS4));
        if (s > 0 && s < Count) sel_ = s;
        dirty_ = true;
    }
    void onInput(const InputEvent& e) {
        dirty_ = true;
        if (e.is(InputEvent::Turn, Knob::Select)) move(e.delta);
        else if (e.is(InputEvent::KnobDown, Knob::Select)) activate();
        else if (e.type == InputEvent::ButtonDown) {
            const Button b = Button(e.id);
            if (scr_.panel.held(Button::Mod) || kbMod_) {
                if (b == Button::Triangle) {
                    ::run("sh ./midi-routing-ctl reconnect");
                    toast("Reconnecting ...");
                }
            } else if (b == Button::Triangle) move(-1);
            else if (b == Button::Square) move(+1);
            else if (b == Button::Hexagon) activate();
            else if (b == Button::Circle) quit_ = true;
        }
    }
    void onKey(const KeyEvent& k) {
        auto press = [&](Button b) { onInput({InputEvent::ButtonDown, uint8_t(b), 0}); };
        if (k.code >= KEY_F1 && k.code <= KEY_F4) {
            kbMod_ = k.shift;
            press(Button(uint8_t(Button::Triangle) + (k.code - KEY_F1)));
            kbMod_ = false;
            return;
        }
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
        const std::string st = status_.count("state") ? status_["state"] : "";
        std::string right = btRunning_ != "on" ? "Bluetooth off" : st.empty() ? "BLE MIDI not running"
                          : st == "connected" ? "connected: " + status_["peer"] : "BLE MIDI " + st;
        uint32_t rc = st == "connected" ? kGreen : btRunning_ == "on" && !st.empty() ? kAmber : kDim;
        if (nowMs() < toastUntil_) right = toast_, rc = kFg;
        drawHeader(c, f, "MIDI Routing", right, rc);
        const char* titles[Count] = {"BLUETOOTH", "Bluetooth", "BLE MIDI", "Connect to", "S-4 APP", "BLE MIDI goes into the S-4 app"};
        constexpr int rowH = 50, y0 = kHeaderH;
        for (int i = 0; i < Count; ++i) {
            const int y = y0 + i * rowH;
            if (i == HeadBt || i == HeadS4) {
                c.text(f, 12, y + 34, titles[i], kSmallPx - 2, kDim);
                continue;
            }
            const bool on = i == sel_;
            if (on) c.fillRounded(0, y + 3, Canvas::kW, rowH - 6, 4, kHiBg);
            const uint32_t fg = on ? kHiFg : kFg;
            const std::string v = value(i);
            const int vw = std::min(f.width(v, kSmallPx + 2), 470);
            c.text(f, 16, y + 35, titles[i], kItemPx - 2, fg);
            c.text(f, Canvas::kW - 16 - vw, y + 34, f.fit(v, kSmallPx + 2, 470), kSmallPx + 2, on ? rgb(60, 60, 60) : kDim);
        }
        std::string desc;
        switch (sel_) {
        case Bluetooth: desc = "Off at the factory. Changing it needs a restart of the S-4."; break;
        case Ble: desc = st == "connected" ? "Connected to " + status_["peer"] + " (" + status_["address"] + "), " + status_["messages"] + " messages"
                       : "Looks for BLE MIDI devices (switch on the device's Bluetooth MIDI) and connects."; break;
        case Target: desc = std::to_string(devices_.size()) + " BLE MIDI device(s) seen. CHANGE cycles through them."; break;
        case Input: desc = "Set the S-4 track's MIDI channel to the device's. Takes effect at once; the S-4 app must have started after installing."; break;
        default: break;
        }
        c.text(f, 8, kFooterY - 16, f.fit(desc, kSmallPx - 2, Canvas::kW - 16), kSmallPx - 2, kDim);
        drawFooter(c, f, labels());
        scr_.footerLeds(labels(), scr_.panel.held(Button::Mod));
        scr_.present();
    }
};

int App::run() {
    std::string err;
    if (!scr_.open(&err)) {
        fprintf(stderr, "midi-routing: %s\n", err.c_str());
        return 1;
    }
    refreshBt();
    refresh();
    std::vector<KeyEvent> keys;
    int64_t last = 0;
    bool modWas = false;
    while (!quit_ && !gTerm) {
        InputEvent e;
        while (scr_.panel.poll(e)) onInput(e);
        keys.clear();
        scr_.keyboard.poll(keys);
        for (auto& k : keys) onKey(k);
        if (nowMs() - last > 1000) {
            last = nowMs();
            refresh();
            if (toastUntil_ && nowMs() > toastUntil_) toastUntil_ = 0;
        }
        if (scr_.panel.held(Button::Mod) != modWas) {
            modWas = !modWas;
            dirty_ = true;
        }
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
