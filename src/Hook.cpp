// libs4hook.so: brings the shared overlay and panel mirror (lib/Overlay.h) to the S-4 app.
//
// Loaded with LD_PRELOAD into S4-service, whose child /usr/bin/S4 inherits it. It does nothing in any other process.
// In S4 it wraps ioctl():
//  - SPI reads (SPI_IOC_MESSAGE): publish the 6 panel bytes, apply injected presses, hide captured buttons and
//    claimed controls, turn the knobs for apps (Input.h);
//  - the first DRM page flip: remember the display fd and CRTC and start the overlay plane thread.
// No factory file is changed; without LD_PRELOAD the S-4 app runs exactly as shipped.
#include <dlfcn.h>
#include <linux/spi/spidev.h>
#include <sys/ioctl.h>

#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "Feel.h"
#include "Overlay.h"

extern "C" char* program_invocation_short_name;

namespace {

using IoctlFn = int (*)(int, unsigned long, ...);
IoctlFn realIoctl = nullptr;
int active = -1;  // -1 unknown, 0 not the S-4 app, 1 S-4 app
void* shm = nullptr;
uint64_t lastShmTry = 0;
s4ov::Plane* plane = nullptr;
bool planeTried = false;

bool isS4() {
    if (active < 0) active = std::strcmp(program_invocation_short_name, "S4") == 0 ? 1 : 0;
    return active == 1;
}

void logLine(const char* msg) {
    if (FILE* f = std::fopen("/tmp/s4hook.log", "a")) {
        std::fprintf(f, "%s\n", msg);
        std::fclose(f);
    }
}

}  // namespace

extern "C" int ioctl(int fd, unsigned long request, ...) {
    if (!realIoctl) realIoctl = reinterpret_cast<IoctlFn>(dlsym(RTLD_NEXT, "ioctl"));
    va_list ap;
    va_start(ap, request);
    void* arg = va_arg(ap, void*);
    va_end(ap);
    if (!isS4()) return realIoctl(fd, request, arg);

    // SPI panel read: 6-byte full-duplex transfer
    if (_IOC_TYPE(request) == SPI_IOC_MAGIC && _IOC_NR(request) == 0) {
        const int r = realIoctl(fd, request, arg);
        auto* t = static_cast<spi_ioc_transfer*>(arg);
        if (r >= 0 && t && t->len == 6 && t->rx_buf) {
            if (!shm && s4ov::nowMs() - lastShmTry > 1000) {
                lastShmTry = s4ov::nowMs();
                shm = s4ov::open(false);
            }
            static s4in::Reader* input = new s4in::Reader;  // never destroyed: this thread may outlive main()
            auto* rx = reinterpret_cast<uint8_t*>(uintptr_t(t->rx_buf));
            s4ov::publishPanel(shm, rx, *input);
            // Turns sent by apps: libs4knobs.so makes them if it is loaded, as its curves would change them otherwise
            static const auto turn = reinterpret_cast<void (*)(int, int, int)>(dlsym(RTLD_DEFAULT, "s4knobs_turn"));
            static s4feel::Knobs* own = turn ? nullptr : new s4feel::Knobs;
            for (int k = 0; k < s4enc::kKnobs; ++k)
                if (bool fast; const int q = input->take(k, &fast)) turn ? turn(k, q, fast) : own->send(k, q, fast);
            if (own) {
                static const s4feel::Config plain;  // no curves
                timespec now;
                clock_gettime(CLOCK_MONOTONIC, &now);
                own->apply(rx, uint64_t(now.tv_sec) * 1000000 + uint64_t(now.tv_nsec) / 1000, plain, false);
            }
        }
        return r;
    }

    // DRM page flip (legacy API, as the S-4 app uses): learn the display and start the overlay plane once
    if (_IOC_TYPE(request) == DRM_IOCTL_BASE && _IOC_NR(request) == _IOC_NR(DRM_IOCTL_MODE_PAGE_FLIP) && !planeTried) {
        planeTried = true;
        const uint32_t crtc = static_cast<drm_mode_crtc_page_flip*>(arg)->crtc_id;
        plane = new s4ov::Plane;
        char msg[96];
        if (plane->start(fd, crtc)) {
            std::snprintf(msg, sizeof msg, "s4hook: overlay plane %u on crtc %u", plane->planeId(), crtc);
        } else {
            std::snprintf(msg, sizeof msg, "s4hook: no overlay plane (crtc %u)", crtc);
            delete plane;
            plane = nullptr;
        }
        logLine(msg);
    }
    return realIoctl(fd, request, arg);
}
