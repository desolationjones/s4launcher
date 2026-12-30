// Shared overlay + front-panel mirror for the S-4 (header-only; also used by the factory-app hook).
//
// /dev/shm/s4-overlay holds:
//  - an overlay image (920x592 canvas, premultiplied ARGB) that the program in front shows on a spare DRM plane;
//  - a mirror of the front panel: the program that reads the panel (an s4ui app, or the S-4 app through the hook)
//    publishes the raw SPI bytes on every read, hides "captured" bits from itself (they read as released), and
//    applies "injected" presses (testing / automation).
// The owner of the overlay (s4-overlay, the Hotkeys service) writes the image and the masks. If the owner process
// dies, the publisher clears its image and capture, so a crashed prompt can't leave buttons captured.
#pragma once

#include <fcntl.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#include <drm_fourcc.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <thread>

#include "Input.h"

namespace s4ov {

constexpr const char* kPath = "/dev/shm/s4-overlay";
constexpr uint32_t kMagic = 0x53344F56;  // "S4OV"
constexpr uint32_t kVersion = 1;
constexpr int kW = 920, kH = 592, kInsetX = 20, kInsetY = 24;  // the visible canvas inside the bezel
constexpr int kPhysW = 640, kPhysH = 960;                       // the panel is portrait
constexpr size_t kHeaderSize = 4096;
constexpr size_t kSize = kHeaderSize + size_t(kW) * kH * 4;

struct Header {
    uint32_t magic, version, w, h;
    uint32_t frameSeq;      // seqlock for the image: odd while being written
    uint32_t visible;       // 1 = show the image
    uint32_t ownerPid;      // process that owns image + capture (0 = none)
    uint32_t panelSeq;      // seqlock for raw[]
    uint8_t raw[8];         // latest panel read (6 bytes, active-low), after injection, before capture
    uint32_t publisherPid;  // process that publishes raw[]
    uint32_t fullscreen;    // 1 = also cover the bezel margin around the canvas (opaque black)
    uint64_t publishMs;     // CLOCK_MONOTONIC ms of the last publish
    uint8_t capture[8];     // 1 bits are hidden from the front app (read as released)
    uint8_t inject[8];      // 1 bits read as pressed while injectUntilMs is in the future
    uint64_t injectUntilMs;
    char owner[32];         // what owns the overlay, for status
};
static_assert(sizeof(Header) < kHeaderSize, "header too large");

inline uint64_t nowMs() {
    using namespace std::chrono;
    return uint64_t(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}
template <class T> inline T ld(const T& v) { return __atomic_load_n(&v, __ATOMIC_ACQUIRE); }
template <class T> inline void st(T& v, T x) { __atomic_store_n(&v, x, __ATOMIC_RELEASE); }

inline Header* header(void* base) { return static_cast<Header*>(base); }
inline uint32_t* pixels(void* base) { return reinterpret_cast<uint32_t*>(static_cast<uint8_t*>(base) + kHeaderSize); }

// Maps the shared file. create: make it if missing (owners); publishers pass false and retry later.
inline void* open(bool create) {
    const int fd = ::open(kPath, O_RDWR | O_CLOEXEC | (create ? O_CREAT : 0), 0666);
    if (fd < 0) return nullptr;
    if (create) fchmod(fd, 0666);
    struct stat sb {};
    if (fstat(fd, &sb) != 0 || (size_t(sb.st_size) < kSize && (!create || ftruncate(fd, off_t(kSize)) != 0))) {
        ::close(fd);
        return nullptr;
    }
    void* p = mmap(nullptr, kSize, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    ::close(fd);
    if (p == MAP_FAILED) return nullptr;
    Header* h = header(p);
    if (h->magic != kMagic || h->version != kVersion) {
        if (!create) {
            munmap(p, kSize);
            return nullptr;
        }
        std::memset(p, 0, kHeaderSize);
        h->w = kW;
        h->h = kH;
        h->version = kVersion;
        st(h->magic, kMagic);
    }
    return p;
}

// ---- panel mirror (publisher side: whoever reads the panel) ------------------------------------------------------

// Call right after each 6-byte panel read: applies injected presses, publishes the bytes, then hides captured bits
// from the caller. Also expires the overlay of a dead owner (checked about once a second). `in` adds the input service's
// buttons and claims (Input.h); base may be null (no overlay yet).
inline void publishPanel(void* base, uint8_t* rx, s4in::Reader& in) {
    if (!base) {
        in.merge(rx);
        in.filter(rx, nullptr);
        return;
    }
    Header* h = header(base);
    const uint64_t t = nowMs();
    if (t < ld(h->injectUntilMs))
        for (int i = 0; i < 6; ++i) rx[i] = uint8_t(rx[i] & ~h->inject[i]);
    in.merge(rx);
    const uint32_t s = ld(h->panelSeq);
    st(h->panelSeq, s + 1);
    std::memcpy(h->raw, rx, 6);
    st(h->panelSeq, s + 2);
    st(h->publisherPid, uint32_t(getpid()));
    if (t - ld(h->publishMs) > 1000) {  // about once a second: drop a dead owner's overlay and capture
        const uint32_t owner = ld(h->ownerPid);
        if (owner && kill(pid_t(owner), 0) != 0 && errno == ESRCH) {
            std::memset(h->capture, 0, sizeof h->capture);
            st(h->visible, 0u);
            st(h->fullscreen, 0u);
            st(h->ownerPid, 0u);
            st(h->frameSeq, ld(h->frameSeq) + 2);
        }
    }
    st(h->publishMs, t);
    in.filter(rx, h->capture);
    for (int i = 0; i < 6; ++i) rx[i] = uint8_t(rx[i] | h->capture[i]);
}

// Reader side (prompt tools, Hotkeys): copies the latest raw bytes. Returns false if nobody has published in the
// last 500 ms (no front program reads the panel through s4ui or the hook).
inline bool readPanel(void* base, uint8_t* out) {
    Header* h = header(base);
    for (int tries = 0; tries < 100; ++tries) {
        const uint32_t a = ld(h->panelSeq);
        if (a & 1) continue;
        std::memcpy(out, h->raw, 6);
        if (ld(h->panelSeq) == a) return nowMs() - ld(h->publishMs) < 500;
    }
    return false;
}

// ---- overlay image ----------------------------------------------------------------------------------------------

// Copies the canvas-sized ARGB image into a portrait 640x960 plane buffer (rotated like Display::present).
inline void rotateInto(const uint32_t* src, uint32_t* dst, int dstStride) {
    for (int ty = 0; ty < kH; ty += 8)
        for (int tx = 0; tx < kW; tx += 8)
            for (int ly = ty, ly1 = (ty + 8 < kH ? ty + 8 : kH); ly < ly1; ++ly) {
                const uint32_t* s = src + ly * kW + tx;
                uint32_t* d = dst + (tx + kInsetX) * dstStride + (kPhysW - 1 - (ly + kInsetY));
                const int n = (kW - tx < 8 ? kW - tx : 8);
                for (int k = 0; k < n; ++k) d[k * dstStride] = s[k];
            }
}

// Shows the shared image on a spare overlay plane of the program that owns the display. A background thread checks
// the shared file every 20 ms and only copies when the image changed, so the program never has to redraw for it.
class Plane {
public:
    ~Plane() { stop(); }
    // fd: the display's DRM fd (master); crtc: the CRTC in use
    bool start(int fd, uint32_t crtc) {
        fd_ = fd;
        crtc_ = crtc;
        if (!findPlane() || !createFb()) return false;
        running_ = true;
        thread_ = std::thread([this] { loop(); });
        return true;
    }
    void stop() {
        if (!running_) return;
        running_ = false;
        if (thread_.joinable()) thread_.join();
        if (shown_) drmModeSetPlane(fd_, plane_, crtc_, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
        shown_ = false;
        if (map_) munmap(map_, size_);
        if (fb_) drmModeRmFB(fd_, fb_);
        if (handle_) {
            drm_mode_destroy_dumb dd{};
            dd.handle = handle_;
            drmIoctl(fd_, DRM_IOCTL_MODE_DESTROY_DUMB, &dd);
        }
        map_ = nullptr;
        fb_ = handle_ = 0;
        if (shm_) munmap(shm_, kSize);
        shm_ = nullptr;
    }
    uint32_t planeId() const { return plane_; }

private:
    bool findPlane() {
        drmModeRes* res = drmModeGetResources(fd_);
        if (!res) return false;
        int idx = -1;
        for (int i = 0; i < res->count_crtcs; ++i)
            if (res->crtcs[i] == crtc_) idx = i;
        drmModeFreeResources(res);
        if (idx < 0) return false;
        drmModePlaneRes* pr = drmModeGetPlaneResources(fd_);  // overlay planes only (no universal-planes cap)
        if (!pr) return false;
        for (uint32_t i = 0; i < pr->count_planes; ++i) {  // the last free one is the topmost
            drmModePlane* p = drmModeGetPlane(fd_, pr->planes[i]);
            if (!p) continue;
            if ((p->possible_crtcs & (1u << idx)) && p->fb_id == 0) {
                for (uint32_t f = 0; f < p->count_formats; ++f)
                    if (p->formats[f] == DRM_FORMAT_ARGB8888) plane_ = p->plane_id;
            }
            drmModeFreePlane(p);
        }
        drmModeFreePlaneResources(pr);
        return plane_ != 0;
    }
    bool createFb() {
        drm_mode_create_dumb cd{};
        cd.width = kPhysW;
        cd.height = kPhysH;
        cd.bpp = 32;
        if (drmIoctl(fd_, DRM_IOCTL_MODE_CREATE_DUMB, &cd) != 0) return false;
        handle_ = cd.handle;
        pitch_ = cd.pitch;
        size_ = cd.size;
        const uint32_t handles[4] = {handle_}, pitches[4] = {pitch_}, offsets[4] = {0};
        if (drmModeAddFB2(fd_, kPhysW, kPhysH, DRM_FORMAT_ARGB8888, handles, pitches, offsets, &fb_, 0) != 0) return false;
        drm_mode_map_dumb md{};
        md.handle = handle_;
        if (drmIoctl(fd_, DRM_IOCTL_MODE_MAP_DUMB, &md) != 0) return false;
        void* p = mmap(nullptr, size_, PROT_READ | PROT_WRITE, MAP_SHARED, fd_, off_t(md.offset));
        if (p == MAP_FAILED) return false;
        map_ = static_cast<uint32_t*>(p);
        std::memset(map_, 0, size_);
        return true;
    }
    void loop() {
        uint64_t lastOpen = 0;
        while (running_) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            if (!shm_) {
                if (nowMs() - lastOpen < 1000) continue;
                lastOpen = nowMs();
                shm_ = open(false);
                if (!shm_) continue;
            }
            Header* h = header(shm_);
            const bool vis = ld(h->visible) != 0;
            const uint32_t seq = ld(h->frameSeq);
            const bool full = ld(h->fullscreen) != 0;
            if (vis && full != full_) {  // margin outside the canvas: transparent, or black for full-screen overlays
                full_ = full;
                const uint32_t m = full ? 0xFF000000u : 0u;
                for (uint32_t i = 0; i < size_ / 4; ++i) map_[i] = m;
                lastSeq_ = ~0u;  // the canvas area is copied again below
            }
            if (vis && !(seq & 1) && seq != lastSeq_) {
                rotateInto(pixels(shm_), map_, int(pitch_ / 4));
                if (ld(h->frameSeq) == seq) lastSeq_ = seq;  // else copy again next round
            }
            if (vis != shown_) {
                if (vis) drmModeSetPlane(fd_, plane_, crtc_, fb_, 0, 0, 0, kPhysW, kPhysH, 0, 0, kPhysW << 16, kPhysH << 16);
                else drmModeSetPlane(fd_, plane_, crtc_, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
                shown_ = vis;
            }
        }
    }
    int fd_ = -1;
    uint32_t crtc_ = 0, plane_ = 0, handle_ = 0, fb_ = 0, pitch_ = 0;
    uint64_t size_ = 0;
    uint32_t* map_ = nullptr;
    void* shm_ = nullptr;
    uint32_t lastSeq_ = ~0u;
    bool shown_ = false, full_ = false;
    std::atomic<bool> running_{false};
    std::thread thread_;
};

// Panel bit positions (byte, bit), active-low, in s4::Button order; then the select encoder A, B, press.
struct BitPos {
    uint8_t byte, bit;
};
constexpr BitPos kButtonBits[21] = {
    {5, 4}, {4, 4}, {3, 7}, {3, 0}, {3, 6}, {3, 1}, {3, 4}, {3, 3}, {0, 4}, {0, 3}, {3, 2},
    {3, 5}, {4, 1}, {4, 2}, {2, 3}, {2, 4}, {4, 0}, {4, 3}, {1, 4}, {1, 3}, {5, 3},
};
constexpr const char* kButtonIds[21] = {"PROJECT", "CONFIG", "MOD",  "TRIANGLE", "SQUARE", "HEXAGON", "CIRCLE",
                                        "MATERIAL", "GRANULAR", "FILTER", "COLOR", "SPACE", "PLAY", "COPY",
                                        "CLEAR", "CTRL", "TRACK", "SCENE", "MIX", "PERFORM", "TEMP"};
constexpr BitPos kSelA{4, 7}, kSelB{4, 6}, kSelPress{4, 5};
inline bool down(const uint8_t* raw, BitPos b) { return !((raw[b.byte] >> b.bit) & 1); }

}  // namespace s4ov
