// Tests the input service with a made-up panel, off the S-4 (uses /dev/shm/s4-input and @s4-input: run it in a container):
// (named S4, like the S-4 app, because claims can name the program in front)
//   toolchain/dbuild sh -c 'g++ -std=c++20 -Ilib -o build/S4 tools/test-input.cpp -lpthread && build/S4 build/launcher/s4-input'
#include <fcntl.h>
#include <signal.h>
#include <sys/file.h>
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
static std::atomic<int> gKnob[kTurns], gKnobSeen[kTurns], gKnobMirror[kTurns], gTaken[kTurns];  // positions; line changes in all
static std::atomic<int> gJumps{0}, gFast{-1};
static std::atomic<bool> gPause{false};  // the program in front hangs or is gone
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
        if (gPause) {
            ms(5);
            continue;
        }
        uint8_t rx[6], cap[8]{};
        std::memset(rx, 0xFF, 6);
        press(rx, gPanel);
        for (int k = 0; k < kTurns; ++k) s4enc::setPosition(rx, k, (gKnob[k] + s4enc::kRest) & 3);
        const uint64_t k = gCapture;
        for (int c = 0; c < kControls; ++c)
            if (k >> c & 1) cap[kPos[c].byte] |= uint8_t(1u << kPos[c].bit);
        r.merge(rx);
        gMirror = decode(rx);
        static int mir[kTurns], app[kTurns];
        static bool init = false;
        auto follow = [&](int* was, std::atomic<int>* sum, bool count) {
            for (int k = 0; k < kTurns; ++k) {
                const int p = s4enc::position(rx, k), d = init ? s4enc::moved(was[k], p) : 0;
                if (count && d == 2) ++gJumps;
                sum[k] += d;
                was[k] = p;
            }
        };
        follow(mir, gKnobMirror, false);
        r.filter(rx, cap);
        for (int i = 0; i < 6; ++i) rx[i] |= cap[i];
        follow(app, gKnobSeen, true);
        init = true;
        for (int k = 0; k < kTurns; ++k) {
            bool fast;
            const int q = r.take(k, &fast);
            gTaken[k] += q;
            if (q) gFast = fast;
        }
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
        setenv("S4_INPUT_STATE_FILE", "/tmp/test-state", 1);  // instead of the S-4's screen and lights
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
    {   // turning
        const int P1 = 0, P2 = 1, SEL = s4enc::kSelect;
        auto turn = [](int k, int changes) {
            for (int i = 0; i < std::abs(changes); ++i) gKnob[k] += changes > 0 ? 1 : -1, ms(3);
            ms(40);
        };
        auto sum = [](const std::vector<std::string>& v, const std::string& start, const std::string& with) {
            double t = 0;
            for (auto& l : v)
                if (l.rfind(start, 0) == 0 && l.find(with) != std::string::npos) t += std::atof(l.c_str() + start.size());
            return t;
        };
        int s0 = 0;
        auto seen = [&](int k) { const int d = gKnobSeen[k] - s0; s0 = gKnobSeen[k]; return d; };
        s4input::Client a("A"), b("B"), w("w");
        a.connect(), b.connect(), w.connect(), w.send("watch"), drain(w);
        s0 = gKnobSeen[P1];
        turn(P1, 6);
        auto v = drain(w);
        check("a turn reaches the app and the watcher", seen(P1) == 6 && sum(v, "turn P1 ", "to=front from=panel") == 1.5);
        a.send("claim 1 TURN_P1"), drain(a);
        turn(P1, 7);
        check("claimed: the app sees nothing, the claimer all of it", seen(P1) == 0 && sum(drain(a), "turn P1 ", "claim=1 from=panel") == 1.75);
        check("Hotkeys' mirror still turns", gKnobMirror[P1] == gKnob[P1]);
        b.send("claim 1 TURN_P1+TURN_P2");
        check("a second claim is refused", has(drain(b), "busy 1 TURN_P1 A"));
        gPanel = mod, ms(30);
        turn(P1, 3);
        check("with MOD held it isn't this claim's", seen(P1) == 3 && sum(drain(a), "turn P1 ", "") == 0);
        gPanel = 0, ms(40);
        b.send("claim 1 TURN_P1 with=MOD"), drain(b);
        gPanel = mod, ms(30);
        turn(P1, -5);
        check("MOD and turning can be claimed", seen(P1) == 0 && sum(drain(b), "turn P1 ", "claim=1") == -1.25);
        gPanel = 0, ms(40);
        b.send("claim 2 PLAY with=TURN_P1"), b.send("hold TURN_P1");
        v = drain(b);
        check("turning can't be held or a modifier", has(v, "error 2") && has(v, "error hold"));
        turn(P1, 2);
        a.send("release 1"), drain(a);
        check("released: the lines stay where they were", seen(P1) == 0);
        turn(P1, 5);
        check("... and go on from there", seen(P1) == 5 && gJumps == 0);

        s0 = gKnobSeen[SEL];
        turn(SEL, 12);
        check("clicks of the select knob reach the app", seen(SEL) == 12);
        a.send("claim 2 TURN_SELECT"), drain(a), drain(w);
        turn(SEL, -8);
        v = drain(a);
        check("claimed clicks", seen(SEL) == 0 && sum(v, "turn SELECT ", "claim=2") == -2);
        gKnob[SEL]++, ms(10), gKnob[SEL]++, ms(10);
        a.send("release 2"), ms(40);
        gKnob[SEL]++, ms(10), gKnob[SEL]++, ms(40);
        check("released in the middle of a click: the app gets none of it", seen(SEL) == 0);
        turn(SEL, 4);
        check("... and the next one whole", seen(SEL) == 4 && gJumps == 0);
        const uint64_t select = C("SELECT");
        a.send("claim 2 TURN_SELECT"), drain(a), drain(w);
        gCapture = select, ms(30);
        const int m0 = gKnobMirror[SEL];
        turn(SEL, 4);
        check("a prompt's clicks aren't the claimer's", drain(a).empty() && sum(drain(w), "turn SELECT ", "to=prompt") == 1);
        gKnob[SEL] += 0;
        b.send("turn SELECT -3"), ms(300);
        check("clicks sent to a prompt turn the mirror", gKnobMirror[SEL] - m0 == 4 - 12 && gTaken[SEL] == 0);
        check("... and nothing else", drain(a).empty() && sum(drain(w), "turn SELECT ", "to=prompt from=B") == -3);
        b.send("turn SELECT 5"), ms(70);
        gCapture = 0, ms(300);
        check("prompt closed: the rest is dropped", seen(SEL) == 0 && gTaken[SEL] == 0);
        drain(a), drain(w), drain(b);

        b.send("turn SELECT 2");
        check("a sent turn goes to the claimer", sum(drain(a), "turn SELECT ", "claim=2 from=B") == 2 && gTaken[SEL] == 0);
        a.send("turn SELECT 3"), drain(a);
        check("an app's own turn goes to the app in front", gTaken[SEL] == 12);
        b.send("turn SELECT -1 below"), drain(b);
        check("so does 'below'", gTaken[SEL] == 8 && drain(a).empty());
        b.send("turn P2 +2.5"), b.send("turn TURN_P2 -2.5"), b.send("turn P2 1"), drain(b);
        check("turns add up, also back to nothing", gTaken[P2] == 4);
        check("one at a time unless asked", gFast == 0);
        b.send("turn P2 1 below fast"), drain(b);
        check("fast", gFast == 1 && gTaken[P2] == 8);
        b.send("turn P2 -1 below"), drain(b);
        check("fast is per turn", gFast == 0 && gTaken[P2] == 4);
        for (const char* bad : {"turn P9 1", "turn P1 0", "turn P1 501", "turn P1 0.1", "turn SELECT 0.5", "turn P1 x", "turn P1 1 often", "turn"}) {
            b.send(bad);
            check(bad, has(drain(b), "error turn"));
        }
        {
            s4input::Client c("quick");
            c.connect(), c.send("turn P2 10"), c.close(), ms(60);
            check("a client that leaves at once: its turn still counts", gTaken[P2] == 44);
        }
        ms(600);
        check("... once", gTaken[P2] == 44);
        a.close(), ms(40);
        turn(SEL, 4);
        check("claimer gone: the app gets the knob back", seen(SEL) == 4 && gJumps == 0);
    }
    {   // "follow"
        auto state = [](const char* s) {
            FILE* f = std::fopen("/tmp/test-state.new", "w");
            std::fputs(s, f), std::fclose(f), std::rename("/tmp/test-state.new", "/tmp/test-state");
            ms(100);
        };
        auto count = [](const std::vector<std::string>& v, const std::string& start) {
            int n = 0;
            for (auto& l : v) n += l.rfind(start, 0) == 0;
            return n;
        };
        state("120.0 no FILTER 2");
        s4input::Client f("F"), a("My App"), g("G");
        f.connect(), a.connect(), a.send("claim 1 PLAY+TURN_P1 with=MOD front=S4"), drain(a);
        f.send("follow"), ms(100);
        auto v = drain(f);
        check("follow: everything at once", has(v, "ok follow") && has(v, "state tempo 120.0") && has(v, "state playing no") && has(v, "state page FILTER") &&
                                                has(v, "state track 2") && has(v, "state clock -") && has(v, "state transport -") && has(v, "claimed PLAY+TURN_P1 with=MOD front=S4 by My App"));
        ms(400);
        check("nothing while nothing changes", drain(f).empty());
        state("121.5 yes FILTER 2");
        v = drain(f);
        check("only what changed", v.size() == 2 && has(v, "state tempo 121.5") && has(v, "state playing yes"));
        g.connect(), g.send("follow"), ms(60);
        check("a second one gets everything, the first nothing", count(drain(g), "state ") == 6 && drain(f).empty());
        a.send("claim 2 TURN_SELECT any"), ms(40);
        check("a new claim", has(drain(f), "claimed TURN_SELECT any by My App"));
        a.close(), ms(60);
        v = drain(f);
        check("an app that leaves: its claims are released", v.size() == 2 && count(v, "released ") == 2);
        if (FILE* o = std::fopen("/tmp/s4midi-clock-owner", "w")) std::fprintf(o, "%d\n", int(getpid())), std::fclose(o);
        ms(350);
        check("who has the clock", has(drain(f), "state clock S4"));
        if (FILE* o = std::fopen("/tmp/s4midi-clock-owner", "w")) std::fprintf(o, "999999\n"), std::fclose(o);
        ms(350);
        check("an owner that is gone doesn't count", has(drain(f), "state clock -"));
        std::remove("/tmp/s4midi-clock-owner");
        tap(play);
        check("followers get no presses", count(drain(f), "down ") == 0);
        drain(g);
        gPause = true, ms(1400);
        v = drain(f);
        check("nobody in front: unknown", has(v, "state tempo -") && has(v, "state playing -") && has(v, "state page -"));
        gPause = false, ms(400);
        check("back: known again", has(drain(f), "state tempo 121.5"));
        f.close(), g.close(), ms(40);
    }
    {   // the transport role: clock and Play, both or neither
        const char* const file = "/tmp/s4midi-clock-owner";
        const char* const bridge = "/tmp/s4-link.clock-owner";
        auto owner = [&] {
            int pid = 0;
            if (FILE* f = std::fopen(file, "r")) (void)!std::fscanf(f, "%d", &pid), std::fclose(f);
            return pid;
        };
        auto lockFree = [&] {
            const int fd = ::open("/tmp/s4midi-clock-owner.lock", O_RDWR | O_CREAT, 0600);
            const bool free = flock(fd, LOCK_EX | LOCK_NB) == 0;
            ::close(fd);
            return free;
        };
        const int me = int(getpid());
        s4input::Client a("A"), b("B"), c("C"), w("W");
        for (auto* x : {&a, &b, &c, &w}) x->connect();
        ms(40), drain(a), drain(b), drain(c), drain(w);
        w.send("follow"), ms(60), drain(w);
        b.send("claim 1 PLAY front=S4"), drain(b);
        a.send("transport");
        check("refused while another app has Play", has(drain(a), "busy transport B") && owner() == 0 && lockFree());
        ms(600);
        check("... said once", drain(a).empty());
        b.send("release 1"), ms(300);
        check("granted when Play is free", has(drain(a), "ok transport") && owner() == me && !lockFree());
        auto v = drain(w);
        check("followers see it", has(v, "state transport A") && has(v, "state clock S4"));
        a.send("transport");
        check("asking again", has(drain(a), "ok transport"));
        b.send("claim 1 PLAY front=S4"), b.send("claim 2 PLAY any"), b.send("claim 3 PLAY");
        v = drain(b);
        check("Play goes with it", has(v, "busy 1 PLAY A") && has(v, "busy 2 PLAY A") && has(v, "busy 3 PLAY A"));
        b.send("claim 1 PLAY with=MOD front=S4"), b.send("claim 2 PLAY front=launcher");
        v = drain(b);
        check("... but not MOD + PLAY, nor other programs", has(v, "ok 1") && has(v, "ok 2"));
        b.send("release 1"), b.send("release 2"), drain(b);
        check("the role alone leaves Play to the S-4 app", tap(play) == play);
        a.send("claim 1 PLAY front=S4"), drain(a);
        check("its holder can claim Play", tap(play) == 0 && has(drain(a), "down PLAY claim=1"));
        b.send("hold PLAY"), ms(60), b.send("hold -"), ms(40);
        check("Play sent by another app goes to the holder", has(drain(a), "down PLAY claim=1 from=B"));
        drain(b);
        c.send("transport"), ms(20), b.send("transport");
        check("others wait", has(drain(c), "busy transport A") && has(drain(b), "busy transport A"));
        w.send("status");
        check("status", has(drain(w), "transport by A"));
        a.send("release transport");
        check("given up, but it still claims Play", has(drain(a), "ok release transport") && drain(c).empty() && owner() == 0 && lockFree());
        a.send("release 1"), ms(300);
        check("the first in the queue gets it", has(drain(c), "ok transport") && owner() == me);
        check("the next is told who has it now", has(drain(b), "busy transport C"));
        c.close(), ms(300);
        check("holder gone: the next gets it", has(drain(b), "ok transport") && owner() == me && !lockFree());
        auto bridgeSyncs = [&] {
            timespec t;
            clock_gettime(CLOCK_MONOTONIC, &t);
            if (FILE* f = std::fopen(bridge, "w")) std::fprintf(f, "%d %lld\n", me, (long long)t.tv_sec * 1000000 + t.tv_nsec / 1000), std::fclose(f);
        };
        bridgeSyncs(), ms(350);
        check("LINK AUDIO BRIDGE comes first", has(drain(b), "lost transport S4") && owner() == 0 && lockFree());
        ms(3400);
        check("... and it comes back after", has(drain(b), "ok transport") && owner() == me);
        std::remove(bridge);
        b.send("release transport"), drain(b);
        // Apps that claim the clock without the service, as before the role existed
        int lock = ::open("/tmp/s4midi-clock-owner.lock", O_RDWR | O_CREAT, 0600);
        auto direct = [&](int pid) {
            if (FILE* f = std::fopen(file, "w")) std::fprintf(f, "%d\n", pid), std::fclose(f);
        };
        flock(lock, LOCK_EX), direct(d);
        a.send("transport");
        check("refused while a program has the clock by itself", has(drain(a), "busy transport s4-input") && owner() == d);
        direct(me), ms(300);
        check("its own claim counts as its own", has(drain(a), "ok transport") && owner() == me);
        std::remove(file), flock(lock, LOCK_UN), ms(300);
        check("... and the service takes it over", owner() == me && !lockFree());
        kill(d, SIGTERM), waitpid(d, nullptr, 0);
        check("service gone: the clock stays, and can be claimed", owner() == me && flock(lock, LOCK_EX | LOCK_NB) == 0);
        ::close(lock);
        d = startDaemon(argv[1]);
        std::string l;
        while (a.receive(l)) {}
        ms(1100);
        a.connect(), a.send("transport");
        check("a new service", has(drain(a), "ok transport") && owner() == me);
        a.close(), ms(300);
        check("all released", owner() == 0 && lockFree());
    }
    {
        s4input::Client w("w");
        w.connect(), w.send("watch"), drain(w);
        tap(copy);
        check("watch reports where a press went", has(drain(w), "down COPY to=front from=panel"));
        s4input::Client a("A");
        a.connect(), a.send("claim 1 PLAY any"), a.send("claim 2 TURN_P1 any"), a.send("turn P1 5"), a.send("hold COPY"), ms(40);
        const int t0 = gTaken[0];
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
        check("an old turn isn't made again", gTaken[0] == t0);
        a.close(), ms(40);
    }
    gRun = false, t.join();
    kill(d, SIGTERM);
    waitpid(d, nullptr, 0);
    std::printf(gFail ? "%d FAILED\n" : "all passed\n", gFail);
    return gFail != 0;
}
