// How the knobs (P1..P8 and the main one) feel in the S-4 app: a stage between the panel and the
// app (knobs/src/Knobs.cpp applies it).
//
// The S-4 app counts one step per 4 changes of a knob's two lines, counted from where the knob stood when the app
// started, so which change counts isn't known here. It speeds up by "heat", per knob and whatever the direction: a count moves floor(1 + heat) steps
// and adds kHeat; heat drains by kCool per ms (measured on OS 2.2.0, NOTES.md "Encoders in the S-4 app"). At a steady
// speed above 17 cycles per second the heat never stops growing: the knob runs away.
//
// Knob reads the real turns, decides how many steps they are worth (Shape), and gives the app lines of its own that make
// it move exactly that much: always 4 changes in a row, which hold exactly one count, started when the app's next jump
// (it keeps the same heat) fits what is still owed. With no shape set the real lines pass through untouched.
//
// The main knob follows the same rule for tempo and volume (one click is one cycle), but moves lists one item per count,
// whatever the heat, so its shape only applies while the screen sets a value (S4Screen.h).
#pragma once

#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "Encoders.h"

namespace s4feel {

struct Shape {
    // A cycle is 4 line changes: one step in the S-4's own feel, turned slowly
    float slow = 1;      // steps per cycle up to `slowAt` cycles per second
    float fast = 1;      // steps per cycle from `fastAt` on; a straight line in between
    float slowAt = 6, fastAt = 30;
    float maxHeat = 25;  // the largest single jump; more is quicker, but takes longer to settle afterwards
};

constexpr float kHeat = 6.25f, kCool = 0.106f;  // per count, per ms
constexpr float kSendHeat = 12.5f;             // for fast turns sent by apps: about 150 steps per second
constexpr uint64_t kLineUs = 1000;             // between two line changes given to the app (it reads every 0.5 ms)

class Knob {
public:
    // pos: the state of the real lines as a position 0..3 that rises when turned clockwise. Returns the one for the app.
    int step(int pos, uint64_t us, const Shape* shape) {
        if (real_ < 0) real_ = out_ = pos, last_ = us;
        cool(us);
        const int d = ((pos - real_ + 5) & 3) - 1;  // -1, 0, 1, or 2: a state was missed
        real_ = pos;
        const int want = int(sent_);  // whole steps that apps have sent
        if (want && !sending_) {
            sending_ = true;
            chain_ = 0;
            // After real turns without a shape the heat is only roughly known: wait until it's certainly gone
            wait_ = shape || heat_ <= 0 ? us : us + uint64_t((heat_ / kCool + kHeat / kCool) * 1000);
        } else if (!want && sending_ && !left_ && (shape || std::fabs(owed_) < 1)) {
            sending_ = false;
        }
        static constexpr Shape kPlain{1, 1, 6, 30, kSendHeat};  // for real turns in the meantime
        if (!shape && sending_) shape = &kPlain;
        if (!shape) {  // straight through; keep the heat about right for switching over
            owed_ = 0;
            if (left_ && us - moved_ >= kLineUs) {  // first finish the changes that were under way
                out_ = (out_ + way_) & 3;
                moved_ = us;
                --left_;
            } else if (!left_) {
                const int e = ((pos - out_ + 5) & 3) - 1;
                if (e) heat_ += kHeat / 4;
                // two apart (after a switch): one at a time, as the app ignores both lines changing at once
                out_ = e == 2 && d != 2 ? (out_ + (dir_ ? dir_ : 1)) & 3 : pos;
            }
            return out_;
        }
        if (d) turned(d == 2 ? 2 * dir_ : d, us, *shape);
        if (want) {
            // The app's heat drains up to 0.5% differently from the model, which adds up until it is gone. So a jump needs
            // to be well clear of the rounding on both sides (panel reads also come late now and then), and the heat has to
            // be gone for certain (cold) before every single step, and every 0.2 s for jumps.
            const bool cold = heat_ <= 0 && us - hot_ >= 5000;
            const float whole = std::floor(heat_), part = heat_ - whole;
            const bool sure = cold || (fastSend_ && us < chain_ && heat_ <= kSendHeat && part > 0.45f && part < 0.55f);
            if (!left_ && us >= wait_ && sure && 1 + whole <= float(std::abs(want))) {
                if (cold) chain_ = us + 200000;
                way_ = want > 0 ? 1 : -1;
                left_ = 4;
                sent_ -= float(way_) * (1 + whole);
                heat_ += kHeat;
            }
        } else if (!left_ && std::fabs(owed_) > 0.99f && heat_ <= shape->maxHeat &&
            // Keep clear of the rounding: 0.4 heat is 4 ms. The count can fall anywhere in the 4 changes, and a long
            // fast turn adds up what the drain is off.
            std::floor(1 + heat_ + 0.4f) <= std::fabs(owed_) + 0.3f) {
            way_ = owed_ > 0 ? 1 : -1;
            left_ = 4;
            owed_ -= float(way_) * std::floor(1 + heat_);
            heat_ += kHeat;
        }
        if (left_ && us - moved_ >= kLineUs) {
            out_ = (out_ + way_) & 3;
            moved_ = us;
            --left_;
        }
        return out_;
    }
    // A list (a menu, or a parameter like SCALE) moves one item per count whatever the heat, a value moves by the jump.
    // One count at a time, with the heat gone, is right for both: about 15 steps per second. fast: jumps, for values.
    void send(float steps, bool fast) {
        if (std::fabs(sent_) < 1) fastSend_ = fast;
        fastSend_ = fastSend_ && fast;
        sent_ = std::clamp(sent_ + steps, -1000.f, 1000.f);
    }
    float owed() const { return owed_; }
    float heat() const { return heat_; }

private:
    void cool(uint64_t us) {
        if (heat_ > 0) hot_ = us;
        heat_ = std::max(0.f, heat_ - float(us - last_) * 0.001f * kCool);
        last_ = us;
    }
    void turned(int d, uint64_t us, const Shape& s) {
        const int way = d > 0 ? 1 : -1;
        // A fast turn leaves part of a step behind, which could swallow the first slow click after it
        if (fast_ && std::fabs(owed_) < 1 && (way != dir_ || us - turned_ > 150000)) owed_ = 0, fast_ = false;
        turned_ = us;
        if (way != dir_) {
            dir_ = way;
            n_ = 0;
            if (owed_ * float(way) < 0 && std::fabs(owed_) >= 1) owed_ = 0;  // turning back: what is left is no longer wanted
        }
        // Speed over the last whole cycle: single line changes aren't evenly spaced
        const float v = n_ >= 4 ? 1e6f / float(std::max<uint64_t>(us - at_[n_ & 3], 1)) : 0;
        for (int i = 0; i < std::abs(d); ++i) at_[n_++ & 3] = us;
        const float k = std::clamp((v - s.slowAt) / std::max(1.f, s.fastAt - s.slowAt), 0.f, 1.f);
        if (k > 0) fast_ = true;
        owed_ += float(d) * 0.25f * (s.slow + (s.fast - s.slow) * k);
        const float most = std::max(20.f, s.maxHeat * 4);  // about 0.2 s of catching up at most
        owed_ = std::clamp(owed_, -most, most);
    }
    int real_ = -1, out_ = 0, dir_ = 0, way_ = 0, left_ = 0;
    unsigned n_ = 0;
    uint64_t at_[4]{}, last_ = 0, moved_ = 0, turned_ = 0;
    uint64_t wait_ = 0, hot_ = 0, chain_ = 0;  // hot_: when there was last any heat; chain_: no jumps after this
    bool fast_ = false, sending_ = false, fastSend_ = false;
    float heat_ = 0, owed_ = 0, sent_ = 0;
};

// The settings, one line for each group of knobs: "params = on 0.7 16 8 30 40" (P1..P8) and "main = off 1 6 8 30 25".
// "off" is the S-4's own feel; the numbers are kept for later. Anything unreadable counts as off.
struct Setting {
    bool on = false;
    Shape shape;
};
struct Config {
    Setting main{false, {1, 6, 8, 30, 25}}, params{false, {0.7f, 16, 8, 30, 40}};
};
constexpr const char* kConfPath = "/opt/s4-knobs/knobs.conf";

// The same limits as in knobs/s4-knobs
inline bool valid(const Shape& f) {
    return f.slow >= 0.1f && f.slow <= 100 && f.fast >= 0.1f && f.fast <= 100 && f.slowAt >= 0.1f && f.fastAt <= 100 &&
           f.fastAt > f.slowAt && f.maxHeat >= 1 && f.maxHeat <= 55;
}

inline bool load(Config& c, const char* path = kConfPath) {  // false: no file, c is the default
    c = Config{};
    FILE* f = std::fopen(path, "re");
    if (!f) return false;
    char line[200];
    while (std::fgets(line, sizeof line, f)) {
        char key[16], state[8];
        Shape s;
        const int n = std::sscanf(line, " %15[a-z] = %7[a-z] %f %f %f %f %f", key, state, &s.slow, &s.fast, &s.slowAt, &s.fastAt, &s.maxHeat);
        if (n < 2) continue;
        Setting* to = !std::strcmp(key, "main") ? &c.main : !std::strcmp(key, "params") ? &c.params : nullptr;
        if (!to) continue;
        const bool ok = n == 7 && valid(s);
        if (ok) to->shape = s;
        to->on = ok && !std::strcmp(state, "on");
    }
    std::fclose(f);
    return true;
}

inline bool save(const Config& c, const char* path = kConfPath) {
    char tmp[256];
    std::snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE* f = std::fopen(tmp, "we");
    if (!f) return false;
    std::fputs("# S-4 encoder curves: on|off, then SLOW FAST SLOW_AT FAST_AT MAX_JUMP. off = the S-4's own feel\n", f);
    for (const Setting* s : {&c.params, &c.main})
        std::fprintf(f, "%s = %s %g %g %g %g %g\n", s == &c.main ? "main" : "params", s->on ? "on" : "off", s->shape.slow,
                     s->shape.fast, s->shape.slowAt, s->shape.fastAt, s->shape.maxHeat);
    const bool ok = std::fflush(f) == 0 && fsync(fileno(f)) == 0;
    return (std::fclose(f) == 0) && ok && std::rename(tmp, path) == 0;
}

// All nine knobs of a 6-byte panel read (active-low lines; see kEnc in Panel.cpp)
class Knobs {
public:
    // value: the main knob sets a value on this screen
    void apply(uint8_t* rx, uint64_t us, const Config& c, bool value) {
        for (int k = 0; k < s4enc::kKnobs; ++k) {
            const int pos = s4enc::position(rx, k);
            const Shape* shape = k == s4enc::kSelect ? (c.main.on && value ? &c.main.shape : nullptr) : c.params.on ? &c.params.shape : nullptr;
            const int out = knob_[k].step(pos, us, shape);
            if (out != pos) s4enc::setPosition(rx, k, out);
        }
    }
    // Turns sent by apps (the input service), in line changes: past the curve, and exactly this far
    void send(int k, int changes, bool fast) {
        if (k >= 0 && k < s4enc::kKnobs) knob_[k].send(float(changes) * 0.25f, fast && k != s4enc::kSelect);
    }

private:
    Knob knob_[s4enc::kKnobs];
};

}  // namespace s4feel
