#include "Bridge.h"

#include <dirent.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <tuple>

namespace routing {

namespace {

// Starts a bridge process from a clean slate. With system(), the bridge inherited the service's open JACK client
// socket and semaphores and its signal state, and a bridge started that way clicked about 13 times a second
// (measured); the same command started from a shell was clean.
int launch(const std::vector<std::string>& argv) {
    const pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        sigset_t none;
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, nullptr);
        for (int sig = 1; sig < NSIG; ++sig) signal(sig, SIG_DFL);
        for (int fd = 3; fd < 1024; ++fd) close(fd);
        setsid();
        std::vector<char*> a;
        for (const auto& s : argv) a.push_back(const_cast<char*>(s.c_str()));
        a.push_back(nullptr);
        execv(a[0], a.data());
        _exit(127);
    }
    int st = 0;
    waitpid(pid, &st, 0);  // start-stop-daemon -b returns at once
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

long long nowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

std::string readFile(const std::string& p) {
    std::ifstream f(p);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

std::string trim(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == ' ')) s.pop_back();
    return s;
}

// Highest "Channels:" in the Playback: or Capture: part of /proc/asound/cardN/stream0 (0 = direction absent).
int channels(int card, const std::string& section) {
    std::istringstream in(readFile("/proc/asound/card" + std::to_string(card) + "/stream0"));
    std::string line;
    bool inSection = false;
    int best = 0;
    while (std::getline(in, line)) {
        if (line == "Playback:" || line == "Capture:") inSection = line == section + ":";
        else if (inSection && line.find("Channels:") != std::string::npos) best = std::max(best, std::atoi(line.c_str() + line.find(':') + 1));
    }
    return best;
}

// The device rate for one direction: 48000 (JACK's rate on the S-4) if offered, else the highest offered rate.
// alsa_out must be told (-r): without it, it converted as if the device ran at 48 kHz (ratio 1.0 instead of 0.919
// for the OP-1 Field) and its drift correction never settled, constantly overfilling the device.
int rate(int card, const std::string& section) {
    std::istringstream in(readFile("/proc/asound/card" + std::to_string(card) + "/stream0"));
    std::string line;
    bool inSection = false;
    int best = 0;
    while (std::getline(in, line)) {
        if (line == "Playback:" || line == "Capture:") inSection = line == section + ":";
        else if (inSection && line.find("Rates:") != std::string::npos) {
            std::istringstream r(line.substr(line.find(':') + 1));
            std::string v;
            while (std::getline(r, v, ',')) {
                const int hz = std::atoi(v.c_str());
                if (hz == 48000) return 48000;
                best = std::max(best, hz);
            }
        }
    }
    return best ? best : 48000;
}

std::string argOf(const std::vector<std::string>& a, const std::string& opt) {
    for (size_t i = 0; i + 1 < a.size(); ++i)
        if (a[i] == opt) return a[i + 1];
    return "";
}

}  // namespace

std::vector<Bridge::Proc> Bridge::find(const std::string& name, const std::string& client) {
    std::vector<Proc> out;
    DIR* d = opendir("/proc");
    if (!d) return out;
    while (dirent* e = readdir(d)) {
        const int pid = std::atoi(e->d_name);
        if (pid <= 0) continue;
        // comm first: cheap, and avoids reading every process's command line each second
        if (trim(readFile("/proc/" + std::string(e->d_name) + "/comm")) != name) continue;
        const std::string raw = readFile("/proc/" + std::string(e->d_name) + "/cmdline");
        std::vector<std::string> args;
        for (size_t i = 0; i < raw.size();) {
            const size_t z = raw.find('\0', i);
            args.push_back(raw.substr(i, z == std::string::npos ? std::string::npos : z - i));
            if (z == std::string::npos) break;
            i = z + 1;
        }
        if (args.empty()) continue;
        const std::string base = args[0].substr(args[0].rfind('/') + 1);
        if (base != name) continue;
        args.erase(args.begin());
        if (argOf(args, "-j") == client) out.push_back({pid, args});
    }
    closedir(d);
    return out;
}

// Process start time in clock ticks since boot (field 22 of /proc/PID/stat).
static long long startTime(int pid) {
    const std::string st = readFile("/proc/" + std::to_string(pid) + "/stat");
    const size_t rp = st.rfind(')');
    if (rp == std::string::npos) return 0;
    std::istringstream in(st.substr(rp + 2));
    std::string f;
    for (int k = 3; k <= 22 && in >> f; ++k)
        if (k == 22) return std::atoll(f.c_str());
    return 0;
}

std::string Bridge::manage(bool enabled) {
    const long long t = nowMs();
    const auto ins = find("alsa_in", "usb-in"), outs = find("alsa_out", "usb-out");
    const Proc* in = ins.empty() ? nullptr : &ins[0];
    const Proc* out = outs.empty() ? nullptr : &outs[0];
    status_.clear();
    if (!in && !out) {
        firstSeen_.clear();
        return "";
    }
    const std::string dev = argOf((in ? in : out)->args, "-d");
    if (dev.rfind("hw:", 0) != 0) return "";
    const int card = std::atoi(dev.c_str() + 3);
    const std::string id = trim(readFile("/proc/asound/card" + std::to_string(card) + "/id"));
    if (id.empty() || id == "UAC2Gadget") return "";  // the S-4's own USB gadget: the factory bridge stays

    // A bridge we started is recognised by its arguments, without touching the sound card: reading
    // /proc/asound/cardN/stream0 every second disturbed the USB stream, so channel counts are read only when replacing.
    // -p 512 -n 3: JACK-sized periods (-p 256 -n 2) underran on the USB side with the OP-1 Field (about 4 clicks a
    // second, no JACK xruns); the factory -p 1024 -n 2 is clean too but has more latency.
    auto ours = [](const Proc* p) {
        return p && argOf(p->args, "-q") == "2" && argOf(p->args, "-p") == "512" && argOf(p->args, "-n") == "3" &&
               !argOf(p->args, "-r").empty();
    };
    auto desc = [&](const Proc* p, const char* dir) {
        return p ? std::string(dir) + " " + argOf(p->args, "-c") + " ch " +
                       (ours(p) ? argOf(p->args, "-r") + " Hz sinc" : "factory")
                 : "";
    };
    status_ = id + " " + dev + ": " + desc(in, "in") + (in && out ? ", " : "") + desc(out, "out");

    std::string log;
    if (!enabled) {
        firstSeen_.clear();
        if ((ours(in) || ours(out)) && !restoredFactory_) {  // turned off: S4-jack-utils restarts the factory bridge
            restoredFactory_ = true;
            launch({"/bin/sh", "-c", "/usr/bin/S4-jack-utils start >/dev/null 2>&1"});
            log = "bridge: back to the factory settings";
        }
        return log;
    }
    restoredFactory_ = false;
    // The output must start before the input: an alsa_out started while alsa_in runs left the OP-1 Field's input
    // with about 13 clicks a second (measured), and S4-jack-utils starts them the other way round.
    const bool badOrder = in && out && startTime(in->pid) < startTime(out->pid);
    if ((!in || ours(in)) && (!out || ours(out)) && !badOrder) {
        firstSeen_.clear();
        return "";
    }
    for (const Proc* p : {in, out})  // let S4-jack-utils finish first (it often runs twice in a row)
        if (p) firstSeen_.try_emplace(p->pid, t);
    for (const Proc* p : {in, out})
        if (p && t - firstSeen_[p->pid] < 2000) return "";
    for (const Proc* p : {in, out})
        if (p) kill(p->pid, SIGTERM);
    for (const Proc* p : {in, out})
        for (int i = 0; p && i < 20 && kill(p->pid, 0) == 0; ++i) usleep(50000);
    firstSeen_.clear();
    auto start = [&](const std::string& name, const std::string& client, int ch, int hz) {
        std::vector<std::string> cmd = {"/sbin/start-stop-daemon", "-b", "-S", "-m", "-p", "/var/run/" + name + ".pid",
                                        "-x", "/usr/bin/" + name, "--", "-j", client, "-d", dev, "-c", std::to_string(ch),
                                        "-r", std::to_string(hz), "-p", "512", "-n", "3", "-q", "2"};
        const int r = launch(cmd);
        log += (log.empty() ? "" : ", ") + name + " " + std::to_string(ch) + " ch at " + std::to_string(hz) + " Hz" +
               (r ? " (FAILED)" : "");
    };
    const int outCh = channels(card, "Playback"), inCh = channels(card, "Capture");
    if (outCh > 0) start("alsa_out", "usb-out", outCh, rate(card, "Playback"));
    usleep(300000);
    if (inCh > 0) start("alsa_in", "usb-in", inCh, rate(card, "Capture"));
    return "bridge on " + id + " (" + dev + ") restarted, output first, sinc resampling: " + log;
}

}  // namespace routing
