// What the S-4 app is doing, for the input service's "follow": tempo and track from the picture, the page and whether it
// plays from the button lights. Only reads, from outside the app, and only makes sense while the S-4 app is in front.
//
// Checked on OS 2.2.0. The digits stand in fixed cells and are always drawn the same, so they are compared pixel by
// pixel; with another firmware or theme nothing matches, and the value is unknown rather than wrong.
#pragma once

#include <drm_fourcc.h>
#include <linux/dma-buf.h>
#include <signal.h>
#include <sys/mman.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

#include "PlayLight.h"
#include "S4Screen.h"

namespace s4status {

struct State {  // "-" is unknown
    std::string tempo = "-", playing = "-", page = "-", track = "-";
    bool operator==(const State&) const = default;
};

// --- The picture (landscape coordinates; bit i of a row: pixel x + i is light)
constexpr int kDigitX = 752, kDigitY = 26, kDigitW = 24, kDigitH = 32;  // five cells: "120.0", " 94.0"
constexpr uint32_t kDigits[10][kDigitH] = {
    {0x0, 0x0, 0x0, 0x7e00, 0x1ff80, 0x381c0, 0x700e0, 0xe0070, 0xc0030, 0xc0030, 0x1c0038, 0x180018, 0x180018,
     0x180018, 0x180018, 0x181818, 0x183c18, 0x183c18, 0x181818, 0x180018, 0x180018, 0x180018, 0x180018,
     0x1c0038, 0xc0030, 0xc0030, 0xe0070, 0x700e0, 0x381c0, 0x1ff80, 0x7e00, 0x0},  // 0
    {0x0, 0x0, 0x0, 0x3c00, 0x3e00, 0x3700, 0x3380, 0x31c0, 0x30e0, 0x3070, 0x3038, 0x3010, 0x3000, 0x3000,
     0x3000, 0x3000, 0x3000, 0x3000, 0x3000, 0x3000, 0x3000, 0x3000, 0x3000, 0x3000, 0x3000, 0x3000, 0x3000,
     0x3000, 0x3000, 0x3ffff0, 0x3ffff0, 0x0},  // 1
    {0x0, 0x0, 0x0, 0x7f00, 0x1ffc0, 0x381e0, 0x70070, 0x60030, 0xe0038, 0xe0010, 0xe0000, 0xc0000, 0xe0000,
     0xe0000, 0x60000, 0x70000, 0x30000, 0x18000, 0x1c000, 0xe000, 0x7000, 0x3800, 0x1c00, 0xe00, 0x300, 0x1c0,
     0xe0, 0x70, 0x38, 0x1ffff8, 0x1ffff8, 0x0},  // 2
    {0x0, 0x0, 0x0, 0x7f00, 0x1ffc0, 0x3c1e0, 0x70070, 0x60030, 0xe0000, 0xe0000, 0xe0000, 0x60000, 0x60000,
     0x30000, 0x1c000, 0x7f00, 0xff00, 0x3c000, 0x70000, 0x60000, 0xe0000, 0xc0000, 0xc0000, 0xc0000, 0xc0000,
     0xe0000, 0x60018, 0x70038, 0x3c0f0, 0x1ffe0, 0x3f00, 0x0},  // 3
    {0x0, 0x0, 0x0, 0x3c000, 0x3c000, 0x3e000, 0x37000, 0x33000, 0x31800, 0x31c00, 0x30c00, 0x30600, 0x30700,
     0x30300, 0x30180, 0x301c0, 0x300c0, 0x30060, 0x30070, 0x30030, 0x30018, 0x30018, 0x3000c, 0x3ffffc,
     0x3ffffc, 0x30000, 0x30000, 0x30000, 0x30000, 0x30000, 0x30000, 0x0},  // 4
    {0x0, 0x0, 0x0, 0xfffe0, 0xfffe0, 0x60, 0x60, 0x60, 0x60, 0x60, 0x60, 0x60, 0x20, 0x30, 0xfc30, 0x3ff30,
     0x781b0, 0xe0070, 0xe0000, 0xc0000, 0x1c0000, 0x1c0000, 0x1c0000, 0x1c0000, 0x1c0000, 0xc0000, 0xe0038,
     0x70070, 0x381e0, 0x1ffc0, 0x7f00, 0x0},  // 5
    {0x0, 0x0, 0x0, 0xe000, 0x3800, 0x1c00, 0xe00, 0x700, 0x380, 0x180, 0x1c0, 0xe0, 0x60, 0x70, 0xfc30,
     0x3ff30, 0x781b8, 0xe0078, 0xc0038, 0x1c0038, 0x1c0038, 0x180018, 0x180018, 0x180018, 0x1c0038, 0xc0030,
     0xc0030, 0x60060, 0x781c0, 0x1ff80, 0x7e00, 0x0},  // 6
    {0x0, 0x0, 0x0, 0x1ffff8, 0x1ffff8, 0x1c0018, 0xc0018, 0xe0018, 0x60018, 0x60018, 0x70018, 0x30000,
     0x38000, 0x18000, 0x1c000, 0xc000, 0xc000, 0xe000, 0x6000, 0x7000, 0x3000, 0x3800, 0x1800, 0x1c00, 0x1c00,
     0xc00, 0xe00, 0x600, 0x700, 0x300, 0x380, 0x0},  // 7
    {0x0, 0x0, 0x0, 0xff00, 0x3ffc0, 0x781e0, 0xe0070, 0xc0030, 0xc0030, 0x1c0038, 0x1c0038, 0xc0030, 0xc0030,
     0x60060, 0x381c0, 0x1ff80, 0x1ff80, 0x781e0, 0xe0070, 0x1c0038, 0x180018, 0x180018, 0x180018, 0x180018,
     0x180018, 0x180018, 0x1c0038, 0xe0070, 0x781e0, 0x3ffc0, 0xff00, 0x0},  // 8
    {0x0, 0x0, 0x0, 0x7e00, 0x1ff80, 0x381e0, 0x60060, 0xc0030, 0xc0030, 0x180038, 0x180018, 0x180018,
     0x180018, 0x180038, 0x1c0038, 0x1c0030, 0x1e0070, 0x1d81e0, 0xcffc0, 0xc3f00, 0xe0000, 0x60000, 0x70000,
     0x30000, 0x18000, 0x1c000, 0xe000, 0x7000, 0x3800, 0x1c00, 0x700, 0x0},  // 9
};
constexpr int kTrackX = 26, kTrackY = 28, kTrackW = 22, kTrackH = 28;  // dark on the light symbol
constexpr uint32_t kTracks[4][kTrackH] = {
    {0x0, 0x1e00, 0x1f00, 0x1b80, 0x19c0, 0x18e0, 0x1870, 0x1838, 0x181c, 0x180c, 0x1800, 0x1800, 0x1800,
     0x1800, 0x1800, 0x1800, 0x1800, 0x1800, 0x1800, 0x1800, 0x1800, 0x1800, 0x1800, 0x1800, 0x1800, 0x1800,
     0x1800, 0x1ffff8},  // 1
    {0x0, 0x3f80, 0xffe0, 0x1e0f0, 0x38038, 0x30018, 0x7001c, 0x7000c, 0x70000, 0x70000, 0x70000, 0x70000,
     0x30000, 0x38000, 0x1c000, 0x1c000, 0xe000, 0x7000, 0x3800, 0x1c00, 0xe00, 0x700, 0x1c0, 0xe0, 0x70, 0x38,
     0x1c, 0xffffc},  // 2
    {0x0, 0x3f80, 0xffe0, 0x1e0f0, 0x38038, 0x30018, 0x70000, 0x70000, 0x70000, 0x30000, 0x30000, 0x18000,
     0xe000, 0x3f80, 0x7f80, 0x1e000, 0x38000, 0x30000, 0x70000, 0x60000, 0x60000, 0x60000, 0x60000, 0x70000,
     0x7000c, 0x3801c, 0x1e078, 0xfff0},  // 3
    {0x0, 0x1e000, 0x1e000, 0x1f000, 0x1b800, 0x19800, 0x18c00, 0x18e00, 0x18600, 0x18300, 0x18380, 0x18180,
     0x180c0, 0x180e0, 0x18060, 0x18030, 0x18038, 0x18018, 0x1800c, 0x1800e, 0x18006, 0x1ffffe, 0x1ffffe,
     0x18000, 0x18000, 0x18000, 0x18000, 0x18000},  // 4
};
constexpr int kWrong = 20;  // pixels that may differ: the shapes differ by 89 or more

inline void cell(const uint32_t* px, int stride, int x, int y, int w, int h, bool dark, uint32_t* rows) {
    uint32_t col[64];  // the buffer is slow to read, so each pixel is read once
    std::memset(rows, 0, size_t(h) * 4);
    for (int i = 0; i < w; ++i) {
        std::memcpy(col, px + (x + i) * stride + (s4screen::kW - y - h), size_t(h) * 4);
        for (int j = 0; j < h; ++j) rows[j] |= uint32_t(((col[h - 1 - j] >> 8 & 255) > 110) != dark) << i;
    }
}
template <int N, int H> int which(const uint32_t (&shapes)[N][H], const uint32_t* rows) {
    for (int n = 0; n < N; ++n) {
        int wrong = 0;
        for (int j = 0; j < H; ++j) wrong += __builtin_popcount(shapes[n][j] ^ rows[j]);
        if (wrong <= kWrong) return n;
    }
    return -1;
}
// "120.0", or "" if it isn't shown (menus and browsers)
inline std::string readTempo(const uint32_t* px, int stride) {
    if (!s4screen::shows(px, stride, s4screen::kMetronome, 0)) return "";
    std::string s;
    uint32_t rows[kDigitH];
    for (int c = 0; c < 5; ++c) {
        cell(px, stride, kDigitX + c * kDigitW, kDigitY, kDigitW, kDigitH, false, rows);
        if (c == 3) {  // the point: a few pixels at the bottom
            int n = 0;
            for (const uint32_t r : rows) n += __builtin_popcount(r);
            if (n < 8 || n > 30) return "";
            s += '.';
            continue;
        }
        const int d = which(kDigits, rows);
        if (d >= 0) {
            s += char('0' + d);
            continue;
        }
        int n = 0;
        for (const uint32_t r : rows) n += __builtin_popcount(r);
        if (n > 4 || !s.empty() || c > 1) return "";
    }
    return s;
}
inline std::string readTrack(const uint32_t* px, int stride) {  // "1".."4", or "" (MIX, SCENE, menus)
    uint32_t rows[kTrackH];
    cell(px, stride, kTrackX, kTrackY, kTrackW, kTrackH, true, rows);
    const int t = which(kTracks, rows);
    return t < 0 ? "" : std::string(1, char('1' + t));
}

// The picture on the display, whoever shows it
class Picture {
public:
    ~Picture() { close(); }
    void close() {
        if (fd_ >= 0) ::close(fd_);
        fd_ = -1;
    }
    bool read(const std::function<void(const uint32_t* px, int stride)>& use) {
        for (int c = 0; fd_ < 0 && c < 4; ++c) {
            char path[32];
            std::snprintf(path, sizeof path, "/dev/dri/card%d", c);
            fd_ = ::open(path, O_RDWR | O_CLOEXEC);
            if (fd_ < 0) continue;
            drmDropMaster(fd_);  // given to whoever opens it first: never keep it from the program in front
            if (!shown()) close();
        }
        const uint32_t id = fd_ < 0 ? 0 : shown();
        drmModeFB2* fb = id ? drmModeGetFB2(fd_, id) : nullptr;
        if (!fb) return false;
        bool ok = false;
        int buf = -1;
        if (fb->handles[0] && fb->width == s4screen::kW && fb->height == s4screen::kH &&
            (fb->modifier == DRM_FORMAT_MOD_LINEAR || !(fb->flags & DRM_MODE_FB_MODIFIERS)) &&
            (fb->pixel_format == DRM_FORMAT_ARGB8888 || fb->pixel_format == DRM_FORMAT_XRGB8888) &&
            drmPrimeHandleToFD(fd_, fb->handles[0], O_RDONLY | O_CLOEXEC, &buf) == 0) {
            const size_t size = size_t(fb->pitches[0]) * s4screen::kH + fb->offsets[0];
            void* m = mmap(nullptr, size, PROT_READ, MAP_SHARED, buf, 0);
            if (m != MAP_FAILED) {
                dma_buf_sync s{DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ};
                ::ioctl(buf, DMA_BUF_IOCTL_SYNC, &s);
                use(reinterpret_cast<const uint32_t*>(static_cast<const uint8_t*>(m) + fb->offsets[0]), int(fb->pitches[0] / 4));
                s.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ;
                ::ioctl(buf, DMA_BUF_IOCTL_SYNC, &s);
                munmap(m, size);
                ok = true;
            }
            ::close(buf);
        }
        if (fb->handles[0]) drmCloseBufferHandle(fd_, fb->handles[0]);
        drmModeFreeFB2(fb);
        return ok;
    }

private:
    uint32_t shown() {
        uint32_t id = 0;
        drmModeRes* r = drmModeGetResources(fd_);
        for (int i = 0; r && !id && i < r->count_crtcs; ++i)
            if (drmModeCrtc* c = drmModeGetCrtc(fd_, r->crtcs[i])) {
                if (c->mode_valid) id = c->buffer_id;
                drmModeFreeCrtc(c);
            }
        if (r) drmModeFreeResources(r);
        return id;
    }
    int fd_ = -1;
};

// --- The page: its button is lit, the others are dimmer (or off, a setting). TEMP and CTRL only light up while held.
struct PageLight {
    const char* name;
    uint8_t chip, group;
};
constexpr PageLight kPages[] = {{"PROJECT", 0x30, 10}, {"CONFIG", 0x30, 11}, {"MOD", 0x33, 11},  {"MATERIAL", 0x30, 7},
                                {"GRANULAR", 0x30, 6}, {"FILTER", 0x30, 5},  {"COLOR", 0x30, 4}, {"SPACE", 0x30, 3},
                                {"TRACK", 0x33, 3},    {"SCENE", 0x33, 2},   {"MIX", 0x33, 1},   {"PERFORM", 0x33, 0}};
constexpr int kPageCount = int(sizeof kPages / sizeof *kPages);

// The page from all levels, or -1 when it isn't clear (between two pages, or two buttons lit)
inline int litPage(const int (&level)[kPageCount]) {
    int best = 0, second = -1;
    for (int i = 1; i < kPageCount; ++i)
        if (level[i] > level[best]) best = i;
    for (int i = 0; i < kPageCount; ++i)
        if (i != best && level[i] > second) second = level[i];
    return level[best] > second + second / 8 + 32 ? best : -1;
}

class PageReader {
public:
    PageReader() : fd_(::open("/dev/i2c-6", O_RDWR | O_CLOEXEC)) {}
    ~PageReader() {
        if (fd_ >= 0) ::close(fd_);
    }
    void reset() { page_ = -1; }
    // The light controllers' bus is slow and the S-4 app uses it too: one light is read, and all only after a change.
    int read() {
        if (fd_ < 0) return -1;
        if (page_ >= 0 && level(page_) == lit_) return page_;
        int l[kPageCount];
        for (int i = 0; i < kPageCount; ++i)
            if ((l[i] = level(i)) < 0) return page_;
        const int p = litPage(l);
        if (p >= 0) page_ = p, lit_ = l[p];
        return page_;
    }

private:
    int level(int i) {
        uint8_t reg = uint8_t(1 + kPages[i].group * 6), v[2];  // green
        i2c_msg m[2] = {{kPages[i].chip, 0, 1, &reg}, {kPages[i].chip, I2C_M_RD, 2, v}};
        i2c_rdwr_ioctl_data d{m, 2};
        return ioctl(fd_, I2C_RDWR, &d) == 2 ? v[0] | v[1] << 8 : -1;
    }
    int fd_, page_ = -1, lit_ = 0;
};

// --- Keeps the state up to date on a thread of its own while told to, and calls `changed` from there
class Follower {
public:
    explicit Follower(std::function<void()> changed) : changed_(std::move(changed)) {
        if (const char* f = std::getenv("S4_INPUT_STATE_FILE")) fake_ = f;  // for tools/test-input.cpp
        sigset_t all, old;
        sigfillset(&all);
        pthread_sigmask(SIG_SETMASK, &all, &old);
        std::thread([this] { run(); }).detach();
        pthread_sigmask(SIG_SETMASK, &old, nullptr);
    }
    void follow(bool on) { on_ = on; }                  // someone wants to know, and the S-4 app is in front
    void playPressed() { pressed_ = s4ns(); }           // it may stop now: the light needs less time to show it
    State state() {
        const std::lock_guard<std::mutex> l(m_);
        return state_;
    }

private:
    static uint64_t s4ns() {
        timespec t;
        clock_gettime(CLOCK_MONOTONIC, &t);
        return uint64_t(t.tv_sec) * 1000000000 + uint64_t(t.tv_nsec);
    }
    void set(const State& s) {
        {
            const std::lock_guard<std::mutex> l(m_);
            if (s == state_) return;
            state_ = s;
        }
        changed_();
    }
    void run() {
        State s;
        std::string seenTempo, seenTrack;
        for (unsigned n = 0;; ++n) {
            usleep(20000);
            if (!on_) {
                if (n) set(s = {}), light_.reset(), page_.reset(), picture_.close(), seenTempo = seenTrack = "", top_ = 0;
                n = unsigned(-1);
                continue;
            }
            if (fake_) {
                char t[4][16] = {"-", "-", "-", "-"};
                if (FILE* f = std::fopen(fake_, "r")) {
                    if (std::fscanf(f, "%15s %15s %15s %15s", t[0], t[1], t[2], t[3]) == 4) s = {t[0], t[1], t[2], t[3]};
                    std::fclose(f);
                }
                set(s);
                continue;
            }
            play(s);
            if (n % 3 == 0) {
                const int p = page_.read();
                s.page = p < 0 ? "-" : kPages[p].name;
            }
            if (n % 5 == 0) {
                std::string tempo, track;
                picture_.read([&](const uint32_t* px, int stride) { tempo = readTempo(px, stride), track = readTrack(px, stride); });
                // Twice the same: the app may have been drawing. Not shown (a menu): it stays what it was
                if (!tempo.empty() && tempo == seenTempo) s.tempo = tempo;
                if (!track.empty() && track == seenTrack) s.track = track;
                seenTempo = tempo, seenTrack = track;
            }
            if (on_) set(s);
        }
    }
    void play(State& s) {
        const uint64_t now = s4ns(), pressed = pressed_;
        const double tempo = s.tempo == "-" ? 60 : std::max(20.0, std::atof(s.tempo.c_str())), beatNs = 60e9 / tempo;
        if (tempo < top_ * 0.98) dropped_ = now, top_ = tempo;
        top_ = std::max(top_, tempo);
        const bool justPressed = pressed && now - pressed < 1000000000ull;
        const bool dropped = dropped_ && double(now - dropped_) < beatNs * 2.5;  // it may be waiting for a slower clock
        const uint64_t otherNs = uint64_t(400e6 + beatNs * 3);
        light_.read(now, dropped && !justPressed ? otherNs : uint64_t((justPressed ? 130e6 : 400e6) + beatNs * 0.1), otherNs);
        const auto l = light_.ok() ? light_.state() : PlayLight::Unknown;
        s.playing = l == PlayLight::Unknown ? "-" : l == PlayLight::Playing ? "yes" : "no";
    }

    std::function<void()> changed_;
    const char* fake_ = nullptr;
    std::atomic<bool> on_{false};
    std::atomic<uint64_t> pressed_{0};
    std::mutex m_;
    State state_;
    PlayLight light_;
    PageReader page_;
    Picture picture_;
    double top_ = 0;
    uint64_t dropped_ = 0;
};

}  // namespace s4status
