// A small VT100/xterm-subset terminal emulator: cursor movement, erase, insert/delete, scroll regions,
// SGR colours (16 + 256 mapped down), alternate screen, UTF-8, scrollback.
#pragma once

#include <cstdint>
#include <deque>
#include <string>
#include <vector>

struct Cell {
    uint32_t ch = ' ';
    uint8_t fg = 7, bg = 0;
    uint8_t attr = 0;  // kBold | kReverse | kUnderline
};

class Vt {
public:
    static constexpr uint8_t kBold = 1, kReverse = 2, kUnderline = 4;
    Vt(int cols, int rows);
    void feed(const char* data, size_t n);
    std::string takeResponse();  // bytes to send back to the program (cursor reports)

    int cols() const { return cols_; }
    int rows() const { return rows_; }
    int cursorX() const { return x_; }
    int cursorY() const { return y_; }
    bool cursorVisible() const { return cursorOn_; }
    bool appCursorKeys() const { return appCursor_; }
    // Row y of the view scrolled back by `back` lines (0 = live screen).
    const std::vector<Cell>& line(int y, int back) const;
    int scrollbackSize() const { return int(scrollback_.size()); }
    bool dirty = true;

private:
    using Line = std::vector<Cell>;
    void put(uint32_t cp);
    void control(char c);
    void lineFeed();
    void scrollUp(int top, int bot, int n);
    void scrollDown(int top, int bot, int n);
    void eraseLine(int y, int x0, int x1);
    void csi(char final);
    void sgr();
    void setMode(bool on);
    void reset();
    int param(size_t i, int def) const { return i < params_.size() && params_[i] > 0 ? params_[i] : def; }
    Cell blank() const {
        Cell c;
        c.bg = cur_.bg;
        return c;
    }
    void clampCursor();

    int cols_, rows_;
    std::vector<Line> screen_, altSaved_;
    bool altActive_ = false;
    std::deque<Line> scrollback_;
    int x_ = 0, y_ = 0, savedX_ = 0, savedY_ = 0;
    Cell cur_, savedCur_;
    int top_ = 0, bot_ = 0;
    bool wrapPending_ = false, autowrap_ = true, cursorOn_ = true, appCursor_ = false;
    enum class St { Normal, Esc, Csi, Osc, OscEsc, Charset } st_ = St::Normal;
    std::vector<int> params_;
    bool private_ = false;
    uint32_t utf8_ = 0;
    int utf8Left_ = 0;
    std::string response_;
};
