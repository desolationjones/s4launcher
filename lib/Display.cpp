#include "Display.h"

#include <algorithm>

#include <fcntl.h>
#include <poll.h>
#include <sys/mman.h>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

#include <cstring>

#include "Canvas.h"
#include "Overlay.h"

namespace s4 {

Display::~Display() { close(); }

bool Display::open(std::string* error) {
    auto fail = [&](const std::string& m) {
        if (error) *error = m;
        close();
        return false;
    };
    // find the card with a connected DSI connector
    for (int card = 0; card < 4 && !connId_; ++card) {
        std::string path = "/dev/dri/card" + std::to_string(card);
        int fd = ::open(path.c_str(), O_RDWR | O_CLOEXEC);
        if (fd < 0) continue;
        drmModeRes* res = drmModeGetResources(fd);
        if (!res) {
            ::close(fd);
            continue;
        }
        for (int i = 0; i < res->count_connectors && !connId_; ++i) {
            drmModeConnector* c = drmModeGetConnector(fd, res->connectors[i]);
            if (!c) continue;
            if (c->connector_type == DRM_MODE_CONNECTOR_DSI && c->connection == DRM_MODE_CONNECTED && c->count_modes > 0) {
                uint32_t crtc = 0;
                if (c->encoder_id) {
                    drmModeEncoder* e = drmModeGetEncoder(fd, c->encoder_id);
                    if (e) {
                        crtc = e->crtc_id;
                        drmModeFreeEncoder(e);
                    }
                }
                for (int k = 0; k < c->count_encoders && !crtc; ++k) {
                    drmModeEncoder* e = drmModeGetEncoder(fd, c->encoders[k]);
                    if (!e) continue;
                    for (int j = 0; j < res->count_crtcs; ++j)
                        if (e->possible_crtcs & (1u << j)) {
                            crtc = res->crtcs[j];
                            break;
                        }
                    drmModeFreeEncoder(e);
                }
                if (crtc) {
                    fd_ = fd;
                    connId_ = c->connector_id;
                    crtcId_ = crtc;
                    auto* m = new drmModeModeInfo;
                    *m = c->modes[0];
                    mode_ = m;
                }
            }
            drmModeFreeConnector(c);
        }
        drmModeFreeResources(res);
        if (!connId_) ::close(fd);
    }
    if (!connId_) return fail("no connected DSI display found");
    drmSetMaster(fd_);  // succeeds when no other process holds the display (factory app stopped)
    auto* m = static_cast<drmModeModeInfo*>(mode_);
    if (m->hdisplay != kPhysW || m->vdisplay != kPhysH)
        return fail("unexpected display mode " + std::to_string(m->hdisplay) + "x" + std::to_string(m->vdisplay));
    savedCrtc_ = drmModeGetCrtc(fd_, crtcId_);
    for (auto& f : fb_)
        if (!createFb(f)) return fail("cannot create framebuffers");
    if (drmModeSetCrtc(fd_, crtcId_, fb_[0].fbId, 0, 0, &connId_, 1, m) != 0)
        return fail(std::string("drmModeSetCrtc failed: ") + std::strerror(errno));
    back_ = 1;
    overlay_ = new s4ov::Plane;
    if (!overlay_->start(fd_, crtcId_)) {  // optional: no spare plane means no overlays
        delete overlay_;
        overlay_ = nullptr;
    }
    return true;
}

bool Display::createFb(Fb& fb) {
    drm_mode_create_dumb cd{};
    cd.width = kPhysW;
    cd.height = kPhysH;
    cd.bpp = 32;
    if (drmIoctl(fd_, DRM_IOCTL_MODE_CREATE_DUMB, &cd) != 0) return false;
    fb.handle = cd.handle;
    fb.pitch = cd.pitch;
    fb.size = cd.size;
    if (drmModeAddFB(fd_, kPhysW, kPhysH, 24, 32, fb.pitch, fb.handle, &fb.fbId) != 0) return false;
    drm_mode_map_dumb md{};
    md.handle = fb.handle;
    if (drmIoctl(fd_, DRM_IOCTL_MODE_MAP_DUMB, &md) != 0) return false;
    void* p = mmap(nullptr, fb.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd_, off_t(md.offset));
    if (p == MAP_FAILED) return false;
    fb.map = static_cast<uint32_t*>(p);
    std::memset(fb.map, 0, fb.size);
    return true;
}

void Display::destroyFb(Fb& fb) {
    if (fb.map) munmap(fb.map, fb.size);
    if (fb.fbId) drmModeRmFB(fd_, fb.fbId);
    if (fb.handle) {
        drm_mode_destroy_dumb dd{};
        dd.handle = fb.handle;
        drmIoctl(fd_, DRM_IOCTL_MODE_DESTROY_DUMB, &dd);
    }
    fb = Fb{};
}

static void onFlip(int, unsigned, unsigned, unsigned, void* data) { *static_cast<bool*>(data) = false; }

void Display::waitFlip() {
    while (flipPending_) {
        pollfd p{fd_, POLLIN, 0};
        if (poll(&p, 1, 100) <= 0) {
            flipPending_ = false;  // don't hang if the event never comes
            break;
        }
        drmEventContext ev{};
        ev.version = 2;
        ev.page_flip_handler = onFlip;
        drmHandleEvent(fd_, &ev);
    }
}

void Display::present(const Canvas& c) {
    waitFlip();
    Fb& fb = fb_[back_];
    // canvas (lx, ly) -> landscape (lx + insetX, ly + insetY) -> physical column 639 - ly', row lx' (8x8 tiles for
    // cache locality). The margins outside the canvas stay black (buffers are zeroed at creation).
    constexpr int ix = Canvas::kInsetX, iy = Canvas::kInsetY;
    const uint32_t* src = c.pixels();
    const int stride = int(fb.pitch / 4);
    for (int ty = 0; ty < Canvas::kH; ty += 8)
        for (int tx = 0; tx < Canvas::kW; tx += 8)
            for (int ly = ty, ly1 = std::min(ty + 8, Canvas::kH); ly < ly1; ++ly) {
                const uint32_t* s = src + ly * Canvas::kW + tx;
                uint32_t* d = fb.map + (tx + ix) * stride + (kPhysW - 1 - (ly + iy));
                const int n = std::min(8, Canvas::kW - tx);  // the canvas need not be a multiple of 8
                for (int k = 0; k < n; ++k) d[k * stride] = s[k];
            }
    if (drmModePageFlip(fd_, crtcId_, fb.fbId, DRM_MODE_PAGE_FLIP_EVENT, &flipPending_) == 0) {
        flipPending_ = true;
    } else {
        drmModeSetCrtc(fd_, crtcId_, fb.fbId, 0, 0, &connId_, 1, static_cast<drmModeModeInfo*>(mode_));
    }
    back_ ^= 1;
}

void Display::close() {
    delete overlay_;  // stops its thread and detaches the plane
    overlay_ = nullptr;
    if (fd_ >= 0) {
        waitFlip();
        if (savedCrtc_) {
            auto* s = static_cast<drmModeCrtc*>(savedCrtc_);
            drmModeSetCrtc(fd_, s->crtc_id, s->buffer_id, s->x, s->y, &connId_, 1, &s->mode);
            drmModeFreeCrtc(s);
            savedCrtc_ = nullptr;
        }
        for (auto& f : fb_) destroyFb(f);
        drmDropMaster(fd_);
        ::close(fd_);
        fd_ = -1;
    }
    delete static_cast<drmModeModeInfo*>(mode_);
    mode_ = nullptr;
    connId_ = crtcId_ = 0;
}

}  // namespace s4
