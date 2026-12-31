// Tests lib/S4Status.h: reading the tempo, track and page.
//   toolchain/dbuild sh -c 'g++ -std=c++20 -O2 -Ilib -I/usr/include/libdrm -o build/test-status tools/test-status.cpp -ldrm -lpthread && build/test-status'
// Pictures from the S-4 (tools/drmgrab.cpp) can be given as FILE.ppm=TEMPO,TRACK ("-": not shown).
#include <random>
#include <vector>

#include "S4Status.h"

using namespace s4status;
static int gFail = 0, gChecks = 0;
static void check(bool ok, const std::string& what) {
    ++gChecks;
    if (!ok) ++gFail, std::printf("FAILED: %s\n", what.c_str());
}
constexpr int kStride = 640;
struct Pic {
    std::vector<uint32_t> px = std::vector<uint32_t>(640 * 960, 0xff000000);
    void set(int x, int y, bool light) { px[size_t(x * kStride + 639 - y)] = light ? 0xffd0d0d0 : 0xff101010; }
    void tempo(const std::string& s) {
        for (int j = 0; j < s4screen::kMetronome.h; ++j)
            for (int i = 0; i < s4screen::kMetronome.w; ++i) set(712 + i, 28 + j, s4screen::kMetronomeRows[j] >> i & 1);
        for (int c = 0; c < 5; ++c)
            for (int j = 0; j < kDigitH; ++j)
                for (int i = 0; i < kDigitW; ++i)
                    set(kDigitX + c * kDigitW + i, kDigitY + j,
                        s[c] == '.' ? j >= 27 && j < 31 && i >= 10 && i < 14 : s[c] != ' ' && (kDigits[s[c] - '0'][j] >> i & 1));
    }
    void track(int t) {
        for (int j = 0; j < 36; ++j)
            for (int i = 0; i < 42; ++i) set(16 + i, 24 + j, true);
        for (int j = 0; j < kTrackH; ++j)
            for (int i = 0; i < kTrackW; ++i) set(kTrackX + i, kTrackY + j, !(kTracks[t - 1][j] >> i & 1));
    }
};

int main(int argc, char** argv) {
    Pic p;
    check(readTempo(p.px.data(), kStride).empty() && readTrack(p.px.data(), kStride).empty(), "black");
    for (int t = 200; t < 4000; ++t) {
        char s[8];
        std::snprintf(s, sizeof s, "%5.1f", t / 10.0);
        p.tempo(s);
        std::string want = s;
        want.erase(0, want.find_first_not_of(' '));
        check(readTempo(p.px.data(), kStride) == want, want);
    }
    for (int t = 1; t <= 4; ++t) p.track(t), check(readTrack(p.px.data(), kStride) == std::string(1, char('0' + t)), "track");
    // Half drawn: one tempo over another, cut anywhere. The digit may be the old or the new one, or nothing, never a third
    std::mt19937 g(1);
    for (int n = 0; n < 2000; ++n) {
        const int a = int(g() % 3800 + 200), b = int(g() % 3800 + 200), cut = kDigitY + int(g() % kDigitH);
        char s[8], u[8];
        std::snprintf(s, sizeof s, "%5.1f", a / 10.0), std::snprintf(u, sizeof u, "%5.1f", b / 10.0);
        Pic q;
        p.tempo(s), q.tempo(u);
        for (int x = 740; x < 880; ++x)
            for (int y = cut; y < 64; ++y) p.px[size_t(x * kStride + 639 - y)] = q.px[size_t(x * kStride + 639 - y)];
        std::string r = readTempo(p.px.data(), kStride);
        bool ok = true;
        if (!r.empty()) {
            r.insert(0, 5 - r.size(), ' ');
            for (int c = 0; c < 5; ++c) ok &= r[size_t(c)] == s[c] || r[size_t(c)] == u[c];
        }
        check(ok, std::string("torn ") + s + " " + u + " read " + r);
    }
    // Levels as measured (backlight on), and with the other buttons off
    for (int base : {1071, 0, 1024})
        for (int i = 0; i < kPageCount; ++i) {
            int l[kPageCount];
            std::fill(l, l + kPageCount, base);
            check(litPage(l) < 0, "nothing lit");
            l[i] = 1530;
            check(litPage(l) == i, "page");
            l[(i + 5) % kPageCount] = 1530;
            check(litPage(l) < 0, "two lit");
        }
    for (int a = 1; a < argc; ++a) {
        const std::string arg = argv[a];
        const size_t eq = arg.rfind('='), comma = arg.rfind(',');
        std::vector<uint8_t> b(960 * 640 * 3);
        FILE* f = std::fopen(arg.substr(0, eq).c_str(), "rb");
        if (!f || std::fseek(f, -long(b.size()), SEEK_END) != 0 || std::fread(b.data(), 1, b.size(), f) != b.size()) return 1;
        std::fclose(f);
        for (int y = 0; y < 640; ++y)
            for (int x = 0; x < 960; ++x) {
                const uint8_t* c = &b[size_t(y * 960 + x) * 3];
                p.px[size_t(x * kStride + 639 - y)] = uint32_t(c[0] << 16 | c[1] << 8 | c[2]);
            }
        std::string t = readTempo(p.px.data(), kStride), k = readTrack(p.px.data(), kStride);
        t = t.empty() ? "-" : t, k = k.empty() ? "-" : k;
        check(t == arg.substr(eq + 1, comma - eq - 1) && k == arg.substr(comma + 1), arg + " read " + t + "," + k);
    }
    std::printf("%d checks, %d failed\n", gChecks, gFail);
    return gFail != 0;
}
