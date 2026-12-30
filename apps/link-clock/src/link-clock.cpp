// link-clock: the Link Clock app's service. Joins an Ableton Link session and drives the S-4 app's clock through the MIDI
// hub (libs4midi.so), using only its public interface (S4MidiClient.h): owns the clock, injects 24 PPQN clock in phase
// with the Link beat, and Start/Stop from Link's start/stop sync. It also listens to the S-4 app's MIDI output and,
// when its Play button starts it, restarts it on the session's next bar line; with --follow, its Start/Stop also
// starts/stops the Link session.
//
// Licence: links Ableton Link (GPL-2.0-or-later), so this program is GPL-2.0-or-later (the rest of the repository is
// MIT). Built by apps/link-clock/build.sh.
//   link-clock [--quantum 4] [--follow] [--lead MS] [--status FILE] [--verbose]
// --lead MS: how much earlier than Link's beat the clock goes out, to make up for the S-4's audio delay (default 10).
// --status FILE: rewritten twice a second with peers=, tempo=, playing=, hub= (0 when the MIDI hub isn't loaded in the
// S-4 app, so clock can't be delivered), s4out= (clock ticks seen from the S-4 app's MIDI output) and blocked= (1 while
// another program owns the clock: nothing is sent then).
#include <ableton/Link.hpp>

#include <fcntl.h>
#include <ifaddrs.h>
#include <linux/i2c-dev.h>
#include <linux/i2c.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <set>
#include <string>
#include <thread>

#include "../../../lib/InputClient.h"
#include "../../midi-routing/src/S4MidiClient.h"

namespace {
std::atomic<bool> quit{false};
void onSignal(int) { quit = true; }

// The set of up, non-loopback interfaces with an IPv4 address ("wlan0=10.0.0.5 ..."): changes when Wi-Fi
// (re)connects or the address changes.
std::string networkKey() {
    std::string key;
    ifaddrs* list = nullptr;
    if (getifaddrs(&list) != 0) return key;
    for (ifaddrs* a = list; a; a = a->ifa_next) {
        if (!a->ifa_addr || a->ifa_addr->sa_family != AF_INET || (a->ifa_flags & IFF_LOOPBACK) ||
            !(a->ifa_flags & IFF_UP) || !(a->ifa_flags & IFF_RUNNING))
            continue;
        const auto ip = reinterpret_cast<sockaddr_in*>(a->ifa_addr)->sin_addr.s_addr;
        key += std::string(a->ifa_name) + "=" + std::to_string(ip) + " ";
    }
    freeifaddrs(list);
    return key;
}

// LINK AUDIO BRIDGE (another Launcher app that syncs the S-4 to Link) claims the clock in its own file, rewritten while
// it syncs. Two Link clocks at once make no sense, so this one steps aside.
bool linkBridgeActive() {
    std::ifstream f("/tmp/s4-link.clock-owner");
    uint64_t pid = 0, us = 0;
    if (!(f >> pid >> us) || !pid) return false;
    const uint64_t now = s4midi::monotonicNs() / 1000;
    return us <= now && now - us <= 3000000;
}

// Whether the S-4 is set to follow MIDI clock and Start/Stop (SYNC IN), and to send its own (SYNC OUT): its MIDI menu,
// read when changed.
class S4Settings {
public:
    bool synced(bool* changed) {
        struct stat s {};
        const time_t t = stat(kFile, &s) == 0 ? s.st_mtime : 0;
        *changed = t != seen_ || s.st_size != size_;
        if (!*changed) return synced_;
        seen_ = t;
        size_ = s.st_size;
        std::ifstream f(kFile);
        const std::string all((std::istreambuf_iterator<char>(f)), {});
        auto on = [&](const char* k) { return all.find("\"" + std::string(k) + "\":true") != std::string::npos; };
        synced_ = on("sync_in_enabled") && on("start_stop_enabled");
        sends_ = on("sync_out_enabled");
        return synced_;
    }
    bool sends() const { return sends_; }

private:
    static constexpr const char* kFile = "/data/settings.json";
    time_t seen_ = -1;
    off_t size_ = -1;
    bool synced_ = false, sends_ = false;
};

// Whether the S-4 app plays, from the light of its Play button, for when SYNC OUT is off. The light is steady while it
// is stopped and fades once per beat while it plays; the fade fills the beat at any tempo, and other buttons and pages
// don't change it (OS 2.2.0). Only reads the light controller, and only makes sense while the S-4 app is in front.
class PlayLight {
public:
    PlayLight() : fd_(open("/dev/i2c-6", O_RDWR | O_CLOEXEC)) {}
    ~PlayLight() {
        if (fd_ >= 0) close(fd_);
    }
    enum State { Unknown, Stopped, Playing };
    bool ok() const { return fd_ >= 0 && errors_ < 10; }
    State state() const { return state_; }
    bool fading() const { return moves_ > 0; }
    void reset() { state_ = Unknown, level_ = -1, moves_ = errors_ = 0; }
    // True if the light has moved twice since `ns`: the S-4 has started
    bool movedSince(uint64_t ns) const { return moves_ >= 2 && before_ > ns; }
    // `steadyNs`: how long the light has to stay the same to count as stopped. When the tempo drops, the S-4 waits for
    // the clock and the light freezes anywhere in its fade for up to a beat, so at another level than the one it had when
    // last stopped, it takes `otherNs` (that level changes with the brightness setting).
    void read(uint64_t now, uint64_t steadyNs, uint64_t otherNs) {
        uint8_t reg = 1 + 36, v[2];  // the green channel of PLAY (chip 0x33), 16 bits
        i2c_msg m[2] = {{0x33, 0, 1, &reg}, {0x33, I2C_M_RD, 2, v}};
        i2c_rdwr_ioctl_data d{m, 2};
        if (ioctl(fd_, I2C_RDWR, &d) != 2) {
            ++errors_;
            return;
        }
        errors_ = 0;
        const int level = v[0] | v[1] << 8;
        if (level != level_) {
            if (level_ >= 0) ++moves_, before_ = at_;
            level_ = level;
            at_ = now;
            if (moves_ >= 3) state_ = Playing;  // a single change is a brightness setting, not a beat
        } else if (now - at_ > (rest_ < 0 || level == rest_ ? steadyNs : otherNs)) {
            state_ = Stopped;
            rest_ = level;
            moves_ = 0;
        }
    }

private:
    int fd_, level_ = -1, rest_ = -1, moves_ = 0, errors_ = 0;
    uint64_t at_ = 0, before_ = 0;  // the last change, and the one before
    State state_ = Unknown;
};

void toast(const char* text) {
    const char* const argv[] = {"/opt/launcher/bin/s4-overlay", "toast", text, "-s", "1.2", nullptr};
    pid_t pid;
    posix_spawn(&pid, argv[0], nullptr, nullptr, const_cast<char**>(argv), environ);
}
}  // namespace

int main(int argc, char** argv) {
    double quantum = 4, leadMs = 10;  // the S-4's sound comes 10 ms after the clock: its audio buffer (2 x 256 frames)
    bool follow = false, verbose = false;
    std::string statusPath;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--quantum" && i + 1 < argc) quantum = std::atof(argv[++i]);
        else if (a == "--follow") follow = true;
        else if (a == "--lead" && i + 1 < argc) leadMs = std::clamp(std::atof(argv[++i]), -100.0, 100.0);
        else if (a == "--verbose") verbose = true;
        else if (a == "--status" && i + 1 < argc) statusPath = argv[++i];
        else {
            std::fprintf(stderr, "usage: link-clock [--quantum N] [--follow] [--lead MS] [--status FILE] [--verbose]\n");
            return 2;
        }
    }
    signal(SIGINT, onSignal);
    signal(SIGTERM, onSignal);
    signal(SIGCHLD, SIG_IGN);  // toasts aren't waited for

    ableton::Link link(120.0);
    link.enableStartStopSync(true);
    link.enable(true);
    link.setNumPeersCallback([](std::size_t n) { std::printf("link: %zu peer(s)\n", n), std::fflush(stdout); });
    link.setTempoCallback([](double bpm) { std::printf("link: tempo %.2f\n", bpm), std::fflush(stdout); });

    s4midi::Injector inject;
    s4midi::Tap tap;
    s4midi::ClockOwner owner;
    std::atomic<bool> blocked{true};  // no clock is sent until this program owns it
    auto claim = [&] {
        if (linkBridgeActive()) owner.release();
        const bool now = linkBridgeActive() || !owner.acquire();
        if (blocked.exchange(now) != now) std::printf(now ? "clock: another program owns it\n" : "clock: owned\n"), std::fflush(stdout);
    };
    claim();
    // The S-4's Play button starts it at once, wherever the session's bar is, and often with a two-beat count-in of its
    // own. So Link Clock claims the button from the input service while the S-4 is stopped, and `pending` starts it on
    // the next bar line. Without the service (or the S-4 app's hook) the S-4 starts by itself: then it is stopped right
    // away, which can be heard as a click.
    std::atomic<bool> pending{false};
    // The S-4 app repeats the Start and Stop it receives on its MIDI output, a Start even beats later. Its Play button
    // sends Stop while it runs, so a Start is its own only if it was stopped; no timing tells them apart.
    std::atomic<bool> s4Running{false};
    std::atomic<uint64_t> startedAt{0};  // when the last Start went out, until the S-4 is seen to follow it
    std::atomic<uint64_t> haltedAt{0};   // the last Stop, either way: a clock tick or two may still come after it
    std::atomic<uint64_t> sentStop{0};  // when a Stop went out whose repeat hasn't come yet
    std::atomic<bool> adoptStop{false};  // the S-4 stopped by itself and Link was told: don't send it back

    // The clock thread: one F8 per 1/24 beat, scheduled on Link's timeline so it stays in phase with the session.
    std::atomic<bool> delivering{true};
    const auto lead = std::chrono::microseconds(std::lround(leadMs * 1000));
    std::thread clock([&] {
        bool wasPlaying = false;
        long lastTick = -1;
        uint64_t sent = 0, failed = 0;
        auto report = std::chrono::steady_clock::now();
        while (!quit) {
            const auto now = link.clock().micros() + lead;  // everything below happens this much early
            auto st = link.captureAppSessionState();
            const bool playing = st.isPlaying();
            const double beat = st.beatAtTime(now, quantum);
            const long tick = long(std::floor(beat * 24.0));
            if (blocked) {
                lastTick = -1;
                wasPlaying = false;
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
                continue;
            }
            if (!playing && adoptStop.exchange(false)) wasPlaying = false;
            // Start waits for a bar line of the Link session (Link quantises its own start the same way), so the
            // S-4's bar 1 lines up with the session's bar; the clock keeps running meanwhile. Start goes out just before
            // the bar line's own clock tick: the first tick after Start is beat 1.
            const long perBar = std::max(1L, std::lround(quantum * 24.0));
            const bool atBar = tick != lastTick && tick % perBar == 0;
            const bool start = atBar && (pending || (playing && !wasPlaying));
            if (start || (!playing && wasPlaying)) {
                if (start) {
                    s4Running = true;
                    startedAt = s4midi::monotonicNs();
                    inject.send(0xFA);
                    std::printf("s4: start (beat %.3f)\n", beat);
                } else {
                    s4Running = false;
                    startedAt = 0;
                    sentStop = haltedAt = s4midi::monotonicNs();
                    inject.send(0xFC);
                    std::printf("s4: stop\n");
                }
                std::fflush(stdout);
                wasPlaying = playing;
                pending = false;
            }
            // Clock runs while stopped too, so the S-4 shows the session tempo before it starts.
            if (tick != lastTick) {
                if (lastTick >= 0 && tick - lastTick > 1 && verbose) std::printf("clock: skipped %ld ticks\n", tick - lastTick - 1);
                const bool ok = inject.send(0xF8);
                (ok ? sent : failed)++;
                delivering = ok;
                lastTick = tick;
            }
            if (verbose && std::chrono::steady_clock::now() - report > std::chrono::seconds(5)) {
                report = std::chrono::steady_clock::now();
                std::printf("clock: %llu sent, %llu not delivered, tempo %.2f, peers %zu\n", (unsigned long long)sent,
                            (unsigned long long)failed, st.tempo(), link.numPeers());
                std::fflush(stdout);
            }
            // sleep until just before the next tick (ticks are >= 10 ms apart up to 250 BPM)
            const double next = double(tick + 1) / 24.0;
            const auto at = st.timeAtBeat(next, quantum);
            const auto wait = at - lead - link.clock().micros() - std::chrono::microseconds(300);
            if (wait > std::chrono::microseconds(0)) std::this_thread::sleep_for(std::min(wait, std::chrono::microseconds(5000)));
            else std::this_thread::sleep_for(std::chrono::microseconds(100));
        }
    });

    // The main thread: what the S-4 app sends out.
    uint64_t outClock = 0, lastStart = 0, lastStop = 0, lastTickOut = 0;
    auto lastOutReport = std::chrono::steady_clock::now();
    auto lastStatus = std::chrono::steady_clock::time_point{};
    // Rejoining Link's multicast group. Linux announces a group membership to the network (IGMP) only when the group
    // is joined or the router asks. Routers that filter multicast by those announcements (IGMP snooping) never learn
    // about the S-4 if the join happened before Wi-Fi finished connecting (at boot) or Wi-Fi reconnected since, and
    // Link then finds no peers until the router is restarted. So Link is turned off and on (closing and reopening its
    // sockets, which joins again) a few seconds after the network changes, and every 30 s while there are no peers.
    using Clock = std::chrono::steady_clock;
    std::string net = networkKey();
    auto netChanged = Clock::now(), lastCheck = Clock::now(), lastRejoin = Clock::now();
    bool rejoinPending = true;  // once after start: the boot-time join may have gone out too early
    auto rejoin = [&](const char* why) {
        link.enable(false);
        link.enable(true);
        lastRejoin = Clock::now();
        std::printf("link: rejoined (%s)\n", why);
        std::fflush(stdout);
    };
    // The Play button: claimed while the S-4 is stopped, so its press comes here instead of to the S-4 app.
    s4input::Client input("Link Clock");
    S4Settings settings;
    PlayLight light;
    bool s4Front = false;     // the S-4 app is in front, so the light is its own
    bool useLight = false;    // SYNC OUT is off: the light tells whether it plays
    uint64_t playSeen = 0;    // the last press of Play that went to the S-4
    std::set<std::string> held;  // the buttons that are down
    uint64_t stopCheck = 0;   // Play was pressed to stop the S-4: see from the light that it did
    double topTempo = 0;      // to notice a tempo drop, and when it was
    uint64_t droppedAt = 0;
    bool claimed = false, asked = false, follows = true, passOn = false;
    auto askAgain = Clock::now(), letGo = Clock::time_point{};
    // Play was pressed while the S-4 was stopped: start on the next bar line, or, pressed again before that, don't.
    auto playPressed = [&] {
        const auto at = link.clock().micros();
        auto st = link.captureAppSessionState();
        if (pending.exchange(false)) {
            std::printf("s4: start cancelled\n");
            if (!follow || !st.isPlaying()) return false;
            st.setIsPlaying(false, at);
        } else {
            std::printf("s4: play, on the next bar\n");
            // Without peers nobody else has a bar line to wait for: it is put right here instead
            if (link.numPeers() == 0) st.requestBeatAtTime(0, at + std::chrono::milliseconds(30), quantum);
            if (follow) st.setIsPlaying(true, at);
            pending = true;
        }
        link.commitAppSessionState(st);
        return bool(pending);
    };
    auto linkStop = [&] {
        auto st = link.captureAppSessionState();
        if (!follow || !st.isPlaying()) return;
        adoptStop = true;
        st.setIsPlaying(false, link.clock().micros());
        link.commitAppSessionState(st);
    };
    // The S-4 started by itself (Play without the claim, MOD + PLAY): stop it and start on the next bar line instead
    auto ownStart = [&] {
        s4Running = false;
        sentStop = haltedAt = s4midi::monotonicNs();
        inject.send(0xFC);
        playPressed();
    };
    auto readLight = [&] {
        const uint64_t now = s4midi::monotonicNs();
        const double tempo = std::max(20.0, link.captureAppSessionState().tempo()), beatNs = 60e9 / tempo;
        if (tempo < topTempo * 0.98) droppedAt = now, topTempo = tempo;
        topTempo = std::max(topTempo, tempo);
        // Stopping Link stops everyone, so be sure about it, unless Play was just pressed
        const bool pressed = playSeen && now - playSeen < 1000000000ull;
        const auto was = light.state();
        const bool dropped = droppedAt && double(now - droppedAt) < beatNs * 2.5;
        const uint64_t otherNs = uint64_t(400e6 + beatNs * 3);
        light.read(now, dropped && !pressed ? otherNs : uint64_t((pressed ? 130e6 : 400e6) + beatNs * 0.1), otherNs);
        if (stopCheck) {
            if (light.state() == PlayLight::Stopped || s4Running || now - stopCheck > 3000000000ull) {
                stopCheck = 0;
            } else if (light.movedSince(stopCheck + 400000000ull)) {  // it still plays, but Link was told it stopped
                stopCheck = 0;
                sentStop = haltedAt = now;
                inject.send(0xFC);
                std::printf("s4 light: still playing; stopped it\n");
            }
        }
        if (startedAt && light.movedSince(startedAt + 20000000ull)) startedAt = 0, follows = true;
        if (light.state() == was) return;
        if (light.state() == PlayLight::Stopped) {
            if (startedAt || !s4Running.exchange(false)) return;
            haltedAt = now;
            std::printf("s4 light: stopped\n");
            if (!blocked) linkStop();
        } else if (!s4Running.exchange(true)) {
            std::printf("s4 light: playing\n");
            // Not known before (this program or the S-4 app has just started): leave it as it is
            if (was == PlayLight::Stopped && !blocked && follows) ownStart();
        }
    };
    auto serveInput = [&] {
        const auto now = Clock::now();
        bool fresh = false, changed = false;
        if (!input.connect(&fresh)) claimed = asked = s4Front = false;
        if (fresh) claimed = asked = s4Front = false, held.clear(), input.send("watch");
        for (std::string l; input.receive(l);) {
            if (l == "ok 1") claimed = asked;
            else if (l.rfind("front ", 0) == 0) s4Front = l == "front S4";
            else if (const size_t to = l.find(" to="); to != std::string::npos) {  // a watched button
                const bool down = l.rfind("down ", 0) == 0;
                const std::string b = l.substr(down ? 5 : 3, to - (down ? 5 : 3));
                if (down && b == "PLAY" && l.compare(to, 9, " to=front") == 0) {
                    playSeen = s4midi::monotonicNs();
                    // Play alone stops it. The light needs 0.2 s to show that, so tell Link now and check afterwards
                    if (useLight && s4Running && !startedAt && held.empty()) {
                        s4Running = false;
                        haltedAt = stopCheck = playSeen;
                        std::printf("s4: stopped by its Play button\n");
                        if (!blocked) linkStop();
                    }
                }
                if (down) held.insert(b);
                else held.erase(b);
            }
            else if (l.rfind("busy 1", 0) == 0) {
                std::printf("play button: %s\n", l.c_str());
                asked = claimed = false;
                askAgain = now + std::chrono::seconds(10);
            } else if (l.rfind("down PLAY claim=1", 0) == 0) {
                if (s4Running) {  // it has just started: this press means stop
                    s4Running = false;
                    startedAt = 0;
                    sentStop = haltedAt = s4midi::monotonicNs();
                    inject.send(0xFC);
                    linkStop();
                } else if (playPressed()) {
                    passOn = true;
                    const auto st = link.captureAppSessionState();
                    const double left = quantum - st.phaseAtTime(link.clock().micros(), quantum);
                    if (link.numPeers() && left * 60 / st.tempo() > 0.4) toast("Starting on the next bar");
                }
            }
        }
        const bool synced = settings.synced(&changed);
        if (changed) follows = true;
        const bool use = synced && !settings.sends() && s4Front && light.ok();
        if (use != useLight) useLight = use, light.reset(), stopCheck = 0;
        if (useLight) readLight();
        // A Start the S-4 didn't follow: its Play button must not seem dead, so give it the press and leave it alone
        if (const uint64_t t = startedAt; t && s4midi::monotonicNs() - t > 1500000000ull) {
            startedAt = 0;
            s4Running = false;
            if (follows) std::printf("s4: does not follow MIDI Start; leaving its Play button alone\n");
            follows = false;
            if (passOn && input.send("hold PLAY below")) letGo = now + std::chrono::milliseconds(80);
            passOn = false;
        }
        if (!pending && !startedAt) passOn = false;
        if (letGo != Clock::time_point{} && now >= letGo) input.send("hold - below"), letGo = {};
        // It sends clock all the while it plays (at 20 BPM every 125 ms), so silence means it is stopped
        if (synced && settings.sends() && s4Running && !startedAt && s4midi::monotonicNs() - std::max(lastTickOut, lastStart) > 1000000000ull) s4Running = false;
        const bool want = synced && (settings.sends() || (useLight && light.state() != PlayLight::Unknown)) && follows && !blocked && delivering && !s4Running;
        if (want != asked && (!want || now >= askAgain)) {
            input.send(want ? "claim 1 PLAY front=S4" : "release 1");
            asked = want;
            if (!want) claimed = false;
        }
    };
    auto writeStatus = [&] {
        if (statusPath.empty()) return;
        const auto st = link.captureAppSessionState();
        const std::string tmp = statusPath + ".tmp";
        {
            std::ofstream f(tmp);
            char tempo[32];
            std::snprintf(tempo, sizeof tempo, "%.1f", st.tempo());
            f << "peers=" << link.numPeers() << "\ntempo=" << tempo << "\nplaying=" << (st.isPlaying() ? 1 : 0)
              << "\nblocked=" << (blocked ? 1 : 0) << "\nhub=" << (delivering ? 1 : 0) << "\ns4out=" << outClock << "\nplay=" << (claimed ? 1 : 0) << "\nfollow=" << (follow ? 1 : 0) << "\n";
        }
        std::rename(tmp.c_str(), statusPath.c_str());
    };
    while (!quit) {
        if (std::chrono::steady_clock::now() - lastStatus > std::chrono::milliseconds(500)) {
            lastStatus = std::chrono::steady_clock::now();
            writeStatus();
        }
        if (Clock::now() - lastCheck > std::chrono::seconds(1)) {
            lastCheck = Clock::now();
            claim();
            const std::string k = networkKey();
            if (k != net) net = k, netChanged = Clock::now(), rejoinPending = true;
            if (rejoinPending && !net.empty() && Clock::now() - netChanged > std::chrono::seconds(5)) {
                rejoinPending = false;
                rejoin("network up");
            } else if (!net.empty() && link.numPeers() == 0 && Clock::now() - lastRejoin > std::chrono::seconds(30)) {
                rejoin("no peers");
            }
        }
        tap.renew();
        serveInput();
        pollfd p[2] = {{tap.fd(), POLLIN, 0}, {input.fd(), POLLIN, 0}};
        const bool fast = pending || letGo != Clock::time_point{} ||
                          (useLight && (s4Running || light.fading() || light.state() == PlayLight::Unknown));
        if (poll(p, 2, fast ? 20 : useLight ? 100 : 200) <= 0) continue;
        serveInput();
        s4midi::Tap::Packet pkt;
        while (tap.receive(pkt)) {
            for (size_t i = 0; i < pkt.size; ++i) {
                const uint8_t c = pkt.data[i];
                if (c == 0xF8) {  // sent only while it plays
                    ++outClock;
                    // two close together: it also sends a single one now and then while stopped (MOD + PLAY)
                    if (pkt.timeNs > haltedAt + 300000000ull && pkt.timeNs - lastTickOut < 200000000ull) s4Running = true;
                    lastTickOut = pkt.timeNs;
                    if (startedAt && pkt.timeNs > startedAt) startedAt = 0, follows = true;
                    continue;
                }
                if (c == 0xFA || c == 0xFB || c == 0xFC) {
                    std::printf("s4 out (%c): %s\n", pkt.source, c == 0xFC ? "stop" : c == 0xFA ? "start" : "continue");
                    if (startedAt && pkt.timeNs > startedAt) startedAt = 0, follows = true;  // it answers
                    uint64_t& last = c == 0xFC ? lastStop : lastStart;
                    const bool again = last && pkt.timeNs - last < 150000000ull;  // it sends one on each MIDI port
                    last = pkt.timeNs;
                    if (again) continue;
                    if (c == 0xFC) {
                        const uint64_t sent = sentStop.exchange(0);
                        if (sent && pkt.timeNs < sent + 500000000ull) continue;  // the repeat of the Stop it was sent
                        s4Running = false;
                        haltedAt = pkt.timeNs;
                        if (!blocked) linkStop();
                        continue;
                    }
                    if (s4Running.exchange(true) || blocked || !follows) continue;
                    ownStart();
                }
            }
            if (verbose) {
                std::string hex;
                char b[4];
                for (size_t i = 0; i < pkt.size && i < 12; ++i) {
                    if (pkt.data[i] == 0xF8) continue;
                    std::snprintf(b, sizeof b, "%02X ", pkt.data[i]);
                    hex += b;
                }
                if (!hex.empty()) std::printf("s4 out (%c): %s\n", pkt.source, hex.c_str());
            }
        }
        if (std::chrono::steady_clock::now() - lastOutReport > std::chrono::seconds(5) && outClock) {
            lastOutReport = std::chrono::steady_clock::now();
            std::printf("s4 out: %llu clock ticks so far\n", (unsigned long long)outClock);
        }
        std::fflush(stdout);
    }
    clock.join();
    owner.release();
    if (!statusPath.empty()) std::remove(statusPath.c_str());
    return 0;
}
