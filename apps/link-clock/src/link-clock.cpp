// link-clock: the Link Clock app's service. Joins an Ableton Link session and drives the S-4 app's clock through the MIDI
// hub (libs4midi.so), using only its public interface (S4MidiClient.h): owns the clock, injects 24 PPQN clock in phase
// with the Link beat, and Start/Stop from Link's start/stop sync. It also listens to the S-4 app's MIDI output and,
// with --follow, starts/stops the Link session when the S-4 sends Start/Stop.
//
// Licence: links Ableton Link (GPL-2.0-or-later), so this program is GPL-2.0-or-later (the rest of the repository is
// MIT). Built by apps/link-clock/build.sh.
//   link-clock [--quantum 4] [--follow] [--status FILE] [--verbose]
// --status FILE: rewritten twice a second with peers=, tempo=, playing=, hub= (0 when the MIDI hub isn't loaded in the
// S-4 app, so clock can't be delivered) and s4out= (clock ticks seen from the S-4 app's MIDI output).
#include <ableton/Link.hpp>

#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <thread>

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
}  // namespace

int main(int argc, char** argv) {
    double quantum = 4;
    bool follow = false, verbose = false;
    std::string statusPath;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--quantum" && i + 1 < argc) quantum = std::atof(argv[++i]);
        else if (a == "--follow") follow = true;
        else if (a == "--verbose") verbose = true;
        else if (a == "--status" && i + 1 < argc) statusPath = argv[++i];
        else {
            std::fprintf(stderr, "usage: link-clock [--quantum N] [--follow] [--status FILE] [--verbose]\n");
            return 2;
        }
    }
    signal(SIGINT, onSignal);
    signal(SIGTERM, onSignal);

    ableton::Link link(120.0);
    link.enableStartStopSync(true);
    link.enable(true);
    link.setNumPeersCallback([](std::size_t n) { std::printf("link: %zu peer(s)\n", n), std::fflush(stdout); });
    link.setTempoCallback([](double bpm) { std::printf("link: tempo %.2f\n", bpm), std::fflush(stdout); });

    s4midi::Injector inject;
    s4midi::Tap tap;
    s4midi::ClockOwner owner;
    if (!owner.acquire()) std::fprintf(stderr, "cannot take the clock (%s)\n", s4midi::ClockOwner::kPath);

    // The clock thread: one F8 per 1/24 beat, scheduled on Link's timeline so it stays in phase with the session.
    std::atomic<bool> delivering{true};
    std::thread clock([&] {
        bool wasPlaying = false;
        long lastTick = -1;
        uint64_t sent = 0, failed = 0;
        auto report = std::chrono::steady_clock::now();
        while (!quit) {
            const auto now = link.clock().micros();
            auto st = link.captureAppSessionState();
            const bool playing = st.isPlaying();
            const double beat = st.beatAtTime(now, quantum);
            const long tick = long(std::floor(beat * 24.0));
            // Start waits for a bar line of the Link session (Link quantises its own start the same way), so the
            // S-4's bar 1 lines up with the session's bar; the clock keeps running meanwhile.
            const bool atBar = st.phaseAtTime(now, quantum) < 0.02;
            if (playing != wasPlaying && (!playing || atBar)) {
                if (playing) {
                    inject.send(0xFA);
                    lastTick = tick;  // the first clock after Start is the next tick
                    std::printf("s4: start (beat %.3f)\n", beat);
                } else {
                    inject.send(0xFC);
                    std::printf("s4: stop\n");
                }
                std::fflush(stdout);
                wasPlaying = playing;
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
            const auto wait = at - link.clock().micros() - std::chrono::microseconds(300);
            if (wait > std::chrono::microseconds(0)) std::this_thread::sleep_for(std::min(wait, std::chrono::microseconds(5000)));
            else std::this_thread::sleep_for(std::chrono::microseconds(100));
        }
    });

    // The main thread: what the S-4 app sends out.
    uint64_t outClock = 0;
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
    auto writeStatus = [&] {
        if (statusPath.empty()) return;
        const auto st = link.captureAppSessionState();
        const std::string tmp = statusPath + ".tmp";
        {
            std::ofstream f(tmp);
            char tempo[32];
            std::snprintf(tempo, sizeof tempo, "%.1f", st.tempo());
            f << "peers=" << link.numPeers() << "\ntempo=" << tempo << "\nplaying=" << (st.isPlaying() ? 1 : 0)
              << "\nhub=" << (delivering ? 1 : 0) << "\ns4out=" << outClock << "\nfollow=" << (follow ? 1 : 0) << "\n";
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
        pollfd p{tap.fd(), POLLIN, 0};
        if (poll(&p, 1, 500) <= 0) continue;
        s4midi::Tap::Packet pkt;
        while (tap.receive(pkt)) {
            for (size_t i = 0; i < pkt.size; ++i) {
                const uint8_t c = pkt.data[i];
                if (c == 0xF8) { ++outClock; continue; }
                if (c == 0xFA || c == 0xFB || c == 0xFC) {
                    std::printf("s4 out (%c): %s\n", pkt.source, c == 0xFC ? "stop" : c == 0xFA ? "start" : "continue");
                    if (follow) {
                        auto st = link.captureAppSessionState();
                        st.setIsPlayingAndRequestBeatAtTime(c != 0xFC, link.clock().micros(), 0, quantum);
                        link.commitAppSessionState(st);
                    }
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
