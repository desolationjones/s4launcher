#include "Ui.h"

#include <linux/input.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace s4 {

using namespace theme;

void drawShape(Canvas& c, Shape s, int cx, int cy, int size, uint32_t col) {
    const int r = size / 2;
    switch (s) {
    case Shape::Triangle: {
        const int top = cy - r, bot = cy + r - 1;
        c.line(cx, top, cx - r, bot, col, 2);
        c.line(cx, top, cx + r, bot, col, 2);
        c.line(cx - r, bot, cx + r, bot, col, 2);
        break;
    }
    case Shape::Square: c.rect(cx - r + 1, cy - r + 1, size - 2, size - 2, col, 2); break;
    case Shape::Hexagon: {
        int px[6], py[6];
        for (int i = 0; i < 6; ++i) {  // flat left/right points, like the panel's HEX button
            const double a = M_PI / 3 * i;
            px[i] = cx + int(std::lround(r * std::cos(a)));
            py[i] = cy + int(std::lround(r * 0.88 * std::sin(a)));
        }
        for (int i = 0; i < 6; ++i) c.line(px[i], py[i], px[(i + 1) % 6], py[(i + 1) % 6], col, 2);
        break;
    }
    case Shape::Circle: c.circle(cx, cy, r, col, 2); break;
    }
}

std::string upper(std::string s) {
    for (char& ch : s)
        if (ch >= 'a' && ch <= 'z') ch = char(ch - 32);
    return s;
}

void drawFooter(Canvas& c, Font& f, const Labels& labels) {
    const int w = (Canvas::kW - 3 * kFooterGap) / 4;
    for (int i = 0; i < 4; ++i) {
        const int x = i * (w + kFooterGap);
        c.fillRounded(x, kFooterY, w, kFooterH, 3, kBox);
        if (labels[size_t(i)].empty()) continue;
        drawShape(c, Shape(i), x + 26, kFooterY + kFooterH / 2, 22, kFg);
        const std::string s = f.fit(upper(labels[size_t(i)]), kFooterPx, w - 56);
        c.text(f, x + 48, kFooterY + 34, s, kFooterPx, kFg);
    }
}

void drawHeader(Canvas& c, Font& f, const std::string& title, const std::string& right, uint32_t rightColor) {
    c.text(f, 4, 38, title, kTitlePx, kFg);
    if (!right.empty()) c.text(f, Canvas::kW - 4 - f.width(right, kSmallPx), 36, right, kSmallPx, rightColor);
    c.hline(0, kHeaderH - 6, Canvas::kW, kFaint);
}

std::vector<std::string> wrap(Font& f, const std::string& text, int px, int maxW) {
    std::vector<std::string> out;
    size_t start = 0;
    while (start <= text.size()) {
        size_t nl = text.find('\n', start);
        if (nl == std::string::npos) nl = text.size();
        const std::string para = text.substr(start, nl - start);
        std::string line;
        size_t i = 0;
        while (i <= para.size()) {
            size_t sp = para.find(' ', i);
            if (sp == std::string::npos) sp = para.size();
            const std::string word = para.substr(i, sp - i);
            const std::string cand = line.empty() ? word : line + " " + word;
            if (!line.empty() && f.width(cand, px) > maxW) {
                out.push_back(line);
                line = word;
            } else {
                line = cand;
            }
            i = sp + 1;
        }
        out.push_back(f.fit(line, px, maxW));
        start = nl + 1;
    }
    return out;
}

int drawDialog(Canvas& c, Font& f, const std::string& title, const std::vector<std::string>& body, uint32_t tc) {
    const int x = 60, w = Canvas::kW - 120;
    std::vector<std::string> lines;
    for (const auto& b : body)
        for (auto& l : wrap(f, b, kSmallPx + 2, w - 48)) lines.push_back(l);
    const int maxLines = (kFooterY - 40 - 90) / 32;
    if (int(lines.size()) > maxLines) lines.resize(size_t(maxLines));
    const int h = 84 + int(lines.size()) * 32 + 16;
    const int y = std::max(theme::kHeaderH, (kFooterY - h) / 2 + 10);
    c.fillRounded(x - 2, y - 2, w + 4, h + 4, 6, kFaint);
    c.fillRounded(x, y, w, h, 5, rgb(14, 14, 14));
    c.text(f, x + 24, y + 48, f.fit(title, kItemPx, w - 48), kItemPx, tc);
    int ly = y + 92;
    for (const auto& l : lines) {
        c.text(f, x + 24, ly, l, kSmallPx + 2, kFg);
        ly += 32;
    }
    return ly;
}

// ---- Screen --------------------------------------------------------------------------------------

bool Screen::open(std::string* error) {
    if (!fontLoaded && !(fontLoaded = font.load(Font::kDefaultPath, error))) return false;
    if (!display.open(error)) return false;
    if (!panel.open(error)) {
        display.close();
        return false;
    }
    return true;
}

void Screen::close() {
    keyboard.close();
    panel.close();
    display.close();
}

void Screen::footerLeds(const Labels& labels, bool modHeld) {
    const Button shapes[4] = {Button::Triangle, Button::Square, Button::Hexagon, Button::Circle};
    for (int i = 0; i < 4; ++i) panel.setLed(shapes[i], labels[size_t(i)].empty() ? 0.f : 0.35f);
    panel.setLed(Button::Mod, modHeld ? 0.6f : 0.12f);
    panel.flushLeds();
}

// ---- TextEntry -----------------------------------------------------------------------------------

namespace {
constexpr int kCols = 10;
// Four pages of 4 rows x 10 columns; ' ' is the space key, '\0' an empty cell.
const char* const kPages[3] = {
    "abcdefghij" "klmnopqrst" "uvwxyz.-_ " "0123456789",
    "ABCDEFGHIJ" "KLMNOPQRST" "UVWXYZ.-_ " "0123456789",
    "!@#$%^&*()" "`~-_=+[]{}" ";:'\",.<>/?" "\\| \0\0\0\0\0\0\0",
};
const char* const kPageNames[3] = {"abc", "ABC", "#+="};
constexpr int kCells = 40;
}  // namespace

void TextEntry::begin(const std::string& title, const std::string& initial, size_t maxLen) {
    title_ = title;
    text_ = initial;
    maxLen_ = maxLen;
    page_ = 0;
    cell_ = 0;
}

void TextEntry::type(char ch) {
    if (text_.size() < maxLen_) text_ += ch;
}

Labels TextEntry::labels(bool modHeld) const {
    if (modHeld) return {"Clear", "Space", "", "Cancel"};
    return {"Delete", kPageNames[(page_ + 1) % 3], "Type", "Done"};
}

TextEntry::Result TextEntry::handle(const InputEvent& e, bool modHeld) {
    auto move = [&](int d) {
        do cell_ = (cell_ + d + kCells) % kCells;
        while (kPages[page_][cell_] == '\0');
    };
    if (e.type == InputEvent::Turn) {
        if (e.id == uint8_t(Knob::Select)) move(e.delta);
        else if (e.id == uint8_t(Knob::P1)) move(e.delta);
        else if (e.id == uint8_t(Knob::P2)) move(e.delta * kCols);
        return None;
    }
    if (e.is(InputEvent::KnobDown, Knob::Select)) {
        type(kPages[page_][cell_]);
        return None;
    }
    if (e.type != InputEvent::ButtonDown) return None;
    const Button b = Button(e.id);
    if (modHeld) {
        if (b == Button::Triangle) text_.clear();
        else if (b == Button::Square) type(' ');
        else if (b == Button::Circle) return Cancel;
        return None;
    }
    switch (b) {
    case Button::Triangle:
        if (!text_.empty()) {  // remove one UTF-8 character
            size_t n = text_.size() - 1;
            while (n > 0 && (static_cast<unsigned char>(text_[n]) & 0xC0) == 0x80) --n;
            text_.erase(n);
        }
        break;
    case Button::Square:
        page_ = (page_ + 1) % 3;
        if (kPages[page_][cell_] == '\0') cell_ = 0;
        break;
    case Button::Hexagon: type(kPages[page_][cell_]); break;
    case Button::Circle: return Done;
    default: break;
    }
    return None;
}

TextEntry::Result TextEntry::handleKey(const KeyEvent& k) {
    if (k.code == KEY_ENTER || k.code == KEY_KPENTER) return Done;
    if (k.code == KEY_ESC) return Cancel;
    if (k.code == KEY_BACKSPACE) {
        if (!text_.empty()) text_.pop_back();
        return None;
    }
    if (k.ctrl && k.code == KEY_U) {
        text_.clear();
        return None;
    }
    if (k.ch >= 32 && k.ch < 127 && !k.ctrl) type(char(k.ch));
    return None;
}

void TextEntry::draw(Canvas& c, Font& f, bool modHeld, const std::string& hint) const {
    drawHeader(c, f, title_, hint);
    // text field
    const int fx = 40, fy = 76, fw = Canvas::kW - 80, fh = 64;
    c.fillRounded(fx, fy, fw, fh, 4, kBox);
    std::string shown = text_;
    while (!shown.empty() && f.width(shown, kItemPx) > fw - 40) shown.erase(0, 1);
    const int ex = c.text(f, fx + 16, fy + 44, shown, kItemPx, kFg);
    c.fill(ex + 2, fy + 14, 3, 38, kFg);  // cursor
    c.text(f, fx + fw - 90, fy + fh + 26, std::to_string(text_.size()) + " chars", kSmallPx - 4, kDim);
    // grid
    const int cw = 82, ch = 62, gx = (Canvas::kW - kCols * cw) / 2, gy = 178;
    for (int i = 0; i < kCells; ++i) {
        const char k = kPages[page_][i];
        if (k == '\0') continue;
        const int x = gx + (i % kCols) * cw, y = gy + (i / kCols) * ch;
        const bool on = i == cell_;
        c.fillRounded(x + 3, y + 3, cw - 6, ch - 6, 4, on ? kHiBg : kBox);
        const std::string label = k == ' ' ? "space" : std::string(1, k);
        const int px = k == ' ' ? kSmallPx - 4 : kItemPx;
        c.text(f, x + (cw - f.width(label, px)) / 2, y + ch / 2 + px / 3, label, px, on ? kHiFg : kFg);
    }
    c.text(f, gx, gy + 4 * ch + 26, "turn SELECT or P1 to move, P2 for rows; press SELECT to type", kSmallPx - 4, kDim);
    drawFooter(c, f, labels(modHeld));
}

}  // namespace s4
