#include "Vt.h"

#include <algorithm>
#include <cstdio>

Vt::Vt(int cols, int rows) : cols_(cols), rows_(rows) { reset(); }

void Vt::reset() {
    screen_.assign(size_t(rows_), Line(size_t(cols_)));
    cur_ = Cell{};
    x_ = y_ = 0;
    top_ = 0;
    bot_ = rows_ - 1;
    wrapPending_ = false;
    autowrap_ = cursorOn_ = true;
    appCursor_ = false;
    dirty = true;
}

std::string Vt::takeResponse() {
    std::string r;
    r.swap(response_);
    return r;
}

const std::vector<Cell>& Vt::line(int y, int back) const {
    const int idx = int(scrollback_.size()) - back + y;  // index in scrollback ++ screen
    if (idx < int(scrollback_.size())) return scrollback_[size_t(std::max(0, idx))];
    return screen_[size_t(std::min(rows_ - 1, idx - int(scrollback_.size())))];
}

void Vt::clampCursor() {
    x_ = std::clamp(x_, 0, cols_ - 1);
    y_ = std::clamp(y_, 0, rows_ - 1);
    wrapPending_ = false;
}

void Vt::scrollUp(int top, int bot, int n) {
    for (int k = 0; k < n; ++k) {
        if (top == 0 && !altActive_) {
            scrollback_.push_back(screen_[size_t(top)]);
            if (scrollback_.size() > 1000) scrollback_.pop_front();
        }
        screen_.erase(screen_.begin() + top);
        screen_.insert(screen_.begin() + bot, Line(size_t(cols_), blank()));
    }
}

void Vt::scrollDown(int top, int bot, int n) {
    for (int k = 0; k < n; ++k) {
        screen_.erase(screen_.begin() + bot);
        screen_.insert(screen_.begin() + top, Line(size_t(cols_), blank()));
    }
}

void Vt::eraseLine(int y, int x0, int x1) {
    for (int x = std::max(0, x0); x < std::min(cols_, x1); ++x) screen_[size_t(y)][size_t(x)] = blank();
}

void Vt::lineFeed() {
    if (y_ == bot_) scrollUp(top_, bot_, 1);
    else if (y_ < rows_ - 1) ++y_;
}

void Vt::put(uint32_t cp) {
    if (wrapPending_) {
        x_ = 0;
        lineFeed();
        wrapPending_ = false;
    }
    Cell c = cur_;
    c.ch = cp;
    screen_[size_t(y_)][size_t(x_)] = c;
    if (x_ == cols_ - 1) wrapPending_ = autowrap_;
    else ++x_;
}

void Vt::control(char c) {
    switch (c) {
    case '\r': x_ = 0; wrapPending_ = false; break;
    case '\n': case '\v': case '\f': lineFeed(); wrapPending_ = false; break;
    case '\b': if (x_ > 0) --x_; wrapPending_ = false; break;
    case '\t': x_ = std::min(cols_ - 1, (x_ / 8 + 1) * 8); break;
    default: break;  // BEL, SO/SI, ...
    }
}

void Vt::feed(const char* data, size_t n) {
    dirty = true;
    for (size_t i = 0; i < n; ++i) {
        const auto b = static_cast<unsigned char>(data[i]);
        switch (st_) {
        case St::Normal:
            if (utf8Left_) {
                if ((b & 0xC0) == 0x80) {
                    utf8_ = utf8_ << 6 | (b & 0x3F);
                    if (--utf8Left_ == 0) put(utf8_);
                    continue;
                }
                utf8Left_ = 0;
                put('?');
            }
            if (b == 0x1B) st_ = St::Esc;
            else if (b < 0x20 || b == 0x7F) control(char(b));
            else if (b < 0x80) put(b);
            else if ((b & 0xE0) == 0xC0) utf8_ = b & 0x1F, utf8Left_ = 1;
            else if ((b & 0xF0) == 0xE0) utf8_ = b & 0x0F, utf8Left_ = 2;
            else if ((b & 0xF8) == 0xF0) utf8_ = b & 0x07, utf8Left_ = 3;
            else put('?');
            break;
        case St::Esc:
            st_ = St::Normal;
            switch (b) {
            case '[': st_ = St::Csi; params_.clear(); private_ = false; break;
            case ']': st_ = St::Osc; break;
            case '(': case ')': case '*': case '+': st_ = St::Charset; break;
            case '7': savedX_ = x_; savedY_ = y_; savedCur_ = cur_; break;
            case '8': x_ = savedX_; y_ = savedY_; cur_ = savedCur_; clampCursor(); break;
            case 'D': lineFeed(); break;
            case 'E': x_ = 0; lineFeed(); break;
            case 'M': if (y_ == top_) scrollDown(top_, bot_, 1); else if (y_ > 0) --y_; break;
            case 'c': reset(); break;
            default: break;  // '=', '>' keypad modes and others
            }
            break;
        case St::Charset: st_ = St::Normal; break;
        case St::Osc:  // OSC ... BEL or ESC \ : ignored (window titles)
            if (b == 0x07) st_ = St::Normal;
            else if (b == 0x1B) st_ = St::OscEsc;
            break;
        case St::OscEsc: st_ = b == '\\' ? St::Normal : St::Osc; break;
        case St::Csi:
            if (b >= '0' && b <= '9') {
                if (params_.empty()) params_.push_back(0);
                params_.back() = std::min(9999, params_.back() * 10 + (b - '0'));
            } else if (b == ';' || b == ':') {
                if (params_.empty()) params_.push_back(0);
                params_.push_back(0);
            } else if (b == '?' || b == '>' || b == '=' || b == '!') {
                private_ = true;
            } else if (b >= 0x40 && b <= 0x7E) {
                st_ = St::Normal;
                csi(char(b));
            } else if (b < 0x20) {
                control(char(b));  // controls inside a sequence still act
            }
            break;
        }
    }
}

void Vt::setMode(bool on) {
    for (size_t i = 0; i < std::max<size_t>(1, params_.size()); ++i) {
        const int p = i < params_.size() ? params_[i] : 0;
        if (!private_) continue;
        switch (p) {
        case 1: appCursor_ = on; break;
        case 7: autowrap_ = on; break;
        case 25: cursorOn_ = on; break;
        case 47: case 1047: case 1049:
            if (on && !altActive_) {
                if (p == 1049) savedX_ = x_, savedY_ = y_, savedCur_ = cur_;
                altSaved_ = screen_;
                screen_.assign(size_t(rows_), Line(size_t(cols_)));
                altActive_ = true;
            } else if (!on && altActive_) {
                screen_ = altSaved_;
                altActive_ = false;
                if (p == 1049) x_ = savedX_, y_ = savedY_, cur_ = savedCur_;
            }
            break;
        default: break;
        }
    }
}

void Vt::sgr() {
    if (params_.empty()) params_.push_back(0);
    auto map256 = [](int n) -> uint8_t {
        if (n < 16) return uint8_t(n);
        if (n >= 232) return n < 244 ? 8 : 7;  // greys
        n -= 16;
        const int r = n / 36, g = (n / 6) % 6, b = n % 6;
        const int bright = (r > 3 || g > 3 || b > 3) ? 8 : 0;
        return uint8_t(((r > 1) << 0 | (g > 1) << 1 | (b > 1) << 2) + bright);
    };
    for (size_t i = 0; i < params_.size(); ++i) {
        const int p = params_[i];
        if (p == 0) cur_ = Cell{};
        else if (p == 1) cur_.attr |= kBold;
        else if (p == 4) cur_.attr |= kUnderline;
        else if (p == 7) cur_.attr |= kReverse;
        else if (p == 22) cur_.attr &= uint8_t(~kBold);
        else if (p == 24) cur_.attr &= uint8_t(~kUnderline);
        else if (p == 27) cur_.attr &= uint8_t(~kReverse);
        else if (p >= 30 && p <= 37) cur_.fg = uint8_t(p - 30);
        else if (p == 39) cur_.fg = 7;
        else if (p >= 40 && p <= 47) cur_.bg = uint8_t(p - 40);
        else if (p == 49) cur_.bg = 0;
        else if (p >= 90 && p <= 97) cur_.fg = uint8_t(p - 90 + 8);
        else if (p >= 100 && p <= 107) cur_.bg = uint8_t(p - 100 + 8);
        else if ((p == 38 || p == 48) && i + 1 < params_.size()) {
            if (params_[i + 1] == 5 && i + 2 < params_.size()) {
                (p == 38 ? cur_.fg : cur_.bg) = map256(params_[i + 2]);
                i += 2;
            } else if (params_[i + 1] == 2 && i + 4 < params_.size()) {
                const int r = params_[i + 2], g = params_[i + 3], b = params_[i + 4];
                const uint8_t c = uint8_t((r > 127) | (g > 127) << 1 | (b > 127) << 2 | ((r + g + b) > 500 ? 8 : 0));
                (p == 38 ? cur_.fg : cur_.bg) = c;
                i += 4;
            }
        }
    }
}

void Vt::csi(char f) {
    if (private_ && f != 'h' && f != 'l') {
        if (f == 'c' || f == 'n' || f == 'm') return;  // secondary DA, xterm extensions
    }
    const int n = param(0, 1);
    switch (f) {
    case 'A': y_ = std::max(y_ < top_ ? 0 : top_, y_ - n); wrapPending_ = false; break;
    case 'B': case 'e': y_ = std::min(y_ > bot_ ? rows_ - 1 : bot_, y_ + n); wrapPending_ = false; break;
    case 'C': case 'a': x_ = std::min(cols_ - 1, x_ + n); wrapPending_ = false; break;
    case 'D': x_ = std::max(0, x_ - n); wrapPending_ = false; break;
    case 'E': x_ = 0; y_ = std::min(rows_ - 1, y_ + n); wrapPending_ = false; break;
    case 'F': x_ = 0; y_ = std::max(0, y_ - n); wrapPending_ = false; break;
    case 'G': case '`': x_ = n - 1; clampCursor(); break;
    case 'd': y_ = n - 1; clampCursor(); break;
    case 'H': case 'f': y_ = param(0, 1) - 1; x_ = param(1, 1) - 1; clampCursor(); break;
    case 'J': {
        const int m = params_.empty() ? 0 : params_[0];
        if (m == 0) {
            eraseLine(y_, x_, cols_);
            for (int y = y_ + 1; y < rows_; ++y) eraseLine(y, 0, cols_);
        } else if (m == 1) {
            eraseLine(y_, 0, x_ + 1);
            for (int y = 0; y < y_; ++y) eraseLine(y, 0, cols_);
        } else {
            for (int y = 0; y < rows_; ++y) eraseLine(y, 0, cols_);
            if (m == 3) scrollback_.clear();
        }
        break;
    }
    case 'K': {
        const int m = params_.empty() ? 0 : params_[0];
        if (m == 0) eraseLine(y_, x_, cols_);
        else if (m == 1) eraseLine(y_, 0, x_ + 1);
        else eraseLine(y_, 0, cols_);
        break;
    }
    case 'L': if (y_ >= top_ && y_ <= bot_) scrollDown(y_, bot_, std::min(n, bot_ - y_ + 1)); break;
    case 'M': if (y_ >= top_ && y_ <= bot_) scrollUp(y_, bot_, std::min(n, bot_ - y_ + 1)); break;
    case 'P': {
        Line& l = screen_[size_t(y_)];
        const int k = std::min(n, cols_ - x_);
        l.erase(l.begin() + x_, l.begin() + x_ + k);
        l.insert(l.end(), size_t(k), blank());
        break;
    }
    case '@': {
        Line& l = screen_[size_t(y_)];
        const int k = std::min(n, cols_ - x_);
        l.insert(l.begin() + x_, size_t(k), blank());
        l.resize(size_t(cols_));
        break;
    }
    case 'X': eraseLine(y_, x_, x_ + n); break;
    case 'S': scrollUp(top_, bot_, n); break;
    case 'T': scrollDown(top_, bot_, n); break;
    case 'm': sgr(); break;
    case 'r': {
        const int t = param(0, 1) - 1, b = param(1, rows_) - 1;
        if (t < b && b < rows_) {
            top_ = t;
            bot_ = b;
        }
        x_ = y_ = 0;
        wrapPending_ = false;
        break;
    }
    case 's': savedX_ = x_; savedY_ = y_; break;
    case 'u': x_ = savedX_; y_ = savedY_; clampCursor(); break;
    case 'h': setMode(true); break;
    case 'l': setMode(false); break;
    case 'n':
        if (param(0, 0) == 6) {
            char b[32];
            snprintf(b, sizeof b, "\x1b[%d;%dR", y_ + 1, x_ + 1);
            response_ += b;
        } else if (param(0, 0) == 5) {
            response_ += "\x1b[0n";
        }
        break;
    case 'c': response_ += "\x1b[?6c"; break;  // VT102
    default: break;
    }
}
