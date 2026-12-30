// S4MidiClient.h: talk to the MIDI hub in the S-4 app (libs4midi.so, from MIDI Routing). MIT, header-only, no
// dependencies: copy it into your app. The protocol is described in docs/app-format.md, "MIDI in and out of the S-4
// app"; in short:
//  - Inject:  send complete MIDI messages, one per datagram, to the abstract unix socket "@s4-midi-inject". They go
//             into the S-4 app's DIN or USB input (MIDI Routing's setting).
//  - Tap:     bind your own socket, send any datagram to "@s4-midi-out" at least every 2 s, and receive a copy of
//             everything the S-4 app sends out of its MIDI ports: [version 1][source 'd'|'u'|'?'][u64 monotonic ns,
//             little-endian, taken just before the app's write][MIDI bytes as written].
//  - Clock:   while your process owns the clock (ClockOwner below), the hub drops MIDI clock, start, continue and
//             stop (F8 FA FB FC) from the S-4's physical MIDI inputs and from every other injector, so the S-4 app
//             follows only you.
//  - Load:    the hub is loaded into the S-4 app only while someone needs it: Bluetooth on in MIDI Routing, or an app
//             registered with "midi-routing-ctl hub-user add APPID" (remove it when off or uninstalled). It takes
//             effect the next time the S-4 app starts.
#pragma once

#include <fcntl.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace s4midi {

inline socklen_t abstractAddr(sockaddr_un& a, const char* name) {  // name without the leading '@'
    std::memset(&a, 0, sizeof a);
    a.sun_family = AF_UNIX;
    const size_t n = std::strlen(name);
    std::memcpy(a.sun_path + 1, name, n);
    return socklen_t(offsetof(sockaddr_un, sun_path) + 1 + n);
}

inline uint64_t monotonicNs() {
    timespec t{};
    clock_gettime(CLOCK_MONOTONIC, &t);
    return uint64_t(t.tv_sec) * 1000000000ull + uint64_t(t.tv_nsec);
}

// Sends MIDI into the S-4 app. Never blocks; returns false if the hub isn't there (S-4 app not running, or started
// without the hub) or its queue is full.
class Injector {
public:
    Injector() { fd_ = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0); }
    ~Injector() { if (fd_ >= 0) ::close(fd_); }
    Injector(const Injector&) = delete;
    Injector& operator=(const Injector&) = delete;
    bool send(const uint8_t* msg, size_t n) const {
        sockaddr_un a;
        const socklen_t len = abstractAddr(a, "s4-midi-inject");
        return fd_ >= 0 && sendto(fd_, msg, n, MSG_DONTWAIT, reinterpret_cast<sockaddr*>(&a), len) == ssize_t(n);
    }
    bool send(uint8_t byte) const { return send(&byte, 1); }

private:
    int fd_ = -1;
};

// Receives what the S-4 app sends out of its MIDI ports. Call renew() at least every 2 s (cheap), and poll fd() for
// reading, then receive().
class Tap {
public:
    struct Packet {
        char source = '?';     // 'd' DIN, 'u' USB, '?' other
        uint64_t timeNs = 0;   // CLOCK_MONOTONIC, just before the S-4 app wrote it
        const uint8_t* data = nullptr;
        size_t size = 0;
    };
    Tap() {
        fd_ = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
        sockaddr_un a{};
        a.sun_family = AF_UNIX;  // autobind: the kernel gives the socket a unique abstract name
        if (fd_ >= 0 && bind(fd_, reinterpret_cast<sockaddr*>(&a), sizeof(sa_family_t)) != 0) {
            ::close(fd_);
            fd_ = -1;
        }
        renew(true);
    }
    ~Tap() { if (fd_ >= 0) ::close(fd_); }
    Tap(const Tap&) = delete;
    Tap& operator=(const Tap&) = delete;
    int fd() const { return fd_; }
    void renew(bool now = false) {
        const uint64_t t = monotonicNs();
        if (fd_ < 0 || (!now && t - lastRenew_ < 1000000000ull)) return;
        lastRenew_ = t;
        sockaddr_un a;
        const socklen_t len = abstractAddr(a, "s4-midi-out");
        static const char hello[] = "subscribe 1";
        sendto(fd_, hello, sizeof hello - 1, MSG_DONTWAIT, reinterpret_cast<sockaddr*>(&a), len);
    }
    bool receive(Packet& p) {  // false when nothing is waiting
        const ssize_t n = recv(fd_, buf_, sizeof buf_, MSG_DONTWAIT);
        if (n < 10 || buf_[0] != 1) return false;
        p.source = char(buf_[1]);
        p.timeNs = 0;
        for (int i = 7; i >= 0; --i) p.timeNs = (p.timeNs << 8) | buf_[2 + i];
        p.data = buf_ + 10;
        p.size = size_t(n) - 10;
        return true;
    }

private:
    int fd_ = -1;
    uint64_t lastRenew_ = 0;
    uint8_t buf_[2048];
};

// Holds the clock for as long as the object lives (or until release()). acquire() fails while another program holds it
// (a lock on kPath.lock, which the kernel drops if that program dies). The hub checks the owner every 250 ms; a stale
// lease (the process is gone) is ignored.
class ClockOwner {
public:
    static constexpr const char* kPath = "/tmp/s4midi-clock-owner";
    bool acquire() {
        if (held_) return true;
        if (lock_ < 0) lock_ = ::open((std::string(kPath) + ".lock").c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
        if (lock_ < 0 || flock(lock_, LOCK_EX | LOCK_NB) != 0) return false;
        const std::string tmp = std::string(kPath) + ".tmp";
        FILE* f = std::fopen(tmp.c_str(), "w");
        if (!f) return false;
        std::fprintf(f, "%d\n", int(getpid()));
        std::fclose(f);
        held_ = std::rename(tmp.c_str(), kPath) == 0;
        return held_;
    }
    void release() {
        if (!held_) return;
        if (FILE* f = std::fopen(kPath, "r")) {  // only remove our own lease
            int pid = 0;
            const bool ours = std::fscanf(f, "%d", &pid) == 1 && pid == int(getpid());
            std::fclose(f);
            if (ours) std::remove(kPath);
        }
        flock(lock_, LOCK_UN);
        held_ = false;
    }
    bool held() const { return held_; }
    ~ClockOwner() {
        release();
        if (lock_ >= 0) ::close(lock_);
    }

private:
    bool held_ = false;
    int lock_ = -1;
};

}  // namespace s4midi
