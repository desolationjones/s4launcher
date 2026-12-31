// Whether the main knob of the S-4 app sets a value on the screen it shows now (tempo, or the volume on MIX) or moves
// through a list. Lists move one item per count of the knob, so a feel (Feel.h) would lose items there.
//
// Told from the picture: the metronome next to the tempo is on every page and in no menu or browser, and MIX has its own
// symbol. Checked on OS 2.2.0: 19 pages and 6 menus or browsers, all exact. Anything else counts as a list, so with
// another firmware or theme the knob keeps the S-4's own feel.
#pragma once

#include <drm_fourcc.h>
#include <fcntl.h>
#include <linux/dma-buf.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace s4screen {

constexpr int kW = 640, kH = 960;  // the buffer is portrait: landscape (x, y) is column 639 - y of row x
struct Icon {
    int x, y, w, h;
    const uint64_t* rows;  // bit i of rows[j]: pixel (x + i, y + j) is light
};
constexpr uint64_t kMetronomeRows[] = {
    0x3000ull, 0x7800ull, 0x780cull, 0x7c1cull, 0xfc1cull, 0xcc18ull, 0x1ce38ull, 0x1c630ull, 0x38770ull,
    0x38770ull, 0x303e0ull, 0x703e0ull, 0x601c0ull, 0xe01c0ull, 0xe01c0ull, 0x1c03e0ull, 0x1c03e0ull,
    0x180370ull, 0x380770ull, 0x300638ull, 0x700e38ull, 0x600e18ull, 0xe00c1cull, 0xe01c0cull, 0x1c0180eull,
    0x1c0380eull, 0x1ffffffull, 0x3ffffffull, 0x1fffffeull};
constexpr uint64_t kMixRows[] = {
    0x3ffffffffffull, 0x3ffffffffffull, 0x3ffffffffffull, 0x3fe3fffe1ffull, 0x3fe3fffe1ffull,
    0x3fe3fffe1ffull, 0x3fe3fffe1ffull, 0x3fe3fffe1ffull, 0x3fe3fffe1ffull, 0x3fe3ff8e1ffull,
    0x3fe3ff0e1ffull, 0x3fe3ff0e1ffull, 0x3fe3ff0e1ffull, 0x3fe3ff0e1ffull, 0x3fe3ff0e1ffull,
    0x3fe3ff0e1ffull, 0x3fe3ff0e1ffull, 0x3fe3c70e1ffull, 0x3fe3870e1ffull, 0x3fe3870e1ffull,
    0x3fe3870e1ffull, 0x3fe3870e1ffull, 0x3fe3870e1ffull, 0x3fe3870e1ffull, 0x3fe3870e1ffull,
    0x3fe3870e1ffull, 0x3fe3870e1ffull, 0x3fe3870e1ffull, 0x3fe3870e1ffull, 0x3fe3870e1ffull,
    0x3fe3870e1ffull, 0x3fe3c70e1ffull, 0x3fe3c79f3ffull, 0x3ffffffffffull, 0x3ffffffffffull, 0x3ffffffffffull};
constexpr Icon kMetronome{712, 28, 26, 29, kMetronomeRows}, kMix{16, 24, 42, 36, kMixRows};

// px: the buffer, stride in pixels. left: how far to the left of its place the icon may be (a wider tempo)
inline bool shows(const uint32_t* px, int stride, const Icon& icon, int left) {
    constexpr int kCols = 96;
    static thread_local uint32_t part[kCols + 64][64];  // the buffer is slow to read, so each pixel is read once
    if (left + icon.w > kCols + 64 || icon.h > 64) return false;
    for (int i = 0; i < left + icon.w; ++i)
        std::memcpy(part[i], px + (icon.x - left + i) * stride + (kW - icon.y - icon.h), size_t(icon.h) * 4);
    const int allowed = icon.w * icon.h / 50;
    for (int off = left; off >= 0; --off) {
        int wrong = 0;
        for (int i = 0; i < icon.w && wrong <= allowed; ++i)
            for (int j = 0; j < icon.h; ++j)
                wrong += ((part[off + i][icon.h - 1 - j] >> 8 & 255) > 110) != ((icon.rows[j] >> i & 1) != 0);
        if (wrong <= allowed) return true;
    }
    return false;
}
inline bool setsValue(const uint32_t* px, int stride) { return shows(px, stride, kMetronome, 60) || shows(px, stride, kMix, 0); }

// Looks at the picture when told to, from one thread, with its own handle on the display
class Watcher {
public:
    // fb: the buffer of the app's last page flip
    void flipped(uint32_t fb) { fb_.store(fb, std::memory_order_relaxed); }
    void update() {
        const uint32_t fb = fb_.load(std::memory_order_relaxed);
        const bool v = fb && look(fb);
        at_ = nowMs();
        value_ = v;
    }
    bool value() const { return value_.load(std::memory_order_relaxed) && nowMs() - at_.load(std::memory_order_relaxed) < 400; }

private:
    static uint64_t nowMs() {
        timespec t;
        clock_gettime(CLOCK_MONOTONIC, &t);
        return uint64_t(t.tv_sec) * 1000 + uint64_t(t.tv_nsec) / 1000000;
    }
    bool look(uint32_t id) {
        for (int c = 0; fd_ < 0 && c < 4; ++c) {
            char path[32];
            std::snprintf(path, sizeof path, "/dev/dri/card%d", c);
            fd_ = ::open(path, O_RDWR | O_CLOEXEC);
            drmModeFB2* fb = fd_ < 0 ? nullptr : drmModeGetFB2(fd_, id);
            if (!fb && fd_ >= 0) ::close(fd_), fd_ = -1;
            else if (fb) release(fb);
        }
        if (fd_ < 0) return false;
        drmModeFB2* fb = drmModeGetFB2(fd_, id);
        if (!fb) return false;
        bool v = false;
        int buf = -1;
        if (fb->handles[0] && fb->width == kW && fb->height == kH && (fb->modifier == DRM_FORMAT_MOD_LINEAR || !(fb->flags & DRM_MODE_FB_MODIFIERS)) &&
            (fb->pixel_format == DRM_FORMAT_ARGB8888 || fb->pixel_format == DRM_FORMAT_XRGB8888) &&
            drmPrimeHandleToFD(fd_, fb->handles[0], O_RDONLY | O_CLOEXEC, &buf) == 0) {
            const size_t size = size_t(fb->pitches[0]) * kH + fb->offsets[0];
            void* m = mmap(nullptr, size, PROT_READ, MAP_SHARED, buf, 0);
            if (m != MAP_FAILED) {
                dma_buf_sync s{DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ};
                ::ioctl(buf, DMA_BUF_IOCTL_SYNC, &s);
                v = setsValue(reinterpret_cast<const uint32_t*>(static_cast<const uint8_t*>(m) + fb->offsets[0]), int(fb->pitches[0] / 4));
                s.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ;
                ::ioctl(buf, DMA_BUF_IOCTL_SYNC, &s);
                munmap(m, size);
            }
            ::close(buf);
        }
        release(fb);
        return v;
    }
    void release(drmModeFB2* fb) {
        if (fb->handles[0]) drmCloseBufferHandle(fd_, fb->handles[0]);
        drmModeFreeFB2(fb);
    }
    int fd_ = -1;
    std::atomic<uint32_t> fb_{0};
    std::atomic<bool> value_{false};
    std::atomic<uint64_t> at_{0};
};

}  // namespace s4screen
