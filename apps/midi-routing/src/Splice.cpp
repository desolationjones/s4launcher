// libs4midi.so: the MIDI hub inside the S-4 app. Merges MIDI from other programs (ble-midid, or any app) into the
// S-4 app's own MIDI input, lets programs listen to what the S-4 app sends out, and lets one program own the clock.
// The protocol for other apps is in S4MidiClient.h and docs/app-format.md.
//
// The S-4 app reads its MIDI devices (DIN = SerialMIDI, USB = the f_midi gadget) as raw device files and ignores
// other ports, so this library, preloaded into the app, adds messages to one of those streams:
//  - open()/openat(): notes which file descriptors are raw MIDI devices opened for reading (and for writing);
//  - a unix datagram socket "@s4-midi-inject" receives complete MIDI messages from ble-midid and other programs;
//  - read() on the chosen device returns queued messages, but only at message boundaries of the real stream
//    (real-time bytes go anywhere); afterwards the real running status is restored before running-status data;
//  - poll()/ppoll() also wake up for the socket, so injected messages don't wait for real input.
// Which device carries the messages: /opt/launcher/data/midi-routing/s4-input ("usb", "din" or "off"; default usb),
// checked every 2 s.
// Output tap: write() on a raw MIDI device is copied (after the real write, never blocking) to every program that
// subscribed on "@s4-midi-out" in the last 5 s.
// Clock owner: while the process named in /tmp/s4midi-clock-owner is alive, MIDI clock, start, continue and stop
// (F8 FA FB FC) are dropped from the S-4's physical MIDI inputs and from every other injector (the sender is known
// from SO_PASSCRED), so the app follows one clock only.
// Active only in the process named S4. Log: /tmp/s4midi.log.
#include <dlfcn.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <time.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <vector>

extern "C" char* program_invocation_short_name;

namespace {

using OpenFn = int (*)(const char*, int, ...);
using OpenatFn = int (*)(int, const char*, int, ...);
using CloseFn = int (*)(int);
using ReadFn = ssize_t (*)(int, void*, size_t);
using PollFn = int (*)(pollfd*, nfds_t, int);
using PpollFn = int (*)(pollfd*, nfds_t, const timespec*, const sigset_t*);
using WriteFn = ssize_t (*)(int, const void*, size_t);

template <class T> T real(const char* name) { return reinterpret_cast<T>(dlsym(RTLD_NEXT, name)); }

int active = -1;
bool isS4() {
    if (active < 0) active = std::strcmp(program_invocation_short_name, "S4") == 0 ? 1 : 0;
    return active == 1;
}

uint64_t nowMs() {
    using namespace std::chrono;
    return uint64_t(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

void logf(const char* fmt, ...) {
    if (FILE* f = std::fopen("/tmp/s4midi.log", "a")) {
        va_list ap;
        va_start(ap, fmt);
        std::vfprintf(f, fmt, ap);
        va_end(ap);
        std::fputc('\n', f);
        std::fclose(f);
    }
}

std::mutex m;
std::map<int, int> midiReadFds;  // fd -> card number (raw MIDI devices opened for reading)
// Lock-free copy of the fds above: every read()/poll()/close() of the app passes through these wrappers (disk
// streaming included), so anything that isn't a raw MIDI device must cost only a few comparisons.
constexpr int kMaxFds = 8;
std::atomic<int> fastFds[kMaxFds] = {-1, -1, -1, -1, -1, -1, -1, -1};
inline bool maybeMidi(int fd) {
    for (const auto& f : fastFds)
        if (f.load(std::memory_order_relaxed) == fd) return true;
    return false;
}
void fastAdd(int fd) {
    for (auto& f : fastFds) {
        int empty = -1;
        if (f.compare_exchange_strong(empty, fd)) return;
    }
}
void fastRemove(int fd) {
    for (auto& f : fastFds) {
        int want = fd;
        f.compare_exchange_strong(want, -1);
    }
}
int sock = -1;
std::deque<std::vector<uint8_t>> queue;  // complete messages waiting to be read by the app
std::vector<uint8_t> partial;            // the rest of a message that didn't fit into the app's buffer
int targetCard = -2;                      // -2 unknown, -1 off
uint64_t targetChecked = 0;

// state of the real stream, to find message boundaries
uint8_t realRunning = 0;
int realPending = 0;  // data bytes still expected
bool realSysex = false, needStatus = false;
uint64_t injected = 0;
int lastFd = -1;
uint64_t injectedNonRt = 0;
// diagnostics, logged every 3 s while something changes
std::atomic<uint64_t> cPollTarget{0}, cReadTarget{0}, cReadReal{0}, cReceived{0};
extern std::atomic<uint64_t> cClockDropped, cTapped;
uint64_t lastDiag = 0, lastDiagSum = 0;
void diag() {  // caller holds m
    const uint64_t t = nowMs();
    if (t - lastDiag < 3000) return;
    lastDiag = t;
    const uint64_t sum = cPollTarget + cReadTarget + cReceived + injected;
    if (sum == lastDiagSum) return;
    lastDiagSum = sum;
    logf("s4midi: target polls %llu, target reads %llu (real data %llu), received %llu, given to the app %llu (%llu not clock), queued %zu, clock bytes dropped %llu, tapped writes %llu",
         (unsigned long long)cPollTarget, (unsigned long long)cReadTarget, (unsigned long long)cReadReal,
         (unsigned long long)cReceived, (unsigned long long)injected, (unsigned long long)injectedNonRt, queue.size(),
         (unsigned long long)cClockDropped, (unsigned long long)cTapped);
}

int dataLen(uint8_t s) {
    switch (s & 0xF0) {
    case 0xC0: case 0xD0: return 1;
    case 0xF0: return s == 0xF2 ? 2 : (s == 0xF1 || s == 0xF3) ? 1 : 0;
    default: return 2;
    }
}

void trackReal(const uint8_t* b, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        const uint8_t c = b[i];
        if (c >= 0xF8) continue;  // real-time
        if (c & 0x80) {
            if (c == 0xF7) {
                realSysex = false;
                realPending = 0;
            } else {
                realSysex = c == 0xF0;
                realPending = realSysex ? 0 : dataLen(c);
                realRunning = c < 0xF0 ? c : 0;
            }
            continue;
        }
        if (realSysex) continue;
        if (realPending > 0) --realPending;
        else if (realRunning) realPending = dataLen(realRunning) - 1;  // running status: a new message started
    }
}
bool realAtBoundary() { return realPending == 0 && !realSysex; }

int cardOfPath(const char* path) {  // "/dev/snd/midiC3D0" -> 3
    int card = -1, dev = -1;
    if (std::sscanf(path, "/dev/snd/midiC%dD%d", &card, &dev) == 2) return card;
    return -1;
}

void refreshTarget() {  // which card carries the messages (usb: f_midi gadget, din: SerialMIDI)
    if (nowMs() - targetChecked < 2000 && targetCard != -2) return;
    targetChecked = nowMs();
    std::string want = "usb";
    if (FILE* f = std::fopen("/opt/launcher/data/midi-routing/s4-input", "r")) {
        char buf[16] = {0};
        if (std::fgets(buf, sizeof buf, f)) want = buf;
        std::fclose(f);
        while (!want.empty() && (want.back() == '\n' || want.back() == ' ')) want.pop_back();
    }
    int found = -1;
    if (want != "off")
        for (int c = 0; c < 8 && found < 0; ++c) {
            char p[64], id[32] = {0};
            std::snprintf(p, sizeof p, "/proc/asound/card%d/id", c);
            if (FILE* f = std::fopen(p, "r")) {
                if (std::fgets(id, sizeof id, f)) {
                    const bool usb = std::strncmp(id, "S4MIDI", 6) == 0, din = std::strncmp(id, "SerialMIDI", 10) == 0;
                    if ((want == "usb" && usb) || (want == "din" && din)) found = c;
                }
                std::fclose(f);
            }
        }
    if (found != targetCard) logf("s4midi: BLE MIDI goes into the S-4 app as %s (card %d)", want.c_str(), found);
    targetCard = found;
}

// ---- clock owner ------------------------------------------------------------------------------------------
std::atomic<int> clockOwner{0};  // pid, 0 = nobody
std::atomic<uint64_t> ownerChecked{0};
// LINK AUDIO BRIDGE (another project's Launcher app) sends its clock to the same socket, but claims it in a file of
// its own: "pid microseconds", CLOCK_MONOTONIC, rewritten while it owns the clock and stale after 3 s.
int linkOwner() {
    int pid = 0;
    unsigned long long stamp = 0;
    if (FILE* f = std::fopen("/tmp/s4-link.clock-owner", "r")) {
        if (std::fscanf(f, "%d %llu", &pid, &stamp) != 2) pid = 0;
        std::fclose(f);
    }
    const uint64_t now = nowMs();
    return pid > 0 && stamp / 1000 <= now && now - stamp / 1000 <= 3000 ? pid : 0;
}
int currentOwner() {  // re-read at most every 250 ms; cheap enough for the read path
    const uint64_t t = nowMs();
    if (t - ownerChecked.load(std::memory_order_relaxed) < 250) return clockOwner.load(std::memory_order_relaxed);
    ownerChecked = t;
    int pid = 0;
    if (FILE* f = std::fopen("/tmp/s4midi-clock-owner", "r")) {
        if (std::fscanf(f, "%d", &pid) != 1) pid = 0;
        std::fclose(f);
    }
    if (pid > 0 && kill(pid, 0) != 0 && errno == ESRCH) pid = 0;  // a stale lease
    if (pid <= 0) pid = linkOwner();
    const int was = clockOwner.exchange(pid);
    if (was != pid) logf("s4midi: clock owner %d (was %d)", pid, was);
    return pid;
}
uint64_t s4midi_now_ns() {
    timespec t{};
    clock_gettime(CLOCK_MONOTONIC, &t);
    return uint64_t(t.tv_sec) * 1000000000ull + uint64_t(t.tv_nsec);
}
inline bool isClockByte(uint8_t c) { return c == 0xF8 || c == 0xFA || c == 0xFB || c == 0xFC; }
size_t stripClock(uint8_t* b, size_t n) {  // plain bytes, in place
    size_t k = 0;
    for (size_t i = 0; i < n; ++i)
        if (!isClockByte(b[i])) b[k++] = b[i];
    return k;
}
constexpr size_t kFrame = 32, kFrameData = 16;
size_t stripClockFramed(uint8_t* b, size_t n) {  // whole frames, in place; frames left empty are dropped
    size_t out = 0;
    for (size_t off = 0; off + kFrame <= n; off += kFrame) {
        uint8_t* f = b + off;
        const size_t len = std::min<size_t>(f[1], kFrameData);
        size_t k = 0;
        for (size_t i = 0; i < len; ++i)
            if (!isClockByte(f[16 + i])) f[16 + k++] = f[16 + i];
        if (len > 0 && k == 0) continue;
        f[1] = uint8_t(k);
        if (out != off) std::memmove(b + out, f, kFrame);
        out += kFrame;
    }
    return out;
}
std::atomic<uint64_t> cClockDropped{0};  // declared above diag()

// ---- output tap -------------------------------------------------------------------------------------------
std::atomic<int> outFds[kMaxFds] = {-1, -1, -1, -1, -1, -1, -1, -1};
inline bool maybeOut(int fd) {
    for (const auto& f : outFds)
        if (f.load(std::memory_order_relaxed) == fd) return true;
    return false;
}
std::mutex tapM;  // never held across anything but non-blocking calls
std::map<int, char> outSource;  // fd -> 'd' DIN, 'u' USB, '?'
struct Subscriber {
    sockaddr_un addr;
    socklen_t len;
    uint64_t seen;
};
std::vector<Subscriber> subscribers;
int tapSock = -1;
uint64_t tapServiced = 0;
std::atomic<uint64_t> cTapped{0};  // declared above diag()
char sourceOfCard(int card) {
    char p[64], id[32] = {0};
    std::snprintf(p, sizeof p, "/proc/asound/card%d/id", card);
    char r = '?';
    if (FILE* f = std::fopen(p, "r")) {
        if (std::fgets(id, sizeof id, f)) r = std::strncmp(id, "S4MIDI", 6) == 0 ? 'u' : std::strncmp(id, "SerialMIDI", 10) == 0 ? 'd' : '?';
        std::fclose(f);
    }
    return r;
}
void openTap() {  // caller holds tapM
    if (tapSock >= 0) return;
    tapSock = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    sockaddr_un a{};
    a.sun_family = AF_UNIX;
    static const char name[] = "\0s4-midi-out";
    std::memcpy(a.sun_path, name, sizeof name - 1);
    if (bind(tapSock, reinterpret_cast<sockaddr*>(&a), socklen_t(offsetof(sockaddr_un, sun_path) + sizeof name - 1)) != 0) {
        logf("s4midi: cannot bind @s4-midi-out: %s", std::strerror(errno));
        ::close(tapSock);
        tapSock = -1;
        return;
    }
    logf("s4midi: output tap on @s4-midi-out");
}
void serviceTap(uint64_t t) {  // new and renewed subscriptions; caller holds tapM
    if (tapSock < 0) return;
    for (;;) {
        char buf[64];
        Subscriber s{};
        s.len = sizeof s.addr;
        const ssize_t n = recvfrom(tapSock, buf, sizeof buf, MSG_DONTWAIT, reinterpret_cast<sockaddr*>(&s.addr), &s.len);
        if (n < 0) break;
        if (s.len <= sizeof(sa_family_t)) continue;  // an unbound sender can't be answered
        s.seen = t;
        bool known = false;
        for (auto& o : subscribers)
            if (o.len == s.len && std::memcmp(&o.addr, &s.addr, s.len) == 0) o.seen = t, known = true;
        if (!known && subscribers.size() < 8) {
            subscribers.push_back(s);
            logf("s4midi: tap subscriber added (%zu)", subscribers.size());
        }
    }
    for (size_t i = 0; i < subscribers.size();)
        if (t - subscribers[i].seen > 5000) subscribers.erase(subscribers.begin() + long(i)), logf("s4midi: tap subscriber expired");
        else ++i;
}
void tap(int fd, const void* data, size_t n, uint64_t ns) {
    std::lock_guard<std::mutex> lk(tapM);
    const uint64_t t = nowMs();
    if (t - tapServiced >= 200 || subscribers.empty()) {
        tapServiced = t;
        serviceTap(t);
    }
    if (subscribers.empty()) return;
    uint8_t pkt[10 + 1024];
    pkt[0] = 1;
    auto it = outSource.find(fd);
    pkt[1] = uint8_t(it == outSource.end() ? '?' : it->second);
    for (int i = 0; i < 8; ++i) pkt[2 + i] = uint8_t(ns >> (8 * i));
    const size_t k = std::min<size_t>(n, 1024);
    std::memcpy(pkt + 10, data, k);
    for (size_t i = 0; i < subscribers.size();) {
        const auto& s = subscribers[i];
        if (sendto(tapSock, pkt, 10 + k, MSG_DONTWAIT, reinterpret_cast<const sockaddr*>(&s.addr), s.len) < 0 &&
            (errno == ECONNREFUSED || errno == ENOENT)) {
            subscribers.erase(subscribers.begin() + long(i));  // gone
            continue;
        }
        ++i;
    }
    ++cTapped;
}
// The S-4 app writes nothing while it is stopped. Without this, renewals would fill the socket's queue meanwhile, a new
// subscriber couldn't get in, and it would miss the first Start. Called from the MIDI input loop; never waits.
void idleTap() {
    std::unique_lock<std::mutex> lk(tapM, std::try_to_lock);
    if (!lk) return;
    const uint64_t t = nowMs();
    if (t - tapServiced < 200) return;
    tapServiced = t;
    serviceTap(t);
}
void trackOut(int fd, const char* path) {
    std::lock_guard<std::mutex> lk(tapM);
    outSource[fd] = sourceOfCard(cardOfPath(path));
    for (auto& f : outFds) {
        int empty = -1;
        if (f.compare_exchange_strong(empty, fd)) break;
    }
    openTap();
    logf("s4midi: %s opened for writing (fd %d)", path, fd);
}
void forgetOut(int fd) {
    std::lock_guard<std::mutex> lk(tapM);
    outSource.erase(fd);
    for (auto& f : outFds) {
        int want = fd;
        f.compare_exchange_strong(want, -1);
    }
}

void openSocket() {
    if (sock >= 0) return;
    sock = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    const int on = 1;
    setsockopt(sock, SOL_SOCKET, SO_PASSCRED, &on, sizeof on);  // to know which program sent a message
    sockaddr_un a{};
    a.sun_family = AF_UNIX;
    static const char name[] = "\0s4-midi-inject";
    std::memcpy(a.sun_path, name, sizeof name - 1);
    if (bind(sock, reinterpret_cast<sockaddr*>(&a), socklen_t(offsetof(sockaddr_un, sun_path) + sizeof name - 1)) != 0) {
        logf("s4midi: cannot bind @s4-midi-inject: %s", std::strerror(errno));
        ::close(sock);
        sock = -1;
        return;
    }
    logf("s4midi: listening on @s4-midi-inject");
}

void drain() {  // socket -> queue (caller holds m)
    if (sock < 0) return;
    uint8_t buf[1024];
    for (;;) {
        iovec io{buf, sizeof buf};
        alignas(cmsghdr) char ctl[CMSG_SPACE(sizeof(ucred))];
        msghdr mh{};
        mh.msg_iov = &io;
        mh.msg_iovlen = 1;
        mh.msg_control = ctl;
        mh.msg_controllen = sizeof ctl;
        const ssize_t n = recvmsg(sock, &mh, MSG_DONTWAIT);
        if (n <= 0) break;
        ++cReceived;
        int sender = 0;
        for (cmsghdr* c = CMSG_FIRSTHDR(&mh); c; c = CMSG_NXTHDR(&mh, c))
            if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_CREDENTIALS) {
                ucred cr{};
                std::memcpy(&cr, CMSG_DATA(c), sizeof cr);
                sender = cr.pid;
            }
        size_t k = size_t(n);
        const int owner = currentOwner();
        if (owner && sender != owner) {
            k = stripClock(buf, k);
            cClockDropped += size_t(n) - k;
        }
        if (k && queue.size() < 512) queue.emplace_back(buf, buf + k);
    }
}

// The S-4 app reads its MIDI inputs in "framed" mode (struct snd_rawmidi_framing_tstamp: 32-byte frames with a
// type, a length, a timestamp and up to 16 data bytes). The mode is shown in /proc/asound/cardN/midi0.
std::map<int, int> framingByCard;  // card -> 1 framed, 0 plain (cached once known)
bool framed(int fd) {  // caller holds m
    auto it = midiReadFds.find(fd);
    if (it == midiReadFds.end()) return false;
    const int card = it->second;
    auto f = framingByCard.find(card);
    if (f != framingByCard.end()) return f->second == 1;
    char p[64];
    std::snprintf(p, sizeof p, "/proc/asound/card%d/midi0", card);
    int mode = 0;
    if (FILE* fp = std::fopen(p, "r")) {
        char line[128];
        bool input = false;
        while (std::fgets(line, sizeof line, fp)) {
            if (std::strncmp(line, "Input", 5) == 0) input = true;
            if (input && std::strstr(line, "Framing") && std::strstr(line, "tstamp")) mode = 1;
        }
        std::fclose(fp);
    }
    framingByCard[card] = mode;
    logf("s4midi: card %d input is %s", card, mode ? "framed (timestamped frames)" : "plain bytes");
    return mode == 1;
}

bool isTarget(int fd) {  // caller holds m
    auto it = midiReadFds.find(fd);
    if (it == midiReadFds.end()) return false;
    refreshTarget();
    return it->second == targetCard;
}

// Is there something we may hand to the app right now?
bool injectable() {
    if (!partial.empty()) return true;
    if (queue.empty()) return false;
    const auto& q = queue.front();
    return (q.size() == 1 && q[0] >= 0xF8) || realAtBoundary();
}

void noteGiven(const std::vector<uint8_t>& msg, size_t k) {
    const bool rt = msg.size() == 1 && msg[0] >= 0xF8;
    if (!rt) needStatus = true;  // the app's running status is now ours
    if (!rt) ++injectedNonRt;
    if (!rt && injectedNonRt <= 12) {  // diagnostics: the first non-clock messages, as bytes
        char hex[64] = {0};
        for (size_t i = 0; i < std::min<size_t>(k, 12); ++i) std::snprintf(hex + 3 * i, 4, "%02X ", msg[i]);
        logf("s4midi: gave the app %s(fd %d)", hex, lastFd);
    }
    ++injected;
}

// Framed version: one frame per message (or per 16 bytes of a longer one), timestamp 0 like the app's own input.
size_t takeInjectedFramed(uint8_t* buf, size_t count) {
    size_t n = 0;
    while (n + kFrame <= count) {
        std::vector<uint8_t> chunk;
        if (!partial.empty()) {
            const size_t k = std::min(kFrameData, partial.size());
            chunk.assign(partial.begin(), partial.begin() + long(k));
            partial.erase(partial.begin(), partial.begin() + long(k));
        } else {
            if (queue.empty()) break;
            const bool rt = queue.front().size() == 1 && queue.front()[0] >= 0xF8;
            if (!rt && !realAtBoundary()) break;
            auto msg = std::move(queue.front());
            queue.pop_front();
            const size_t k = std::min(kFrameData, msg.size());
            chunk.assign(msg.begin(), msg.begin() + long(k));
            if (k < msg.size()) partial.assign(msg.begin() + long(k), msg.end());
            noteGiven(msg, k);
        }
        uint8_t* f = buf + n;
        std::memset(f, 0, kFrame);  // frame_type 0, timestamp 0
        f[1] = uint8_t(chunk.size());
        std::memcpy(f + 16, chunk.data(), chunk.size());
        n += kFrame;
    }
    return n;
}

// Copies queued data into buf (caller holds m and checked injectable()).
size_t takeInjected(uint8_t* buf, size_t count) {
    size_t n = 0;
    if (!partial.empty()) {
        n = std::min(count, partial.size());
        std::memcpy(buf, partial.data(), n);
        partial.erase(partial.begin(), partial.begin() + long(n));
        return n;
    }
    while (!queue.empty() && n < count) {
        auto msg = std::move(queue.front());
        queue.pop_front();
        const bool rt = msg.size() == 1 && msg[0] >= 0xF8;
        if (!rt && !realAtBoundary()) {
            queue.push_front(std::move(msg));
            break;
        }
        const size_t k = std::min(count - n, msg.size());
        std::memcpy(buf + n, msg.data(), k);
        if (k < msg.size()) partial.assign(msg.begin() + long(k), msg.end());
        n += k;
        noteGiven(msg, k);
        if (k < msg.size()) break;
    }
    return n;
}

void trackOpen(int fd, const char* path, int flags) {
    if (fd < 0 || !path || std::strncmp(path, "/dev/snd/midiC", 14) != 0) return;
    if ((flags & O_ACCMODE) != O_RDONLY) trackOut(fd, path);
    if ((flags & O_ACCMODE) == O_WRONLY) return;
    std::lock_guard<std::mutex> lk(m);
    midiReadFds[fd] = cardOfPath(path);
    fastAdd(fd);
    logf("s4midi: %s opened for reading (fd %d)", path, fd);
    openSocket();
}

}  // namespace

extern "C" {

int open(const char* path, int flags, ...) {
    static auto r = real<OpenFn>("open");
    mode_t mode = 0;
    if (flags & (O_CREAT | O_TMPFILE)) {
        va_list ap;
        va_start(ap, flags);
        mode = va_arg(ap, mode_t);
        va_end(ap);
    }
    const int fd = r(path, flags, mode);
    if (isS4()) trackOpen(fd, path, flags);
    return fd;
}

int open64(const char* path, int flags, ...) {
    static auto r = real<OpenFn>("open64");
    mode_t mode = 0;
    if (flags & (O_CREAT | O_TMPFILE)) {
        va_list ap;
        va_start(ap, flags);
        mode = va_arg(ap, mode_t);
        va_end(ap);
    }
    const int fd = r(path, flags, mode);
    if (isS4()) trackOpen(fd, path, flags);
    return fd;
}

int openat(int dirfd, const char* path, int flags, ...) {
    static auto r = real<OpenatFn>("openat");
    mode_t mode = 0;
    if (flags & (O_CREAT | O_TMPFILE)) {
        va_list ap;
        va_start(ap, flags);
        mode = va_arg(ap, mode_t);
        va_end(ap);
    }
    const int fd = r(dirfd, path, flags, mode);
    if (isS4()) trackOpen(fd, path, flags);
    return fd;
}

// glibc's fortified variants (alsa-lib opens devices with __open64_2 and polls with __poll_chk)
int __open64_2(const char* path, int flags) {
    static auto r = real<int (*)(const char*, int)>("__open64_2");
    const int fd = r(path, flags);
    if (isS4()) trackOpen(fd, path, flags);
    return fd;
}

int __open_2(const char* path, int flags) {
    static auto r = real<int (*)(const char*, int)>("__open_2");
    const int fd = r(path, flags);
    if (isS4()) trackOpen(fd, path, flags);
    return fd;
}

int poll(pollfd* fds, nfds_t nfds, int timeout);
int __poll_chk(pollfd* fds, nfds_t nfds, int timeout, size_t) { return poll(fds, nfds, timeout); }

ssize_t read(int fd, void* buf, size_t count);
ssize_t __read_chk(int fd, void* buf, size_t count, size_t) { return read(fd, buf, count); }

int close(int fd) {
    static auto r = real<CloseFn>("close");
    if (isS4() && maybeOut(fd)) forgetOut(fd);
    if (isS4() && maybeMidi(fd)) {
        std::lock_guard<std::mutex> lk(m);
        midiReadFds.erase(fd);
        fastRemove(fd);
    }
    return r(fd);
}

constexpr ssize_t kOnlyClock = -2;  // readInner(): everything real was clock, dropped for the clock owner
ssize_t readInner(int fd, void* buf, size_t count);

ssize_t read(int fd, void* buf, size_t count) {
    static auto r = real<ReadFn>("read");
    if (count == 0 || !maybeMidi(fd) || !isS4()) return r(fd, buf, count);
    for (;;) {
        const ssize_t n = readInner(fd, buf, count);
        if (n != kOnlyClock) return n;
        if (fcntl(fd, F_GETFL) & O_NONBLOCK) {
            errno = EAGAIN;
            return -1;
        }
    }
}

ssize_t readInner(int fd, void* buf, size_t count) {
    static auto r = real<ReadFn>("read");
    {
        std::unique_lock<std::mutex> lk(m);  // never held across a real (blocking) call
        if (!isTarget(fd)) {
            lk.unlock();
            return r(fd, buf, count);
        }
        ++cReadTarget;
        lastFd = fd;
        drain();
        diag();
        if (injectable()) {
            const size_t n = framed(fd) ? takeInjectedFramed(static_cast<uint8_t*>(buf), count)
                                        : takeInjected(static_cast<uint8_t*>(buf), count);
            if (n) return ssize_t(n);
        }
    }
    // A blocking read (the S-4 app's MIDI threads use them) would wait for real data only: wait for the device or
    // the BLE socket instead, and hand over BLE messages as soon as they arrive.
    static auto realPoll = real<PollFn>("poll");
    if (!(fcntl(fd, F_GETFL) & O_NONBLOCK) && sock >= 0) {
        for (;;) {
            pollfd pf[2] = {{fd, POLLIN, 0}, {sock, POLLIN, 0}};
            const int ready = realPoll(pf, 2, 500);
            if (ready < 0) {
                if (errno == EINTR) return -1;  // keep the read's EINTR behaviour
                break;
            }
            idleTap();
            if (ready == 0) continue;
            if (pf[0].revents) break;  // real data (or an error): read it below
            std::lock_guard<std::mutex> lk(m);
            drain();
            diag();
            if (injectable()) {
                const size_t n = framed(fd) ? takeInjectedFramed(static_cast<uint8_t*>(buf), count)
                                            : takeInjected(static_cast<uint8_t*>(buf), count);
                if (n) return ssize_t(n);
            }
        }
    }
    bool isFramed;
    {
        std::lock_guard<std::mutex> lk(m);
        isFramed = framed(fd);
    }
    auto* b = static_cast<uint8_t*>(buf);
    if (isFramed) {  // real frames; keep one frame free in case the running status needs a frame of its own
        ssize_t n = r(fd, b, count >= 2 * kFrame ? count - kFrame : count);
        if (n <= 0) return n;
        ++cReadReal;
        if (currentOwner()) {  // physical clock is ignored while a program owns the clock
            const ssize_t k = ssize_t(stripClockFramed(b, size_t(n)));
            if (k != n) cClockDropped += size_t(n - k) / kFrame;
            if (k == 0) return kOnlyClock;
            n = k;
        }
        std::lock_guard<std::mutex> lk(m);
        ssize_t total = n;
        for (size_t off = 0; off + kFrame <= size_t(total); off += kFrame) {
            uint8_t* f = b + off;
            uint8_t len = std::min<uint8_t>(f[1], kFrameData);
            if (needStatus) {
                size_t i = 0;
                while (i < len && f[16 + i] >= 0xF8) ++i;
                if (i < len) {
                    if (!(f[16 + i] & 0x80) && realRunning && !realSysex && realPending == 0) {
                        if (len < kFrameData) {  // room in this frame: insert the status byte
                            std::memmove(f + 16 + i + 1, f + 16 + i, len - i);
                            f[16 + i] = realRunning;
                            f[1] = ++len;
                        } else if (size_t(total) + kFrame <= count) {  // a frame of its own, in front
                            std::memmove(f + kFrame, f, size_t(total) - off);
                            std::memset(f, 0, kFrame);
                            f[1] = 1;
                            f[16] = realRunning;
                            total += ssize_t(kFrame);
                            trackReal(f + 16, 1);
                            needStatus = false;
                            continue;  // the moved frame is handled next
                        }
                    }
                    needStatus = false;
                }
            }
            trackReal(f + 16, len);
        }
        return total;
    }
    // real data (plain bytes); keep one byte free in case the running status must be put back in front
    ssize_t n = r(fd, b, count > 1 ? count - 1 : count);
    if (n <= 0) return n;
    ++cReadReal;
    if (currentOwner()) {
        const ssize_t k = ssize_t(stripClock(b, size_t(n)));
        cClockDropped += size_t(n - k);
        if (k == 0) return kOnlyClock;
        n = k;
    }
    std::lock_guard<std::mutex> lk(m);
    ssize_t total = n;
    if (needStatus && count > 1) {
        // the first real byte that isn't real-time decides: data byte = running status continues
        size_t i = 0;
        while (i < size_t(n) && b[i] >= 0xF8) ++i;
        if (i < size_t(n)) {
            if (!(b[i] & 0x80) && realRunning && !realSysex && realPending == 0) {
                std::memmove(b + i + 1, b + i, size_t(n) - i);
                b[i] = realRunning;
                ++total;
            }
            needStatus = false;
        }
    }
    trackReal(b, size_t(total));
    return total;
}

// The output tap: the real write first, then a copy to the subscribers (non-blocking, dropped if they lag).
ssize_t write(int fd, const void* buf, size_t count) {
    static auto r = real<WriteFn>("write");
    if (!maybeOut(fd) || !isS4()) return r(fd, buf, count);
    const uint64_t ns = s4midi_now_ns();
    const ssize_t n = r(fd, buf, count);
    if (n > 0) tap(fd, buf, size_t(n), ns);
    return n;
}

int poll(pollfd* fds, nfds_t nfds, int timeout) {
    static auto r = real<PollFn>("poll");
    bool any = false;
    for (nfds_t i = 0; i < nfds && !any; ++i) any = maybeMidi(fds[i].fd);
    if (!any || !isS4()) return r(fds, nfds, timeout);
    int target = -1;
    {
        std::unique_lock<std::mutex> lk(m);  // never held across a real (blocking) call
        for (nfds_t i = 0; i < nfds && target < 0; ++i)
            if ((fds[i].events & POLLIN) && isTarget(fds[i].fd)) target = int(i);
        if (target < 0 || sock < 0) {
            lk.unlock();
            return r(fds, nfds, timeout);
        }
        ++cPollTarget;
        drain();
        diag();
        if (injectable()) {  // data for the app now: report it at once, plus whatever else is ready
            const int k = r(fds, nfds, 0);
            if (!(fds[target].revents & POLLIN)) {
                fds[target].revents |= POLLIN;
                return (k < 0 ? 0 : k) + 1;
            }
            return k;
        }
    }
    // wait for the app's own fds or the socket
    std::vector<pollfd> all(fds, fds + nfds);
    all.push_back({sock, POLLIN, 0});
    int k = r(all.data(), all.size(), timeout);
    if (k < 0) return k;
    const bool sockReady = all.back().revents & POLLIN;
    for (nfds_t i = 0; i < nfds; ++i) fds[i].revents = all[i].revents;
    if (sockReady) {
        --k;
        std::lock_guard<std::mutex> lk(m);
        drain();
        if (injectable() && !(fds[target].revents & POLLIN)) {
            fds[target].revents |= POLLIN;
            ++k;
        }
    }
    return k;
}

int ppoll(pollfd* fds, nfds_t nfds, const timespec* ts, const sigset_t* sigmask) {
    static auto r = real<PpollFn>("ppoll");
    bool any = false;
    for (nfds_t i = 0; i < nfds && !any; ++i) any = maybeMidi(fds[i].fd);
    if (!any || !isS4()) return r(fds, nfds, ts, sigmask);
    int target = -1;
    {
        std::unique_lock<std::mutex> lk(m);  // never held across a real (blocking) call
        for (nfds_t i = 0; i < nfds && target < 0; ++i)
            if ((fds[i].events & POLLIN) && isTarget(fds[i].fd)) target = int(i);
        if (target < 0 || sock < 0) {
            lk.unlock();
            return r(fds, nfds, ts, sigmask);
        }
        ++cPollTarget;
        drain();
        diag();
        if (injectable()) {
            timespec zero{0, 0};
            const int k = r(fds, nfds, &zero, sigmask);
            if (!(fds[target].revents & POLLIN)) {
                fds[target].revents |= POLLIN;
                return (k < 0 ? 0 : k) + 1;
            }
            return k;
        }
    }
    std::vector<pollfd> all(fds, fds + nfds);
    all.push_back({sock, POLLIN, 0});
    int k = r(all.data(), all.size(), ts, sigmask);
    if (k < 0) return k;
    const bool sockReady = all.back().revents & POLLIN;
    for (nfds_t i = 0; i < nfds; ++i) fds[i].revents = all[i].revents;
    if (sockReady) {
        --k;
        std::lock_guard<std::mutex> lk(m);
        drain();
        if (injectable() && !(fds[target].revents & POLLIN)) {
            fds[target].revents |= POLLIN;
            ++k;
        }
    }
    return k;
}

}  // extern "C"
