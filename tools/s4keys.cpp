// Type keys on the S-4 through a virtual uinput keyboard (for testing UIs without touching the panel).
//   s4keys [-d MS] KEY...     KEY: up down left right enter esc tab bksp space o, a-z, 0-9, or text:WORD
// Build: toolchain/dbuild g++ -O2 -o build/s4keys tools/s4keys.cpp
#include <fcntl.h>
#include <linux/uinput.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

static int fd;
static void emit(int type, int code, int val) {
    input_event e{};
    e.type = uint16_t(type);
    e.code = uint16_t(code);
    e.value = val;
    (void)write(fd, &e, sizeof e);
}
static void tap(int code, bool shift = false) {
    if (shift) emit(EV_KEY, KEY_LEFTSHIFT, 1), emit(EV_SYN, SYN_REPORT, 0);
    emit(EV_KEY, code, 1), emit(EV_SYN, SYN_REPORT, 0);
    usleep(20000);
    emit(EV_KEY, code, 0), emit(EV_SYN, SYN_REPORT, 0);
    if (shift) emit(EV_KEY, KEY_LEFTSHIFT, 0), emit(EV_SYN, SYN_REPORT, 0);
}
static int letter(char c) {
    static const int L[26] = {KEY_A, KEY_B, KEY_C, KEY_D, KEY_E, KEY_F, KEY_G, KEY_H, KEY_I, KEY_J, KEY_K, KEY_L, KEY_M,
                              KEY_N, KEY_O, KEY_P, KEY_Q, KEY_R, KEY_S, KEY_T, KEY_U, KEY_V, KEY_W, KEY_X, KEY_Y, KEY_Z};
    static const int D[10] = {KEY_0, KEY_1, KEY_2, KEY_3, KEY_4, KEY_5, KEY_6, KEY_7, KEY_8, KEY_9};
    if (c >= 'a' && c <= 'z') return L[c - 'a'];
    if (c >= '0' && c <= '9') return D[c - '0'];
    switch (c) {
    case ' ': return KEY_SPACE; case '-': return KEY_MINUS; case '.': return KEY_DOT; case '/': return KEY_SLASH;
    case '=': return KEY_EQUAL; case ';': return KEY_SEMICOLON; case ',': return KEY_COMMA;
    default: return 0;
    }
}

int main(int argc, char** argv) {
    fd = open("/dev/uinput", O_WRONLY | O_NONBLOCK);
    if (fd < 0) { perror("/dev/uinput"); return 1; }
    ioctl(fd, UI_SET_EVBIT, EV_KEY);
    for (int k = 1; k < 256; ++k) ioctl(fd, UI_SET_KEYBIT, k);
    uinput_setup us{};
    us.id.bustype = BUS_USB;
    strcpy(us.name, "s4keys virtual keyboard");
    ioctl(fd, UI_DEV_SETUP, &us);
    ioctl(fd, UI_DEV_CREATE);
    sleep(3);  // let the app's keyboard rescan (every 2 s) pick us up
    int delay = 400;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "-d" && i + 1 < argc) { delay = atoi(argv[++i]); continue; }
        if (a.rfind("sleep:", 0) == 0) { usleep(atoi(a.c_str() + 6) * 1000); continue; }
        if (a.rfind("text:", 0) == 0) {
            for (char c : a.substr(5)) {
                const bool up = isupper(static_cast<unsigned char>(c));
                if (int k = letter(char(tolower(c)))) tap(k, up);
                else if (c == '_') tap(KEY_MINUS, true);
                else if (c == ':') tap(KEY_SEMICOLON, true);
                else if (c == '$') tap(KEY_4, true);
                usleep(30000);
            }
        } else if (a == "up") tap(KEY_UP);
        else if (a == "down") tap(KEY_DOWN);
        else if (a == "left") tap(KEY_LEFT);
        else if (a == "right") tap(KEY_RIGHT);
        else if (a == "enter") tap(KEY_ENTER);
        else if (a == "esc") tap(KEY_ESC);
        else if (a == "tab") tap(KEY_TAB);
        else if (a == "bksp") tap(KEY_BACKSPACE);
        else if (a == "space") tap(KEY_SPACE);
        else if (a.size() == 2 && a[0] == 'F' && a[1] >= '1' && a[1] <= '4') tap(KEY_F1 + (a[1] - '1'));
        else if (a.size() == 4 && a.rfind("S-F", 0) == 0) tap(KEY_F1 + (a[3] - '1'), true);
        else if (a == "ctrl-c") { emit(EV_KEY, KEY_LEFTCTRL, 1); tap(KEY_C); emit(EV_KEY, KEY_LEFTCTRL, 0); emit(EV_SYN, SYN_REPORT, 0); }
        else if (a.size() == 1 && letter(a[0])) tap(letter(a[0]));
        else fprintf(stderr, "unknown key %s\n", a.c_str());
        usleep(delay * 1000);
    }
    usleep(200000);
    ioctl(fd, UI_DEV_DESTROY);
    close(fd);
    return 0;
}
