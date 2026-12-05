// USB keyboards through evdev (/dev/input/event*), US layout. Hot-plug is picked up by rescanning every 2 s.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace s4 {

struct KeyEvent {
    uint16_t code = 0;  // linux/input-event-codes.h KEY_*
    uint32_t ch = 0;    // printable character (ASCII) or 0
    bool ctrl = false, shift = false, alt = false;
};

class Keyboard {
public:
    ~Keyboard();
    void poll(std::vector<KeyEvent>& out);  // non-blocking; also rescans for new keyboards
    bool connected() const { return !devs_.empty(); }
    void close();

private:
    void rescan();
    struct Dev {
        int fd;
        std::string path;
    };
    std::vector<Dev> devs_;
    int64_t lastScanMs_ = -100000;
    bool shift_ = false, ctrl_ = false, alt_ = false, caps_ = false;
};

}  // namespace s4
