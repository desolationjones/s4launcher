// s4-overlay: toasts and prompts on top of whatever app is in front (see lib/Overlay.h).
//
//   s4-overlay toast TEXT [-s SECONDS]                 message at the top right (default 2.5 s)
//   s4-overlay prompt TITLE [-m LINE]... -o "T,S,H,C" [-t SECONDS] [-d LABEL]
//        buttons left to right (TRIANGLE, SQUARE, HEXAGON, CIRCLE; empty = unused), e.g. -o ",,Restart,Cancel".
//        Prints the chosen label (select press = HEXAGON). With -t, the -d label is chosen when time runs out.
//        Exit 0 with a choice, 2 on timeout without -d, 3 if no app in front publishes the panel (nobody could answer).
//   s4-overlay switcher                                task switcher over the app in front: switch apps (ends the app in
//        front, after asking) or run app actions while it keeps running. Exit 3 if no app publishes the panel.
//   s4-overlay inject BUTTON[+BUTTON...] [MS]          press panel buttons for MS (default 300) - testing/automation
//   s4-overlay clear                                   remove any overlay and release captured buttons
//   s4-overlay status
#include <signal.h>
#include <sys/file.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include <fstream>

#include "InputClient.h"
#include "Overlay.h"
#include "Packages.h"
#include "Ui.h"

using namespace s4;
using namespace s4::theme;

namespace {

void* gShm = nullptr;
volatile sig_atomic_t gStop = 0;
void onSignal(int) { gStop = 1; }

uint64_t now() { return s4ov::nowMs(); }

std::vector<std::string> split(const std::string& s, char d) {
    std::vector<std::string> v;
    size_t i = 0;
    for (;;) {
        const size_t j = s.find(d, i);
        v.push_back(s.substr(i, j == std::string::npos ? std::string::npos : j - i));
        if (j == std::string::npos) break;
        i = j + 1;
    }
    return v;
}

// Takes the overlay for this process (waits up to `waitMs` for another owner to finish).
int takeLock(int waitMs) {
    const int fd = open("/dev/shm/s4-overlay.lock", O_RDWR | O_CREAT | O_CLOEXEC, 0666);
    if (fd < 0) return -1;
    for (int t = 0; flock(fd, LOCK_EX | LOCK_NB) != 0; t += 50) {
        if (t >= waitMs) {
            close(fd);
            return -1;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return fd;
}

// Everything drawn has a non-black background (boxes, dialog, footer), so pure black means "not drawn": those
// pixels get the background alpha (0 = see-through, or a dim level behind prompts); everything else is opaque.
struct Painter {
    Canvas c;
    Font font;
    bool ok = false;
    uint32_t bgAlpha = 0;
    Painter() {
        std::string err;
        ok = font.load(Font::kDefaultPath, &err);
        c.clear(0);
    }
    void box(int x, int y, int w, int h, uint32_t col) { c.fillRounded(x, y, w, h, 6, col); }
    void publish() {
        s4ov::Header* h = s4ov::header(gShm);
        uint32_t* dst = s4ov::pixels(gShm);
        const uint32_t seq = s4ov::ld(h->frameSeq);
        s4ov::st(h->frameSeq, (seq | 1u) + ((seq & 1u) ? 2u : 0u));  // odd: writing
        const uint32_t* cp = c.pixels();
        for (int i = 0; i < s4ov::kW * s4ov::kH; ++i)
            dst[i] = cp[i] ? (0xFF000000u | cp[i]) : bgAlpha << 24;  // black with alpha: premultiplied
        s4ov::st(h->frameSeq, s4ov::ld(h->frameSeq) + 1);  // even: done
        s4ov::st(h->ownerPid, uint32_t(getpid()));
        s4ov::st(h->visible, 1u);
    }
};

void release(bool waitForButtons) {
    if (!gShm) return;
    s4ov::Header* h = s4ov::header(gShm);
    if (s4ov::ld(h->ownerPid) != uint32_t(getpid())) return;  // someone else took over (or it expired)
    // Don't hand a still-held captured button back to the app: it would see a fresh press.
    for (int i = 0; waitForButtons && i < 400; ++i) {
        uint8_t raw[6];
        if (!s4ov::readPanel(gShm, raw)) break;
        bool held = false;
        for (int b = 0; b < 6; ++b)
            if (~raw[b] & h->capture[b]) held = true;
        if (!held) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    std::memset(h->capture, 0, sizeof h->capture);
    s4ov::st(h->visible, 0u);
    s4ov::st(h->fullscreen, 0u);
    s4ov::st(h->ownerPid, 0u);
    std::memset(h->owner, 0, sizeof h->owner);
}

// Toasts are low priority: they wait while a prompt is up (up to 30 s), and any newer toast or prompt replaces
// them at once. Only prompts take the lock, so prompts queue behind each other but never behind a toast.
bool promptUp() {
    s4ov::Header* h = s4ov::header(gShm);
    const uint32_t pid = s4ov::ld(h->ownerPid);
    return pid && std::strncmp(h->owner, "prompt", 6) == 0 && kill(pid_t(pid), 0) == 0;
}

int toast(const std::string& text, double seconds) {
    for (int i = 0; promptUp() && i < 600 && !gStop; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    if (promptUp()) return 1;
    Painter p;
    if (!p.ok) return 1;
    s4ov::Header* hd = s4ov::header(gShm);
    s4ov::st(hd->ownerPid, uint32_t(getpid()));
    s4ov::st(hd->fullscreen, 0u);
    std::snprintf(hd->owner, 32, "toast");
    const int w = 560, x = s4ov::kW - w - 8, y = 8;
    const auto lines = wrap(p.font, text, kSmallPx + 2, w - 40);
    const int h = 28 + int(lines.size()) * 32;
    p.box(x, y, w, h, rgb(26, 26, 26));
    p.c.rect(x, y, w, h, kFaint);
    int ly = y + 38;
    for (const auto& l : lines) {
        p.c.text(p.font, x + 20, ly, l, kSmallPx + 2, kFg);
        ly += 32;
    }
    p.publish();
    const uint64_t end = now() + uint64_t(seconds * 1000);
    while (!gStop && now() < end && s4ov::ld(hd->ownerPid) == uint32_t(getpid()))  // until replaced or timed out
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    release(false);  // only if still ours
    return 0;
}

int prompt(const std::string& title, const std::vector<std::string>& body, const std::vector<std::string>& opts,
           double timeout, const std::string& def) {
    uint8_t raw[6];
    if (!s4ov::readPanel(gShm, raw)) {
        std::fprintf(stderr, "s4-overlay: no app in front reads the panel; can't ask\n");
        return 3;
    }
    const int lock = takeLock(15000);
    if (lock < 0) return 1;
    Painter p;
    if (!p.ok) return 1;
    s4ov::Header* hd = s4ov::header(gShm);
    std::snprintf(hd->owner, 32, "prompt");
    Labels labels;
    for (size_t i = 0; i < 4 && i < opts.size(); ++i) labels[i] = opts[i];
    const s4ov::BitPos shapes[4] = {s4ov::kButtonBits[3], s4ov::kButtonBits[4], s4ov::kButtonBits[5], s4ov::kButtonBits[6]};
    uint8_t cap[8]{};
    for (const auto& b : shapes) cap[b.byte] |= uint8_t(1u << b.bit);
    for (const auto& b : {s4ov::kSelA, s4ov::kSelB, s4ov::kSelPress}) cap[b.byte] |= uint8_t(1u << b.bit);
    std::memcpy(hd->capture, cap, sizeof cap);
    s4ov::st(hd->ownerPid, uint32_t(getpid()));

    const uint64_t deadline = timeout > 0 ? now() + uint64_t(timeout * 1000) : 0;
    auto draw = [&] {
        p.c.clear(0);
        p.bgAlpha = 150;  // dim the app behind the prompt
        std::vector<std::string> b = body;
        if (deadline) {
            const int left = int((deadline - std::min(deadline, now()) + 999) / 1000);
            b.push_back(def.empty() ? "Closing in " + std::to_string(left) + " s" : def + " in " + std::to_string(left) + " s");
        }
        drawDialog(p.c, p.font, title, b);
        drawFooter(p.c, p.font, labels);
        p.publish();
    };
    draw();
    int lastSec = -1, choice = -1;
    int cnt[5]{}, state[5]{};  // debounced: 4 shapes + select press
    while (!gStop && choice < 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        if (!s4ov::readPanel(gShm, raw)) continue;
        for (int i = 0; i < 5; ++i) {
            const bool d = s4ov::down(raw, i < 4 ? shapes[i] : s4ov::kSelPress);
            const int need = i < 4 ? 2 : 5;  // the select press is noisy
            if (d == bool(state[i])) {
                cnt[i] = 0;
                continue;
            }
            if (++cnt[i] >= need) {
                cnt[i] = 0;
                state[i] = d;
                if (d) {
                    const int b = i < 4 ? i : 2;
                    if (!labels[size_t(b)].empty()) choice = b;
                }
            }
        }
        if (deadline) {
            if (now() >= deadline) break;
            const int sec = int((deadline - now()) / 1000);
            if (sec != lastSec) {
                lastSec = sec;
                draw();
            }
        }
    }
    release(true);
    close(lock);
    if (choice >= 0) {
        std::printf("%s\n", labels[size_t(choice)].c_str());
        return 0;
    }
    if (!def.empty()) {
        std::printf("%s\n", def.c_str());
        return 0;
    }
    return 2;
}

int inject(const std::string& spec, int ms) {
    // through the input service, so it adds to what others hold; without it, directly
    s4input::Client in("s4-overlay inject");
    if (in.connect()) {
        in.send("hold " + spec);
        std::string l;
        for (int i = 0; i < 100 && l.rfind("ok hold", 0) != 0 && l.rfind("error hold", 0) != 0; ++i)
            if (!in.receive(l)) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        if (l.rfind("ok hold", 0) != 0) {
            std::fprintf(stderr, "%s\n", l.c_str());
            return 1;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(ms));
        in.close();  // lets go
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        return 0;
    }
    uint8_t mask[8]{};
    for (const auto& name : split(spec, '+')) {
        bool found = false;
        for (int i = 0; i < 21; ++i)
            if (name == s4ov::kButtonIds[i]) {
                mask[s4ov::kButtonBits[i].byte] |= uint8_t(1u << s4ov::kButtonBits[i].bit);
                found = true;
            }
        if (name == "SELECT") {
            mask[s4ov::kSelPress.byte] |= uint8_t(1u << s4ov::kSelPress.bit);
            found = true;
        }
        if (!found) {
            std::fprintf(stderr, "unknown button %s\n", name.c_str());
            return 1;
        }
    }
    s4ov::Header* h = s4ov::header(gShm);
    std::memcpy(h->inject, mask, sizeof mask);
    s4ov::st(h->injectUntilMs, now() + uint64_t(ms));
    std::this_thread::sleep_for(std::chrono::milliseconds(ms + 20));
    std::memset(h->inject, 0, sizeof h->inject);  // or the next one to extend injectUntilMs presses them again
    return 0;
}

// Starts a command detached (own session, no inherited files or signals), in `dir`.
void spawnDetached(const std::string& cmd, const std::string& dir, const std::string& appId) {
    if (fork() != 0) return;
    sigset_t none;
    sigemptyset(&none);
    sigprocmask(SIG_SETMASK, &none, nullptr);
    for (int sig = 1; sig < NSIG; ++sig) signal(sig, SIG_DFL);
    for (int fd = 3; fd < 1024; ++fd) close(fd);
    setsid();
    if (chdir(dir.empty() ? "/" : dir.c_str()) != 0) _exit(127);
    if (!appId.empty()) {
        setenv("APP_ID", appId.c_str(), 1);
        setenv("APP_DIR", dir.c_str(), 1);
        setenv("APP_DATA", (launcher::rootDir() + "/data/" + appId).c_str(), 1);
    }
    execl("/bin/sh", "sh", "-c", cmd.c_str(), static_cast<char*>(nullptr));
    _exit(127);
}

int switcher() {
    uint8_t raw[6];
    if (!s4ov::readPanel(gShm, raw)) {
        std::fprintf(stderr, "s4-overlay: no app in front reads the panel\n");
        return 3;
    }
    const int lock = takeLock(5000);
    if (lock < 0) return 1;
    Painter p;
    if (!p.ok) return 1;
    p.bgAlpha = 255;  // opaque: the switcher covers the whole screen, bezel margin included
    s4ov::st(s4ov::header(gShm)->fullscreen, 1u);

    launcher::Catalog cat;
    cat.scan();
    std::string cur;
    std::ifstream("/var/run/launcher.app") >> cur;  // the app the Launcher started (empty: its menu is in front)
    const launcher::Manifest* curM = cat.findInstalled(cur);
    if (!curM) cur.clear();
    const std::string curName = curM ? curM->name : "";

    struct Item {
        enum Kind { Section, Close, Home, Launch, Action } kind;
        std::string label, id, command, dir;
    };
    std::vector<Item> items = {{Item::Section, "APPS", "", "", ""}, {Item::Close, curM ? "Back to " + curName : "Close", "", "", ""}};
    if (curM) items.push_back({Item::Home, "Launcher menu", "", "", ""});
    for (const auto& m : cat.installed)
        if (!m.isLibrary() && m.id != cur) items.push_back({Item::Launch, "Open " + m.name, m.id, "", ""});
    bool header = false;
    for (const auto& m : cat.installed)
        for (const auto& a : m.actions) {
            if (a.when == "running" && m.id != cur) continue;
            if (!header) items.push_back({Item::Section, "ACTIONS (the app in front keeps running)", "", "", ""}), header = true;
            items.push_back({Item::Action, m.name + ": " + a.label, m.id, a.command, m.path});
        }

    s4ov::Header* hd = s4ov::header(gShm);
    uint8_t cap[8]{};
    for (const auto& b : s4ov::kButtonBits) cap[b.byte] |= uint8_t(1u << b.bit);
    for (const auto& b : {s4ov::kSelA, s4ov::kSelB, s4ov::kSelPress}) cap[b.byte] |= uint8_t(1u << b.bit);
    std::memcpy(hd->capture, cap, sizeof cap);
    std::snprintf(hd->owner, 32, "switcher");
    s4ov::st(hd->ownerPid, uint32_t(getpid()));

    int sel = 1, top = 0, confirm = -1, chosen = -1;
    bool done = false;
    uint64_t lastInput = now();
    auto move = [&](int d) {
        int s2 = sel;
        do s2 += d;
        while (s2 >= 0 && s2 < int(items.size()) && items[size_t(s2)].kind == Item::Section);
        if (s2 >= 0 && s2 < int(items.size())) sel = s2;
    };
    auto draw = [&] {
        Canvas& c = p.c;
        Font& f = p.font;
        c.clear(0);
        drawHeader(c, f, "Switcher", curM ? "in front: " + curName : "Launcher menu in front");
        constexpr int rowH = 44, y0 = kHeaderH - 2, descY = kFooterY - 16;
        const int visible = (descY - 30 - y0) / rowH;
        if (sel < top) top = sel;
        if (sel >= top + visible) top = sel - visible + 1;
        if (top > 0 && items[size_t(top - 1)].kind == Item::Section && sel == top) --top;
        for (int i = top; i < int(items.size()) && i < top + visible; ++i) {
            const Item& it = items[size_t(i)];
            const int y = y0 + i * rowH - top * rowH;
            if (it.kind == Item::Section) {
                c.text(f, 12, y + 32, it.label, kSmallPx - 2, kDim);
                continue;
            }
            const bool on = i == sel;
            if (on) c.fillRounded(0, y + 3, Canvas::kW, rowH - 6, 4, kHiBg);
            c.text(f, 16, y + 32, f.fit(it.label, kItemPx - 4, Canvas::kW - 32), kItemPx - 4, on ? kHiFg : kFg);
        }
        const Item& it = items[size_t(sel)];
        std::string desc = it.kind == Item::Action ? "Runs now; " + (curM ? curName : std::string("the Launcher")) + " keeps running."
                         : it.kind == Item::Close  ? "Closes the switcher."
                         : curM                    ? "Ends " + curName + " first (unsaved changes may be lost)."
                                                   : "Opens it from the Launcher menu.";
        c.text(f, 8, descY, f.fit(desc, kSmallPx - 2, Canvas::kW - 16), kSmallPx - 2, kDim);
        Labels lb = {"Up", "Down", it.kind == Item::Action ? "Run" : it.kind == Item::Close ? "Close" : "Open", "Close"};
        if (confirm >= 0) {
            const Item& ci = items[size_t(confirm)];
            drawDialog(c, f, (ci.kind == Item::Home ? std::string("Go to the Launcher menu?") : ci.label + "?"),
                       {"This ends " + curName + ". Anything not saved in it may be lost."}, kAmber);
            lb = {"", "", "Switch", "Cancel"};
        }
        drawFooter(c, f, lb);
        p.publish();
    };
    auto activate = [&](int b) {  // b: 0..3 = TRIANGLE..CIRCLE
        if (confirm >= 0) {
            if (b == 2) chosen = confirm, done = true;
            else if (b == 3) confirm = -1;
            return;
        }
        if (b == 0) move(-1);
        else if (b == 1) move(+1);
        else if (b == 3) done = true;
        else if (b == 2) {
            const Item& it = items[size_t(sel)];
            if (it.kind == Item::Close) done = true;
            else if ((it.kind == Item::Home || it.kind == Item::Launch) && curM) confirm = sel;
            else chosen = sel, done = true;
        }
    };
    draw();
    const s4ov::BitPos shapes[4] = {s4ov::kButtonBits[3], s4ov::kButtonBits[4], s4ov::kButtonBits[5], s4ov::kButtonBits[6]};
    int cnt[5]{}, state[5]{};
    int phase = 0;  // select encoder: 0 idle, +1 / -1 detent in progress, 2 unknown
    bool primed = false;
    while (!gStop && !done) {
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
        if (!s4ov::readPanel(gShm, raw)) continue;
        bool changed = false;
        for (int i = 0; i < 5; ++i) {
            const bool d = s4ov::down(raw, i < 4 ? shapes[i] : s4ov::kSelPress);
            if (!primed) {  // buttons already held when the switcher opens don't count as presses
                state[i] = d;
                continue;
            }
            if (d == bool(state[i])) {
                cnt[i] = 0;
                continue;
            }
            if (++cnt[i] >= (i < 4 ? 2 : 5)) {
                cnt[i] = 0;
                state[i] = d;
                if (d) {
                    activate(i < 4 ? i : 2);
                    changed = true;
                }
            }
        }
        primed = true;
        const bool a = !s4ov::down(raw, s4ov::kSelA), b = !s4ov::down(raw, s4ov::kSelB);  // idle high
        if (phase == 0) {
            if (!a && b) phase = -1;
            else if (!b && a) phase = +1;
            else if (!a && !b) phase = 2;
        } else if (a && b) {
            if ((phase == 1 || phase == -1) && confirm < 0) move(phase), changed = true;
            phase = 0;
        }
        if (changed) {
            lastInput = now();
            if (!done) draw();
        }
        if (now() - lastInput > 60000) done = true;
    }
    release(true);
    close(lock);
    if (chosen < 0) return 0;
    const Item& it = items[size_t(chosen)];
    const std::string ctl = launcher::rootDir() + "/bin/launcher-ctl";
    if (it.kind == Item::Home) spawnDetached(ctl + " home", "/", "");
    else if (it.kind == Item::Launch) spawnDetached(ctl + " launch " + it.id, "/", "");
    else if (it.kind == Item::Action) spawnDetached(it.command, it.dir, it.id);
    std::printf("%s\n", it.label.c_str());
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: s4-overlay toast|prompt|inject|clear|status ...\n");
        return 1;
    }
    signal(SIGTERM, onSignal);
    signal(SIGINT, onSignal);
    signal(SIGHUP, onSignal);
    gShm = s4ov::open(true);
    if (!gShm) {
        std::fprintf(stderr, "s4-overlay: cannot open %s\n", s4ov::kPath);
        return 1;
    }
    const std::string cmd = argv[1];
    std::vector<std::string> body, opts;
    double seconds = 2.5, timeout = 0;
    std::string def, text = argc > 2 ? argv[2] : "";
    for (int i = 3; i < argc; ++i) {
        const std::string a = argv[i];
        const char* v = i + 1 < argc ? argv[i + 1] : "";
        if (a == "-s") seconds = std::atof(v), ++i;
        else if (a == "-m") body.push_back(v), ++i;
        else if (a == "-o") opts = split(v, ','), ++i;
        else if (a == "-t") timeout = std::atof(v), ++i;
        else if (a == "-d") def = v, ++i;
    }
    if (cmd == "toast") return toast(text, seconds);
    if (cmd == "prompt") return prompt(text, body, opts.empty() ? std::vector<std::string>{"", "", "OK", ""} : opts, timeout, def);
    if (cmd == "switcher") return switcher();
    if (cmd == "inject") return inject(text, argc > 3 ? std::atoi(argv[3]) : 300);
    s4ov::Header* h = s4ov::header(gShm);
    if (cmd == "clear") {
        std::memset(h->capture, 0, sizeof h->capture);
        s4ov::st(h->visible, 0u);
        s4ov::st(h->ownerPid, 0u);
        return 0;
    }
    if (cmd == "status") {
        uint8_t raw[6];
        const bool live = s4ov::readPanel(gShm, raw);
        std::printf("visible=%u owner=%s(%u) publisher=%u panel=%s raw=%02x%02x%02x%02x%02x%02x\n", s4ov::ld(h->visible),
                    h->owner, s4ov::ld(h->ownerPid), s4ov::ld(h->publisherPid), live ? "live" : "none", raw[0], raw[1],
                    raw[2], raw[3], raw[4], raw[5]);
        return 0;
    }
    std::fprintf(stderr, "unknown command %s\n", cmd.c_str());
    return 1;
}
