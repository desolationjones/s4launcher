// hotkeysd: runs actions for button chords pressed in any app that publishes the panel (s4ui apps, and the S-4 app
// when libs4hook.so is loaded). A chord fires when exactly its buttons have been held together for 0.4 s, once per
// press (all buttons must be released before it can fire again).
// Log: /tmp/hotkeys.log. Status for the settings screen: /tmp/hotkeys.status.
#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdarg>
#include <cstdio>
#include <ctime>
#include <thread>

#include "Hotkeys.h"
#include "Overlay.h"

namespace {

volatile sig_atomic_t gQuit = 0;
void onSignal(int) { gQuit = 1; }
FILE* gLog = stderr;

void logf(const char* fmt, ...) {
    char ts[16];
    const time_t t = time(nullptr);
    strftime(ts, sizeof ts, "%H:%M:%S", localtime(&t));
    fprintf(gLog, "%s ", ts);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(gLog, fmt, ap);
    va_end(ap);
    fputc('\n', gLog);
    fflush(gLog);
}

// Starts a command detached, in its own session, without our files or signal state.
void spawn(const std::string& cmd, const std::string& dir, const std::string& appId) {
    const pid_t pid = fork();
    if (pid != 0) return;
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
    setenv("LAUNCHER_ROOT", launcher::rootDir().c_str(), 1);
    execl("/bin/sh", "sh", "-c", cmd.c_str(), static_cast<char*>(nullptr));
    _exit(127);
}

std::string currentApp() {
    std::string id;
    if (FILE* f = fopen("/var/run/launcher.app", "r")) {
        char buf[64] = {0};
        if (fgets(buf, sizeof buf, f)) id = buf;
        fclose(f);
    }
    while (!id.empty() && (id.back() == '\n' || id.back() == ' ')) id.pop_back();
    return id;
}

}  // namespace

int main(int argc, char** argv) {
    if (FILE* f = fopen(argc > 1 ? argv[1] : "/tmp/hotkeys.log", "a")) gLog = f;
    signal(SIGTERM, onSignal);
    signal(SIGINT, onSignal);
    signal(SIGCHLD, SIG_IGN);  // actions are not waited for
    void* shm = s4ov::open(true);
    if (!shm) {
        logf("cannot open %s", s4ov::kPath);
        return 1;
    }
    logf("start (pid %d), config %s", int(getpid()), hotkeys::confPath().c_str());

    std::map<uint32_t, std::string> chords;  // mask -> action reference
    time_t confMtime = -1;
    uint8_t raw[6];
    int cnt[21]{};
    uint32_t stable = 0;     // debounced pressed set
    uint32_t candidate = 0;  // pressed set being timed
    uint64_t since = 0;
    bool armed = true, live = false;
    uint64_t lastStatus = 0, lastConfCheck = 0;
    std::string lastFired = "-";
    launcher::Catalog cat;
    cat.scan();

    while (!gQuit) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        const uint64_t t = s4ov::nowMs();
        if (t - lastConfCheck > 1000) {  // reload the chords when the settings screen saves them
            lastConfCheck = t;
            struct stat sb {};
            const time_t mt = stat(hotkeys::confPath().c_str(), &sb) == 0 ? sb.st_mtime : 0;
            if (mt != confMtime) {
                confMtime = mt;
                chords.clear();
                for (const auto& [k, v] : hotkeys::load()) chords[hotkeys::chordMask(k)] = v;
                cat.scan();
                logf("%zu chord(s) loaded", chords.size());
            }
        }
        const bool nowLive = s4ov::readPanel(shm, raw);
        if (nowLive != live) {
            live = nowLive;
            logf(live ? "panel live (publisher %u)" : "no app publishes the panel", s4ov::ld(s4ov::header(shm)->publisherPid));
            for (auto& c : cnt) c = 0;
            stable = candidate = 0;
            armed = true;
        }
        if (live) {
            for (int i = 0; i < 21; ++i) {  // debounce: 3 consecutive samples
                const bool d = s4ov::down(raw, s4ov::kButtonBits[i]);
                if (d == bool(stable >> i & 1)) cnt[i] = 0;
                else if (++cnt[i] >= 3) {
                    cnt[i] = 0;
                    stable ^= 1u << i;
                }
            }
            if (stable == 0) armed = true;
            if (stable != candidate) {
                candidate = stable;
                since = t;
            } else if (armed && stable && t - since >= 400) {
                auto it = chords.find(stable);
                if (it != chords.end()) {
                    armed = false;
                    const hotkeys::Resolved r = hotkeys::resolve(it->second, cat);
                    if (!r.ok) {
                        logf("chord %08x: unknown action %s", stable, it->second.c_str());
                        spawn(launcher::rootDir() + "/bin/s4-overlay toast 'Hotkey: action not available' -s 2", "/", "");
                    } else if (r.when == "running" && currentApp() != r.appId) {
                        logf("chord %08x: %s only works while that app runs", stable, r.label.c_str());
                        spawn(launcher::rootDir() + "/bin/s4-overlay toast " + launcher::shellQuote("Hotkey: " + r.label + " needs the app open") + " -s 2", "/", "");
                    } else {
                        logf("chord %08x: %s: %s", stable, it->second.c_str(), r.command.c_str());
                        lastFired = r.label;
                        if (it->second != "launcher:switcher")
                            spawn(launcher::rootDir() + "/bin/s4-overlay toast " + launcher::shellQuote("Hotkey: " + r.label) + " -s 1.5", "/", "");
                        spawn(r.command, r.dir, r.appId);
                    }
                }
            }
        }
        if (t - lastStatus > 1000) {
            lastStatus = t;
            if (FILE* f = fopen("/tmp/hotkeys.status.tmp", "w")) {
                fprintf(f, "state=running\npanel=%s\nchords=%zu\nlast=%s\npid=%d\n", live ? "live" : "none", chords.size(),
                        lastFired.c_str(), int(getpid()));
                fclose(f);
                rename("/tmp/hotkeys.status.tmp", "/tmp/hotkeys.status");
            }
        }
    }
    logf("stop");
    unlink("/tmp/hotkeys.status");
    return 0;
}
