// Tests lib/Feel.h against a model of the S-4 app's knob handling. Runs anywhere:
//   c++ -std=c++20 -O2 -Ilib -o build/test-feel tools/test-feel.cpp && build/test-feel
#include "Feel.h"

#include <cstdio>
#include <random>
#include <vector>
using namespace s4feel;

struct App {  // the S-4 app: floor(1 + heat) steps per crossing, exactly as measured; its clock may run a little late
    int pos = 0, edge = 0, total = 0, biggest = 0, missed = 0;
    float heat = 0, scale = 1;
    uint64_t last = 0;
    void read(int p, uint64_t us) {
        heat = std::max(0.f, heat - float(us - last) * 0.001f * kCool * scale);
        last = us;
        const int d = ((p - pos + 5) & 3) - 1;
        if (d == 2) ++missed;
        const bool up = pos == edge && p == ((edge + 1) & 3), down = p == edge && pos == ((edge + 1) & 3);
        if (up || down) {
            const int jump = int(std::floor(1 + heat));
            total += up ? jump : -jump;
            biggest = std::max(biggest, jump);
            heat += kHeat;
        }
        pos = p;
    }
};
struct Move { double cyclesPerSec, seconds; };  // negative = back; 0 = rest
struct Result { int factory, felt, missed; double wanted, settleMs; };

Result run(const Shape* shape, const std::vector<Move>& moves, int edge, float scale, unsigned seed, int start) {
    std::mt19937 g(seed);
    std::uniform_int_distribution<int> gap(450, 700);
    Knob k;
    App own, felt;
    own.edge = felt.edge = edge;
    own.pos = felt.pos = start;
    felt.scale = scale;
    double finger = 0.5;
    uint64_t us = 1000000, end = 0, changed = 0;
    double wanted = 0;
    own.last = felt.last = us;
    auto tick = [&](double v, double dt) {
        finger += v * 4 * dt;
        const int p = (int(std::floor(finger)) + start) & 3;
        own.read(p, us);
        const int before = felt.total;
        felt.read(k.step(p, us, shape), us);
        if (felt.total != before) changed = us;
    };
    for (const Move& m : moves)
        for (double t = 0; t < m.seconds;) {
            const int dt = gap(g);
            us += unsigned(dt), t += dt / 1e6;
            tick(m.cyclesPerSec, dt / 1e6);
        }
    end = us;
    for (int i = 0; i < 4000; ++i) us += 500, tick(0, 0.0005);
    wanted = felt.total + k.owed();
    return {own.total, felt.total, own.missed + felt.missed, wanted, changed > end ? double(changed - end) / 1000 : 0};
}

// Turns sent by an app: what the S-4 app makes of them, after some real turns
struct SendResult { int total, before, biggest; double ms; };
SendResult runSend(const Shape* shape, double v, const std::vector<int>& sends, int gapMs, int edge, float scale, unsigned seed, int start, bool fast, bool list) {
    std::mt19937 g(seed);
    std::uniform_int_distribution<int> gap(450, 700), late(0, 60);
    Knob k;
    App app;
    app.edge = edge, app.pos = start, app.scale = scale;
    double finger = 0.5;
    uint64_t us = 1000000, changed = 0;
    app.last = us;
    int counts = 0;
    auto tick = [&](double speed) {
        const int dt = late(g) ? gap(g) : 2500;  // now and then a late read, as measured
        us += unsigned(dt);
        finger += speed * 4 * dt / 1e6;
        const int before = app.total;
        app.read(k.step((int(std::floor(finger)) + start) & 3, us, shape), us);
        if (app.total != before) changed = us, counts += app.total > before ? 1 : -1;
    };
    auto until = [&](uint64_t end, double speed) { while (us < end) tick(speed); };
    if (v != 0) until(us + 300000, v);
    until(us + 5000, 0);
    if (shape) until(us + 900000, 0);  // what the curve still owes
    const int before = list ? counts : app.total;
    const uint64_t t0 = us;
    app.biggest = 0;
    for (int n : sends) {
        k.send(float(n), fast);
        until(us + uint64_t(gapMs) * 1000, 0);
    }
    until(us + (fast ? 4000000 : 7000000), 0);
    return {(list ? counts : app.total) - before, before, app.biggest, double(changed - t0) / 1000};
}

int main() {
    int bad = 0, n = 0;
    auto check = [&](bool ok, const char* what) { ++n; if (!ok) ++bad, std::printf("FAILED: %s\n", what); };
    const Shape fine{1, 1, 6, 30, 25}, smooth{1, 10, 6, 30, 25}, quick{1, 25, 5, 25, 45};
    const struct { const char* name; const Shape* s; } shapes[] = {{"factory", nullptr}, {"fine", &fine}, {"smooth", &smooth}, {"quick", &quick}};
    const struct { const char* name; std::vector<Move> m; } moves[] = {
        {"slow, 3 cycles/s for 2 s", {{3, 2}}}, {"10 cycles/s for 1 s", {{10, 1}}}, {"20 cycles/s for 1 s", {{20, 1}}},
        {"40 cycles/s for 1 s", {{40, 1}}}, {"flick, 60 cycles/s for 0.15 s", {{60, .15}}},
        {"flick, rest 0.1 s, 2 cycles back", {{60, .15}, {0, .1}, {-4, .5}}}, {"40 up, 40 down", {{40, .5}, {-40, .5}}}};
    std::printf("%-34s", "steps (ms to settle)");
    for (auto& s : shapes) std::printf("%16s", s.name);
    std::puts("");
    for (auto& m : moves) {
        std::printf("%-34s", m.name);
        for (auto& s : shapes) {
            const Result r = run(s.s, m.m, 2, 1, 1, 1);
            char b[40];
            std::snprintf(b, sizeof b, "%d (%.0f)", r.felt, r.settleMs);
            std::printf("%16s", b);
        }
        std::puts("");
    }
    for (int edge = 0; edge < 4; ++edge)
        for (int start = 0; start < 4; ++start)
            for (unsigned seed = 1; seed <= 5; ++seed)
                for (auto& m : moves) {
                    const Result p = run(nullptr, m.m, edge, 1, seed, start);
                    check(p.factory == p.felt, "without a shape the app sees the real turns");
                    const Result f = run(&fine, {{12, 1}}, edge, 1, seed, start);
                    check(f.felt == 12 && f.missed == 0, "fine gives one step per cycle");
                    const Result a = run(&smooth, {{40, .4}, {0, .1}, {3, 1}, {-3, 1}}, edge, 1, seed, start);
                    const Result b = run(&smooth, {{40, .4}}, edge, 1, seed, start);
                    check(std::abs(a.felt - b.felt) <= 1, "slow turns after a fast one come back to the same value");
                    const Shape main{1, 6, 8, 30, 25};  // the main knob: every slow click counts, also after a fast turn
                    for (double v : {20., 27., 45.})
                        for (double back : {-4., 4.}) {
                            const Result q = run(&main, {{v, .5}}, edge, 1, seed, start);
                            const Result w = run(&main, {{v, .5}, {0, .6}, {back, 1}}, edge, 1, seed, start);
                            check(w.felt - q.felt == int(back), "slow clicks after a fast turn all count");
                        }
                    for (float drift : {0.995f, 1.005f}) {  // the app's draining differs a little from the model
                        const Result x = run(&smooth, m.m, edge, drift, seed, start), y = run(&smooth, m.m, edge, 1, seed, start);
                        check(std::abs(x.felt - y.felt) <= 10, "a 0.5% error in the model stays small");
                    }
                }
    std::puts("sent turns: steps wanted, made (ms)");
    for (int n : {1, 3, 7, 8, 20, 100, 500}) {
        const SendResult r = runSend(nullptr, 0, {n}, 0, 2, 1, 1, 1, true, false);
        std::printf("%5d %5d (%.0f)\n", n, r.total, r.ms);
    }
    const Shape curve{0.7f, 16, 8, 30, 40};
    for (int edge = 0; edge < 4; ++edge)
        for (int start = 0; start < 4; ++start)
            for (unsigned seed = 1; seed <= 5; ++seed)
                for (const Shape* s : {static_cast<const Shape*>(nullptr), &curve})
                    for (double v : {0., 8., -30.}) {
                        for (int n : {1, -1, 5, 7, -8, 23, 100, -300})
                            check(runSend(s, v, {n}, 0, edge, 1, seed, start, true, false).total == n, "sent turns are exact");
                        check(runSend(s, v, {5, -5, 3, 40, -12}, 30, edge, 1, seed, start, true, false).total == 31, "several in a row add up");
                        for (int n : {1, -4, 25}) {
                            check(runSend(s, v, {n}, 0, edge, 1, seed, start, false, false).total == n, "one at a time: exact on a value");
                            check(runSend(s, v, {n}, 0, edge, 1, seed, start, false, true).total == n, "one at a time: exact in a list");
                        }
                        check(runSend(s, v, {40, 3}, 1, edge, 1, seed, start, true, false).total == 43, "added while turning");
                        for (float drift : {0.995f, 1.005f}) {  // the app's draining differs a little from the model
                            for (int n : {200, -500}) check(std::abs(runSend(s, v, {n}, 0, edge, drift, seed, start, true, false).total - n) <= 1, "fast turns: at most a step off with a 0.5% error");
                            check(runSend(s, v, {-40}, 0, edge, drift, seed, start, false, false).total == -40, "single steps stay exact with a 0.5% error");
                        }
                    }
    std::printf("%d checks, %d failed\n", n, bad);
    return bad != 0;
}
