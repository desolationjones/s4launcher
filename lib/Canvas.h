// Software 2D canvas (XRGB8888) with FreeType text, sized to the visible part of the S-4 screen.
// The bezel hides the outer 20-25 px of the 960x640 landscape panel, so the canvas is inset by kInsetX / kInsetY
// (Display::present places it).
#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace s4 {

constexpr uint32_t rgb(int r, int g, int b) { return uint32_t(r) << 16 | uint32_t(g) << 8 | uint32_t(b); }

// Decodes one UTF-8 code point at s[i] and advances i (invalid bytes come back as themselves).
uint32_t nextCodepoint(const std::string& s, size_t& i);

class Font {
public:
    ~Font();
    static constexpr const char* kDefaultPath = "/usr/share/fonts/Torso-Display-Light.ttf";
    bool load(const std::string& path, std::string* error);
    struct Glyph {
        int w = 0, h = 0, left = 0, top = 0, advance = 0;
        std::vector<uint8_t> alpha;
    };
    const Glyph& glyph(uint32_t codepoint, int px);
    int width(const std::string& text, int px);
    // Shortens text with "..." so it fits in maxW pixels.
    std::string fit(const std::string& text, int px, int maxW);

private:
    void* lib_ = nullptr;
    void* face_ = nullptr;
    std::unordered_map<uint64_t, Glyph> cache_;
};

class Canvas {
public:
    static constexpr int kScreenW = 960, kScreenH = 640;
    static constexpr int kInsetX = 20, kInsetY = 24;  // bezel overlap: left/right, top/bottom
    static constexpr int kW = kScreenW - 2 * kInsetX, kH = kScreenH - 2 * kInsetY;  // 920 x 592
    Canvas() : px_(size_t(kW) * kH, 0) {}

    const uint32_t* pixels() const { return px_.data(); }
    uint32_t* pixels() { return px_.data(); }  // kW x kH, row after row
    void clear(uint32_t c);
    void fill(int x, int y, int w, int h, uint32_t c);
    void fillRounded(int x, int y, int w, int h, int r, uint32_t c);
    void hline(int x, int y, int w, uint32_t c) { fill(x, y, w, 1, c); }
    void vline(int x, int y, int h, uint32_t c) { fill(x, y, 1, h, c); }
    void rect(int x, int y, int w, int h, uint32_t c, int thick = 1);
    void line(int x0, int y0, int x1, int y1, uint32_t c, int thick = 1);
    void circle(int cx, int cy, int r, uint32_t c, int thick = 1);
    void disc(int cx, int cy, int r, uint32_t c);
    // Text with its baseline at y. Returns the x after the last glyph. `maxW` > 0 clips (no ellipsis).
    int text(Font& f, int x, int y, const std::string& s, int px, uint32_t c, int maxW = 0);
    void put(int x, int y, uint32_t c) {
        if (unsigned(x) < unsigned(kW) && unsigned(y) < unsigned(kH)) px_[size_t(y) * kW + x] = c;
    }
    uint32_t get(int x, int y) const {
        return unsigned(x) < unsigned(kW) && unsigned(y) < unsigned(kH) ? px_[size_t(y) * kW + x] : 0;
    }

private:
    std::vector<uint32_t> px_;
};

}  // namespace s4
