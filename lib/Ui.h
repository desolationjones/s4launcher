// Shared look and widgets for the Launcher and its apps: theme, header, the four-button footer (shape icon +
// label, like the factory UI), list rows, dialogs and an on-screen text entry that also takes a USB keyboard.
#pragma once

#include <array>
#include <string>
#include <vector>

#include "Canvas.h"
#include "Display.h"
#include "Keyboard.h"
#include "Panel.h"

namespace s4 {

namespace theme {
constexpr uint32_t kBg = rgb(0, 0, 0);
constexpr uint32_t kFg = rgb(208, 208, 208);
constexpr uint32_t kDim = rgb(120, 120, 120);
constexpr uint32_t kFaint = rgb(60, 60, 60);
constexpr uint32_t kBox = rgb(26, 26, 26);
constexpr uint32_t kHiBg = rgb(208, 208, 208);
constexpr uint32_t kHiFg = rgb(0, 0, 0);
constexpr uint32_t kGreen = rgb(60, 200, 100);
constexpr uint32_t kRed = rgb(225, 80, 70);
constexpr uint32_t kAmber = rgb(230, 170, 60);
constexpr int kTitlePx = 34, kItemPx = 30, kFooterPx = 26, kSmallPx = 22;
constexpr int kHeaderH = 56;
constexpr int kFooterH = 48, kFooterY = Canvas::kH - kFooterH, kFooterGap = 8;
}  // namespace theme

enum class Shape { Triangle, Square, Hexagon, Circle };
void drawShape(Canvas& c, Shape s, int cx, int cy, int size, uint32_t col);

// Footer labels, left to right: TRIANGLE, SQUARE, HEXAGON, CIRCLE. An empty label draws an empty box.
using Labels = std::array<std::string, 4>;
void drawFooter(Canvas& c, Font& f, const Labels& labels);
void drawHeader(Canvas& c, Font& f, const std::string& title, const std::string& right = "",
                uint32_t rightColor = theme::kDim);
// Wraps text to lines no wider than maxW.
std::vector<std::string> wrap(Font& f, const std::string& text, int px, int maxW);
std::string upper(std::string s);

// A dialog box in the middle of the screen: title + body lines. Returns the y below the last line.
int drawDialog(Canvas& c, Font& f, const std::string& title, const std::vector<std::string>& body,
               uint32_t titleColor = theme::kFg);

// Everything an on-device app needs: display, canvas, font, panel, keyboard.
struct Screen {
    Display display;
    Canvas canvas;
    Font font;
    Panel panel;
    Keyboard keyboard;
    bool fontLoaded = false;
    bool open(std::string* error);  // font + display + panel
    void close();                   // releases display and panel (LEDs off)
    void present() { display.present(canvas); }
    // Lights the shape buttons that have a function (non-empty label) and MOD while held.
    void footerLeds(const Labels& labels, bool modHeld);
};

// On-screen keyboard. Select turn moves through the character grid, P1 / P2 move by column / row,
// select press or HEX types the character. A USB keyboard types directly.
class TextEntry {
public:
    enum Result { None, Done, Cancel };
    void begin(const std::string& title, const std::string& initial, size_t maxLen = 128);
    Result handle(const InputEvent& e, bool modHeld);
    Result handleKey(const KeyEvent& k);
    void draw(Canvas& c, Font& f, bool modHeld, const std::string& hint = "") const;
    Labels labels(bool modHeld) const;
    const std::string& text() const { return text_; }

private:
    void type(char ch);
    std::string title_, text_;
    size_t maxLen_ = 128;
    int page_ = 0, cell_ = 0;
};

}  // namespace s4
