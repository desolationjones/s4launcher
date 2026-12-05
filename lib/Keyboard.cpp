#include "Keyboard.h"

#include <dirent.h>
#include <fcntl.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>

namespace s4 {

namespace {

int64_t nowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

bool testBit(const uint8_t* bits, int n) { return bits[n / 8] & (1 << (n % 8)); }

// US layout: unshifted / shifted characters by key code (0 = not printable)
struct Map {
    uint16_t code;
    char lo, hi;
};
constexpr Map kMap[] = {
    {KEY_1, '1', '!'},  {KEY_2, '2', '@'},          {KEY_3, '3', '#'},          {KEY_4, '4', '$'},
    {KEY_5, '5', '%'},  {KEY_6, '6', '^'},          {KEY_7, '7', '&'},          {KEY_8, '8', '*'},
    {KEY_9, '9', '('},  {KEY_0, '0', ')'},          {KEY_MINUS, '-', '_'},      {KEY_EQUAL, '=', '+'},
    {KEY_Q, 'q', 'Q'},  {KEY_W, 'w', 'W'},          {KEY_E, 'e', 'E'},          {KEY_R, 'r', 'R'},
    {KEY_T, 't', 'T'},  {KEY_Y, 'y', 'Y'},          {KEY_U, 'u', 'U'},          {KEY_I, 'i', 'I'},
    {KEY_O, 'o', 'O'},  {KEY_P, 'p', 'P'},          {KEY_LEFTBRACE, '[', '{'},  {KEY_RIGHTBRACE, ']', '}'},
    {KEY_A, 'a', 'A'},  {KEY_S, 's', 'S'},          {KEY_D, 'd', 'D'},          {KEY_F, 'f', 'F'},
    {KEY_G, 'g', 'G'},  {KEY_H, 'h', 'H'},          {KEY_J, 'j', 'J'},          {KEY_K, 'k', 'K'},
    {KEY_L, 'l', 'L'},  {KEY_SEMICOLON, ';', ':'},  {KEY_APOSTROPHE, '\'', '"'}, {KEY_GRAVE, '`', '~'},
    {KEY_BACKSLASH, '\\', '|'}, {KEY_Z, 'z', 'Z'},  {KEY_X, 'x', 'X'},          {KEY_C, 'c', 'C'},
    {KEY_V, 'v', 'V'},  {KEY_B, 'b', 'B'},          {KEY_N, 'n', 'N'},          {KEY_M, 'm', 'M'},
    {KEY_COMMA, ',', '<'}, {KEY_DOT, '.', '>'},     {KEY_SLASH, '/', '?'},      {KEY_SPACE, ' ', ' '},
    {KEY_KP0, '0', '0'}, {KEY_KP1, '1', '1'},       {KEY_KP2, '2', '2'},        {KEY_KP3, '3', '3'},
    {KEY_KP4, '4', '4'}, {KEY_KP5, '5', '5'},       {KEY_KP6, '6', '6'},        {KEY_KP7, '7', '7'},
    {KEY_KP8, '8', '8'}, {KEY_KP9, '9', '9'},       {KEY_KPDOT, '.', '.'},      {KEY_KPSLASH, '/', '/'},
    {KEY_KPASTERISK, '*', '*'}, {KEY_KPMINUS, '-', '-'}, {KEY_KPPLUS, '+', '+'},
};

}  // namespace

Keyboard::~Keyboard() { close(); }

void Keyboard::close() {
    for (auto& d : devs_) ::close(d.fd);
    devs_.clear();
}

void Keyboard::rescan() {
    DIR* dir = opendir("/dev/input");
    if (!dir) return;
    while (dirent* e = readdir(dir)) {
        if (std::strncmp(e->d_name, "event", 5) != 0) continue;
        const std::string path = std::string("/dev/input/") + e->d_name;
        if (std::any_of(devs_.begin(), devs_.end(), [&](const Dev& d) { return d.path == path; })) continue;
        int fd = ::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;
        uint8_t keys[KEY_MAX / 8 + 1]{};
        if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof keys), keys) < 0 || !testBit(keys, KEY_A) || !testBit(keys, KEY_Z) ||
            !testBit(keys, KEY_ENTER)) {
            ::close(fd);  // not a keyboard
            continue;
        }
        devs_.push_back({fd, path});
    }
    closedir(dir);
}

void Keyboard::poll(std::vector<KeyEvent>& out) {
    const int64_t t = nowMs();
    if (t - lastScanMs_ > 2000) {
        lastScanMs_ = t;
        rescan();
    }
    for (size_t i = 0; i < devs_.size();) {
        input_event ev[32];
        const ssize_t n = read(devs_[i].fd, ev, sizeof ev);
        if (n < 0 && errno != EAGAIN) {  // unplugged
            ::close(devs_[i].fd);
            devs_.erase(devs_.begin() + long(i));
            continue;
        }
        for (ssize_t k = 0; k < n / ssize_t(sizeof(input_event)); ++k) {
            const input_event& e = ev[k];
            if (e.type != EV_KEY) continue;
            const bool down = e.value != 0;  // 1 = press, 2 = autorepeat
            switch (e.code) {
            case KEY_LEFTSHIFT: case KEY_RIGHTSHIFT: shift_ = down; continue;
            case KEY_LEFTCTRL: case KEY_RIGHTCTRL: ctrl_ = down; continue;
            case KEY_LEFTALT: case KEY_RIGHTALT: alt_ = down; continue;
            case KEY_CAPSLOCK: if (e.value == 1) caps_ = !caps_; continue;
            default: break;
            }
            if (!down) continue;
            KeyEvent k2;
            k2.code = e.code;
            k2.ctrl = ctrl_;
            k2.shift = shift_;
            k2.alt = alt_;
            for (const Map& m : kMap)
                if (m.code == e.code) {
                    bool up = shift_;
                    if (caps_ && m.lo >= 'a' && m.lo <= 'z') up = !up;
                    k2.ch = uint32_t(static_cast<unsigned char>(up ? m.hi : m.lo));
                    break;
                }
            out.push_back(k2);
        }
        ++i;
    }
}

}  // namespace s4
