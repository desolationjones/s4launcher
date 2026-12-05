// Audio Routing: choose which S-4 signals feed each USB audio channel (and where USB inputs go), and switch the
// USB audio click fix (xHCI host mode). The table is applied by audio-routing-service (see service.cpp).
#include <jack/jack.h>
#include <linux/input.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <functional>
#include <map>
#include <thread>

#include "Routing.h"
#include "Ui.h"

using namespace s4;
using namespace s4::theme;
using namespace routing;

namespace {

volatile sig_atomic_t gTerm = 0;
void onTerm(int) { gTerm = 1; }

int64_t nowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

std::string run(const std::string& cmd, bool* ok = nullptr) {
    std::string out;
    int st = -1;
    if (FILE* p = popen((cmd + " 2>&1").c_str(), "r")) {
        char buf[512];
        while (fgets(buf, sizeof buf, p)) out += buf;
        st = pclose(p);
    }
    if (ok) *ok = st != -1 && WIFEXITED(st) && WEXITSTATUS(st) == 0;
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
    return out;
}

std::map<std::string, std::string> readKv(const std::string& path) {
    std::map<std::string, std::string> m;
    std::ifstream f(path);
    std::string l;
    while (std::getline(f, l))
        if (auto eq = l.find('='); eq != std::string::npos) m[l.substr(0, eq)] = l.substr(eq + 1);
    return m;
}

class App {
public:
    int run();

private:
    struct Row {
        enum Kind { Header, Out, In, Fix, Pin, Bridge } kind;
        int ch;
        std::string title;
    };
    struct Dialog {
        bool open = false;
        std::string title;
        std::vector<std::string> body;
        Labels labels;
        std::function<void(int)> onButton;
        uint32_t color = kFg;
    };

    Screen scr_;
    Table table_;
    std::vector<Row> rows_;
    int sel_ = 1, top_ = 0;
    bool editing_ = false;
    std::vector<std::string> choices_;
    int choice_ = 0;
    Dialog dlg_;
    std::vector<std::string> outPorts_, inPorts_;  // JACK sources / destinations seen now
    std::map<std::string, std::string> status_;
    std::string usbConfigured_ = "dwc2", usbRunning_ = "dwc2", cards_ = "default";
    bool cardsPending_ = false;  // pinning changed but only takes effect after a restart
    std::string toast_;
    int64_t toastUntil_ = 0;
    bool dirty_ = true, quit_ = false;
    bool kbMod_ = false;  // Shift + F1-F4 on a USB keyboard acts as MOD

    void buildRows();
    void refreshPorts();
    void refreshUsbMode();
    void apply();
    std::string valueOf(const Row& r) const;
    void beginEdit();
    void endEdit(bool keep);
    void fixPrompt();
    void pinPrompt();
    void presetPrompt();
    void slotsPrompt();
    void onInput(const InputEvent& e);
    void onKey(const KeyEvent& k);
    Labels labels() const;
    void draw();
    void info(const std::string& t, std::vector<std::string> b, uint32_t c = kFg) {
        dlg_ = {true, t, std::move(b), {"", "", "", "OK"}, {}, c};
        dirty_ = true;
    }
    void toast(const std::string& s) {
        toast_ = s;
        toastUntil_ = nowMs() + 2500;
        dirty_ = true;
    }
};

void App::buildRows() {
    rows_.clear();
    rows_.push_back({Row::Header, 0, "TO THE COMPUTER (USB OUT)"});
    for (int ch = 1; ch <= kChannels; ++ch) rows_.push_back({Row::Out, ch, "USB out " + std::to_string(ch)});
    rows_.push_back({Row::Header, 0, "FROM THE COMPUTER (USB IN)"});
    for (int ch = 1; ch <= kChannels; ++ch) rows_.push_back({Row::In, ch, "USB in " + std::to_string(ch)});
    rows_.push_back({Row::Header, 0, "USB DEVICES"});
    rows_.push_back({Row::Bridge, 0, "Better interface audio"});
    rows_.push_back({Row::Pin, 0, "Keep S-4 sound cards first"});
    rows_.push_back({Row::Fix, 0, "USB audio click fix (xHCI host)"});
}

void App::refreshPorts() {
    outPorts_.clear();
    inPorts_.clear();
    jack_status_t st;
    jack_set_error_function([](const char*) {});
    jack_client_t* c = jack_client_open("audio-routing-ui", JackNoStartServer, &st);
    if (!c) return;
    auto list = [&](unsigned long flags, std::vector<std::string>& v) {
        if (const char** a = jack_get_ports(c, nullptr, JACK_DEFAULT_AUDIO_TYPE, flags)) {
            for (int i = 0; a[i]; ++i) v.push_back(a[i]);
            jack_free(a);
        }
    };
    list(JackPortIsOutput, outPorts_);
    list(JackPortIsInput, inPorts_);
    jack_client_close(c);
    // the USB ports themselves are what we route, not choices
    inPorts_.erase(std::remove_if(inPorts_.begin(), inPorts_.end(), [](auto& p) { return p.rfind("usb-out:", 0) == 0; }), inPorts_.end());
}

void App::refreshUsbMode() {
    const std::string s = ::run("sh ./usbmode.sh status");
    auto get = [&](const std::string& k) {
        const size_t p = s.find(k + "=");
        if (p == std::string::npos) return std::string();
        const size_t e = s.find(' ', p);
        return s.substr(p + k.size() + 1, e == std::string::npos ? std::string::npos : e - p - k.size() - 1);
    };
    usbConfigured_ = get("configured");
    usbRunning_ = get("running");
    cards_ = get("cards");
}

void App::apply() {
    if (!save(table_, confPath())) {
        info("Could not save", {confPath()}, kRed);
        return;
    }
    int pid = 0;
    if (FILE* f = fopen(kPidFile, "r")) {
        if (fscanf(f, "%d", &pid) != 1) pid = 0;
        fclose(f);
    }
    if (pid <= 0 || kill(pid, SIGHUP) != 0) ::run("/etc/init.d/S29zaudio-routing start");
    dirty_ = true;
}

std::string App::valueOf(const Row& r) const {
    if (r.kind == Row::Bridge) return table_.betterBridge ? "on" : "off";
    if (r.kind == Row::Pin) {
        const std::string v = cards_ == "pinned" ? "on" : "off";
        return cardsPending_ ? v + " after restart" : v;
    }
    if (r.kind == Row::Fix) {
        const bool on = usbConfigured_ == "xhci", now = usbRunning_ == "xhci";
        if (on == now) return on ? "on" : "off";
        return on ? "on after restart" : "off after restart";
    }
    const auto& m = r.kind == Row::Out ? table_.out : table_.in;
    auto it = m.find(r.ch);
    return it == m.end() ? "factory" : label(it->second);
}

void App::beginEdit() {
    const Row& r = rows_[size_t(sel_)];
    if (r.kind == Row::Fix) {
        fixPrompt();
        return;
    }
    if (r.kind == Row::Pin) {
        pinPrompt();
        return;
    }
    if (r.kind == Row::Bridge) {
        table_.betterBridge = !table_.betterBridge;
        apply();
        toast(table_.betterBridge ? "Interfaces: sinc resampling" : "Interfaces: factory bridge");
        return;
    }
    if (r.kind == Row::Header) return;
    refreshPorts();
    choices_ = {"factory", "-"};
    const auto& ports = r.kind == Row::Out ? outPorts_ : inPorts_;
    // S-4 mix outputs first, then everything else
    std::vector<std::string> a, b;
    for (const auto& p : ports) (p.rfind("mix:", 0) == 0 ? a : b).push_back(p);
    for (auto* v : {&a, &b}) choices_.insert(choices_.end(), v->begin(), v->end());
    const auto& m = r.kind == Row::Out ? table_.out : table_.in;
    auto it = m.find(r.ch);
    const std::string cur = it == m.end() ? "factory" : it->second;
    auto pos = std::find(choices_.begin(), choices_.end(), cur);
    if (pos == choices_.end()) pos = choices_.insert(choices_.end(), cur);  // saved port not present right now
    choice_ = int(pos - choices_.begin());
    editing_ = true;
    dirty_ = true;
}

void App::endEdit(bool keep) {
    editing_ = false;
    dirty_ = true;
    if (!keep) return;
    const Row& r = rows_[size_t(sel_)];
    auto& m = r.kind == Row::Out ? table_.out : table_.in;
    const std::string& c = choices_[size_t(choice_)];
    if (c == "factory") m.erase(r.ch);
    else m[r.ch] = c;
    apply();
}

void App::fixPrompt() {
    const bool on = usbConfigured_ == "xhci";
    Dialog d;
    d.open = true;
    if (!on) {
        d.title = "Turn on the USB audio click fix?";
        d.body = {"For an external USB audio interface plugged into the S-4: the USB-C port is driven by the xHCI "
                  "controller, which avoids the clicks of the default controller.",
                  "While on, the S-4 can't be a USB device for a computer: no USB audio, MIDI or network to a computer. "
                  "USB mass storage restarts the S-4 in device mode for that session.",
                  "Takes effect after a restart."};
        d.labels = {"", "", "Turn on", "Cancel"};
        d.color = kAmber;
    } else {
        d.title = "Turn off the USB audio click fix?";
        d.body = {"The USB-C port goes back to the factory USB device mode after a restart."};
        d.labels = {"", "", "Turn off", "Cancel"};
    }
    d.onButton = [this, on](int b) {
        if (b != 2) return;
        bool ok = false;
        const std::string out = ::run(std::string("sh ./usbmode.sh set ") + (on ? "dwc2" : "xhci"), &ok);
        refreshUsbMode();
        if (!ok) {
            info("Could not change the USB mode", {out}, kRed);
            return;
        }
        Dialog r;
        r.open = true;
        r.title = "Restart the S-4 now?";
        r.body = {std::string("The USB port switches to ") + (on ? "device mode" : "host mode (xHCI)") + " after a restart."};
        r.labels = {"", "", "Restart", "Later"};
        r.onButton = [](int bb) {
            if (bb == 2) ::run("sync; reboot");
        };
        dlg_ = r;
    };
    dlg_ = d;
    dirty_ = true;
}

void App::pinPrompt() {
    const bool on = cards_ == "pinned";
    if (on && usbConfigured_ == "xhci") {
        info("Needed by the click fix", {"The USB audio click fix needs this on. Turn the fix off first."}, kAmber);
        return;
    }
    Dialog d;
    d.open = true;
    d.title = on ? "Stop keeping the S-4 sound cards first?" : "Keep the S-4 sound cards first?";
    d.body = on ? std::vector<std::string>{"USB audio interfaces get the first free sound card number again."}
                : std::vector<std::string>{
                      "A USB audio interface that is plugged in at power-on can take the sound card number of the "
                      "S-4's own audio, so JACK and the S-4 app don't start (or start without audio).",
                      "With this on, USB audio interfaces always come after the S-4's cards, so you can leave the "
                      "interface plugged in while the S-4 starts."};
    d.labels = {"", "", on ? "Turn off" : "Turn on", "Cancel"};
    d.onButton = [this, on](int b) {
        if (b != 2) return;
        bool ok = false;
        const std::string out = ::run(std::string("sh ./usbmode.sh cards ") + (on ? "unpin" : "pin"), &ok);
        refreshUsbMode();
        if (!ok) {
            info("Could not change the setting", {out}, kRed);
            return;
        }
        cardsPending_ = out.find("applied=restart") != std::string::npos;
        if (cardsPending_) info("Takes effect after a restart", {"A USB audio interface is in use right now."});
        else toast(on ? "Sound cards: default order" : "S-4 sound cards stay first");
    };
    dlg_ = d;
    dirty_ = true;
}

void App::slotsPrompt() {
    auto summary = [&](int n) { return "Slot " + std::to_string(n) + ": " + ::run("sh ./audio-routing-ctl show " + std::to_string(n)); };
    Dialog d;
    d.open = true;
    d.title = "Routing slots";
    d.body = {summary(1), summary(2), summary(3),
              "A slot keeps the routing table and the USB settings. Hotkeys can load them too."};
    d.labels = {"Save ...", "Load ...", "", "Cancel"};
    d.onButton = [this](int b) {
        if (b > 1) return;
        const bool saving = b == 0;
        Dialog p;
        p.open = true;
        p.title = saving ? "Save the current routing to ..." : "Load ...";
        p.labels = {"Slot 1", "Slot 2", "Slot 3", "Cancel"};
        p.onButton = [this, saving](int n) {
            if (n > 2) return;
            // load may ask about a restart through the overlay (it shows over this screen)
            const std::string out = ::run("sh ./audio-routing-ctl " + std::string(saving ? "save " : "load ") + std::to_string(n + 1));
            load(table_, confPath());
            refreshUsbMode();
            toast(out.empty() ? "Done" : out.substr(out.rfind('\n') == std::string::npos ? 0 : out.rfind('\n') + 1));
        };
        dlg_ = p;
        dirty_ = true;
    };
    dlg_ = d;
    dirty_ = true;
}

void App::presetPrompt() {
    const auto ps = presets();
    Dialog d;
    d.open = true;
    d.title = "Load a preset";
    for (const auto& p : ps) d.body.push_back(p.name + ": " + p.description);
    d.body.push_back("Presets only set USB outs; USB ins stay as they are.");
    d.labels = {ps[0].shortName, ps[1].shortName, ps[2].shortName, "Cancel"};
    d.onButton = [this, ps](int b) {
        if (b > 2) return;
        table_.out = ps[size_t(b)].table.out;
        apply();
        toast("Preset: " + ps[size_t(b)].name);
    };
    dlg_ = d;
    dirty_ = true;
}

Labels App::labels() const {
    if (dlg_.open) return dlg_.labels;
    if (editing_) return {"Previous", "Next", "Done", "Cancel"};
    if (scr_.panel.held(Button::Mod) || kbMod_) return {"Presets", "Reset row", "Reset all", "Slots"};
    const auto k = rows_[size_t(sel_)].kind;
    return {"Up", "Down", k == Row::Fix || k == Row::Pin || k == Row::Bridge ? "Change" : "Edit", "Exit"};
}

void App::onInput(const InputEvent& e) {
    dirty_ = true;
    const bool mod = scr_.panel.held(Button::Mod) || kbMod_;
    if (dlg_.open) {
        int b = -1;
        if (e.type == InputEvent::ButtonDown && e.id >= uint8_t(Button::Triangle) && e.id <= uint8_t(Button::Circle))
            b = e.id - uint8_t(Button::Triangle);
        else if (e.is(InputEvent::KnobDown, Knob::Select)) b = 2;
        if (b >= 0 && !dlg_.labels[size_t(b)].empty()) {
            auto cb = dlg_.onButton;
            dlg_.open = false;
            if (cb) cb(b);
        }
        return;
    }
    if (editing_) {
        const int n = int(choices_.size());
        if (e.is(InputEvent::Turn, Knob::Select)) choice_ = (choice_ + e.delta + n) % n;
        else if (e.is(InputEvent::ButtonDown, Button::Triangle)) choice_ = (choice_ - 1 + n) % n;
        else if (e.is(InputEvent::ButtonDown, Button::Square)) choice_ = (choice_ + 1) % n;
        else if (e.is(InputEvent::ButtonDown, Button::Hexagon) || e.is(InputEvent::KnobDown, Knob::Select)) endEdit(true);
        else if (e.is(InputEvent::ButtonDown, Button::Circle)) endEdit(false);
        return;
    }
    auto move = [&](int d) {
        int s = sel_;
        do s += d;
        while (s >= 0 && s < int(rows_.size()) && rows_[size_t(s)].kind == Row::Header);
        if (s >= 0 && s < int(rows_.size())) sel_ = s;
    };
    if (e.is(InputEvent::Turn, Knob::Select)) move(e.delta);
    else if (e.is(InputEvent::KnobDown, Knob::Select)) beginEdit();
    else if (e.type == InputEvent::ButtonDown) {
        const Button b = Button(e.id);
        const Row& r = rows_[size_t(sel_)];
        if (mod) {
            if (b == Button::Triangle) presetPrompt();
            else if (b == Button::Circle) slotsPrompt();
            else if (b == Button::Square && (r.kind == Row::Out || r.kind == Row::In)) {
                (r.kind == Row::Out ? table_.out : table_.in).erase(r.ch);
                apply();
            } else if (b == Button::Hexagon) {
                dlg_ = {true, "Reset all channels to factory?",
                        {"The service stops managing every USB channel. Connections change back the next time the "
                         "S-4 app starts (or the USB audio restarts)."},
                        {"", "", "Reset", "Cancel"},
                        [this](int bb) {
                            if (bb != 2) return;
                            table_ = Table{};
                            apply();
                            toast("All channels: factory");
                        },
                        kFg};
            }
        } else if (b == Button::Triangle) move(-1);
        else if (b == Button::Square) move(+1);
        else if (b == Button::Hexagon) beginEdit();
        else if (b == Button::Circle) quit_ = true;
    }
}

void App::onKey(const KeyEvent& k) {
    auto press = [&](Button b) { onInput({InputEvent::ButtonDown, uint8_t(b), 0}); };
    if (k.code >= KEY_F1 && k.code <= KEY_F4) {  // shape buttons; with Shift: MOD + shape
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

void App::draw() {
    Canvas& c = scr_.canvas;
    Font& f = scr_.font;
    c.clear(kBg);
    const std::string state = status_.count("state") ? status_["state"] : "";
    const bool running = state == "running";
    std::string right = state.empty() ? "service not running" : "service " + state;
    if (nowMs() < toastUntil_) right = toast_;
    drawHeader(c, f, "Audio Routing", right, nowMs() < toastUntil_ ? kFg : running ? kGreen : state.empty() ? kRed : kAmber);

    constexpr int rowH = 40, y0 = kHeaderH - 4, descY = kFooterY - 16;
    const int visible = (descY - 30 - y0) / rowH;
    if (sel_ < top_) top_ = sel_;
    if (sel_ >= top_ + visible) top_ = sel_ - visible + 1;
    if (top_ > 0 && sel_ - 1 == top_ - 1 && rows_[size_t(top_ - 1)].kind == Row::Header) --top_;
    for (int i = top_; i < int(rows_.size()) && i < top_ + visible; ++i) {
        const Row& r = rows_[size_t(i)];
        const int y = y0 + (i - top_) * rowH;
        if (r.kind == Row::Header) {
            c.text(f, 12, y + 30, r.title, kSmallPx - 2, kDim);
            continue;
        }
        const bool on = i == sel_;
        std::string v = valueOf(r);
        if (on && editing_) {
            const std::string& ch = choices_[size_t(choice_)];
            v = "<  " + (ch == "factory" ? ch : label(ch)) + "  >";
            c.rect(0, y + 2, Canvas::kW, rowH - 4, kFg, 2);
        } else if (on) {
            c.fillRounded(0, y + 2, Canvas::kW, rowH - 4, 4, kHiBg);
        }
        const uint32_t fg = on && !editing_ ? kHiFg : kFg;
        const bool factory = v == "factory" || v == "off";
        c.text(f, 16, y + 29, r.title, kItemPx - 4, fg);
        const int vw = f.width(v, kItemPx - 4);
        c.text(f, Canvas::kW - 16 - vw, y + 29, v, kItemPx - 4, factory && !(on && !editing_) ? kDim : fg);
    }
    // description line
    std::string desc;
    uint32_t dc = kDim;
    const Row& r = rows_[size_t(sel_)];
    if (editing_) {
        const std::string& ch = choices_[size_t(choice_)];
        desc = ch == "factory" ? "Leave this channel as the S-4 app connects it."
             : ch == "-"      ? "Keep this channel silent (no connections)."
                              : ch + ([&] {
                                    const auto& ports = r.kind == Row::Out ? outPorts_ : inPorts_;
                                    return std::find(ports.begin(), ports.end(), ch) == ports.end()
                                               ? "  (not present now: connected when it appears)" : "";
                                }());
    } else if (r.kind == Row::Bridge) {
        const std::string b = status_.count("bridge") ? status_["bridge"] : "";
        desc = !b.empty() ? b
             : table_.betterBridge ? "External USB interfaces get proper resampling and their real channel counts."
                                   : "Off: external interfaces use the factory bridge (crushed sound at rates other than 48 kHz).";
    } else if (r.kind == Row::Pin) {
        desc = cards_ == "pinned" ? "USB audio interfaces come after the S-4's own sound cards: safe to plug in before power-on."
                                  : "Off: plug USB audio interfaces in after the S-4 app has started.";
    } else if (r.kind == Row::Fix) {
        desc = usbRunning_ == "xhci" ? "The USB-C port is a USB host now (xHCI): plug a USB audio interface into the S-4."
                                     : "Off: the S-4 is a USB device (audio, MIDI, mass storage) for a computer.";
    } else {
        const auto& m = r.kind == Row::Out ? table_.out : table_.in;
        auto it = m.find(r.ch);
        if (it != m.end()) desc = (r.kind == Row::Out ? it->second + "  >  " + usbOut(r.ch) : usbIn(r.ch) + "  >  " + it->second);
        else desc = "factory: not managed";
        if (status_.count("missing") && status_["missing"] != "0") desc += "   (" + status_["missing"] + " port(s) waiting to appear)";
    }
    c.text(f, 8, descY, f.fit(desc, kSmallPx - 2, Canvas::kW - 16), kSmallPx - 2, dc);
    if (dlg_.open) drawDialog(c, f, dlg_.title, dlg_.body, dlg_.color);
    drawFooter(c, f, labels());
    scr_.footerLeds(labels(), scr_.panel.held(Button::Mod));
    scr_.present();
}

int App::run() {
    std::string err;
    if (!scr_.open(&err)) {
        fprintf(stderr, "audio-routing: %s\n", err.c_str());
        return 1;
    }
    load(table_, confPath());
    buildRows();
    refreshUsbMode();
    std::vector<KeyEvent> keys;
    int64_t lastStatus = 0;
    bool modWas = false;
    while (!quit_ && !gTerm) {
        InputEvent e;
        while (scr_.panel.poll(e)) onInput(e);
        keys.clear();
        scr_.keyboard.poll(keys);
        for (auto& k : keys) onKey(k);
        if (nowMs() - lastStatus > 1000) {
            lastStatus = nowMs();
            auto s = readKv(kStatusFile);
            int pid = 0;
            if (FILE* fp = fopen(kPidFile, "r")) {
                if (fscanf(fp, "%d", &pid) != 1) pid = 0;
                fclose(fp);
            }
            if (pid <= 0 || kill(pid, 0) != 0) s.clear();  // stale status file
            if (s != status_) {
                status_ = s;
                dirty_ = true;
            }
            if (toastUntil_ && nowMs() > toastUntil_) toastUntil_ = 0, dirty_ = true;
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
