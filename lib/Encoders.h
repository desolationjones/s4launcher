// The lines of the nine knobs in a 6-byte panel read. A knob's two lines make a position 0..3 that rises when it is
// turned clockwise; 4 changes are one click of the select knob, or one step in the S-4 app (NOTES.md).
#pragma once

#include <cstdint>

namespace s4enc {

constexpr int kKnobs = 9, kSelect = 8;  // P1..P8, then the select (main) knob
constexpr int kRest = 2;                // the select knob rests here: both lines high

struct Lines {
    uint8_t aByte, aBit, bByte, bBit;
    bool inverted;
};
constexpr Lines kLines[kKnobs] = {{1, 5, 1, 2, true}, {1, 7, 1, 1, true}, {0, 5, 0, 2, true},  {0, 7, 0, 1, true},
                                  {2, 5, 2, 2, true}, {2, 7, 2, 1, true}, {5, 5, 5, 2, false}, {5, 6, 5, 0, false},
                                  {4, 7, 4, 6, false}};

inline int position(const uint8_t* rx, int k) {
    constexpr int kPosOf[4] = {0, 1, 3, 2};  // A << 1 | B -> position
    const Lines& e = kLines[k];
    const int p = kPosOf[(rx[e.aByte] >> e.aBit & 1) << 1 | (rx[e.bByte] >> e.bBit & 1)];
    return e.inverted ? 3 - p : p;
}
inline void setPosition(uint8_t* rx, int k, int pos) {
    constexpr int kLinesOf[4] = {0, 1, 3, 2};
    const Lines& e = kLines[k];
    const int l = kLinesOf[(e.inverted ? 3 - pos : pos) & 3];
    rx[e.aByte] = uint8_t((rx[e.aByte] & ~(1u << e.aBit)) | unsigned(l >> 1) << e.aBit);
    rx[e.bByte] = uint8_t((rx[e.bByte] & ~(1u << e.bBit)) | unsigned(l & 1) << e.bBit);
}
inline int moved(int from, int to) { return ((to - from + 5) & 3) - 1; }  // -1, 0, 1, or 2: a state was missed

}  // namespace s4enc
