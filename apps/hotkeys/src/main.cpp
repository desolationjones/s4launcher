// Hotkeys and Encoders: assign actions to button chords, turn hotkeys inside the S-4 app on or off, and edit the encoder
// curves of the S-4 app (lib/Feel.h).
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

#include "Feel.h"
#include "Hotkeys.h"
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

std::string pretty(const std::string& chord) {  // "PROJECT+CONFIG" -> "PROJECT + CONFIG"
    std::string s;
    for (char c : chord) s += c == '+' ? std::string(" + ") : std::string(1, c);
    return s;
}

class App {
public:
    int run();

private:
    struct Row {
        enum Kind { Header, Chord, Hook, Curves } kind;
        std::string chord, title;
    };
    Screen scr_;
    launcher::Catalog cat_;
    std::map<std::string, std::string> map_;
    std::vector<Row> rows_;
    std::vector<std::pair<std::string, std::string>> choices_;
    int sel_ = 0, top_ = 0, choice_ = 0;
    bool editing_ = false, dirty_ = true, quit_ = false, kbMod_ = false;
    std::map<std::string, std::string> status_;
    std::string toast_;
    int64_t toastUntil_ = 0;

    std::string hookFlag() const { return launcher::rootDir() + "/hook.enabled"; }
    bool hookOn() const { return access(hookFlag().c_str(), F_OK) == 0; }
    std::string labelOf(const std::string& ref) const {
        if (ref.empty()) return "-";
        const auto r = hotkeys::resolve(ref, cat_);
        return r.ok ? r.label : ref + " (missing)";
    }
    void toast(const std::string& s) {
        toast_ = s;
        toastUntil_ = nowMs() + 2500;
        dirty_ = true;
    }
    void build();
    void onInput(const InputEvent& e);
    void onKey(const KeyEvent& k);
    Labels labels() const;
    void draw();
    void readStatus();
    // Text that doesn't fit scrolls left and back, pausing at both ends.
    void drawScrolling(Canvas& c, Font& f, const std::string& text, int x, int y, int w, int px) {
        const int tw = f.width(text, px);
        if (tw <= w) {
            c.text(f, x, y, text, px, kFg);
            return;
        }
        const int over = tw - w, travelMs = over * 1000 / 70, cycle = 1200 + travelMs + 1200 + travelMs;
        const int t = int((nowMs() - scrollStart_) % cycle);
        int off = t < 1200 ? 0 : t < 1200 + travelMs ? (t - 1200) * 70 / 1000 : t < 2400 + travelMs ? over
                : over - (t - 2400 - travelMs) * 70 / 1000;
        // draw glyph by glyph inside [x, x + w)
        int gx = x - off;
        for (size_t i = 0; i < text.size();) {
            const size_t start = i;
            const auto& g = f.glyph(nextCodepoint(text, i), px);
            if (gx >= x && gx + g.advance <= x + w) c.text(f, gx, y, text.substr(start, i - start), px, kFg);
            gx += g.advance;
        }
        scrolling_ = true;
    }
    // Encoder curves: a table with a row for each value and a column for each group of encoders
    static constexpr int kValues = 6;  // on/off, then the five numbers
    bool curves_ = false, cellEdit_ = false;
    int cell_ = 0;  // column * kValues + row
    s4feel::Config conf_, before_;
    s4feel::Setting& column(int c) { return c ? conf_.params : conf_.main; }
    static float& number(s4feel::Shape& s, int row) {
        float* const n[] = {&s.slow, &s.fast, &s.slowAt, &s.fastAt, &s.maxHeat};
        return *n[row - 1];
    }
    void saveCurves() {
        if (s4feel::save(conf_)) return;
        s4feel::load(conf_);
        toast("Could not save the curves");
    }
    void change(int d);
    void onCurvesInput(const InputEvent& e);
    void drawCurves();
    int64_t scrollStart_ = 0;
    bool scrolling_ = false;
};

void App::build() {
    rows_.clear();
    rows_.push_back({Row::Curves, "", "Customize Encoder Curves..."});
    rows_.push_back({Row::Header, "", "CHORDS (hold the buttons together)"});
    for (const auto& c : hotkeys::candidateChords()) rows_.push_back({Row::Chord, c, pretty(c)});
    for (const auto& [c, ref] : map_)  // chords set by hand in hotkeys.conf
        if (std::find(hotkeys::candidateChords().begin(), hotkeys::candidateChords().end(), c) == hotkeys::candidateChords().end())
            rows_.push_back({Row::Chord, c, pretty(c)});
    rows_.push_back({Row::Header, "", "S-4 APP"});
    rows_.push_back({Row::Hook, "", "Hotkeys and overlays in the S-4 app"});
}

void App::readStatus() {
    std::map<std::string, std::string> m;
    std::ifstream f("/tmp/hotkeys.status");
    std::string l;
    while (std::getline(f, l))
        if (auto eq = l.find('='); eq != std::string::npos) m[l.substr(0, eq)] = l.substr(eq + 1);
    if (m != status_) {
        status_ = m;
        dirty_ = true;
    }
}

Labels App::labels() const {
    if (curves_ && cellEdit_) return {"-", "+", "Done", "Cancel"};
    if (curves_ && (scr_.panel.held(Button::Mod) || kbMod_)) return {"Defaults", "", "", ""};
    if (curves_) return {"Previous", "Next", cell_ % kValues ? "Edit" : "On / Off", "Back"};
    if (editing_) return {"Previous", "Next", "Done", "Cancel"};
    if (scr_.panel.held(Button::Mod) || kbMod_) return {"Run now", "Clear", "", ""};
    return {"Up", "Down", rows_[size_t(sel_)].kind == Row::Hook ? "Change" : rows_[size_t(sel_)].kind == Row::Curves ? "Open" : "Edit", "Exit"};
}

void App::change(int d) {  // the number being edited
    const int row = cell_ % kValues;
    s4feel::Shape& s = column(cell_ / kValues).shape;
    float& v = number(s, row);
    const float step = row == 1 ? 0.1f : 1;
    // from a value in between (1.5 with steps of 1), on to the next whole step
    const float at = v / step, near = std::round(at);
    const float from = std::fabs(at - near) < 0.01f ? near : d > 0 ? std::floor(at) : std::ceil(at);
    float lo = step, hi = 100;
    if (row == 3) hi = s.fastAt - step;
    if (row == 4) lo = std::floor(s.slowAt) + step;
    if (row == 5) hi = 55;
    // a number already outside this range (set by hand) only moves back towards it
    if (d > 0) v = std::max(v, std::min(hi, (from + float(d)) * step));
    else v = std::min(v, std::max(lo, (from + float(d)) * step));
}

void App::onCurvesInput(const InputEvent& e) {
    const bool mod = scr_.panel.held(Button::Mod) || kbMod_;
    const bool ok = e.is(InputEvent::ButtonDown, Button::Hexagon) || e.is(InputEvent::KnobDown, Knob::Select);
    const bool back = e.is(InputEvent::ButtonDown, Button::Circle);
    int d = e.is(InputEvent::Turn, Knob::Select) ? e.delta : 0;
    if (cellEdit_) {
        if (e.is(InputEvent::ButtonDown, Button::Triangle)) d = -1;
        if (e.is(InputEvent::ButtonDown, Button::Square)) d = 1;
        if (d) change(d);
        if (ok) {
            cellEdit_ = false;
            saveCurves();
        } else if (back) {
            cellEdit_ = false;
            conf_ = before_;
        }
        return;
    }
    if (mod) {
        if (e.is(InputEvent::ButtonDown, Button::Triangle)) {
            const s4feel::Config fresh;
            column(cell_ / kValues).shape = cell_ / kValues ? fresh.params.shape : fresh.main.shape;
            saveCurves();
            toast(cell_ / kValues ? "P1 to P8: default numbers" : "Main encoder: default numbers");
        }
        return;
    }
    if (e.is(InputEvent::ButtonDown, Button::Triangle)) d = -1;
    if (e.is(InputEvent::ButtonDown, Button::Square)) d = 1;
    if (d) cell_ = std::clamp(cell_ + d, 0, 2 * kValues - 1);
    if (back) curves_ = false;
    if (!ok) return;
    if (cell_ % kValues) {
        before_ = conf_;
        cellEdit_ = true;
    } else {
        s4feel::Setting& s = column(cell_ / kValues);
        s.on = !s.on;
        saveCurves();
    }
}

void App::onInput(const InputEvent& e) {
    dirty_ = true;
    if (curves_) return onCurvesInput(e);
    const bool mod = scr_.panel.held(Button::Mod) || kbMod_;
    Row& r = rows_[size_t(sel_)];
    if (editing_) {
        const int n = int(choices_.size());
        scrollStart_ = nowMs();  // a new choice starts scrolling from its beginning
        if (e.is(InputEvent::Turn, Knob::Select)) choice_ = (choice_ + e.delta + n) % n;
        else if (e.is(InputEvent::ButtonDown, Button::Triangle)) choice_ = (choice_ - 1 + n) % n;
        else if (e.is(InputEvent::ButtonDown, Button::Square)) choice_ = (choice_ + 1) % n;
        else if (e.is(InputEvent::ButtonDown, Button::Hexagon) || e.is(InputEvent::KnobDown, Knob::Select)) {
            editing_ = false;
            const std::string& ref = choices_[size_t(choice_)].first;
            if (ref.empty()) map_.erase(r.chord);
            else map_[r.chord] = ref;
            if (!hotkeys::save(map_)) toast("Could not save " + hotkeys::confPath());
        } else if (e.is(InputEvent::ButtonDown, Button::Circle)) editing_ = false;
        return;
    }
    auto move = [&](int d) {
        int s = sel_;
        do s += d;
        while (s >= 0 && s < int(rows_.size()) && rows_[size_t(s)].kind == Row::Header);
        if (s >= 0 && s < int(rows_.size())) sel_ = s;
    };
    if (e.is(InputEvent::Turn, Knob::Select)) move(e.delta);
    if (e.type != InputEvent::ButtonDown && !e.is(InputEvent::KnobDown, Knob::Select)) return;
    const Button b = e.type == InputEvent::KnobDown ? Button::Hexagon : Button(e.id);
    if (mod && r.kind == Row::Chord) {
        if (b == Button::Triangle && map_.count(r.chord)) {  // try the action without the chord
            const auto res = hotkeys::resolve(map_[r.chord], cat_);
            if (res.ok) {
                toast("Running: " + res.label);
                if (fork() == 0) {
                    setsid();
                    if (chdir(res.dir.c_str()) != 0) _exit(127);
                    setenv("APP_DATA", (launcher::rootDir() + "/data/" + res.appId).c_str(), 1);
                    execl("/bin/sh", "sh", "-c", res.command.c_str(), static_cast<char*>(nullptr));
                    _exit(127);
                }
            }
        } else if (b == Button::Square) {
            map_.erase(r.chord);
            hotkeys::save(map_);
        }
        return;
    }
    if (b == Button::Triangle) move(-1);
    else if (b == Button::Square) move(+1);
    else if (b == Button::Circle) quit_ = true;
    else if (b == Button::Hexagon) {
        if (r.kind == Row::Curves) {
            if (access("/opt/s4-knobs/libs4knobs.so", F_OK) != 0) return toast("Encoder curves are not installed");
            s4feel::load(conf_);
            curves_ = true;
            cellEdit_ = false;
        } else if (r.kind == Row::Hook) {
            if (hookOn()) unlink(hookFlag().c_str());
            else if (FILE* f = fopen(hookFlag().c_str(), "w")) fclose(f);
            toast(hookOn() ? "On: takes effect next time the S-4 app starts" : "Off: takes effect next time the S-4 app starts");
        } else if (r.kind == Row::Chord) {
            choices_ = hotkeys::choices(cat_);
            choice_ = 0;
            const auto it = map_.find(r.chord);
            for (size_t i = 0; i < choices_.size(); ++i)
                if (it != map_.end() && choices_[i].first == it->second) choice_ = int(i);
            editing_ = true;
            scrollStart_ = nowMs();
        }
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

void App::drawCurves() {
    Canvas& c = scr_.canvas;
    Font& f = scr_.font;
    auto centered = [&](int x, int y, const std::string& t, int px, uint32_t color) { c.text(f, x - f.width(t, px) / 2, y, t, px, color); };
    c.clear(kBg);
    const bool msg = nowMs() < toastUntil_;
    drawHeader(c, f, "Encoder Curves", msg ? toast_ : "in the S-4 app", msg ? kFg : kDim);
    static const char* const kRows[kValues] = {"Curve", "Slow turn", "Fast turn", "Slow up to", "Fast from", "Max jump"};
    static const char* const kUnits[kValues] = {"", "steps per turn", "steps per turn", "turns per second", "turns per second", "steps at once"};
    static const char* const kHelp[kValues] = {
        "Off: the S-4's own feel. The numbers are kept.",
        "How far a value moves per turn when you turn slowly. A turn is one click of the main encoder.",
        "How far a value moves per turn when you turn fast.",
        "Up to this speed, the slow number applies. Above it, the speed-up begins.",
        "From this speed on, the fast number applies.",
        "The largest single jump. Lower is smoother, higher follows fast turns more closely.",
    };
    constexpr int colW = 220, colX[2] = {Canvas::kW - 2 * colW - 12, Canvas::kW - colW}, headY = kHeaderH + 28, y0 = headY + 14, rowH = 58;
    centered(colX[0] + colW / 2, headY, "MAIN", kSmallPx, kDim);
    centered(colX[1] + colW / 2, headY, "P1 - P8", kSmallPx, kDim);
    for (int row = 0; row < kValues; ++row) {
        const int y = y0 + row * rowH;
        c.text(f, 12, y + 38, kRows[row], kItemPx - 4, kFg);
        c.text(f, 190, y + 37, kUnits[row], kSmallPx - 2, kDim);
        for (int col = 0; col < 2; ++col) {
            s4feel::Setting& s = column(col);
            const bool here = cell_ == col * kValues + row;
            char v[24];
            if (row) std::snprintf(v, sizeof v, "%.4g", number(s.shape, row));
            else std::snprintf(v, sizeof v, "%s", s.on ? "On" : "Off");
            if (here && !cellEdit_) c.fillRounded(colX[col], y + 3, colW, rowH - 6, 4, kHiBg);
            else c.fillRounded(colX[col], y + 3, colW, rowH - 6, 4, kBox);
            if (here && cellEdit_) c.rect(colX[col], y + 3, colW, rowH - 6, kFg, 2);
            const uint32_t fg = here && !cellEdit_ ? kHiFg : row == 0 && s.on ? kGreen : s.on || here ? kFg : kDim;
            centered(colX[col] + colW / 2, y + 39, v, kItemPx - 2, fg);
        }
    }
    const int row = cell_ % kValues;
    std::string help = kHelp[row];
    if (row == 1 && cell_ < kValues && conf_.main.shape.slow < 1) help = "Below 1, some clicks of the main encoder do nothing.";
    else if (row == 0 && cell_ < kValues) help = "Tempo, and main volume on MIX. Menus never change. Off: the S-4's own feel.";
    c.text(f, 8, kFooterY - 16, f.fit(help, kSmallPx - 2, Canvas::kW - 16), kSmallPx - 2, kDim);
    drawFooter(c, f, labels());
    scr_.footerLeds(labels(), scr_.panel.held(Button::Mod));
    scr_.present();
}

void App::draw() {
    if (curves_) return drawCurves();
    Canvas& c = scr_.canvas;
    Font& f = scr_.font;
    c.clear(kBg);
    const bool running = status_.count("state");
    std::string right = !running ? "service not running" : status_["panel"] == "live" ? "listening" : "no panel";
    if (nowMs() < toastUntil_) right = toast_;
    drawHeader(c, f, "Hotkeys and Encoders", right, nowMs() < toastUntil_ ? kFg : running ? kGreen : kRed);
    constexpr int rowH = 40, y0 = kHeaderH - 4, descY = kFooterY - 16;
    const int visible = (descY - 30 - y0) / rowH;
    if (sel_ < top_) top_ = sel_;
    if (sel_ >= top_ + visible) top_ = sel_ - visible + 1;
    if (top_ > 0 && rows_[size_t(top_ - 1)].kind == Row::Header && sel_ == top_) --top_;
    for (int i = top_; i < int(rows_.size()) && i < top_ + visible; ++i) {
        const Row& r = rows_[size_t(i)];
        const int y = y0 + (i - top_) * rowH;
        if (r.kind == Row::Header) {
            c.text(f, 12, y + 30, r.title, kSmallPx - 2, kDim);
            continue;
        }
        const bool on = i == sel_;
        std::string v = r.kind == Row::Hook ? (hookOn() ? "on" : "off") : labelOf(map_.count(r.chord) ? map_[r.chord] : "");
        if (r.kind == Row::Curves) v = std::string("main ") + (conf_.main.on ? "on" : "off") + ", P1 - P8 " + (conf_.params.on ? "on" : "off");
        if (on && editing_) {  // the whole row shows the choice; long names scroll
            c.rect(0, y + 2, Canvas::kW, rowH - 4, kFg, 2);
            drawScrolling(c, f, choices_[size_t(choice_)].second, 16, y + 29, Canvas::kW - 32, kItemPx - 6);
            continue;
        } else if (on) {
            c.fillRounded(0, y + 2, Canvas::kW, rowH - 4, 4, kHiBg);
        }
        const uint32_t fg = on && !editing_ ? kHiFg : kFg;
        const int vw = std::min(f.width(v, kSmallPx), 460);
        c.text(f, 16, y + 29, r.title, kItemPx - 6, fg);
        c.text(f, Canvas::kW - 16 - vw, y + 28, f.fit(v, kSmallPx, 460), kSmallPx, v == "-" ? kDim : fg);
    }
    const Row& r = rows_[size_t(sel_)];
    std::string desc = editing_ ? "Choosing the action for " + pretty(r.chord) + "  (" + std::to_string(choice_ + 1) + " of " +
                                      std::to_string(choices_.size()) + ")"
                     : r.kind == Row::Curves ? "How the encoders of the S-4 app respond to slow and fast turns."
                     : r.kind == Row::Hook
                           ? "Loads a small hook into the S-4 app so chords and messages work there too. No files are changed."
                           : "Hold the buttons together for half a second. Last: " + (status_.count("last") ? status_["last"] : std::string("-"));
    c.text(f, 8, descY, f.fit(desc, kSmallPx - 2, Canvas::kW - 16), kSmallPx - 2, kDim);
    drawFooter(c, f, labels());
    scr_.footerLeds(labels(), scr_.panel.held(Button::Mod));
    scr_.present();
}

int App::run() {
    std::string err;
    if (!scr_.open(&err)) {
        fprintf(stderr, "hotkeys: %s\n", err.c_str());
        return 1;
    }
    cat_.scan();
    map_ = hotkeys::load();
    s4feel::load(conf_);
    build();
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
            readStatus();
            if (toastUntil_ && nowMs() > toastUntil_) toastUntil_ = 0, dirty_ = true;
        }
        if (scr_.panel.held(Button::Mod) != modWas) {
            modWas = !modWas;
            dirty_ = true;
        }
        if (scrolling_ && editing_) dirty_ = true;  // keep a scrolling name moving
        if (dirty_) {
            dirty_ = false;
            scrolling_ = false;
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
    signal(SIGCHLD, SIG_IGN);
    return App().run();
}
