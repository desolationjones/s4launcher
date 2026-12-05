// audio-routing-service: keeps the USB audio channels connected as routing.conf says.
//
// A JACK client without audio ports or a process callback (no realtime cost). It reacts to port registrations
// and connection changes, so whenever the S-4 app (re)creates or reconnects its ports, the table is applied again a
// moment later. Waits for jackd and reconnects if jackd restarts. SIGHUP reloads routing.conf.
// Log: /tmp/audio-routing.log. Status for the UI: /tmp/audio-routing.status.
#include <jack/jack.h>
#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <deque>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "Bridge.h"
#include "Routing.h"

using namespace routing;
using Clock = std::chrono::steady_clock;

namespace {

std::atomic<bool> gQuit{false}, gReload{true}, gDirty{true}, gShutdown{false};
std::mutex gM;
std::condition_variable gCv;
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

void wake() {
    gDirty = true;
    gCv.notify_all();
}
void onSignal(int s) {
    if (s == SIGHUP) gReload = true, gDirty = true;
    else gQuit = true;
    // notify from a signal handler is not allowed: the main loop wakes at least every 500 ms
}
// JACK notification thread callbacks: only flag work for the main thread
void onPortReg(jack_port_id_t, int, void*) { wake(); }
void onPortConnect(jack_port_id_t, jack_port_id_t, int, void*) { wake(); }
void onShutdown(void*) {
    gShutdown = true;
    gCv.notify_all();
}

struct Status {
    std::string state = "waiting for JACK";
    int rules = 0, changes = 0, missing = 0;
    std::string lastChange, bridge;
    bool backoff = false;
};

void writeStatus(const Status& s) {
    const std::string tmp = std::string(kStatusFile) + ".tmp";
    if (FILE* f = fopen(tmp.c_str(), "w")) {
        fprintf(f, "state=%s\nrules=%d\nchanges=%d\nmissing=%d\nlast=%s\nbackoff=%d\nbridge=%s\npid=%d\n", s.state.c_str(),
                s.rules, s.changes, s.missing, s.lastChange.c_str(), s.backoff ? 1 : 0, s.bridge.c_str(), int(getpid()));
        fclose(f);
        rename(tmp.c_str(), kStatusFile);
    }
}

std::vector<std::string> connections(jack_client_t* c, jack_port_t* p) {
    std::vector<std::string> v;
    if (const char** a = jack_port_get_all_connections(c, p)) {
        for (int i = 0; a[i]; ++i) v.push_back(a[i]);
        jack_free(a);
    }
    return v;
}

std::set<std::string> gFailing;  // connections that failed: logged once per streak
int gFailed = 0;                 // failed connects in the current pass (retried shortly)

// Applies one rule: `usbPort` must be connected to exactly `want` ("-" = nothing).
// usbIsInput: usb-out ports are JACK inputs (source -> usb), usb-in ports are outputs (usb -> dest).
int enforce(jack_client_t* c, const std::string& usbPort, const std::string& want, bool usbIsInput, int& missing) {
    jack_port_t* p = jack_port_by_name(c, usbPort.c_str());
    if (!p) return 0;  // USB audio not running (yet)
    int n = 0;
    bool have = false;
    for (const auto& other : connections(c, p)) {
        if (other == want) {
            have = true;
            continue;
        }
        const int r = usbIsInput ? jack_disconnect(c, other.c_str(), usbPort.c_str())
                                 : jack_disconnect(c, usbPort.c_str(), other.c_str());
        logf("disconnect %s %s %s%s", other.c_str(), usbIsInput ? "->" : "<-", usbPort.c_str(), r ? " (failed)" : "");
        ++n;
    }
    if (want != "-" && !have) {
        if (!jack_port_by_name(c, want.c_str())) {
            ++missing;  // e.g. the S-4 app isn't running: connect when its ports appear
        } else {
            const int r = usbIsInput ? jack_connect(c, want.c_str(), usbPort.c_str())
                                     : jack_connect(c, usbPort.c_str(), want.c_str());
            const std::string key = want + "|" + usbPort;
            if (r && r != EEXIST) {  // e.g. a port that only just appeared: retried
                ++gFailed;
                if (gFailing.insert(key).second)
                    logf("connect %s %s %s failed, retrying", want.c_str(), usbIsInput ? "->" : "<-", usbPort.c_str());
            } else {
                logf("connect %s %s %s%s", want.c_str(), usbIsInput ? "->" : "<-", usbPort.c_str(),
                     gFailing.erase(key) ? " (after retrying)" : "");
                ++n;
            }
        }
    }
    return n;
}

}  // namespace

int main(int argc, char** argv) {
    const char* logPath = argc > 1 ? argv[1] : "/tmp/audio-routing.log";
    if (FILE* f = fopen(logPath, "a")) gLog = f;
    struct sigaction sa{};
    sa.sa_handler = onSignal;
    sigaction(SIGHUP, &sa, nullptr);
    sigaction(SIGTERM, &sa, nullptr);
    sigaction(SIGINT, &sa, nullptr);
    signal(SIGPIPE, SIG_IGN);
    jack_set_error_function([](const char*) {});  // "cannot connect to server" while waiting is expected
    jack_set_info_function([](const char*) {});

    const std::string conf = confPath();
    logf("start (pid %d), table %s", int(getpid()), conf.c_str());
    Table table;
    Status st;
    time_t confMtime = 0;
    jack_client_t* client = nullptr;
    auto nextTry = Clock::now();
    std::deque<Clock::time_point> recent;  // recent changes, to notice a tug of war with another program
    auto backoffUntil = Clock::now();
    int retryMs = 250;
    Bridge bridge;
    auto nextBridge = Clock::now();

    while (!gQuit) {
        // reload the table on SIGHUP or when the file changes
        struct stat sb{};
        const time_t mt = stat(conf.c_str(), &sb) == 0 ? sb.st_mtime : 0;
        if (gReload || mt != confMtime) {
            gReload = false;
            confMtime = mt;
            Table t;
            load(t, conf);
            if (!(t == table) || st.rules != int(t.out.size() + t.in.size())) {
                table = t;
                st.rules = int(table.out.size() + table.in.size());
                logf("table: %d rule(s)", st.rules);
                gDirty = true;
            }
        }
        // (re)connect to jackd
        if (gShutdown && client) {
            logf("jackd went away");
            jack_client_close(client);
            client = nullptr;
            gShutdown = false;
            st.state = "waiting for JACK";
        }
        if (!client && Clock::now() >= nextTry) {
            jack_status_t js;
            client = jack_client_open("audio-routing", JackNoStartServer, &js);
            if (client) {
                jack_set_port_registration_callback(client, onPortReg, nullptr);
                jack_set_port_connect_callback(client, onPortConnect, nullptr);
                jack_on_shutdown(client, onShutdown, nullptr);
                if (jack_activate(client) != 0) {
                    jack_client_close(client);
                    client = nullptr;
                } else {
                    logf("connected to jackd");
                    st.state = "running";
                    gDirty = true;
                }
            }
            if (!client) nextTry = Clock::now() + std::chrono::seconds(2);
        }
        // apply the table shortly after things settle
        if (client && gDirty && Clock::now() >= backoffUntil) {
            {
                std::unique_lock<std::mutex> lk(gM);
                gCv.wait_for(lk, std::chrono::milliseconds(150));  // let a burst of graph changes finish
            }
            gDirty = false;
            int n = 0;
            st.missing = 0;
            gFailed = 0;
            for (auto& [ch, src] : table.out) n += enforce(client, usbOut(ch), src, true, st.missing);
            for (auto& [ch, dst] : table.in) n += enforce(client, usbIn(ch), dst, false, st.missing);
            if (gFailed) {  // try again soon, backing off up to 5 s
                retryMs = std::min(retryMs * 2, 5000);
                backoffUntil = Clock::now() + std::chrono::milliseconds(retryMs);
                gDirty = true;
            } else {
                retryMs = 250;
            }
            if (n) {
                st.changes += n;
                char ts[16];
                const time_t t = time(nullptr);
                strftime(ts, sizeof ts, "%H:%M:%S", localtime(&t));
                st.lastChange = ts;
                const auto now = Clock::now();
                for (int i = 0; i < n; ++i) recent.push_back(now);
                while (!recent.empty() && now - recent.front() > std::chrono::seconds(10)) recent.pop_front();
                // something else keeps undoing the table: don't fight every moment. (Replugging a USB interface
                // restarts the USB bridge twice and the S-4 app reconnects each time: about 120 changes, so allow more.)
                if (recent.size() > 300) {
                    logf("more than 300 changes in 10 s: another program is changing the same connections; pausing 5 s");
                    backoffUntil = now + std::chrono::seconds(5);
                    st.backoff = true;
                    recent.clear();
                    gDirty = true;
                } else {
                    st.backoff = false;
                }
            }
        }
        if (Clock::now() >= nextBridge) {  // external USB interfaces: better bridge (see Bridge.h)
            nextBridge = Clock::now() + std::chrono::seconds(1);
            const std::string l = bridge.manage(table.betterBridge);
            if (!l.empty()) logf("%s", l.c_str());
            st.bridge = bridge.status();
        }
        writeStatus(st);
        std::unique_lock<std::mutex> lk(gM);
        gCv.wait_for(lk, std::chrono::milliseconds(500), [&] {
            return (gDirty.load() && Clock::now() >= backoffUntil) || gShutdown.load() || gQuit.load();
        });
    }
    if (client) jack_client_close(client);
    st.state = "stopped";
    writeStatus(st);
    logf("stop");
    return 0;
}
