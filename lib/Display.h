// DRM/KMS output on the S-4's DSI panel (640x960 portrait), double-buffered with page flips.
// Callers draw into a landscape 960x640 XRGB8888 Canvas; present() rotates it into the back buffer.
#pragma once

#include <cstdint>
#include <string>

namespace s4ov {
class Plane;
}

namespace s4 {

class Canvas;

class Display {
public:
    ~Display();
    bool open(std::string* error);
    void present(const Canvas& c);  // waits for the previous flip, then flips to the new frame
    void close();

    static constexpr int kPhysW = 640, kPhysH = 960;

private:
    struct Fb {
        uint32_t handle = 0, fbId = 0, pitch = 0;
        uint64_t size = 0;
        uint32_t* map = nullptr;
    };
    bool createFb(Fb& fb);
    void destroyFb(Fb& fb);
    void waitFlip();

    int fd_ = -1;
    uint32_t connId_ = 0, crtcId_ = 0;
    void* mode_ = nullptr;  // drmModeModeInfo
    void* savedCrtc_ = nullptr;
    Fb fb_[2];
    int back_ = 0;
    bool flipPending_ = false;
    s4ov::Plane* overlay_ = nullptr;  // shared overlay (toasts, prompts) on a spare plane
};

}  // namespace s4
