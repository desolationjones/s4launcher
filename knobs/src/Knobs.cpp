// libs4knobs.so: encoder curves for the S-4 app (lib/Feel.h), from /opt/s4-knobs/knobs.conf.
//
// Loaded with LD_PRELOAD into S4-service, whose child /usr/bin/S4 inherits it. It does nothing in any other process.
// In S4 it wraps ioctl(): the knob lines in the panel reads (SPI) are shaped, and page flips tell which picture is shown
// (S4Screen.h). No factory file is changed. It doesn't need the Launcher; next to libs4hook.so it goes first in
// LD_PRELOAD, so the panel mirror sees the real turns.
#include <dlfcn.h>
#include <linux/spi/spidev.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/stat.h>

#include <atomic>
#include <cstdarg>
#include <thread>

#include "Feel.h"
#include "S4Screen.h"

extern "C" char* program_invocation_short_name;

// Should two copies ever be loaded, both see the first one's variable, and only one shapes the knobs.
extern "C" __attribute__((visibility("default"))) std::atomic<const void*> s4knobs_owner;
std::atomic<const void*> s4knobs_owner{nullptr};

namespace {

using IoctlFn = int (*)(int, unsigned long, ...);

struct State {  // never destroyed: the thread may outlive main()
    s4screen::Watcher screen;
    s4feel::Knobs knobs;
    std::atomic<const s4feel::Config*> conf{new s4feel::Config};  // the default: both off

    void run() {
        struct stat was {};
        for (unsigned n = 0;; ++n) {
            if (n % 8 == 0) {  // the settings, about every 0.6 s
                struct stat st {};
                if (stat(s4feel::kConfPath, &st) != 0) st = {};
                if (n == 0 || st.st_ino != was.st_ino || st.st_size != was.st_size || st.st_mtim.tv_sec != was.st_mtim.tv_sec ||
                    st.st_mtim.tv_nsec != was.st_mtim.tv_nsec) {
                    was = st;
                    auto* c = new s4feel::Config;
                    s4feel::load(*c);
                    conf.store(c, std::memory_order_release);  // the old one is left: the panel thread may be using it
                }
            }
            if (conf.load(std::memory_order_relaxed)->main.on) screen.update();
            usleep(80000);
        }
    }
    void start() {
        sigset_t all, old;  // the app's signals are for its own threads
        sigfillset(&all);
        pthread_sigmask(SIG_SETMASK, &all, &old);
        std::thread([this] { run(); }).detach();
        pthread_sigmask(SIG_SETMASK, &old, nullptr);
    }
};

State& state() {
    static State* s = new State;
    return *s;
}

bool isS4() {
    static const bool is = std::strcmp(program_invocation_short_name, "S4") == 0;
    return is;
}

bool mine() {
    static const char me = 0;
    const void* none = nullptr;
    return s4knobs_owner.compare_exchange_strong(none, &me) || none == &me;
}

}  // namespace

// For libs4hook.so: turns sent by apps through the input service, in line changes. Called on the panel thread, inside
// the ioctl() below (this library comes first).
extern "C" __attribute__((visibility("default"))) void s4knobs_turn(int knob, int changes, int fast) {
    state().knobs.send(knob, changes, fast != 0);
}

extern "C" __attribute__((visibility("default"))) int ioctl(int fd, unsigned long request, ...) {
    static const IoctlFn real = reinterpret_cast<IoctlFn>(dlsym(RTLD_NEXT, "ioctl"));
    va_list ap;
    va_start(ap, request);
    void* arg = va_arg(ap, void*);
    va_end(ap);
    if (!isS4()) return real(fd, request, arg);

    if (_IOC_TYPE(request) == SPI_IOC_MAGIC && _IOC_NR(request) == 0) {  // the panel: a 6-byte full-duplex transfer
        const int r = real(fd, request, arg);
        const int err = errno;
        auto* t = static_cast<spi_ioc_transfer*>(arg);
        if (r >= 0 && t && t->len == 6 && t->rx_buf && mine()) {
            State& s = state();
            static const bool started = (s.start(), true);
            (void)started;
            timespec now;
            clock_gettime(CLOCK_MONOTONIC, &now);
            s.knobs.apply(reinterpret_cast<uint8_t*>(uintptr_t(t->rx_buf)), uint64_t(now.tv_sec) * 1000000 + uint64_t(now.tv_nsec) / 1000,
                          *s.conf.load(std::memory_order_acquire), s.screen.value());
        }
        errno = err;
        return r;
    }
    if (_IOC_TYPE(request) == DRM_IOCTL_BASE && _IOC_NR(request) == _IOC_NR(DRM_IOCTL_MODE_PAGE_FLIP) && mine())
        state().screen.flipped(static_cast<drm_mode_crtc_page_flip*>(arg)->fb_id);
    return real(fd, request, arg);
}
