#include "Panel.h"

#include "Overlay.h"

#include <fcntl.h>
#include <linux/i2c-dev.h>
#include <linux/spi/spidev.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstring>

namespace s4 {

int Panel::transitionsPerDetent = 2;

namespace {

struct Bit {
    uint8_t byte, bit;
};
// Button bits (active-low), in Button order
constexpr Bit kButtonBits[] = {
    {5, 4}, {4, 4}, {3, 7}, {3, 0}, {3, 6}, {3, 1}, {3, 4}, {3, 3}, {0, 4}, {0, 3}, {3, 2},
    {3, 5}, {4, 1}, {4, 2}, {2, 3}, {2, 4}, {4, 0}, {4, 3}, {1, 4}, {1, 3}, {5, 3},
};
// LED groups: chip index (0 = 0x30, 1 = 0x33), group (channels 3g..3g+2 = G, B, R)
struct LedPos {
    uint8_t chip, group;
};
constexpr LedPos kLeds[] = {
    {0, 10}, {0, 11}, {1, 11}, {1, 7}, {1, 10}, {1, 8}, {1, 9}, {0, 7}, {0, 6}, {0, 5}, {0, 4},
    {0, 3},  {1, 6},  {1, 5},  {1, 4}, {0, 9},  {1, 3}, {1, 2}, {1, 1}, {1, 0}, {0, 8},
};
const char* kButtonNames[] = {"project", "config",     "mod",    "triangle", "square", "hexagon", "circle",
                              "sampler", "granular",   "filter", "distortion", "reverb", "play", "copy",
                              "clear",   "ctrl",       "track",  "scene",    "mix",    "perform", "temp"};

struct Enc {
    Bit a, b, press;
    bool invert;
};
constexpr Enc kEnc[8] = {
    {{1, 5}, {1, 2}, {1, 6}, true}, {{1, 7}, {1, 1}, {1, 0}, true}, {{0, 5}, {0, 2}, {0, 6}, true},
    {{0, 7}, {0, 1}, {0, 0}, true}, {{2, 5}, {2, 2}, {2, 6}, true}, {{2, 7}, {2, 1}, {2, 0}, true},
    {{5, 5}, {5, 2}, {5, 1}, false}, {{5, 6}, {5, 0}, {5, 7}, false},
};
constexpr Bit kSelA{4, 7}, kSelB{4, 6}, kSelPress{4, 5};

// gray-code delta [prev*4 + new], state = A<<1 | B
constexpr int8_t kGray[16] = {0, +1, -1, 0, -1, 0, 0, +1, +1, 0, 0, -1, 0, -1, +1, 0};

inline int bit(const uint8_t* rx, Bit b) { return (rx[b.byte] >> b.bit) & 1; }

constexpr unsigned long kGpioGetLineHandle = 0xC16CB403;  // GPIO chardev v1
constexpr unsigned long kGpioSetValues = 0xC040B409;
constexpr uint16_t kLedOff = 0, kLedMin = 1024, kLedMax = 2048;  // 1024 = dark

// GPIO chardev v1 line request (struct gpiohandle_request); returns the line fd or -1
int requestLine(int chip, uint32_t line, uint32_t flags, uint8_t initial, const char* label) {
    uint8_t req[364]{};
    std::memcpy(req, &line, 4);
    std::memcpy(req + 256, &flags, 4);
    req[260] = initial;
    std::memcpy(req + 324, label, std::min<size_t>(std::strlen(label), 31));
    const uint32_t lines = 1;
    std::memcpy(req + 356, &lines, 4);
    if (ioctl(chip, kGpioGetLineHandle, req) < 0) return -1;
    int fd;
    std::memcpy(&fd, req + 360, 4);
    return fd;
}

}  // namespace

const char* buttonName(Button b) { return size_t(b) < size_t(Button::Count) ? kButtonNames[size_t(b)] : "?"; }

Panel::~Panel() { close(); }

bool Panel::open(std::string* error) {
    auto fail = [&](const std::string& m) {
        if (error) *error = m;
        close();
        return false;
    };
    spi_ = ::open("/dev/spidev3.0", O_RDWR | O_CLOEXEC);
    if (spi_ < 0) return fail("cannot open /dev/spidev3.0");
    int chip = ::open("/dev/gpiochip0", O_RDWR | O_CLOEXEC);
    if (chip < 0) return fail("cannot open /dev/gpiochip0");
    latch_ = requestLine(chip, 27, 1u << 1, 1, "s4-panel");  // OUTPUT
    // GPIO 24 is read by the factory app on every poll but is not a control. Holding it as an input with a
    // pull-up appeared to reduce select-press noise; optional.
    gpio24_ = requestLine(chip, 24, (1u << 0) | (1u << 5), 0, "s4-panel");
    ::close(chip);
    if (latch_ < 0) return fail("cannot request GPIO 27 (panel latch)");
    i2c_ = ::open("/dev/i2c-6", O_RDWR | O_CLOEXEC);  // LEDs are optional
    havePrev_ = false;
    running_ = true;
    thread_ = std::thread([this] { run(); });
    return true;
}

void Panel::close() {
    running_ = false;
    if (thread_.joinable()) thread_.join();
    if (i2c_ >= 0) {
        ledsOff();
        flushLeds();
        ::close(i2c_);
    }
    if (shm_) munmap(shm_, s4ov::kSize);
    shm_ = nullptr;
    if (spi_ >= 0) ::close(spi_);
    if (latch_ >= 0) ::close(latch_);
    if (gpio24_ >= 0) ::close(gpio24_);
    spi_ = latch_ = i2c_ = gpio24_ = -1;
    std::lock_guard<std::mutex> lk(m_);
    events_.clear();
    for (auto& h : held_) h = false;
}

bool Panel::readPanel(uint8_t* rx) {
    uint8_t v0[64]{}, v1[64]{};
    v1[0] = 1;
    ioctl(latch_, kGpioSetValues, v0);
    ioctl(latch_, kGpioSetValues, v1);
    spi_ioc_transfer t{};
    std::memset(rx, 0xFF, 6);
    t.tx_buf = reinterpret_cast<uintptr_t>(rx);  // in-place, as the factory software does
    t.rx_buf = reinterpret_cast<uintptr_t>(rx);
    t.len = 6;
    t.speed_hz = 1000000;
    t.bits_per_word = 8;
    return ioctl(spi_, SPI_IOC_MESSAGE(1), &t) >= 0;
}

void Panel::run() {
    using namespace std::chrono;
    auto next = steady_clock::now();
    uint8_t rx[6];
    uint64_t lastShmTry = 0;
    s4in::Reader input;
    while (running_) {
        if (!shm_ && s4ov::nowMs() - lastShmTry > 1000) {
            lastShmTry = s4ov::nowMs();
            shm_ = s4ov::open(false);
        }
        if (readPanel(rx)) {
            s4ov::publishPanel(shm_, rx, input);  // mirror for prompts and hotkeys; hides captured and claimed controls
            decode(rx);
            for (int k = 0; k < s4enc::kKnobs; ++k) {  // turns sent by apps
                sentAcc_[k] += input.take(k);
                const int per = k == s4enc::kSelect ? 4 : transitionsPerDetent;
                for (; sentAcc_[k] >= per; sentAcc_[k] -= per) push({InputEvent::Turn, uint8_t(k), +1});
                for (; sentAcc_[k] <= -per; sentAcc_[k] += per) push({InputEvent::Turn, uint8_t(k), -1});
            }
        }
        next += microseconds(1000);
        std::this_thread::sleep_until(next);
        if (steady_clock::now() - next > milliseconds(50)) next = steady_clock::now();
    }
}

void Panel::push(InputEvent e) {
    std::lock_guard<std::mutex> lk(m_);
    if (events_.size() < 1024) events_.push_back(e);
}

bool Panel::poll(InputEvent& e) {
    std::lock_guard<std::mutex> lk(m_);
    if (events_.empty()) return false;
    e = events_.front();
    events_.pop_front();
    return true;
}

void Panel::decode(const uint8_t* rx) {
    if (!havePrev_) {  // controls held at startup count as held, but generate no events
        for (int k = 0; k < 8; ++k) encState_[k] = uint8_t(bit(rx, kEnc[k].a) << 1 | bit(rx, kEnc[k].b));
        for (size_t b = 0; b < size_t(Button::Count); ++b) held_[b] = !bit(rx, kButtonBits[b]);
        for (int k = 0; k < 8; ++k) knobDown_[k] = !bit(rx, kEnc[k].press);
        knobDown_[8] = !bit(rx, kSelPress);
        havePrev_ = true;
        return;
    }
    for (int k = 0; k < 8; ++k) {
        const uint8_t s = uint8_t(bit(rx, kEnc[k].a) << 1 | bit(rx, kEnc[k].b));
        if (s == encState_[k]) continue;
        int8_t d = kGray[encState_[k] * 4 + s];
        if (kEnc[k].invert) d = int8_t(-d);
        encState_[k] = s;
        if (!d) continue;  // skipped a state
        encAcc_[k] = int8_t(encAcc_[k] + d);
        if (encAcc_[k] >= transitionsPerDetent) {
            encAcc_[k] = 0;
            push({InputEvent::Turn, uint8_t(k), +1});
        } else if (encAcc_[k] <= -transitionsPerDetent) {
            encAcc_[k] = 0;
            push({InputEvent::Turn, uint8_t(k), -1});
        }
    }
    {  // select encoder: both lines idle high; per detent both dip; the first to fall gives the direction
        const int a = bit(rx, kSelA), b = bit(rx, kSelB);
        if (selPhase_ == 0) {
            if (!a && b) selPhase_ = -1;
            else if (!b && a) selPhase_ = +1;
            else if (!a && !b) selPhase_ = 2;
        } else if (a && b) {
            if (selPhase_ == 1 || selPhase_ == -1) push({InputEvent::Turn, uint8_t(Knob::Select), selPhase_});
            selPhase_ = 0;
        }
    }
    // Buttons and presses: a change is accepted once `need` consecutive reads agree.
    auto debounce = [](bool raw, bool stable, uint8_t& count, int need) {
        if (raw == stable) {
            count = 0;
            return false;
        }
        if (count < 255) ++count;
        return count >= need;
    };
    for (size_t b = 0; b < size_t(Button::Count); ++b) {
        const bool down = !bit(rx, kButtonBits[b]);
        if (debounce(down, held_[b].load(std::memory_order_relaxed), btnCount_[b], kDebounceReads)) {
            btnCount_[b] = 0;
            held_[b] = down;
            push({down ? InputEvent::ButtonDown : InputEvent::ButtonUp, uint8_t(b), 0});
        }
    }
    for (int k = 0; k < 9; ++k) {
        const bool down = !bit(rx, k < 8 ? kEnc[k].press : kSelPress);
        if (debounce(down, knobDown_[k], knobCount_[k], k == 8 ? kSelectDebounceReads : kDebounceReads)) {
            knobCount_[k] = 0;
            knobDown_[k] = down;
            push({down ? InputEvent::KnobDown : InputEvent::KnobUp, uint8_t(k), 0});
        }
    }
}

void Panel::setLed(Button b, float r, float g, float bl) {
    if (size_t(b) >= size_t(Button::Count)) return;
    auto conv = [](float v) -> uint16_t {
        v = std::clamp(v, 0.f, 1.f);
        return v <= 0.f ? kLedOff : uint16_t(kLedMin + v * (kLedMax - kLedMin));
    };
    const LedPos p = kLeds[size_t(b)];
    uint16_t* c = led_[p.chip] + p.group * 3;
    const uint16_t ng = conv(g), nb = conv(bl * 0.9f), nr = conv(r);  // channel order G, B, R
    if (c[0] != ng || c[1] != nb || c[2] != nr) {
        c[0] = ng;
        c[1] = nb;
        c[2] = nr;
        ledDirty_ = true;
    }
}

void Panel::ledsOff() {
    for (auto& c : led_) std::fill(std::begin(c), std::end(c), kLedOff);
    ledDirty_ = true;
}

void Panel::flushLeds() {
    if (i2c_ < 0 || !ledDirty_) return;
    const uint8_t addr[2] = {0x30, 0x33};
    for (int chip = 0; chip < 2; ++chip) {
        uint8_t buf[73];
        buf[0] = 0x01;
        for (int i = 0; i < 36; ++i) {
            buf[1 + 2 * i] = uint8_t(led_[chip][i] & 0xFF);
            buf[2 + 2 * i] = uint8_t(led_[chip][i] >> 8);
        }
        if (ioctl(i2c_, I2C_SLAVE, addr[chip]) < 0) continue;
        if (write(i2c_, buf, sizeof buf) != ssize_t(sizeof buf)) continue;
        const uint8_t latch[2] = {0x6D, 0x00};
        if (write(i2c_, latch, 2) != 2) continue;
    }
    ledDirty_ = false;
}

}  // namespace s4
