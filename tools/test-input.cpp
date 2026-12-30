// Tests the input service with a made-up panel, off the S-4 (uses /dev/shm/s4-input and @s4-input: run it in a container):
// (named S4, like the S-4 app, because claims can name the program in front)
//   toolchain/dbuild sh -c 'g++ -std=c++20 -Ilib -o build/S4 tools/test-input.cpp -lpthread && build/S4 build/launcher/s4-input'
#include <signal.h>
#include <sys/prctl.h>
#include <sys/wait.h>

#include <cstdlib>
#include <mutex>
#include <thread>
#include <vector>

#include "Input.h"
#include "InputClient.h"

using namespace s4in;
static std::atomic<uint64_t> gPanel{0}, gSeen{0}, gMirror{0}, gCapture{0}, gPresses{0};
static std::atomic<bool> gRun{true};
static int gFail = 0;
static uint64_t C(const char* n) {
    for (int c = 0; c < kControls; ++c)
        if (!std::strcmp(n, kNames[c])) return 1ull << c;
    abort();
}
static void ms(int n) { usleep(useconds_t(n) * 1000); }
static void check(const char* what, bool ok) {
    std::printf("%-4s %s\n", ok ? "ok" : "FAIL", what);
    if (!ok) ++gFail;
}
static void reader() {  // the program in front
    Reader r;
    uint64_t prev = 0;
    while (gRun) {
        uint8_t rx[6], cap[8]{};
        std::memset(rx, 0xFF, 6);
        press(rx, gPanel);
        const uint64_t k = gCapture;
        for (int c = 0; c < kControls; ++c)
            if (k >> c & 1) cap[kPos[c].byte] |= uint8_t(1u << kPos[c].bit);
        r.merge(rx);
        gMirror = decode(rx);
        r.filter(rx, cap);
        for (int i = 0; i < 6; ++i) rx[i] |= cap[i];
        const uint64_t now = decode(rx);
        if (now & ~prev) ++gPresses;
        prev = now;
        gSeen = now;
        usleep(600);
    }
}
static std::vector<std::string> drain(s4input::Client& c) {
    ms(40);
    std::vector<std::string> v;
    for (std::string l; c.receive(l);)
        if (l.rfind("front", 0) != 0 && l != "ok hello 1") v.push_back(l);
    return v;
}
static bool has(const std::vector<std::string>& v, const std::string& start) {
    for (auto& l : v)
        if (l.rfind(start, 0) == 0) return true;
    return false;
}
static pid_t startDaemon(const char* path) {
    const pid_t p = fork();
    if (p == 0) {
        prctl(PR_SET_PDEATHSIG, SIGKILL);
        execl(path, "s4-input", "daemon", nullptr);
        _exit(127);
    }
    ms(150);
    return p;
}

int main(int, char** argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);
    pid_t d = startDaemon(argv[1]);
    std::thread t(reader);
    ms(100);
    const uint64_t play = C("PLAY"), mod = C("MOD"), copy = C("COPY"), hex = C("HEXAGON");
    auto tap = [&](uint64_t m) { gPanel = m; ms(40); const uint64_t s = gSeen; gPanel = 0; ms(40); return s; };

    check("no claims: the press reaches the app", tap(play) == play);
    {
        s4input::Client a("Link Clock"), b("Other");
        a.connect(), b.connect();
        a.send("claim 1 PLAY front=S4");
        check("claim granted", has(drain(a), "ok 1"));
        check("claimed press is hidden from the app", tap(play) == 0);
        auto v = drain(a);
        check("the claimer gets down and up", has(v, "down PLAY claim=1 from=panel") && has(v, "up PLAY claim=1"));
        gPanel = play, ms(30);
        check("Hotkeys still sees it", gMirror == play);
        gPanel = 0, ms(40);
        drain(a);
        gPanel = mod, ms(30), gPanel = mod | play, ms(30);
        check("MOD+PLAY isn't 'PLAY alone': reaches the app", gSeen == (mod | play));
        gPanel = 0, ms(40);
        check("... and the claimer isn't told", drain(a).empty());
        b.send("claim 1 PLAY");
        check("a second claim is refused, naming the holder", has(drain(b), "busy 1 PLAY Link Clock"));
        b.send("claim 1 PLAY with=MOD");
        check("PLAY with MOD can be someone else's", has(drain(b), "ok 1"));
        b.send("claim 2 PLAY front=launcher");
        check("so can PLAY in another app", has(drain(b), "ok 2"));
        b.send("claim 3 NOPE");
        check("unknown button refused", has(drain(b), "error 3"));

        gCapture = play;
        gPanel = play, ms(30);
        gCapture = 0, ms(30);  // the prompt closes with the button still held
        check("a prompt's press stays hidden until it is released", gSeen == 0);
        gPanel = 0, ms(40);
        check("... and isn't given to the claimer", drain(a).empty());
        check("the claim survives the prompt", tap(play) == 0);
        drain(a);

        gPanel = play, ms(30);
        a.send("release 1"), ms(30);
        check("release while held: no press appears in the app", gSeen == 0);
        gPanel = 0, ms(40);
        check("next press reaches the app", tap(play) == play);
        gPanel = play, ms(30);
        a.send("claim 1 PLAY front=S4"), ms(30);
        check("claim while held: the app keeps it until it is up", gSeen == play);
        gPanel = 0, ms(40);
        drain(a);

        const uint64_t before = gPresses;
        for (int i = 0; i < 5; ++i) gPanel = play, ms(2), gPanel = 0, ms(2);
        gPanel = play, ms(30), gPanel = 0, ms(40);
        v = drain(a);
        check("contact bounce is one press", gPresses == before && v.size() == 2);

        b.send("hold PLAY"), ms(40);
        check("a press sent by another app goes to the claimer", gSeen == 0 && has(drain(a), "down PLAY claim=1 from=Other"));
        b.send("hold -"), ms(40);
        drain(a);
        a.send("hold PLAY"), ms(40);
        check("an app's own press doesn't come back to it", gSeen == play && !has(drain(a), "down"));
        a.send("hold -"), ms(40);
        a.send("hold PLAY below"), ms(40);
        check("'below' goes past the claims to the app", gSeen == play && gMirror == 0);
        a.send("hold - below"), ms(40);
        b.send("hold COPY"), a.send("hold HEXAGON"), gPanel = mod, ms(40);
        check("sources and the panel add up", gSeen == (copy | hex | mod));
        a.send("hold -"), ms(40);
        check("one letting go leaves the others", gSeen == (copy | mod));
        gPanel = 0;
        b.close(), ms(60);
        check("a client that goes away lets go of its buttons", gSeen == 0);
        drain(a);
        gPanel = play, ms(30);
        a.close(), ms(40);
        check("claimer dies while held: still hidden", gSeen == 0);
        gPanel = 0, ms(40);
        check("... then the button is the app's again", tap(play) == play);
    }
    {
        s4input::Client w("w");
        w.connect(), w.send("watch"), drain(w);
        tap(copy);
        check("watch reports where a press went", has(drain(w), "down COPY to=front from=panel"));
        s4input::Client a("A");
        a.connect(), a.send("claim 1 PLAY any"), a.send("hold COPY"), ms(40);
        check("before the service dies", gSeen == copy && tap(play) == copy);
        kill(d, SIGSTOP), ms(int(kStaleMs) + 100);
        check("service hangs: held buttons let go, claims off", gSeen == 0 && tap(play) == play);
        kill(d, SIGCONT), ms(300);
        check("service continues: claims work again", tap(play) == copy);
        kill(d, SIGKILL), waitpid(d, nullptr, 0), ms(int(kStaleMs) + 100);
        check("service killed: the panel works", gSeen == 0 && tap(play) == play);
        d = startDaemon(argv[1]);
        std::string l;
        while (a.receive(l)) {}
        bool fresh = false;
        ms(1100);
        check("the client notices and can connect again", a.fd() < 0 && a.connect(&fresh) && fresh);
        a.send("claim 1 PLAY"), drain(a);
        check("claims work with the new service", tap(play) == 0);
        a.close(), ms(40);
    }
    gRun = false, t.join();
    kill(d, SIGTERM);
    waitpid(d, nullptr, 0);
    std::printf(gFail ? "%d FAILED\n" : "all passed\n", gFail);
    return gFail != 0;
}
