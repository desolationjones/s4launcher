#include "Canvas.h"

#include <ft2build.h>
#include FT_FREETYPE_H

#include <algorithm>
#include <cmath>

namespace s4 {

uint32_t nextCodepoint(const std::string& s, size_t& i) {
    const auto b0 = static_cast<unsigned char>(s[i++]);
    int extra = b0 >= 0xF0 ? 3 : b0 >= 0xE0 ? 2 : b0 >= 0xC0 ? 1 : 0;
    if (!extra) return b0;
    uint32_t cp = b0 & (0x3F >> extra);
    const size_t start = i;
    for (int k = 0; k < extra; ++k) {
        if (i >= s.size() || (static_cast<unsigned char>(s[i]) & 0xC0) != 0x80) {
            i = start;
            return b0;  // invalid sequence: show the byte
        }
        cp = cp << 6 | (static_cast<unsigned char>(s[i++]) & 0x3F);
    }
    return cp;
}

// ---- Font --------------------------------------------------------------------------------------

Font::~Font() {
    if (face_) FT_Done_Face(static_cast<FT_Face>(face_));
    if (lib_) FT_Done_FreeType(static_cast<FT_Library>(lib_));
}

bool Font::load(const std::string& path, std::string* error) {
    FT_Library lib;
    if (FT_Init_FreeType(&lib)) {
        if (error) *error = "FT_Init_FreeType failed";
        return false;
    }
    lib_ = lib;
    FT_Face face;
    if (FT_New_Face(lib, path.c_str(), 0, &face)) {
        if (error) *error = "cannot load font " + path;
        return false;
    }
    face_ = face;
    return true;
}

const Font::Glyph& Font::glyph(uint32_t cp, int px) {
    const uint64_t key = uint64_t(cp) << 16 | uint32_t(px);
    auto it = cache_.find(key);
    if (it != cache_.end()) return it->second;
    Glyph g;
    auto face = static_cast<FT_Face>(face_);
    if (face) {
        FT_Set_Pixel_Sizes(face, 0, FT_UInt(px));
        if (FT_Load_Char(face, cp, FT_LOAD_RENDER) == 0) {
            const FT_Bitmap& bm = face->glyph->bitmap;
            g.w = int(bm.width);
            g.h = int(bm.rows);
            g.left = face->glyph->bitmap_left;
            g.top = face->glyph->bitmap_top;
            g.advance = int(face->glyph->advance.x >> 6);
            g.alpha.resize(size_t(g.w) * g.h);
            for (int y = 0; y < g.h; ++y)
                std::copy_n(bm.buffer + y * bm.pitch, g.w, g.alpha.begin() + y * g.w);
        }
    }
    if (!g.advance) g.advance = px / 3;
    return cache_.emplace(key, std::move(g)).first->second;
}

int Font::width(const std::string& s, int px) {
    int w = 0;
    for (size_t i = 0; i < s.size();) w += glyph(nextCodepoint(s, i), px).advance;
    return w;
}

std::string Font::fit(const std::string& s, int px, int maxW) {
    if (width(s, px) <= maxW) return s;
    const int dots = width("...", px);
    std::string out;
    int w = 0;
    for (size_t i = 0; i < s.size();) {
        const size_t start = i;
        const int a = glyph(nextCodepoint(s, i), px).advance;
        if (w + a + dots > maxW) break;
        w += a;
        out.append(s, start, i - start);
    }
    return out + "...";
}

// ---- Canvas ------------------------------------------------------------------------------------

void Canvas::clear(uint32_t c) { std::fill(px_.begin(), px_.end(), c); }

void Canvas::fill(int x, int y, int w, int h, uint32_t c) {
    const int x0 = std::max(0, x), x1 = std::min(kW, x + w);
    const int y0 = std::max(0, y), y1 = std::min(kH, y + h);
    for (int yy = y0; yy < y1; ++yy) std::fill(px_.begin() + yy * kW + x0, px_.begin() + yy * kW + x1, c);
}

void Canvas::fillRounded(int x, int y, int w, int h, int r, uint32_t c) {
    r = std::min({r, w / 2, h / 2});
    for (int yy = 0; yy < h; ++yy) {
        int inset = 0;
        const int dy = yy < r ? r - yy : yy >= h - r ? yy - (h - r - 1) : 0;
        if (dy) inset = r - int(std::sqrt(double(r * r - (dy - 0.5) * (dy - 0.5))) + 0.5);
        hline(x + inset, y + yy, w - 2 * inset, c);
    }
}

void Canvas::rect(int x, int y, int w, int h, uint32_t c, int t) {
    fill(x, y, w, t, c);
    fill(x, y + h - t, w, t, c);
    fill(x, y, t, h, c);
    fill(x + w - t, y, t, h, c);
}

void Canvas::line(int x0, int y0, int x1, int y1, uint32_t c, int thick) {
    const int dx = std::abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    const int dy = -std::abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    const int o = thick / 2;
    for (;;) {
        fill(x0 - o, y0 - o, thick, thick, c);
        if (x0 == x1 && y0 == y1) break;
        const int e2 = 2 * err;
        if (e2 >= dy) {
            err += dy;
            x0 += sx;
        }
        if (e2 <= dx) {
            err += dx;
            y0 += sy;
        }
    }
}

void Canvas::circle(int cx, int cy, int r, uint32_t c, int thick) {
    const double ro = r + 0.5, ri = r + 0.5 - thick;
    for (int y = -r - 1; y <= r + 1; ++y)
        for (int x = -r - 1; x <= r + 1; ++x) {
            const double d = std::sqrt(double(x * x + y * y));
            if (d <= ro && d > ri) put(cx + x, cy + y, c);
        }
}

void Canvas::disc(int cx, int cy, int r, uint32_t c) {
    for (int y = -r; y <= r; ++y) {
        const int w = int(std::sqrt(double(r * r - y * y)) + 0.5);
        hline(cx - w, cy + y, 2 * w + 1, c);
    }
}

static inline uint32_t blend(uint32_t dst, uint32_t src, unsigned a) {
    const unsigned ia = 255 - a;
    const unsigned r = (((src >> 16) & 255) * a + ((dst >> 16) & 255) * ia) / 255;
    const unsigned g = (((src >> 8) & 255) * a + ((dst >> 8) & 255) * ia) / 255;
    const unsigned b = ((src & 255) * a + (dst & 255) * ia) / 255;
    return r << 16 | g << 8 | b;
}

int Canvas::text(Font& f, int x, int y, const std::string& s, int px, uint32_t c, int maxW) {
    const int limit = maxW > 0 ? x + maxW : kW;
    for (size_t i = 0; i < s.size();) {
        const Font::Glyph& g = f.glyph(nextCodepoint(s, i), px);
        if (x + g.advance > limit) break;
        for (int gy = 0; gy < g.h; ++gy) {
            const int yy = y - g.top + gy;
            if (unsigned(yy) >= unsigned(kH)) continue;
            for (int gx = 0; gx < g.w; ++gx) {
                const int xx = x + g.left + gx;
                const unsigned a = g.alpha[size_t(gy) * g.w + gx];
                if (a < 8 || unsigned(xx) >= unsigned(kW)) continue;
                uint32_t& d = px_[size_t(yy) * kW + xx];
                d = a >= 250 ? c : blend(d, c, a);
            }
        }
        x += g.advance;
    }
    return x;
}

}  // namespace s4
