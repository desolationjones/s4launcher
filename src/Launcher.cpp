// Launcher: the boot app menu for the Torso S-4.
//
//   launcher --boot              started by /etc/init.d/S30s4 (boot countdown, fast boot)
//   launcher                     menu without a countdown
//   launcher --splash TEXT [--seconds N]   show a message (used by the USB installer)
//   launcher --version
//
// Controls (list): select turn / TRIANGLE / SQUARE move, select press / HEX load, CIRCLE options.
// Hold MOD: TRIANGLE scan, SQUARE set default, HEX remove, CIRCLE (hold) rearrange.
#include <fcntl.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <linux/input.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <deque>
#include <fstream>
#include <functional>
#include <thread>

#include "Packages.h"
#include "Ui.h"

using namespace s4;
using namespace s4::theme;
namespace L = launcher;

namespace {

volatile sig_atomic_t gTerm = 0, gRequest = 0;
void onTerm(int) { gTerm = 1; }
void onRequest(int) { gRequest = 1; }  // SIGUSR1 from launcher-ctl: read /var/run/launcher.request
constexpr const char* kRequestFile = "/var/run/launcher.request";

// "home" or "launch ID" from launcher-ctl (empty if none)
std::string takeRequest() {
    gRequest = 0;
    std::string r;
    if (FILE* f = fopen(kRequestFile, "r")) {
        char buf[128] = {0};
        if (fgets(buf, sizeof buf, f)) r = buf;
        fclose(f);
    }
    unlink(kRequestFile);
    while (!r.empty() && (r.back() == '\n' || r.back() == ' ')) r.pop_back();
    return r;
}

int64_t nowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

const std::string kVersion = LAUNCHER_VERSION;
constexpr const char* kCurrentApp = "/var/run/launcher.app";
constexpr int kRowH = 50, kListY = kHeaderH, kDescY = kFooterY - 16;
constexpr int kUpdatePromptS = 5;

class App {
public:
    int run(bool boot, const std::string& launchId = "");

private:
    struct Row {
        enum Kind { Installed, Header, Usb } kind;
        std::string id;
    };
    enum class View { List, Options, Libraries, Services, Log, Text };
    enum Opt { kOptTimeout, kOptFast, kOptServer, kOptLibs, kOptServices, kOptLauncher, kOptLog, kOptRestore, kOptCount };
    struct Dialog {
        bool open = false;
        std::string title;
        std::vector<std::string> body;
        Labels labels;
        std::function<void(int)> onButton;  // 0..3 = TRIANGLE..CIRCLE
        int64_t deadline = 0;               // auto-press timeoutButton at this time (0 = none)
        int timeoutButton = 3;
        std::string countdown;  // "... in %d s" line shown while counting down
        uint32_t titleColor = kFg;
    };

    // ---- state
    Screen scr_;
    L::Config cfg_;
    L::Catalog cat_;
    View view_ = View::List;
    std::vector<Row> rows_;
    int sel_ = 0, top_ = 0;
    bool rearranging_ = false;
    Dialog dlg_;
    int64_t bootDeadline_ = 0;
    std::string toast_;
    int64_t toastUntil_ = 0;
    int optSel_ = 0, subSel_ = 0, subTop_ = 0;
    std::vector<std::string> logLines_;
    TextEntry text_;
    std::function<void(const std::string&)> onTextDone_;
    bool dirty_ = true, quit_ = false;
    bool kbMod_ = false;  // Shift held on a USB keyboard's F1-F4 acts as MOD
    int exitCode_ = 0;
    int64_t lastMountCheck_ = 0;
    int lastSecondShown_ = -1;

    // ---- helpers
    bool openScreen();
    void rebuild(const std::string& keepId = "");
    const L::Manifest* selInstalled() const;
    const L::Manifest* selUsb() const;
    std::string displayName(const std::string& id) const;
    void moveSel(int d);
    void setToast(const std::string& s, int ms = 2500) {
        toast_ = s;
        toastUntil_ = nowMs() + ms;
        dirty_ = true;
    }
    void cancelCountdown() {
        if (bootDeadline_) dirty_ = true;
        bootDeadline_ = 0;
    }
    void showDialog(Dialog d) {
        dlg_ = std::move(d);
        dlg_.open = true;
        dirty_ = true;
    }
    void info(const std::string& title, const std::vector<std::string>& body, uint32_t color = kFg) {
        Dialog d;
        d.title = title;
        d.body = body;
        d.labels = {"", "", "", "OK"};
        d.titleColor = color;
        showDialog(d);
    }

    // ---- actions
    void activate();
    void launch(const std::string& id);
    void launchNow(const L::Manifest& m);
    void installPrompt(const L::Manifest& u, std::function<void()> after = {});
    bool runPkg(const std::vector<std::string>& args, const std::string& title, std::vector<std::string>* tail = nullptr);
    bool runCommand(const std::string& cmd, const std::string& title, std::vector<std::string>* tail);
    void removePrompt();
    void setDefault();
    void scan();
    void startRearrange();
    void moveRearrange(int d);
    void optionActivate();
    void loadLog();

    // ---- input + drawing
    void onInput(const InputEvent& e);
    void onKey(const KeyEvent& k);
    void onDialogButton(int b);
    Labels labels() const;
    void draw();
    void drawList();
    void drawOptions();
    void drawSub();
    std::vector<std::pair<std::string, std::string>> optionRows() const;
    std::string optionHelp(int i) const;
};

// ---- setup -------------------------------------------------------------------------------------

bool App::openScreen() {
    std::string err;
    // another app may still be letting go of the display: retry for a few seconds
    for (int i = 0; !scr_.open(&err); ++i) {
        if (i == 25 || gTerm) {
            L::log("cannot open display/panel: " + err);
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
    dirty_ = true;
    return true;
}

std::string App::displayName(const std::string& id) const {
    if (auto* m = cat_.findInstalled(id)) return m->name;
    if (auto* m = cat_.findUsb(id)) return m->name;
    return id;
}

void App::rebuild(const std::string& keepId) {
    std::string keep = keepId;
    if (keep.empty() && sel_ >= 0 && sel_ < int(rows_.size())) keep = rows_[size_t(sel_)].id;
    rows_.clear();
    // 1. system apps (S-4 factory)
    for (const auto& m : cat_.installed)
        if (m.system && !m.isLibrary()) rows_.push_back({Row::Installed, m.id});
    // 2. the default app, pinned
    const L::Manifest* def = cat_.findInstalled(cfg_.defaultApp);
    if (!def || def->isLibrary()) {
        cfg_.defaultApp = "factory";
        def = cat_.findInstalled("factory");
    }
    if (def && !def->system) rows_.push_back({Row::Installed, def->id});
    // 3. the rest in the user's order; new apps at the end, by name
    std::vector<std::string> order;
    for (const auto& id : cfg_.order)
        if (auto* m = cat_.findInstalled(id); m && !m->system && !m->isLibrary()) order.push_back(id);
    std::vector<const L::Manifest*> fresh;
    for (const auto& m : cat_.installed)
        if (!m.system && !m.isLibrary() && std::find(order.begin(), order.end(), m.id) == order.end()) fresh.push_back(&m);
    std::sort(fresh.begin(), fresh.end(), [](auto* a, auto* b) { return a->name < b->name; });
    for (auto* m : fresh) order.push_back(m->id);
    if (order != cfg_.order) {
        cfg_.order = order;
        cfg_.save();
    }
    for (const auto& id : order)
        if (!def || id != def->id) rows_.push_back({Row::Installed, id});
    // 4. apps on USB that aren't installed
    std::vector<const L::Manifest*> avail;
    for (const auto& u : cat_.usb)
        if (!u.isLibrary() && !cat_.findInstalled(u.id)) avail.push_back(&u);
    std::sort(avail.begin(), avail.end(), [](auto* a, auto* b) { return a->name < b->name; });
    if (!avail.empty()) {
        rows_.push_back({Row::Header, ""});
        for (auto* u : avail) rows_.push_back({Row::Usb, u->id});
    }
    sel_ = 0;
    for (size_t i = 0; i < rows_.size(); ++i)
        if (rows_[i].kind != Row::Header && rows_[i].id == keep) sel_ = int(i);
    dirty_ = true;
}

const L::Manifest* App::selInstalled() const {
    if (sel_ < 0 || sel_ >= int(rows_.size()) || rows_[size_t(sel_)].kind != Row::Installed) return nullptr;
    return cat_.findInstalled(rows_[size_t(sel_)].id);
}

const L::Manifest* App::selUsb() const {
    if (sel_ < 0 || sel_ >= int(rows_.size()) || rows_[size_t(sel_)].kind != Row::Usb) return nullptr;
    return cat_.findUsb(rows_[size_t(sel_)].id);
}

void App::moveSel(int d) {
    int s = sel_;
    for (;;) {
        s += d;
        if (s < 0 || s >= int(rows_.size())) return;
        if (rows_[size_t(s)].kind != Row::Header) break;
    }
    sel_ = s;
    dirty_ = true;
}

// ---- launching -----------------------------------------------------------------------------------

void App::activate() {
    if (auto* m = selInstalled()) launch(m->id);
    else if (auto* u = selUsb()) installPrompt(*u);
}

void App::launch(const std::string& id) {
    const L::Manifest* m = cat_.findInstalled(id);
    if (!m) return;
    if (cat_.updateAvailable(id)) {
        const L::Manifest u = *cat_.findUsb(id);
        Dialog d;
        d.title = "Update available";
        d.body = {m->name + "  " + m->version + "  >  " + u.version};
        if (!u.description.empty()) d.body.push_back(u.description);
        d.labels = {"", "", "Update", "Skip"};
        d.countdown = "Loading without updating in %d s";
        d.deadline = nowMs() + kUpdatePromptS * 1000;
        d.timeoutButton = 3;
        const std::string mid = m->id;
        d.onButton = [this, u, mid](int b) {
            if (b == 2) {
                std::vector<std::string> tail;
                if (runPkg({"install", u.path}, "Updating " + u.name, &tail)) {
                    if (auto* nm = cat_.findInstalled(mid)) launchNow(*nm);
                } else {
                    info("Update failed", tail, kRed);
                }
            } else if (b == 3) {
                if (auto* nm = cat_.findInstalled(mid)) launchNow(*nm);
            }
        };
        showDialog(d);
        return;
    }
    launchNow(*m);
}

void App::launchNow(const L::Manifest& mRef) {
    const L::Manifest m = mRef;  // the catalog is rescanned below
    L::log("launch " + m.id + " " + m.version + " (" + m.mode + "): " + m.exec);
    if (FILE* f = fopen(kCurrentApp, "w")) {
        fprintf(f, "%s\n", m.id.c_str());
        fclose(f);
    }
    const std::string dataDir = L::rootDir() + "/data/" + m.id;
    mkdir((L::rootDir() + "/data").c_str(), 0755);
    mkdir(dataDir.c_str(), 0755);
    scr_.close();  // release display, panel and LEDs for the app

    const pid_t pid = fork();
    if (pid == 0) {
        setsid();
        signal(SIGTERM, SIG_DFL);
        signal(SIGINT, SIG_DFL);
        if (chdir(m.path.c_str()) != 0) _exit(127);
        setenv("APP_DIR", m.path.c_str(), 1);
        setenv("APP_DATA", dataDir.c_str(), 1);
        setenv("APP_ID", m.id.c_str(), 1);
        setenv("LAUNCHER_ROOT", L::rootDir().c_str(), 1);
        execl("/bin/sh", "sh", "-c", m.exec.c_str(), static_cast<char*>(nullptr));
        _exit(127);
    }
    int status = 0;
    bool killed = false;
    int64_t killAt = 0;
    while (pid > 0) {
        const pid_t r = waitpid(pid, &status, killed ? WNOHANG : 0);
        if (r == pid) break;
        if (r < 0 && errno != EINTR) break;
        if ((gTerm || gRequest) && !killed) {  // S30s4 stop, or launcher-ctl home/launch: end the app
            kill(-pid, SIGTERM);
            killed = true;
            killAt = nowMs() + 3000;
        }
        if (killed) {
            if (nowMs() > killAt) kill(-pid, SIGKILL);
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    }
    const int rc = pid < 0 ? -1 : WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
    L::log("  " + m.id + (m.background() ? " start command" : "") + " exited with " + std::to_string(rc));
    if (gTerm) {
        quit_ = true;
        return;
    }
    if (gRequest) {  // launcher-ctl: back to the menu, or straight on to another app
        const std::string req = takeRequest();
        if (req.rfind("launch ", 0) == 0) {
            if (auto* next = cat_.findInstalled(req.substr(7)); next && next->id != m.id) {
                unlink(kCurrentApp);
                launchNow(*next);
                return;
            }
        }
    }
    if (m.background() && rc == 0) {  // the app runs on its own now; the Launcher is done
        quit_ = true;
        return;
    }
    unlink(kCurrentApp);
    if (!openScreen()) {
        quit_ = true;
        exitCode_ = 1;
        return;
    }
    cat_.scan();
    rebuild(m.id);
    if (rc != 0)
        info(m.name + (m.background() ? " did not start" : " stopped with an error"),
             {"Exit status " + std::to_string(rc) + ".", "See " + L::rootDir() + "/log/launcher.log"}, kRed);
}

// ---- packages ------------------------------------------------------------------------------------

void App::installPrompt(const L::Manifest& u, std::function<void()> after) {
    const L::Manifest* old = cat_.findInstalled(u.id);
    Dialog d;
    d.title = (old ? "Update " : "Install ") + u.name + "?";
    d.body.push_back(old ? "Version " + old->version + "  >  " + u.version : "Version " + u.version +
                                                                                 (u.size.empty() ? "" : ", " + u.size));
    if (!u.description.empty()) d.body.push_back(u.description);
    bool blocked = false;
    std::string also, missing;
    for (const auto& r : u.needs) {
        if (r.id == "launcher") {
            if (!r.minVersion.empty() && L::compareVersions(kVersion, r.minVersion) < 0) {
                missing += (missing.empty() ? "" : ", ") + std::string("Launcher ") + r.minVersion;
                blocked = true;
            }
            continue;
        }
        const L::Manifest* i = cat_.findInstalled(r.id);
        if (i && (r.minVersion.empty() || L::compareVersions(i->version, r.minVersion) >= 0)) continue;
        const L::Manifest* p = cat_.findUsb(r.id);
        if (p && (r.minVersion.empty() || L::compareVersions(p->version, r.minVersion) >= 0)) {
            also += (also.empty() ? "" : ", ") + p->name + " " + p->version;
        } else {
            missing += (missing.empty() ? "" : ", ") + r.str();
            blocked = true;
        }
    }
    if (!also.empty()) d.body.push_back("Also installs: " + also);
    if (!u.services.empty()) d.body.push_back("Adds boot services: " + [&] {
        std::string s;
        for (auto& x : u.services) s += (s.empty() ? "" : ", ") + x;
        return s;
    }());
    if (!u.source.empty()) d.body.push_back("Downloads its files (needs Wi-Fi).");
    if (blocked) {
        d.body.push_back("Missing requirements: " + missing);
        d.titleColor = kAmber;
    }
    d.labels = {"", "", blocked ? "" : (old ? "Update" : "Install"), "Cancel"};
    d.onButton = [this, u, after](int b) {
        if (b != 2) return;
        std::vector<std::string> tail;
        if (runPkg({"install", u.path}, "Installing " + u.name, &tail)) {
            rebuild(u.id);
            setToast(u.name + " " + u.version + " installed");
            if (after) after();
        } else {
            info("Could not install " + u.name, tail, kRed);
        }
    };
    showDialog(d);
}

bool App::runCommand(const std::string& cmd, const std::string& title, std::vector<std::string>* tail) {
    L::log("run: " + cmd);
    std::deque<std::string> lines;
    auto show = [&] {
        scr_.canvas.clear(kBg);
        drawHeader(scr_.canvas, scr_.font, title);
        int y = kHeaderH + 40;
        for (const auto& l : lines) {
            scr_.canvas.text(scr_.font, 8, y, scr_.font.fit(l, kSmallPx, Canvas::kW - 16), kSmallPx, kFg);
            y += 32;
        }
        drawFooter(scr_.canvas, scr_.font, {"", "", "", ""});
        scr_.footerLeds({"", "", "", ""}, false);
        scr_.present();
    };
    show();
    FILE* p = popen((cmd + " 2>&1").c_str(), "r");
    if (!p) return false;
    char buf[512];
    while (fgets(buf, sizeof buf, p)) {
        std::string l(buf);
        while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back();
        lines.push_back(l);
        if (lines.size() > 13) lines.pop_front();
        show();
    }
    const int st = pclose(p);
    const bool ok = st != -1 && WIFEXITED(st) && WEXITSTATUS(st) == 0;
    if (tail) {
        tail->assign(lines.end() - std::min<long>(6, long(lines.size())), lines.end());
        if (!ok && tail->empty()) tail->push_back("failed (no output)");
    }
    InputEvent e;
    while (scr_.panel.poll(e)) {}  // drop input that arrived meanwhile
    cat_.scan();
    rebuild();
    return ok;
}

bool App::runPkg(const std::vector<std::string>& args, const std::string& title, std::vector<std::string>* tail) {
    std::string path;
    for (const auto& d : cat_.usbDirs) path += (path.empty() ? "" : ":") + d;
    std::string cmd = "LAUNCHER_PKG_PATH=" + L::shellQuote(path) + " " + L::shellQuote(L::rootDir() + "/bin/launcher-pkg");
    for (const auto& a : args) cmd += " " + L::shellQuote(a);
    return runCommand(cmd, title, tail);
}

void App::removePrompt() {
    const L::Manifest* m = selInstalled();
    if (!m) {
        setToast(selUsb() ? "Not installed" : "");
        return;
    }
    if (m->system) {
        setToast(m->name + " can't be removed");
        return;
    }
    Dialog d;
    d.title = "Remove " + m->name + " " + m->version + "?";
    std::vector<std::string> libs;
    for (const auto& r : m->needs) {
        const L::Manifest* lib = cat_.findInstalled(r.id);
        if (!lib || !lib->isLibrary()) continue;
        const auto others = cat_.users(r.id, m->id);
        if (others.empty()) {
            libs.push_back(lib->id);
            d.body.push_back("Uses " + lib->name + " (no other app needs it).");
        } else {
            std::string who;
            for (auto& o : others) who += (who.empty() ? "" : ", ") + o;
            d.body.push_back("Uses " + lib->name + ", also needed by " + who + ": it will be kept.");
        }
    }
    const auto dependents = cat_.users(m->id);
    if (!dependents.empty()) {
        std::string who;
        for (auto& o : dependents) who += (who.empty() ? "" : ", ") + o;
        d.body.push_back("Warning: " + who + " depend" + (dependents.size() == 1 ? "s" : "") + " on this app.");
        d.titleColor = kAmber;
    }
    for (const auto& s : m->services) d.body.push_back("Removes boot service " + s + ".");
    d.body.push_back("Its settings in " + L::rootDir() + "/data/" + m->id + " are deleted too.");
    d.labels = libs.empty() ? Labels{"", "", "Remove", "Cancel"} : Labels{"", "App only", "App + libs", "Cancel"};
    const std::string id = m->id, name = m->name;
    d.onButton = [this, id, name, libs](int b) {
        if (b != 1 && b != 2) return;
        if (b == 1 && libs.empty()) return;
        std::vector<std::string> args = {"remove", id};
        if (b == 2)
            for (auto& l : libs) args.push_back(l);
        std::vector<std::string> tail;
        const bool ok = runPkg(args, "Removing " + name, &tail);
        if (cfg_.defaultApp == id) cfg_.defaultApp = "factory";
        cfg_.order.erase(std::remove(cfg_.order.begin(), cfg_.order.end(), id), cfg_.order.end());
        cfg_.save();
        rebuild();
        if (ok) setToast(name + " removed");
        else info("Could not remove " + name, tail, kRed);
    };
    showDialog(d);
}

void App::setDefault() {
    const L::Manifest* m = selInstalled();
    if (!m) {
        setToast(selUsb() ? "Install it first" : "");
        return;
    }
    cfg_.defaultApp = m->id;
    cfg_.save();
    L::log("default app: " + m->id);
    rebuild(m->id);
    setToast("Default: " + m->name);
}

void App::scan() {
    cat_.scan();
    rebuild();
    int avail = 0, updates = 0;
    for (const auto& u : cat_.usb) {
        if (u.isLibrary()) continue;
        if (!cat_.findInstalled(u.id)) ++avail;
        else if (cat_.updateAvailable(u.id)) ++updates;
    }
    std::string t = cat_.mounts.empty() ? "No USB drive" : "USB: " + std::to_string(avail) + " new, " +
                                                              std::to_string(updates) + " update" + (updates == 1 ? "" : "s");
    if (!cfg_.server.empty()) t += " (app server not supported yet)";
    if (!cat_.problems.empty()) {
        t += ", " + std::to_string(cat_.problems.size()) + " unreadable";
        for (auto& p : cat_.problems) L::log("scan: " + p);
    }
    setToast(t, 3500);
}

void App::startRearrange() {
    const L::Manifest* m = selInstalled();
    if (!m || m->system || m->id == cfg_.defaultApp) {
        setToast(m ? (m->system ? "This entry stays on top" : "The default app is pinned") : "");
        return;
    }
    rearranging_ = true;
    dirty_ = true;
}

void App::moveRearrange(int d) {
    const int t = sel_ + d;
    if (t < 0 || t >= int(rows_.size())) return;
    const Row& r = rows_[size_t(t)];
    if (r.kind != Row::Installed) return;
    const L::Manifest* m = cat_.findInstalled(r.id);
    if (!m || m->system || m->id == cfg_.defaultApp) return;  // can't pass the pinned entries
    std::swap(rows_[size_t(t)], rows_[size_t(sel_)]);
    sel_ = t;
    // order = the movable rows as shown, with the default app kept at its previous index
    std::vector<std::string> order;
    for (const auto& row : rows_)
        if (row.kind == Row::Installed) {
            const L::Manifest* a = cat_.findInstalled(row.id);
            if (a && !a->system && a->id != cfg_.defaultApp) order.push_back(a->id);
        }
    auto it = std::find(cfg_.order.begin(), cfg_.order.end(), cfg_.defaultApp);
    if (it != cfg_.order.end()) {
        const size_t idx = std::min(size_t(it - cfg_.order.begin()), order.size());
        order.insert(order.begin() + long(idx), cfg_.defaultApp);
    }
    cfg_.order = order;
    dirty_ = true;
}

// ---- options -------------------------------------------------------------------------------------

std::vector<std::pair<std::string, std::string>> App::optionRows() const {
    int libs = 0, services = 0;
    for (const auto& m : cat_.installed) {
        libs += m.isLibrary();
        services += int(m.services.size());
    }
    return {
        {"Default app timeout", cfg_.timeout ? std::to_string(cfg_.timeout) + " s" : "never"},
        {"Fast boot", cfg_.fastBoot ? "on" : "off"},
        {"App server", cfg_.server.empty() ? "not set" : cfg_.server},
        {"Installed libraries", std::to_string(libs)},
        {"Boot services", std::to_string(services)},
        {"Launcher", cat_.usbLauncherVersion.empty() ? "v" + kVersion + " (up to date)"
                                                    : "v" + kVersion + "  >  v" + cat_.usbLauncherVersion + " on USB"},
        {"Log", ""},
        {"Restore factory boot", ""},
    };
}

std::string App::optionHelp(int i) const {
    switch (i) {
    case kOptTimeout: return "How long the menu waits at power-on before loading " + displayName(cfg_.defaultApp) + ".";
    case kOptFast: return "Load the default app at power-on without showing this menu. Hold CIRCLE while powering on to get here.";
    case kOptServer: return "Address of an app server to check for apps (reserved for a future version).";
    case kOptLibs: return "Libraries and other requirements installed by apps.";
    case kOptServices: return "Programs that apps added to the S-4's startup.";
    case kOptLauncher: return cat_.usbLauncherVersion.empty() ? "Insert a USB drive with a newer Launcher to update."
                                                             : "Install the Launcher from " + cat_.usbLauncherDir + ".";
    case kOptLog: return "Recent Launcher and install messages.";
    case kOptRestore: return "Boot straight into the S-4 app again, without the Launcher.";
    default: return "";
    }
}

void App::optionActivate() {
    switch (optSel_) {
    case kOptTimeout: {
        const int steps[] = {3, 5, 10, 0};
        int i = 0;
        while (i < 4 && steps[i] != cfg_.timeout) ++i;
        cfg_.timeout = steps[(i + 1) % 4];
        cfg_.save();
        break;
    }
    case kOptFast:
        cfg_.fastBoot = !cfg_.fastBoot;
        cfg_.save();
        break;
    case kOptServer:
        text_.begin("App server address", cfg_.server.empty() ? "http://" : cfg_.server, 200);
        onTextDone_ = [this](const std::string& s) {
            cfg_.server = s == "http://" ? "" : s;
            cfg_.save();
        };
        view_ = View::Text;
        break;
    case kOptLibs: view_ = View::Libraries; subSel_ = subTop_ = 0; break;
    case kOptServices: view_ = View::Services; subSel_ = subTop_ = 0; break;
    case kOptLog: loadLog(); view_ = View::Log; break;
    case kOptLauncher: {
        if (cat_.usbLauncherVersion.empty()) {
            setToast("No newer Launcher on USB");
            break;
        }
        Dialog d;
        d.title = "Update the Launcher to v" + cat_.usbLauncherVersion + "?";
        d.body = {"From " + cat_.usbLauncherDir + ". Installed apps and settings are kept.",
                  "The Launcher restarts afterwards."};
        d.labels = {"", "", "Update", "Cancel"};
        d.onButton = [this](int b) {
            if (b != 2) return;
            std::vector<std::string> tail;
            const std::string cmd = "sh " + L::shellQuote(cat_.usbLauncherDir + "/install.sh") + " --from-launcher";
            if (runCommand(cmd, "Updating the Launcher", &tail)) {
                L::log("restarting after self-update");
                scr_.close();
                execl((L::rootDir() + "/bin/launcher").c_str(), "launcher", static_cast<char*>(nullptr));
                L::log(std::string("re-exec failed: ") + strerror(errno));
                quit_ = true;
            } else {
                info("Launcher update failed", tail, kRed);
            }
        };
        showDialog(d);
        break;
    }
    case kOptRestore: {
        Dialog d;
        d.title = "Restore factory boot?";
        d.body = {"The S-4 will start its own app directly at power-on, without this menu.",
                  "The Launcher's files stay in " + L::rootDir() +
                      "; run the USB installer again to bring the menu back.",
                  "The S-4 app starts now."};
        d.labels = {"", "", "Restore", "Cancel"};
        d.titleColor = kAmber;
        d.onButton = [this](int b) {
            if (b != 2) return;
            std::vector<std::string> tail;
            if (runCommand("sh " + L::shellQuote(L::rootDir() + "/uninstall.sh"), "Restoring factory boot", &tail)) {
                if (auto* f = cat_.findInstalled("factory")) launchNow(*f);
                else quit_ = true;
            } else {
                info("Could not restore factory boot", tail, kRed);
            }
        };
        showDialog(d);
        break;
    }
    default: break;
    }
    dirty_ = true;
}

void App::loadLog() {
    logLines_.clear();
    std::ifstream f(L::rootDir() + "/log/launcher.log");
    std::string l;
    std::deque<std::string> last;
    while (std::getline(f, l)) {
        if (l.size() > 20 && l[4] == '-' && l[10] == ' ') l = l.substr(11);  // drop the date, keep the time
        last.push_back(l);
        if (last.size() > 300) last.pop_front();
    }
    logLines_.assign(last.begin(), last.end());
    if (logLines_.empty()) logLines_.push_back("(empty)");
    subSel_ = int(logLines_.size()) - 1;
}

// ---- input ---------------------------------------------------------------------------------------

Labels App::labels() const {
    const bool mod = scr_.panel.held(Button::Mod);
    if (dlg_.open) return dlg_.labels;
    switch (view_) {
    case View::List:
        if (rearranging_) return {"Move up", "Move down", "", "Rearrange"};
        if (mod) return {"Scan", "Set default", "Remove", "Rearrange"};
        return {"Up", "Down", selUsb() ? "Install" : "Load", "Options"};
    case View::Options: {
        const char* act = "";
        switch (optSel_) {
        case kOptTimeout: case kOptFast: act = "Change"; break;
        case kOptServer: act = "Edit"; break;
        case kOptLibs: case kOptServices: case kOptLog: act = "Open"; break;
        case kOptLauncher: act = cat_.usbLauncherVersion.empty() ? "" : "Update"; break;
        case kOptRestore: act = "Restore"; break;
        }
        return {"Up", "Down", act, "Back"};
    }
    case View::Libraries: {
        std::vector<const L::Manifest*> libs;
        for (const auto& m : cat_.installed)
            if (m.isLibrary()) libs.push_back(&m);
        const bool unused = subSel_ < int(libs.size()) && cat_.users(libs[size_t(subSel_)]->id).empty();
        return {"Up", "Down", unused ? "Remove" : "", "Back"};
    }
    case View::Services: case View::Log: return {"Up", "Down", "", "Back"};
    case View::Text: return text_.labels(mod);
    }
    return {};
}

void App::onDialogButton(int b) {
    if (dlg_.labels[size_t(b)].empty()) return;
    auto cb = dlg_.onButton;
    dlg_.open = false;
    dirty_ = true;
    if (cb) cb(b);
}

void App::onInput(const InputEvent& e) {
    cancelCountdown();
    const bool mod = scr_.panel.held(Button::Mod) || kbMod_;
    if (e.type == InputEvent::ButtonDown || e.type == InputEvent::ButtonUp) {
        if (e.id == uint8_t(Button::Mod)) dirty_ = true;  // footer changes
    }
    if (dlg_.open) {
        dlg_.deadline = 0;  // any input stops a dialog countdown
        if (e.type == InputEvent::ButtonDown) {
            const Button b = Button(e.id);
            if (b == Button::Triangle) onDialogButton(0);
            else if (b == Button::Square) onDialogButton(1);
            else if (b == Button::Hexagon) onDialogButton(2);
            else if (b == Button::Circle) onDialogButton(3);
        } else if (e.is(InputEvent::KnobDown, Knob::Select) && !dlg_.labels[2].empty()) {
            onDialogButton(2);
        }
        dirty_ = true;
        return;
    }
    switch (view_) {
    case View::List: {
        if (e.is(InputEvent::Turn, Knob::Select)) {
            if (rearranging_) moveRearrange(e.delta);
            else moveSel(e.delta);
        } else if (e.is(InputEvent::KnobDown, Knob::Select)) {
            if (!rearranging_) activate();
        } else if (e.is(InputEvent::ButtonUp, Button::Circle) && rearranging_) {
            rearranging_ = false;
            cfg_.save();
            L::log("app order saved");
            setToast("Order saved");
        } else if (e.type == InputEvent::ButtonDown) {
            const Button b = Button(e.id);
            if (rearranging_) {
                if (b == Button::Triangle) moveRearrange(-1);
                else if (b == Button::Square) moveRearrange(+1);
            } else if (mod) {
                if (b == Button::Triangle) scan();
                else if (b == Button::Square) setDefault();
                else if (b == Button::Hexagon) removePrompt();
                else if (b == Button::Circle) startRearrange();
            } else {
                if (b == Button::Triangle) moveSel(-1);
                else if (b == Button::Square) moveSel(+1);
                else if (b == Button::Hexagon) activate();
                else if (b == Button::Circle) {
                    view_ = View::Options;
                    optSel_ = 0;
                }
            }
        }
        break;
    }
    case View::Options: {
        int d = 0;
        if (e.is(InputEvent::Turn, Knob::Select)) d = e.delta;
        else if (e.is(InputEvent::ButtonDown, Button::Triangle)) d = -1;
        else if (e.is(InputEvent::ButtonDown, Button::Square)) d = +1;
        else if (e.is(InputEvent::ButtonDown, Button::Hexagon) || e.is(InputEvent::KnobDown, Knob::Select)) optionActivate();
        else if (e.is(InputEvent::ButtonDown, Button::Circle)) view_ = View::List;
        if (d) optSel_ = std::clamp(optSel_ + d, 0, kOptCount - 1);
        break;
    }
    case View::Libraries: case View::Services: case View::Log: {
        int d = 0;
        if (e.is(InputEvent::Turn, Knob::Select)) d = e.delta;
        else if (e.is(InputEvent::ButtonDown, Button::Triangle)) d = -1;
        else if (e.is(InputEvent::ButtonDown, Button::Square)) d = +1;
        else if (e.is(InputEvent::ButtonDown, Button::Circle)) view_ = View::Options;
        else if (view_ == View::Libraries && e.is(InputEvent::ButtonDown, Button::Hexagon)) {
            std::vector<const L::Manifest*> libs;
            for (const auto& m : cat_.installed)
                if (m.isLibrary()) libs.push_back(&m);
            if (subSel_ < int(libs.size()) && cat_.users(libs[size_t(subSel_)]->id).empty()) {
                const std::string id = libs[size_t(subSel_)]->id, name = libs[size_t(subSel_)]->name;
                Dialog dd;
                dd.title = "Remove " + name + "?";
                dd.body = {"No installed app needs it."};
                dd.labels = {"", "", "Remove", "Cancel"};
                dd.onButton = [this, id, name](int b) {
                    if (b != 2) return;
                    std::vector<std::string> tail;
                    if (!runPkg({"remove", id}, "Removing " + name, &tail)) info("Could not remove " + name, tail, kRed);
                    view_ = View::Libraries;
                    subSel_ = 0;
                };
                showDialog(dd);
            }
        }
        subSel_ = std::max(0, subSel_ + d);
        break;
    }
    case View::Text: {
        const auto r = text_.handle(e, mod);
        if (r == TextEntry::Done && onTextDone_) onTextDone_(text_.text());
        if (r != TextEntry::None) view_ = View::Options;
        break;
    }
    }
    dirty_ = true;
}

void App::onKey(const KeyEvent& k) {
    cancelCountdown();
    dirty_ = true;
    if (view_ == View::Text && !dlg_.open) {
        const auto r = text_.handleKey(k);
        if (r == TextEntry::Done && onTextDone_) onTextDone_(text_.text());
        if (r != TextEntry::None) view_ = View::Options;
        return;
    }
    // arrows / Enter / Escape mirror the panel; F1-F4 are the shape buttons, with Shift they are MOD + shape
    auto ev = [&](InputEvent::Type t, uint8_t id, int8_t d = 0) { onInput({t, id, d}); };
    if (rearranging_ && (k.code == KEY_F4 || k.code == KEY_ENTER || k.code == KEY_ESC)) {
        ev(InputEvent::ButtonUp, uint8_t(Button::Circle));  // Shift+F4 starts rearranging, F4 drops
        return;
    }
    if (k.code >= KEY_F1 && k.code <= KEY_F4) {
        kbMod_ = k.shift;
        ev(InputEvent::ButtonDown, uint8_t(uint8_t(Button::Triangle) + (k.code - KEY_F1)));
        kbMod_ = false;
        return;
    }
    switch (k.code) {
    case KEY_UP: ev(InputEvent::ButtonDown, uint8_t(Button::Triangle)); break;
    case KEY_DOWN: ev(InputEvent::ButtonDown, uint8_t(Button::Square)); break;
    case KEY_ENTER: case KEY_KPENTER: ev(InputEvent::ButtonDown, uint8_t(Button::Hexagon)); break;
    case KEY_ESC: case KEY_O: ev(InputEvent::ButtonDown, uint8_t(Button::Circle)); break;
    default: break;
    }
}

// ---- drawing -------------------------------------------------------------------------------------

void App::draw() {
    Canvas& c = scr_.canvas;
    c.clear(kBg);
    switch (view_) {
    case View::List: drawList(); break;
    case View::Options: drawOptions(); break;
    case View::Libraries: case View::Services: case View::Log: drawSub(); break;
    case View::Text: text_.draw(c, scr_.font, scr_.panel.held(Button::Mod)); break;
    }
    if (dlg_.open) {
        std::vector<std::string> body = dlg_.body;
        if (dlg_.deadline && !dlg_.countdown.empty()) {
            char b[128];
            snprintf(b, sizeof b, dlg_.countdown.c_str(), int((dlg_.deadline - nowMs() + 999) / 1000));
            body.push_back(b);
        }
        drawDialog(c, scr_.font, dlg_.title, body, dlg_.titleColor);
    }
    const Labels lb = labels();
    if (view_ != View::Text || dlg_.open) {
        c.fill(0, kFooterY, Canvas::kW, kFooterH, kBg);
        drawFooter(c, scr_.font, lb);
    }
    scr_.footerLeds(lb, scr_.panel.held(Button::Mod));
    scr_.present();
}

void App::drawList() {
    Canvas& c = scr_.canvas;
    Font& f = scr_.font;
    // header: name + version; right: countdown, toast or USB status
    const int x = c.text(f, 4, 38, "Launcher", kTitlePx, kFg);
    c.text(f, x + 12, 38, "v" + kVersion, kSmallPx, kDim);
    std::string right;
    uint32_t rc = kDim;
    if (bootDeadline_) {
        right = displayName(cfg_.defaultApp) + " in " + std::to_string(int((bootDeadline_ - nowMs() + 999) / 1000)) + " s";
        rc = kAmber;
    } else if (nowMs() < toastUntil_ && !toast_.empty()) {
        right = toast_;
        rc = kFg;
    } else if (!cat_.mounts.empty()) {
        right = "USB drive connected";
    }
    if (!right.empty()) c.text(f, Canvas::kW - 4 - f.width(right, kSmallPx), 36, right, kSmallPx, rc);
    c.hline(0, kHeaderH - 6, Canvas::kW, kFaint);

    const int visible = (kDescY - 34 - kListY) / kRowH;
    if (sel_ < top_) top_ = sel_;
    if (sel_ >= top_ + visible) top_ = sel_ - visible + 1;
    if (top_ > 0 && sel_ - 1 < top_ && rows_[size_t(top_ - 1)].kind == Row::Header) --top_;  // keep header visible
    top_ = std::max(0, std::min(top_, int(rows_.size()) - visible));
    for (int i = top_; i < int(rows_.size()) && i < top_ + visible; ++i) {
        const Row& r = rows_[size_t(i)];
        const int y = kListY + (i - top_) * kRowH;
        if (r.kind == Row::Header) {
            c.text(f, 12, y + 36, "INSTALL FROM USB", kSmallPx, kDim);
            c.hline(12 + f.width("INSTALL FROM USB", kSmallPx) + 14, y + 28, Canvas::kW - 40 - f.width("INSTALL FROM USB", kSmallPx), kFaint);
            continue;
        }
        const bool on = i == sel_;
        const L::Manifest* m = r.kind == Row::Installed ? cat_.findInstalled(r.id) : cat_.findUsb(r.id);
        if (!m) continue;
        uint32_t fg = kFg;
        if (on && rearranging_) {
            c.rect(0, y + 3, Canvas::kW, kRowH - 6, kFg, 2);
        } else if (on) {
            c.fillRounded(0, y + 3, Canvas::kW, kRowH - 6, 4, kHiBg);
            fg = kHiFg;
        }
        const uint32_t dim = on && !rearranging_ ? rgb(70, 70, 70) : kDim;
        // right side: version, tags
        std::string tag;
        if (r.kind == Row::Usb) tag = "v" + m->version + "  install";
        else if (m->system) tag = m->id == cfg_.defaultApp ? "default" : "";
        else tag = (m->id == cfg_.defaultApp ? "default   v" : "v") + m->version;
        const int tagW = tag.empty() ? 0 : f.width(tag, kSmallPx);
        if (!tag.empty()) c.text(f, Canvas::kW - 16 - tagW, y + 34, tag, kSmallPx, dim);
        const std::string name = f.fit(m->name, kItemPx, Canvas::kW - 80 - tagW);
        const int nx = c.text(f, 16, y + 36, name, kItemPx, fg);
        if (r.kind == Row::Installed && cat_.updateAvailable(m->id)) c.disc(nx + 16, y + kRowH / 2, 7, kGreen);
    }
    if (top_ > 0) c.text(f, Canvas::kW - 30, kListY + 4, "^", kSmallPx, kDim);
    if (top_ + visible < int(rows_.size())) c.text(f, Canvas::kW - 30, kDescY - 34, "v", kSmallPx, kDim);

    // description of the highlighted entry
    std::string desc;
    uint32_t dc = kDim;
    if (rearranging_) {
        desc = "Turn SELECT or use TRIANGLE / SQUARE to move. Release CIRCLE to drop.";
    } else if (auto* m = selInstalled()) {
        if (cat_.updateAvailable(m->id)) {
            desc = "Update on USB: v" + m->version + "  >  v" + cat_.findUsb(m->id)->version;
            dc = kGreen;
        } else {
            desc = m->description;
        }
    } else if (auto* u = selUsb()) {
        desc = u->description;
    }
    if (!desc.empty()) c.text(f, 8, kDescY, f.fit(desc, kSmallPx, Canvas::kW - 16), kSmallPx, dc);
}

void App::drawOptions() {
    Canvas& c = scr_.canvas;
    Font& f = scr_.font;
    drawHeader(c, f, "Options", "Launcher v" + kVersion);
    const auto rows = optionRows();
    for (int i = 0; i < int(rows.size()); ++i) {
        const int y = kListY + i * kRowH;
        const bool on = i == optSel_;
        if (on) c.fillRounded(0, y + 3, Canvas::kW, kRowH - 6, 4, kHiBg);
        const uint32_t fg = on ? kHiFg : kFg;
        const std::string& v = rows[size_t(i)].second;
        const int vw = std::min(f.width(v, kSmallPx + 2), 460);
        c.text(f, 16, y + 36, rows[size_t(i)].first, kItemPx, fg);
        if (!v.empty())
            c.text(f, Canvas::kW - 16 - vw, y + 34, f.fit(v, kSmallPx + 2, 460), kSmallPx + 2,
                   i == kOptLauncher && !cat_.usbLauncherVersion.empty() ? (on ? rgb(0, 120, 50) : kGreen) : (on ? rgb(60, 60, 60) : kDim));
    }
    c.text(f, 8, kDescY, f.fit(optionHelp(optSel_), kSmallPx, Canvas::kW - 16), kSmallPx, kDim);
}

void App::drawSub() {
    Canvas& c = scr_.canvas;
    Font& f = scr_.font;
    std::vector<std::pair<std::string, std::string>> rows;
    std::string title, empty;
    int px = kItemPx, rowH = kRowH;
    if (view_ == View::Libraries) {
        title = "Installed libraries";
        empty = "No libraries installed.";
        for (const auto& m : cat_.installed) {
            if (!m.isLibrary()) continue;
            const auto u = cat_.users(m.id);
            std::string who;
            for (auto& o : u) who += (who.empty() ? "" : ", ") + o;
            rows.push_back({m.name + "  v" + m.version, u.empty() ? "unused" : "used by " + who});
        }
    } else if (view_ == View::Services) {
        title = "Boot services";
        empty = "No apps have added boot services.";
        for (const auto& m : cat_.installed)
            for (const auto& s : m.services) rows.push_back({s, "from " + m.name});
    } else {
        title = "Log";
        px = kSmallPx - 2;
        rowH = 30;
        for (const auto& l : logLines_) rows.push_back({l, ""});
    }
    drawHeader(c, f, title);
    if (rows.empty()) {
        c.text(f, 16, kListY + 40, empty, kSmallPx, kDim);
        return;
    }
    subSel_ = std::min(subSel_, int(rows.size()) - 1);
    const int visible = (kFooterY - 10 - kListY) / rowH;
    if (subSel_ < subTop_) subTop_ = subSel_;
    if (subSel_ >= subTop_ + visible) subTop_ = subSel_ - visible + 1;
    for (int i = subTop_; i < int(rows.size()) && i < subTop_ + visible; ++i) {
        const int y = kListY + (i - subTop_) * rowH;
        const bool on = i == subSel_ && view_ != View::Log;
        if (on) c.fillRounded(0, y + 3, Canvas::kW, rowH - 6, 4, kHiBg);
        const auto& [a, b] = rows[size_t(i)];
        const int bw = b.empty() ? 0 : std::min(f.width(b, kSmallPx), 420);
        c.text(f, 16, y + rowH * 7 / 10, f.fit(a, px, Canvas::kW - 48 - bw), px, on ? kHiFg : kFg);
        if (!b.empty()) c.text(f, Canvas::kW - 16 - bw, y + rowH * 7 / 10, f.fit(b, kSmallPx, 420), kSmallPx, on ? rgb(60, 60, 60) : kDim);
    }
}

// ---- main loop -----------------------------------------------------------------------------------

int App::run(bool boot, const std::string& launchId) {
    cfg_.load();
    cat_.scan();
    for (auto& p : cat_.problems) L::log("scan: " + p);
    L::log("start v" + kVersion + (boot ? " (boot)" : "") + ", " + std::to_string(cat_.installed.size()) +
           " installed, " + std::to_string(cat_.usb.size()) + " on USB");

    if (boot && cfg_.fastBoot) {  // load the default app directly unless CIRCLE is held
        Panel p;
        std::string err;
        bool circle = false;
        if (p.open(&err)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(60));
            circle = p.held(Button::Circle);
            p.close();
        }
        const L::Manifest* def = cat_.findInstalled(cfg_.defaultApp);
        if (!def) def = cat_.findInstalled("factory");
        if (def && !circle) {
            L::log("fast boot: " + def->id);
            launchNow(*def);
            if (quit_) return exitCode_;
            boot = false;  // a foreground app returned: show the menu
        } else if (circle) {
            L::log("fast boot skipped (CIRCLE held)");
            boot = false;
        }
    }
    if (!launchId.empty()) {  // launcher-ctl launch ID (from another app or a hotkey)
        if (auto* m = cat_.findInstalled(launchId)) {
            L::log("launch request: " + launchId);
            launchNow(*m);
            if (quit_) return exitCode_;
            boot = false;
        } else {
            L::log("launch request for unknown app " + launchId);
        }
    }
    if (!scr_.panel.isOpen() && !openScreen()) {
        // no display: fall back to the factory app so the S-4 stays usable
        if (auto* f = cat_.findInstalled("factory")) launchNow(*f);
        return 1;
    }
    rebuild(cfg_.defaultApp);
    if (boot && cfg_.timeout > 0) bootDeadline_ = nowMs() + cfg_.timeout * 1000;

    std::vector<KeyEvent> keys;
    while (!quit_ && !gTerm) {
        InputEvent e;
        while (!quit_ && scr_.panel.isOpen() && scr_.panel.poll(e)) onInput(e);
        keys.clear();
        scr_.keyboard.poll(keys);
        for (const auto& k : keys)
            if (!quit_) onKey(k);
        if (quit_ || gTerm) break;
        if (gRequest) {  // launcher-ctl while the menu shows
            const std::string req = takeRequest();
            cancelCountdown();
            if (req.rfind("launch ", 0) == 0) {
                if (auto* m = cat_.findInstalled(req.substr(7))) launchNow(*m);
                continue;
            }
        }
        const int64_t t = nowMs();
        if (bootDeadline_ && t >= bootDeadline_) {
            bootDeadline_ = 0;
            launch(cfg_.defaultApp);
            continue;
        }
        if (dlg_.open && dlg_.deadline && t >= dlg_.deadline) {
            dlg_.deadline = 0;
            onDialogButton(dlg_.timeoutButton);
            continue;
        }
        if (t - lastMountCheck_ > 1000) {
            lastMountCheck_ = t;
            if (cat_.mountsChanged()) {
                const bool had = !cat_.mounts.empty();
                cat_.scan();
                rebuild();
                setToast(cat_.mounts.empty() ? "USB drive removed" : had ? "USB drives changed" : "USB drive connected");
            }
        }
        const int sec = int((bootDeadline_ ? bootDeadline_ : dlg_.deadline ? dlg_.deadline : 0) - t) / 1000;
        if (sec != lastSecondShown_) {
            lastSecondShown_ = sec;
            dirty_ = true;
        }
        if (toastUntil_ && t >= toastUntil_) {
            toastUntil_ = 0;
            dirty_ = true;
        }
        if (dirty_) {
            dirty_ = false;
            draw();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    if (gTerm) L::log("stopped by signal");
    scr_.close();
    return exitCode_;
}

// --splash: a message screen for the installer
int splash(const std::string& msg, int seconds) {
    Display d;
    Font f;
    std::string err;
    if (!f.load(Font::kDefaultPath, &err) || !d.open(&err)) return 1;
    Canvas c;
    c.clear(kBg);
    const int x = c.text(f, 4, 38, "Launcher", kTitlePx, kFg);
    c.text(f, x + 12, 38, "v" + kVersion, kSmallPx, kDim);
    c.hline(0, kHeaderH - 6, Canvas::kW, kFaint);
    int y = 240;
    for (const auto& l : wrap(f, msg, kItemPx, Canvas::kW - 120)) {
        c.text(f, (Canvas::kW - f.width(l, kItemPx)) / 2, y, l, kItemPx, kFg);
        y += 44;
    }
    d.present(c);
    const int64_t end = seconds > 0 ? nowMs() + seconds * 1000 : 0;
    while (!gTerm && (!end || nowMs() < end)) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    d.close();
    return 0;
}

}  // namespace

// The front-panel input service (s4-input) outlives the Launcher; if it runs already, the new one exits at once.
void startInputService() {
    const std::string bin = launcher::rootDir() + "/bin/s4-input";
    const pid_t pid = fork();
    if (pid == 0) {
        if (fork() != 0) _exit(0);  // init adopts it
        setsid();
        for (int sig = 1; sig < NSIG; ++sig) signal(sig, SIG_DFL);
        for (int fd = 3; fd < 1024; ++fd) close(fd);
        const int null = open("/dev/null", O_RDWR);
        for (int fd = 0; fd < 3; ++fd) dup2(null, fd);
        execl(bin.c_str(), "s4-input", "daemon", static_cast<char*>(nullptr));
        _exit(127);
    }
    if (pid > 0) waitpid(pid, nullptr, 0);
}

int main(int argc, char** argv) {
    bool boot = false;
    std::string splashText, launchId;
    int seconds = 0;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--boot") boot = true;
        else if (a == "--version") {
            printf("%s\n", kVersion.c_str());
            return 0;
        } else if (a == "--splash" && i + 1 < argc) splashText = argv[++i];
        else if (a == "--seconds" && i + 1 < argc) seconds = atoi(argv[++i]);
        else if (a == "--launch" && i + 1 < argc) launchId = argv[++i];
    }
    struct sigaction sa{};
    sa.sa_handler = onTerm;  // no SA_RESTART: waitpid returns on SIGTERM
    sigaction(SIGTERM, &sa, nullptr);
    sigaction(SIGINT, &sa, nullptr);
    struct sigaction su{};
    su.sa_handler = onRequest;  // no SA_RESTART: waitpid returns on SIGUSR1 too
    sigaction(SIGUSR1, &su, nullptr);
    signal(SIGPIPE, SIG_IGN);
    if (!splashText.empty()) return splash(splashText, seconds);

    const int lock = open("/var/run/launcher.lock", O_RDWR | O_CREAT | O_CLOEXEC, 0644);
    if (lock >= 0 && flock(lock, LOCK_EX | LOCK_NB) != 0) {
        fprintf(stderr, "launcher: already running\n");
        return 0;
    }
    startInputService();
    return App().run(boot, launchId);
}
