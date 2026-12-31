#pragma once

#include <fcntl.h>
#include <linux/i2c-dev.h>
#include <linux/i2c.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <cstdint>

// Whether the S-4 app plays, from the light of its Play button, for Link Clock (when SYNC OUT is off) and the input service. The light is steady while it
// is stopped and fades once per beat while it plays; the fade fills the beat at any tempo, and other buttons and pages
// don't change it (OS 2.2.0). Only reads the light controller, and only makes sense while the S-4 app is in front.
class PlayLight {
public:
    PlayLight() : fd_(open("/dev/i2c-6", O_RDWR | O_CLOEXEC)) {}
    ~PlayLight() {
        if (fd_ >= 0) close(fd_);
    }
    enum State { Unknown, Stopped, Playing };
    bool ok() const { return fd_ >= 0 && errors_ < 10; }
    State state() const { return state_; }
    bool fading() const { return moves_ > 0; }
    void reset() { state_ = Unknown, level_ = -1, moves_ = errors_ = 0; }
    // True if the light has moved twice since `ns`: the S-4 has started
    bool movedSince(uint64_t ns) const { return moves_ >= 2 && before_ > ns; }
    // `steadyNs`: how long the light has to stay the same to count as stopped. When the tempo drops, the S-4 waits for
    // the clock and the light freezes anywhere in its fade for up to a beat, so at another level than the one it had when
    // last stopped, it takes `otherNs` (that level changes with the brightness setting).
    void read(uint64_t now, uint64_t steadyNs, uint64_t otherNs) {
        uint8_t reg = 1 + 36, v[2];  // the green channel of PLAY (chip 0x33), 16 bits
        i2c_msg m[2] = {{0x33, 0, 1, &reg}, {0x33, I2C_M_RD, 2, v}};
        i2c_rdwr_ioctl_data d{m, 2};
        if (ioctl(fd_, I2C_RDWR, &d) != 2) {
            ++errors_;
            return;
        }
        errors_ = 0;
        const int level = v[0] | v[1] << 8;
        if (level != level_) {
            if (level_ >= 0) ++moves_, before_ = at_;
            level_ = level;
            at_ = now;
            if (moves_ >= 3) state_ = Playing;  // a single change is a brightness setting, not a beat
        } else if (now - at_ > (rest_ < 0 || level == rest_ ? steadyNs : otherNs)) {
            state_ = Stopped;
            rest_ = level;
            moves_ = 0;
        }
    }

private:
    int fd_, level_ = -1, rest_ = -1, moves_ = 0, errors_ = 0;
    uint64_t at_ = 0, before_ = 0;  // the last change, and the one before
    State state_ = Unknown;
};
