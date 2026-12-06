// Sample Server: shares the S-4's data partition (samples, projects) on the network over SMB. The work is done by
// sample-server-ctl (also used by Hotkeys, the boot service and the Launcher's mass-storage hook); this is its screen.
#include <linux/input.h>
#include <signal.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <map>
#include <mutex>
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

std::string run(const std::string& cmd, bool* ok = nullptr) {
    std::string out;
    int st = -1;
    if (FILE* p = popen((cmd + " 2>&1").c_str(), "r")) {
        char buf[256];
        while (fgets(buf, sizeof buf, p)) out += buf;
        st = pclose(p);
    }
    if (ok) *ok = st == 0;
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
    return out;
}

std::string quote(const std::string& s) {  // single-quoted for sh
    std::string q = "'";
    for (char c : s) q += c == '\'' ? std::string("'\\''") : std::string(1, c);
    return q + "'";
}

std::string dataDir() {
    const char* d = getenv("APP_DATA");
    return d && *d ? d : "/opt/launcher/data/sample-server";
}

class App {
public:
    int run();

private:
    enum Row { HeadShare, Sharing, Password, Pass, HeadConnect, Count };
    Screen scr_;
    TextEntry text_;
    bool editing_ = false;
    int sel_ = Sharing;
    bool dirty_ = true, quit_ = false, kbMod_ = false;
    bool running_ = false;
    std::map<std::string, std::string> conf_;
    std::vector<std::string> addr_;
    std::string toast_;
    int64_t toastUntil_ = 0;

    // Every sample-server-ctl call runs on a worker thread: if the system's network side is stuck, the screen still
    // draws and the buttons (Exit) still work. One job at a time; its results are picked up by poll().
    struct Snap {
        bool running = false;
        std::map<std::string, std::string> conf;
        std::vector<std::string> addr;
        std::string toast;
    };
    std::mutex m_;
    Snap snap_;
    std::atomic<bool> busy_{false}, ready_{false}, loaded_{false};
    int64_t jobStart_ = 0;
    bool stuck() const { return busy_ && nowMs() - jobStart_ > 8000; }

    void readConf() {  // a plain file read: safe on the UI thread
        conf_.clear();
        std::ifstream f(dataDir() + "/server.conf");
        std::string l;
        while (std::getline(f, l))
            if (auto eq = l.find('='); eq != std::string::npos) conf_[l.substr(0, eq)] = l.substr(eq + 1);
    }
    // run CMD (if any) then refresh the status, in the background; FAIL is shown if CMD fails
    bool job(const std::string& cmd = "", const std::string& fail = "") {
        if (busy_.exchange(true)) return false;
        jobStart_ = nowMs();
        std::thread([this, cmd, fail] {
            Snap s;
            bool ok = true;
            if (!cmd.empty()) ::run(cmd, &ok);
            if (!ok) s.toast = fail;
            bool on = false;
            ::run("sh ./sample-server-ctl running", &on);
            s.running = on;
            const std::string a = ::run("sh ./sample-server-ctl address");
            for (size_t p = 0; p < a.size();) {
                size_t e = a.find('\n', p);
                if (e == std::string::npos) e = a.size();
                if (e > p) s.addr.push_back(a.substr(p, e - p));
                p = e + 1;
            }
            std::lock_guard<std::mutex> g(m_);
            snap_ = std::move(s);
            ready_ = true;
            busy_ = false;
        }).detach();
        dirty_ = true;
        return true;
    }
    void refresh() { job(); }
    void poll() {
        if (!ready_.exchange(false)) return;
        std::lock_guard<std::mutex> g(m_);
        running_ = snap_.running;
        addr_ = snap_.addr;
        readConf();
        loaded_ = true;
        if (!snap_.toast.empty()) toast(snap_.toast);
        dirty_ = true;
    }
    bool passwordOn() const { return conf_.count("password") && conf_.at("password") == "on"; }
    std::string pass() const { return conf_.count("pass") ? conf_.at("pass") : ""; }
    void toast(const std::string& s) {
        toast_ = s;
        toastUntil_ = nowMs() + 2500;
        dirty_ = true;
    }
    std::string value(int r) const {
        switch (r) {
        case Sharing: return running_ ? "on" : "off";
        case Password: return passwordOn() ? "on" : "off (guest access)";
        case Pass: return pass();
        default: return "";
        }
    }
    void activate() {
        if (busy_ && sel_ != Pass) return toast("Busy, try again in a moment");
        switch (sel_) {
        case Sharing:
            job(std::string("sh ./sample-server-ctl ") + (running_ ? "stop" : "start"),
                "Could not start: see Options > Log in the Launcher");
            break;
        case Password: job(std::string("sh ./sample-server-ctl password ") + (passwordOn() ? "off" : "on")); break;
        case Pass:
            text_.begin("Password for user s4", pass(), 32);
            editing_ = true;
            break;
        default: break;
        }
    }
    void textDone(bool keep) {
        editing_ = false;
        if (keep && !text_.text().empty() && text_.text() != pass()) {
            if (job("sh ./sample-server-ctl password set " + quote(text_.text()))) toast("Password changed");
            else toast("Busy, try again in a moment");
        } else if (keep && text_.text().empty()) {
            toast("The password can't be empty");
        }
        refresh();
    }
    Labels labels() const {
        if (editing_) return text_.labels(scr_.panel.held(Button::Mod));
        if (scr_.panel.held(Button::Mod) || kbMod_) return {"New password", "", "", ""};
        return {"Up", "Down", sel_ == Pass ? "Edit" : "Change", "Exit"};
    }
    void move(int d) {
        int s = sel_ + d;
        if (s >= Sharing && s <= Pass) sel_ = s;
        dirty_ = true;
    }
    void onInput(const InputEvent& e) {
        dirty_ = true;
        if (editing_) {
            const auto r = text_.handle(e, scr_.panel.held(Button::Mod));
            if (r != TextEntry::None) textDone(r == TextEntry::Done);
            return;
        }
        if (e.is(InputEvent::Turn, Knob::Select)) move(e.delta);
        else if (e.is(InputEvent::KnobDown, Knob::Select)) activate();
        else if (e.type == InputEvent::ButtonDown) {
            const Button b = Button(e.id);
            if (scr_.panel.held(Button::Mod) || kbMod_) {
                if (b == Button::Triangle) {
                    if (job("sh ./sample-server-ctl password new")) toast("Making a new password");
                    else toast("Busy, try again in a moment");
                }
            } else if (b == Button::Triangle) move(-1);
            else if (b == Button::Square) move(+1);
            else if (b == Button::Hexagon) activate();
            else if (b == Button::Circle) quit_ = true;
        }
    }
    void onKey(const KeyEvent& k) {
        if (editing_) {
            const auto r = text_.handleKey(k);
            if (r != TextEntry::None) textDone(r == TextEntry::Done);
            dirty_ = true;
            return;
        }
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
        if (editing_) {
            text_.draw(c, f, scr_.panel.held(Button::Mod), "The user name is s4.");
            drawFooter(c, f, labels());
            scr_.footerLeds(labels(), scr_.panel.held(Button::Mod));
            scr_.present();
            return;
        }
        std::string right = !loaded_ ? "checking..." : !running_ ? "off" : addr_.empty() ? "on, no network" : "sharing at " + addr_[0];
        uint32_t rc = !loaded_ || !running_ ? kDim : addr_.empty() ? kAmber : kGreen;
        if (stuck()) right = "not responding", rc = kAmber;
        if (nowMs() < toastUntil_) right = toast_, rc = kFg;
        drawHeader(c, f, "Sample Server", right, rc);
        const char* titles[Count] = {"SHARING", "Sample Server", "Require a password", "Password", "CONNECT FROM A COMPUTER"};
        constexpr int rowH = 50, y0 = kHeaderH;
        for (int i = 0; i < Count; ++i) {
            const int y = y0 + i * rowH;
            if (i == HeadShare || i == HeadConnect) {
                c.text(f, 12, y + 34, titles[i], kSmallPx - 2, kDim);
                continue;
            }
            const bool on = i == sel_;
            if (on) c.fillRounded(0, y + 3, Canvas::kW, rowH - 6, 4, kHiBg);
            const uint32_t fg = on ? kHiFg : kFg;
            const std::string v = value(i);
            const int vw = std::min(f.width(v, kSmallPx + 2), 470);
            const bool dimValue = (i == Sharing && !running_) || (i == Password && !passwordOn()) || (i == Pass && !passwordOn());
            c.text(f, 16, y + 35, titles[i], kItemPx - 2, fg);
            c.text(f, Canvas::kW - 16 - vw, y + 34, f.fit(v, kSmallPx + 2, 470), kSmallPx + 2,
                   on ? rgb(60, 60, 60) : dimValue ? kDim : kFg);
        }
        // how to connect
        std::vector<std::string> how;
        if (stuck()) {
            how = {"The S-4's network isn't responding, so the server can't be checked or changed. Restart the S-4 if this stays."};
        } else if (!loaded_) {
            how = {"Checking the server and the network..."};
        } else if (!running_) {
            how = {"Turn on Sample Server, then connect from a computer on the same network."};
        } else if (addr_.empty()) {
            how = {"The S-4 has no network connection. Join a Wi-Fi network in Wireless Setup."};
        } else {
            how = {"Mac: Finder > Go > Connect to Server, then smb://" + addr_[0] + "/S-4 (or S-4 under Network).",
                   "Windows: type \\\\" + addr_[0] + "\\S-4 in File Explorer's address bar.",
                   passwordOn() ? "User name s4, password " + pass() + "." : "No password needed (sign in as guest if asked)."};
        }
        int y = y0 + Count * rowH + 26;
        for (const auto& line : how)
            for (const auto& w : wrap(f, line, kSmallPx, Canvas::kW - 32)) {
                c.text(f, 16, y, w, kSmallPx, kFg);
                y += 28;
            }
        std::string desc;
        switch (sel_) {
        case Sharing: desc = "Shares SAMPLES and PROJECTS on the network. Stays on after a restart."; break;
        case Password: desc = passwordOn() ? "Only someone with the password can open the files."
                                           : "Off: anyone on the same network can open, change and delete the files."; break;
        case Pass: desc = "Used when a password is required. MOD + TRIANGLE makes up a new one."; break;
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
        fprintf(stderr, "sample-server: %s\n", err.c_str());
        return 1;
    }
    readConf();
    refresh();
    std::vector<KeyEvent> keys;
    int64_t last = nowMs();
    bool modWas = false, wasStuck = false;
    while (!quit_ && !gTerm) {
        InputEvent e;
        while (scr_.panel.poll(e)) onInput(e);
        keys.clear();
        scr_.keyboard.poll(keys);
        for (auto& k : keys) onKey(k);
        poll();
        if (!editing_ && nowMs() - last > 2000) {
            last = nowMs();
            refresh();
        }
        if (toastUntil_ && nowMs() > toastUntil_) toastUntil_ = 0, dirty_ = true;
        if (stuck() != wasStuck) wasStuck = !wasStuck, dirty_ = true;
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
