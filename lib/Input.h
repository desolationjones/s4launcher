// Shared front-panel input: the table the input service (s4-input, src/Input.cpp) writes, and the Reader that the
// program in front applies to every panel read (s4ui apps in Panel.cpp, the S-4 app in Hook.cpp).
//
// Apps don't use this file: they talk to the service (InputClient.h, docs/app-format.md). A press goes through:
//   panel + sources -> Hotkeys watches -> prompts and task switcher (Overlay.h capture) -> claims -> the app in front
// Who gets a press is decided when the button goes down and stays that way until it is up. The panel is read about 1700
// times a second in the S-4 app, so nothing here waits: rules come from shared memory, and if the service stops
// updating it (kStaleMs) its claims and held buttons no longer count.
#pragma once

#include <fcntl.h>
#include <linux/futex.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include <atomic>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace s4in {

constexpr const char* kPath = "/dev/shm/s4-input";
constexpr uint32_t kMagic = 0x5334494E;  // "S4IN"
constexpr uint32_t kVersion = 1;
constexpr uint64_t kStaleMs = 1500;  // the service writes daemonMs every 250 ms
constexpr uint64_t kUpMs = 15;       // a button counts as up after this long, so contact bounce isn't a new press

// Controls: the 21 buttons in s4::Button order, then the presses of the select knob and P1..P8 (byte, bit; active-low).
// 32..40 are kept for turning the select knob and P1..P8.
constexpr int kControls = 30, kTurns = 9, kMaxClaims = 16, kMaxSources = 16, kEvents = 64;
struct Pos {
    uint8_t byte, bit;
};
constexpr Pos kPos[kControls] = {
    {5, 4}, {4, 4}, {3, 7}, {3, 0}, {3, 6}, {3, 1}, {3, 4}, {3, 3}, {0, 4}, {0, 3}, {3, 2}, {3, 5}, {4, 1}, {4, 2}, {2, 3},
    {2, 4}, {4, 0}, {4, 3}, {1, 4}, {1, 3}, {5, 3}, {4, 5}, {1, 6}, {1, 0}, {0, 6}, {0, 0}, {2, 6}, {2, 0}, {5, 1}, {5, 7},
};
constexpr const char* kNames[kControls] = {
    "PROJECT", "CONFIG", "MOD",   "TRIANGLE", "SQUARE", "HEXAGON", "CIRCLE", "MATERIAL", "GRANULAR", "FILTER",
    "COLOR",   "SPACE",  "PLAY",  "COPY",     "CLEAR",  "CTRL",    "TRACK",  "SCENE",    "MIX",      "PERFORM",
    "TEMP",    "SELECT", "P1",    "P2",       "P3",     "P4",      "P5",     "P6",       "P7",       "P8",
};

struct Claim {
    uint32_t id;  // 0 = empty
    uint32_t client;  // the connection: its own presses don't trigger its claims
    uint64_t controls;
    uint64_t with;    // the other controls that must be held, exactly
    uint32_t any;     // 1 = whatever else is held (`with` is ignored)
    char front[16];   // only while this program is in front ("S4" = the S-4 app; empty = any)
    uint32_t reserved;
};
struct Source {
    uint32_t id;  // 0 = empty
    uint32_t client;  // the connection: its own presses don't trigger its claims
    uint32_t below;  // 1 = straight to the app in front, past the claims
    uint32_t reserved;
    uint64_t held;
    int32_t turns[kTurns];  // for later: running totals of steps
    uint32_t reserved2;
};
struct Event {
    uint64_t ms;     // CLOCK_MONOTONIC
    uint32_t claim;  // id of the claim that got it, 0 = the app in front, kPrompt = a prompt
    uint32_t source; // id of the source that pressed it, 0 = the panel
    uint16_t control;
    uint16_t down;
    uint32_t reserved;
};
constexpr uint32_t kPrompt = 0xFFFFFFFF;
struct Table {
    Claim claims[kMaxClaims];
    Source sources[kMaxSources];
};
struct Header {
    uint32_t magic, version, size;
    // written by the service
    uint32_t daemonPid;
    uint64_t daemonMs;
    uint32_t tableSeq;  // odd while being written
    uint32_t reserved[7];
    Table table;
    // written by the program in front
    uint32_t readerPid;
    uint32_t evSeq;  // number of events so far; a futex
    uint64_t readerMs;
    char front[16];
    Event ev[kEvents];
};

inline uint64_t nowMs() {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return uint64_t(t.tv_sec) * 1000 + uint64_t(t.tv_nsec) / 1000000;
}
template <class T> inline T ld(const T& v) { return __atomic_load_n(&v, __ATOMIC_ACQUIRE); }
template <class T> inline void st(T& v, T x) { __atomic_store_n(&v, x, __ATOMIC_RELEASE); }
inline long futex(uint32_t* a, int op, uint32_t v, const timespec* t) { return syscall(SYS_futex, a, op, v, t, nullptr, 0); }

inline Header* open(bool create) {
    const int fd = ::open(kPath, O_RDWR | O_CLOEXEC | (create ? O_CREAT : 0), 0600);
    if (fd < 0) return nullptr;
    struct stat sb {};
    if (fstat(fd, &sb) != 0 || (size_t(sb.st_size) < sizeof(Header) && (!create || ftruncate(fd, sizeof(Header)) != 0))) {
        ::close(fd);
        return nullptr;
    }
    void* p = mmap(nullptr, sizeof(Header), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    ::close(fd);
    if (p == MAP_FAILED) return nullptr;
    auto* h = static_cast<Header*>(p);
    if (h->magic != kMagic || h->version != kVersion) {
        if (!create) {
            munmap(p, sizeof(Header));
            return nullptr;
        }
        std::memset(p, 0, sizeof(Header));
        h->version = kVersion;
        h->size = sizeof(Header);
        st(h->magic, kMagic);
    }
    return h;
}

inline bool isDown(const uint8_t* rx, int c) { return !((rx[kPos[c].byte] >> kPos[c].bit) & 1); }
inline uint64_t decode(const uint8_t* rx) {
    uint64_t m = 0;
    for (int c = 0; c < kControls; ++c)
        if (isDown(rx, c)) m |= 1ull << c;
    return m;
}
inline void press(uint8_t* rx, uint64_t m) {
    for (int c = 0; c < kControls; ++c)
        if (m >> c & 1) rx[kPos[c].byte] = uint8_t(rx[kPos[c].byte] & ~(1u << kPos[c].bit));
}
inline void hide(uint8_t* rx, uint64_t m) {
    for (int c = 0; c < kControls; ++c)
        if (m >> c & 1) rx[kPos[c].byte] = uint8_t(rx[kPos[c].byte] | (1u << kPos[c].bit));
}

// In the program in front: merge() before the panel mirror is published, filter() after it.
class Reader {
public:
    ~Reader() {
        if (h_) munmap(h_, sizeof(Header));
    }
    void merge(uint8_t* rx) {
        t_ = nowMs();
        if (!h_ && t_ - lastTry_ > 1000) {
            lastTry_ = t_;
            h_ = open(false);
        }
        if (!h_) return;
        refresh();
        panel_ = decode(rx);
        top_ = panel_;
        for (const Source& s : table_.sources)
            if (s.id && !s.below) top_ |= s.held;
        press(rx, top_);
    }
    // captured: controls a prompt or the task switcher hides now (1 bits in capture[], as in Overlay.h; may be null)
    void filter(uint8_t* rx, const uint8_t* capture) {
        if (!h_) return;
        uint64_t prompt = 0;
        for (int c = 0; capture && c < kControls; ++c)
            if (capture[kPos[c].byte] >> kPos[c].bit & 1) prompt |= 1ull << c;
        uint64_t hidden = 0;
        for (int c = 0; c < kControls; ++c) {
            const uint64_t bit = 1ull << c;
            if (top_ & bit) {
                upSince_[c] = 0;
                if (!(down_ & bit)) {
                    const uint32_t src = panel_ & bit ? 0 : sourceOf(bit);
                    // held when this program came to the front: nobody's new press
                    owner_[c] = first_ ? 0 : prompt & bit ? kPrompt : claimFor(c, src);
                    origin_[c] = src;
                    down_ |= bit;
                    if (!first_) event(c, true);
                }
            } else if (down_ & bit) {
                if (!upSince_[c]) upSince_[c] = t_;
                if (t_ - upSince_[c] >= kUpMs) {
                    down_ &= ~bit;
                    event(c, false);
                    owner_[c] = 0;
                }
            }
            if (down_ & bit && owner_[c]) hidden |= bit;
        }
        first_ = false;
        hide(rx, hidden);
        for (const Source& s : table_.sources)
            if (s.id && s.below) press(rx, s.held & ~prompt);
        st(h_->readerPid, uint32_t(getpid()));
        st(h_->readerMs, t_);
    }

private:
    void refresh() {
        if (!named_) {
            named_ = true;
            char exe[256];  // not the process name: the S-4 app renames its main thread
            const ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
            if (n > 0) {
                exe[n] = 0;
                const char* base = std::strrchr(exe, '/');
                std::snprintf(front_, sizeof front_, "%.15s", base ? base + 1 : exe);
            }
            std::memcpy(h_->front, front_, sizeof front_);
        }
        const uint64_t beat = ld(h_->daemonMs);
        if (!beat || t_ > beat + kStaleMs) {  // no service: only the panel counts
            if (seq_ != 1) table_ = Table{}, seq_ = 1;
            return;
        }
        const uint32_t s = ld(h_->tableSeq);
        if (s == seq_ || (s & 1)) return;
        Table t;
        std::memcpy(&t, &h_->table, sizeof t);
        std::atomic_thread_fence(std::memory_order_acquire);
        if (ld(h_->tableSeq) != s) return;  // changed meanwhile: next read
        table_ = t;
        seq_ = s;
    }
    uint32_t sourceOf(uint64_t bit) const {
        for (const Source& s : table_.sources)
            if (s.id && !s.below && (s.held & bit)) return s.id;
        return 0;
    }
    uint32_t claimFor(int c, uint32_t source) const {
        const uint64_t bit = 1ull << c, others = top_ & ~bit;
        uint32_t client = 0;
        for (const Source& s : table_.sources)
            if (source && s.id == source) client = s.client;
        for (const Claim& k : table_.claims)
            if (k.id && (k.controls & bit) && (k.any || k.with == others) && k.client != client &&
                (!k.front[0] || std::strncmp(k.front, front_, sizeof k.front) == 0))
                return k.id;
        return 0;
    }
    void event(int c, bool down) {
        const uint32_t n = ld(h_->evSeq);
        h_->ev[n % kEvents] = {t_, owner_[c], origin_[c], uint16_t(c), uint16_t(down), 0};
        st(h_->evSeq, n + 1);
        futex(&h_->evSeq, FUTEX_WAKE, INT_MAX, nullptr);
    }
    Header* h_ = nullptr;
    Table table_{};
    uint32_t seq_ = 1;
    uint64_t t_ = 0, lastTry_ = 0, panel_ = 0, top_ = 0, down_ = 0;
    uint64_t upSince_[kControls]{};
    uint32_t owner_[kControls]{}, origin_[kControls]{};
    char front_[16]{};
    bool first_ = true, named_ = false;
};

}  // namespace s4in
