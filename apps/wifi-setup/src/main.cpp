// Wireless Setup: join a Wi-Fi network with the on-screen keyboard or a USB keyboard.
// Networks are saved in /persistent/wpa_supplicant.conf through wifi.sh (next to this binary).
#include <linux/input.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <mutex>
#include <sstream>
#include <thread>

#include "Ui.h"

using namespace s4;
using namespace s4::theme;

namespace {

volatile sig_atomic_t gTerm = 0;
void onTerm(int) { gTerm = 1; }

std::string quote(const std::string& s) {
    std::string o = "'";
    for (char c : s) o += c == '\'' ? std::string("'\\''") : std::string(1, c);
    return o + "'";
}

// runs "sh wifi.sh ARGS", returns stdout; *ok = exit status 0
std::string wifi(const std::string& args, bool* ok = nullptr, const std::string& pass = "") {
    std::string cmd = "sh ./wifi.sh " + args + " 2>&1";
    if (!pass.empty()) setenv("WIFI_PASS", pass.c_str(), 1);
    else unsetenv("WIFI_PASS");
    std::string out;
    int st = -1;
    if (FILE* p = popen(cmd.c_str(), "r")) {
        char buf[512];
        while (fgets(buf, sizeof buf, p)) out += buf;
        st = pclose(p);
    }
    unsetenv("WIFI_PASS");
    if (ok) *ok = st != -1 && WIFEXITED(st) && WEXITSTATUS(st) == 0;
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
    return out;
}

std::vector<std::string> split(const std::string& s, char d) {
    std::vector<std::string> v;
    std::string x;
    std::istringstream in(s);
    while (std::getline(in, x, d)) v.push_back(x);
    return v;
}

int64_t nowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

struct Net {
    std::string ssid;
    int signal = 0;  // dBm, 0 = not visible
    bool secure = true, saved = false;
    bool band24 = false;  // saved as 2.4 GHz only
};

struct ScanResult {
    std::string scan, saved, status, bands;
};
ScanResult doScan() { return {wifi("scan"), wifi("saved"), wifi("status"), wifi("bands")}; }  // worker thread

class WifiApp {
public:
    int run();

private:
    enum class View { List, Text, Busy, Connecting, Message };
    enum class Entry { Password, HiddenSsid, HiddenPassword };
    Screen scr_;
    View view_ = View::List;
    std::vector<Net> nets_;
    int sel_ = 0, top_ = 0;
    std::string status_, statusSsid_, statusIp_;
    TextEntry text_;
    Entry entry_ = Entry::Password;
    std::string pendingSsid_;
    bool pendingHidden_ = false;
    int64_t connectDeadline_ = 0, nextPoll_ = 0;
    std::string msgTitle_;
    std::vector<std::string> msgBody_;
    uint32_t msgColor_ = kFg;
    bool dirty_ = true, quit_ = false;

    // Every wifi.sh call runs on a worker thread (one at a time): if wpa_supplicant or the kernel's network side is
    // stuck, the screen still draws and CIRCLE cancels the wait. A job's work returns what to do with its result,
    // which poll() runs on the UI thread unless the wait was cancelled.
    using Apply = std::function<void()>;
    std::mutex m_;
    Apply apply_;
    uint64_t gen_ = 0, applyGen_ = 0;
    std::atomic<bool> ready_{false};
    bool busy_ = false, pendingScan_ = false;
    int64_t busySince_ = 0;
    std::string busyMsg_;
    bool stuck() const { return busy_ && nowMs() - busySince_ > 10000; }
    bool job(const std::string& msg, std::function<Apply()> work, bool quiet = false);
    void poll();
    void cancel();
    void applyScan(const ScanResult& r);
    void applyStatus(const std::string& st);

    void refreshStatus();
    void scan();
    void connect(const std::string& ssid, const std::string& pass, bool hidden);
    void activate();
    void forget();
    void toggleBand();
    void message(const std::string& t, std::vector<std::string> b, uint32_t c = kFg) {
        msgTitle_ = t;
        msgBody_ = std::move(b);
        msgColor_ = c;
        view_ = View::Message;
        dirty_ = true;
    }
    int rowCount() const { return int(nets_.size()) + 1; }  // + "Hidden network"
    void onInput(const InputEvent& e);
    void onKey(const KeyEvent& k);
    void textDone(bool ok);
    Labels labels() const;
    void draw();
};

bool WifiApp::job(const std::string& msg, std::function<Apply()> work, bool quiet) {
    if (busy_) {  // the previous command hasn't come back (cancelled, or a quiet status check)
        if (!quiet)
            message("Wi-Fi is not responding", {"The last Wi-Fi command hasn't finished yet.",
                                                "Try again in a moment; restart the S-4 if this stays."}, kAmber);
        return false;
    }
    busy_ = true;
    busySince_ = nowMs();
    const uint64_t g = ++gen_;
    if (!msg.empty()) {
        busyMsg_ = msg;
        view_ = View::Busy;
    }
    std::thread([this, g, work] {
        Apply a = work();
        std::lock_guard<std::mutex> l(m_);
        apply_ = std::move(a);
        applyGen_ = g;
        ready_ = true;
    }).detach();
    dirty_ = true;
    return true;
}

void WifiApp::poll() {
    if (!ready_.exchange(false)) return;
    Apply a;
    uint64_t g;
    {
        std::lock_guard<std::mutex> l(m_);
        a = std::move(apply_);
        g = applyGen_;
    }
    busy_ = false;
    if (g == gen_ && a) a();  // a cancelled job's result is dropped
    dirty_ = true;
}

void WifiApp::cancel() {
    ++gen_;
    pendingScan_ = false;
    connectDeadline_ = 0;
    view_ = View::List;
    dirty_ = true;
}

void WifiApp::applyStatus(const std::string& st) {
    const auto f = split(st, '\t');
    status_ = f.size() > 0 ? f[0] : "";
    statusSsid_ = f.size() > 1 ? f[1] : "";
    statusIp_ = f.size() > 2 ? f[2] : "";
    dirty_ = true;
}

void WifiApp::refreshStatus() {  // while connecting: quietly, once a second
    job("", [this] {
        const std::string st = wifi("status");
        return Apply([this, st] {
            applyStatus(st);
            if (view_ == View::Connecting && status_ == "COMPLETED" && statusSsid_ == pendingSsid_ && !statusIp_.empty())
                message("Connected", {pendingSsid_, "IP address " + statusIp_, "ssh root@" + statusIp_}, kGreen);
        });
    }, true);
}

void WifiApp::scan() {
    if (busy_ && !stuck()) {  // a status check is still running: scan right after it
        pendingScan_ = true;
        busyMsg_ = "Scanning for networks ...";
        view_ = View::Busy;
        dirty_ = true;
        return;
    }
    job("Scanning for networks ...", [this] {
        const ScanResult r = doScan();
        return Apply([this, r] {
            view_ = View::List;
            applyScan(r);
        });
    });
}

void WifiApp::applyScan(const ScanResult& r) {
    const std::string keep = sel_ < int(nets_.size()) ? nets_[size_t(sel_)].ssid : "";
    nets_.clear();
    for (const auto& line : split(r.scan, '\n')) {
        const auto f = split(line, '\t');
        if (f.size() < 3 || f[2].empty() || f[2].find("\\x00") != std::string::npos) continue;
        Net n;
        n.signal = atoi(f[0].c_str());
        n.secure = f[1].find("WPA") != std::string::npos || f[1].find("WEP") != std::string::npos;
        n.ssid = f[2];
        nets_.push_back(n);
    }
    for (const auto& s : split(r.saved, '\n')) {
        if (s.empty()) continue;
        auto it = std::find_if(nets_.begin(), nets_.end(), [&](const Net& n) { return n.ssid == s; });
        if (it != nets_.end()) it->saved = true;
        else nets_.push_back({s, 0, true, true});
    }
    for (const auto& line : split(r.bands, '\n')) {
        const auto f = split(line, '\t');
        if (f.size() < 2 || f[0] != "2.4") continue;
        for (auto& n : nets_)
            if (n.saved && n.ssid == f[1]) n.band24 = true;
    }
    sel_ = 0;
    for (size_t i = 0; i < nets_.size(); ++i)
        if (nets_[i].ssid == keep) sel_ = int(i);
    applyStatus(r.status);
}

void WifiApp::connect(const std::string& ssid, const std::string& pass, bool hidden) {
    job("Saving " + ssid + " ...", [this, ssid, pass, hidden] {
        bool ok = false;
        const std::string r = wifi("add " + quote(ssid) + (hidden ? " hidden" : ""), &ok, pass);
        if (ok) wifi("apply");
        return Apply([this, ssid, ok, r] {
            if (!ok) return message("Could not save " + ssid, {r}, kRed);
            pendingSsid_ = ssid;
            connectDeadline_ = nowMs() + 30000;
            nextPoll_ = nowMs() + 1500;
            view_ = View::Connecting;
        });
    });
}

void WifiApp::activate() {
    if (sel_ == int(nets_.size())) {  // hidden network
        entry_ = Entry::HiddenSsid;
        text_.begin("Hidden network: name (SSID)", "", 32);
        view_ = View::Text;
        return;
    }
    const Net& n = nets_[size_t(sel_)];
    if (n.saved) {  // already saved: just (re)connect
        const std::string ssid = n.ssid;
        job("Connecting to " + ssid + " ...", [this, ssid] {
            wifi("apply");
            return Apply([this, ssid] {
                pendingSsid_ = ssid;
                connectDeadline_ = nowMs() + 30000;
                nextPoll_ = nowMs() + 1500;
                view_ = View::Connecting;
            });
        });
    } else if (!n.secure) {
        connect(n.ssid, "", false);
    } else {
        entry_ = Entry::Password;
        pendingSsid_ = n.ssid;
        text_.begin("Password for " + n.ssid, "", 63);
        view_ = View::Text;
    }
    dirty_ = true;
}

void WifiApp::forget() {
    if (sel_ >= int(nets_.size()) || !nets_[size_t(sel_)].saved) return;
    const std::string s = nets_[size_t(sel_)].ssid;
    job("Forgetting " + s + " ...", [this, s] {
        wifi("forget " + quote(s));
        wifi("apply");
        const ScanResult r = doScan();
        return Apply([this, s, r] {
            applyScan(r);
            message("Forgot " + s, {"The network was removed from the saved networks."});
        });
    });
}

// MOD + SQUARE on a saved network: 2.4 GHz only, or any band again (wifi.sh band). For routers whose 5 GHz radio
// misbehaves with the S-4; Wi-Fi reconnects on the allowed band.
void WifiApp::toggleBand() {
    if (sel_ >= int(nets_.size()) || !nets_[size_t(sel_)].saved) return;
    const std::string s = nets_[size_t(sel_)].ssid;
    const bool to24 = !nets_[size_t(sel_)].band24;
    job(std::string(to24 ? "Limiting " : "Allowing every band for ") + s + (to24 ? " to 2.4 GHz ..." : " ..."), [this, s, to24] {
        bool ok = false;
        const std::string out = wifi("band " + quote(s) + (to24 ? " 2.4" : " any"), &ok);
        if (ok) wifi("apply");
        const ScanResult r = doScan();
        return Apply([this, s, to24, ok, out, r] {
            applyScan(r);
            if (!ok) return message("Could not change " + s, {out}, kRed);
            if (to24) message(s + ": 2.4 GHz only", {"For routers whose 5 GHz radio doesn't work well with the S-4.",
                                                     "While this is set, the S-4 uses 2.4 GHz for every network.",
                                                     "MOD + SQUARE undoes it."});
            else message(s + ": any band", {"The S-4 may use this network's 2.4 GHz or 5 GHz radio."});
        });
    });
}

void WifiApp::textDone(bool ok) {
    if (!ok) {
        view_ = View::List;
        return;
    }
    const std::string t = text_.text();
    switch (entry_) {
    case Entry::Password:
        if (t.size() < 8) {
            message("Password too short", {"Wi-Fi passwords have 8 to 63 characters."}, kAmber);
            return;
        }
        connect(pendingSsid_, t, false);
        break;
    case Entry::HiddenSsid:
        if (t.empty()) {
            view_ = View::List;
            return;
        }
        pendingSsid_ = t;
        entry_ = Entry::HiddenPassword;
        text_.begin("Password for " + t + " (empty: open network)", "", 63);
        view_ = View::Text;
        break;
    case Entry::HiddenPassword:
        if (!t.empty() && t.size() < 8) {
            message("Password too short", {"Wi-Fi passwords have 8 to 63 characters."}, kAmber);
            return;
        }
        connect(pendingSsid_, t, true);
        break;
    }
}

Labels WifiApp::labels() const {
    const bool mod = scr_.panel.held(Button::Mod);
    switch (view_) {
    case View::List: {
        const bool saved = sel_ < int(nets_.size()) && nets_[size_t(sel_)].saved;
        const bool b24 = saved && nets_[size_t(sel_)].band24;
        if (mod) return {"Rescan", saved ? (b24 ? "Any band" : "2.4 GHz") : "", saved ? "Forget" : "", ""};
        return {"Up", "Down", "Connect", "Exit"};
    }
    case View::Text: return text_.labels(mod);
    case View::Busy: return {"", "", "", "Cancel"};
    case View::Connecting: return {"", "", "", "Back"};
    case View::Message: return {"", "", "", "OK"};
    }
    return {};
}

void WifiApp::onInput(const InputEvent& e) {
    const bool mod = scr_.panel.held(Button::Mod);
    dirty_ = true;
    switch (view_) {
    case View::List:
        if (e.is(InputEvent::Turn, Knob::Select)) sel_ = std::clamp(sel_ + e.delta, 0, rowCount() - 1);
        else if (e.is(InputEvent::KnobDown, Knob::Select)) activate();
        else if (e.type == InputEvent::ButtonDown) {
            const Button b = Button(e.id);
            if (mod) {
                if (b == Button::Triangle) scan();
                else if (b == Button::Square) toggleBand();
                else if (b == Button::Hexagon) forget();
            } else if (b == Button::Triangle) sel_ = std::max(0, sel_ - 1);
            else if (b == Button::Square) sel_ = std::min(rowCount() - 1, sel_ + 1);
            else if (b == Button::Hexagon) activate();
            else if (b == Button::Circle) quit_ = true;
        }
        break;
    case View::Text: {
        const auto r = text_.handle(e, mod);
        if (r != TextEntry::None) textDone(r == TextEntry::Done);
        break;
    }
    case View::Busy:
        if (e.is(InputEvent::ButtonDown, Button::Circle)) cancel();
        break;
    case View::Connecting:
    case View::Message:
        if (e.is(InputEvent::ButtonDown, Button::Circle) || e.is(InputEvent::KnobDown, Knob::Select) ||
            e.is(InputEvent::ButtonDown, Button::Hexagon)) {
            view_ = View::List;
            connectDeadline_ = 0;
            scan();
        }
        break;
    }
}

void WifiApp::onKey(const KeyEvent& k) {
    dirty_ = true;
    if (view_ == View::Text) {
        const auto r = text_.handleKey(k);
        if (r != TextEntry::None) textDone(r == TextEntry::Done);
        return;
    }
    auto press = [&](Button b) { onInput({InputEvent::ButtonDown, uint8_t(b), 0}); };
    switch (k.code) {
    case KEY_UP: press(Button::Triangle); break;
    case KEY_DOWN: press(Button::Square); break;
    case KEY_ENTER: case KEY_KPENTER: press(Button::Hexagon); break;
    case KEY_ESC: press(Button::Circle); break;
    default: break;
    }
}

void WifiApp::draw() {
    Canvas& c = scr_.canvas;
    Font& f = scr_.font;
    c.clear(kBg);
    const bool connected = status_ == "COMPLETED" && !statusIp_.empty();
    const std::string st = connected ? statusSsid_ + "  " + statusIp_ : status_ == "COMPLETED" ? statusSsid_ + "  (no IP yet)"
                                                                                               : "not connected";
    const std::string hdr = status_.empty() && busy_ ? "checking..." : st;
    if (view_ == View::Text) {
        text_.draw(c, f, scr_.panel.held(Button::Mod));
    } else {
        drawHeader(c, f, "Wireless Setup", hdr, connected ? kGreen : kDim);
        constexpr int rowH = 50, y0 = kHeaderH, descY = kFooterY - 16;
        const int visible = (descY - 34 - y0) / rowH;
        if (sel_ < top_) top_ = sel_;
        if (sel_ >= top_ + visible) top_ = sel_ - visible + 1;
        for (int i = top_; i < rowCount() && i < top_ + visible; ++i) {
            const int y = y0 + (i - top_) * rowH;
            const bool on = i == sel_;
            if (on) c.fillRounded(0, y + 3, Canvas::kW, rowH - 6, 4, kHiBg);
            const uint32_t fg = on ? kHiFg : kFg, dim = on ? rgb(70, 70, 70) : kDim;
            if (i == int(nets_.size())) {
                c.text(f, 16, y + 36, "Hidden network ...", kItemPx, fg);
                continue;
            }
            const Net& n = nets_[size_t(i)];
            std::string tag;
            if (n.ssid == statusSsid_ && status_ == "COMPLETED") tag = "connected   ";
            else if (n.saved) tag = "saved   ";
            if (n.band24) tag += "2.4 GHz only   ";
            tag += n.signal ? std::to_string(n.signal) + " dBm" : "not in range";
            tag += n.secure ? "  secured" : "  open";
            const int tw = f.width(tag, kSmallPx);
            c.text(f, Canvas::kW - 16 - tw, y + 34, tag, kSmallPx, dim);
            c.text(f, 16, y + 36, f.fit(n.ssid, kItemPx, Canvas::kW - 60 - tw), kItemPx, fg);
        }
        if (nets_.empty() && view_ != View::Busy) c.text(f, 16, y0 + visible * rowH - 10, "No networks found. Hold MOD + TRIANGLE to rescan.", kSmallPx, kDim);
        c.text(f, 8, descY, "Saved networks go to /persistent/wpa_supplicant.conf", kSmallPx, kDim);
        if (view_ == View::Connecting) {
            const int left = int((connectDeadline_ - nowMs() + 999) / 1000);
            drawDialog(c, f, "Connecting to " + pendingSsid_ + " ...",
                       {"Status: " + (status_.empty() ? std::string("waiting") : status_), "Giving up in " + std::to_string(left) + " s"});
        } else if (view_ == View::Busy) {
            std::vector<std::string> body;
            if (stuck()) body = {"No answer from Wi-Fi yet.", "CIRCLE cancels; restart the S-4 if this keeps happening."};
            else body = {"CIRCLE cancels."};
            drawDialog(c, f, busyMsg_, body, stuck() ? kAmber : kFg);
        } else if (view_ == View::Message) {
            drawDialog(c, f, msgTitle_, msgBody_, msgColor_);
        }
        drawFooter(c, f, labels());
    }
    scr_.footerLeds(labels(), scr_.panel.held(Button::Mod));
    scr_.present();
}

int WifiApp::run() {
    std::string err;
    if (!scr_.open(&err)) {
        fprintf(stderr, "wifi-setup: %s\n", err.c_str());
        return 1;
    }
    scan();
    std::vector<KeyEvent> keys;
    int lastSec = -1;
    bool wasStuck = false;
    while (!quit_ && !gTerm) {
        InputEvent e;
        while (scr_.panel.poll(e)) onInput(e);
        keys.clear();
        scr_.keyboard.poll(keys);
        for (auto& k : keys) onKey(k);
        poll();
        if (pendingScan_ && !busy_) {
            pendingScan_ = false;
            scan();
        }
        if (view_ == View::Busy && stuck() != wasStuck) wasStuck = !wasStuck, dirty_ = true;
        if (view_ == View::Connecting) {
            const int64_t t = nowMs();
            if (t >= nextPoll_) {
                nextPoll_ = t + 1000;
                refreshStatus();
            }
            if (t >= connectDeadline_)
                message("Could not connect", {"State: " + (status_.empty() ? std::string("no answer") : status_),
                                              "Check the password (forget the network and add it again)."}, kRed);
            const int sec = int((connectDeadline_ - t) / 1000);
            if (sec != lastSec) {
                lastSec = sec;
                dirty_ = true;
            }
        }
        static bool modWas = false;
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
    // wifi.sh lives next to the binary; the Launcher starts apps in their directory
    return WifiApp().run();
}
