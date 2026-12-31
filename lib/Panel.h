// S-4 front panel: buttons + encoders (SPI shift register, latched by GPIO 27) and button LEDs (I2C).
// Input is polled on its own thread (~1 kHz); the UI thread drains events with poll().
#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>

namespace s4 {

enum class Button : uint8_t {
    Project, Config, Mod, Triangle, Square, Hexagon, Circle, Sampler, Granular, Filter, Distortion, Reverb,
    Play, Copy, Clear, Ctrl, Track, Scene, Mix, Perform, Temp, Count
};
const char* buttonName(Button b);

enum class Knob : uint8_t { P1, P2, P3, P4, P5, P6, P7, P8, Select, Count };

struct InputEvent {
    enum Type : uint8_t { ButtonDown, ButtonUp, Turn, KnobDown, KnobUp } type;
    uint8_t id;     // Button or Knob
    int8_t delta;   // Turn: +1 clockwise / -1
    bool is(Type t, Button b) const { return type == t && id == uint8_t(b); }
    bool is(Type t, Knob k) const { return type == t && id == uint8_t(k); }
};

class Panel {
public:
    ~Panel();
    bool open(std::string* error);
    void close();
    bool isOpen() const { return spi_ >= 0; }

    bool poll(InputEvent& e);  // UI thread
    bool held(Button b) const { return held_[size_t(b)].load(std::memory_order_relaxed); }

    // LEDs: colour components 0..1 (0 = off). Sent on flushLeds() when changed.
    void setLed(Button b, float r, float g, float bl);
    void setLed(Button b, float level) { setLed(b, level, level, level); }
    void ledsOff();
    void flushLeds();

    static int transitionsPerDetent;          // P1..P8 quadrature transitions per detent
    static constexpr int kDebounceReads = 5;  // a button change must hold this many reads (~5 ms)
    // The select press (SPI b4.5) picks up false lows of up to ~19 ms, so it needs 25 reads.
    static constexpr int kSelectDebounceReads = 25;

private:
    void run();
    void decode(const uint8_t* rx);
    void push(InputEvent e);
    bool readPanel(uint8_t* rx);

    int spi_ = -1, latch_ = -1, i2c_ = -1, gpio24_ = -1;
    void* shm_ = nullptr;  // shared panel mirror (Overlay.h), opened when it exists
    std::thread thread_;
    std::atomic<bool> running_{false};
    std::mutex m_;
    std::deque<InputEvent> events_;
    std::array<std::atomic<bool>, size_t(Button::Count)> held_{};

    // decoder state (input thread)
    bool havePrev_ = false;
    uint8_t btnCount_[size_t(Button::Count)]{};
    uint8_t knobCount_[9]{};
    uint8_t encState_[8]{};
    int8_t encAcc_[8]{};
    int sentAcc_[9]{};
    int8_t selPhase_ = 0;  // select encoder: 0 idle, +1 / -1 detent in progress, 2 unknown
    bool knobDown_[9]{};

    uint16_t led_[2][36]{};  // [chip][channel]
    bool ledDirty_ = true;
};

}  // namespace s4
