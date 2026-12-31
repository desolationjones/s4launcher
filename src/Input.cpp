// s4-input: the front-panel input service and its command line.
//
//   s4-input daemon                             the service (the Launcher starts it); one at a time
//   s4-input status                             who is in front, claims and held buttons
//   s4-input press BUTTON[+BUTTON...] [MS] [below]   press buttons for MS (default 300)
//   s4-input watch                              print every press until Ctrl-C
//   s4-input turn KNOB AMOUNT [below] [fast]    turn SELECT or P1..P8: 1 = one click, or one step in the S-4 app
//   s4-input claim CONTROL[+...] [any|with=BUTTON[+...]] [front=NAME]   hold a claim and print what it gets (testing)
//
// Protocol (docs/app-format.md): text lines over the abstract SOCK_SEQPACKET socket @s4-input. Closing the connection
// drops everything the client claimed or held.
#include <poll.h>
#include <signal.h>
#include <sys/eventfd.h>

#include <cmath>
#include <map>
#include <memory>
#include <sstream>
#include <thread>
#include <vector>

#include "Feel.h"
#include "Input.h"
#include "InputClient.h"

using namespace s4in;

namespace {

volatile sig_atomic_t gQuit = 0;
void onSignal(int) { gQuit = 1; }

bool parseControls(const std::string& s, uint64_t& m, std::string& bad) {
    m = 0;
    std::stringstream ss(s);
    for (std::string n; std::getline(ss, n, '+');) {
        int c = 0;
        while (c < kControls && n != kNames[c]) ++c;
        if (c == kControls && n.rfind("TURN_", 0) == 0)
            for (int k = 0; k < kTurns; ++k)
                if (n.substr(5) == kTurnNames[k]) c = kTurn0 + k;
        if (c == kControls) {
            bad = n;
            return false;
        }
        m |= 1ull << c;
    }
    return true;
}
std::string controlNames(uint64_t m) {
    std::string s;
    for (int c = 0; c < kControls; ++c)
        if (m >> c & 1) s += (s.empty() ? "" : "+") + std::string(kNames[c]);
    for (int k = 0; k < kTurns; ++k)
        if (m >> (kTurn0 + k) & 1) s += (s.empty() ? "TURN_" : "+TURN_") + std::string(kTurnNames[k]);
    return s.empty() ? "-" : s;
}
constexpr uint64_t kPresses = (1ull << kControls) - 1;

struct ClientClaim {
    int number;
    Claim c;
};
struct Conn {
    int fd;
    uint32_t id = 0, pid = 0;
    std::string name;
    bool watch = false;
    std::vector<ClientClaim> claims;
    Source top{}, below{};
    bool dead = false;
};

class Daemon {
public:
    int run() {
        const int ls = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
        sockaddr_un a{};
        a.sun_family = AF_UNIX;
        static const char n[] = "\0s4-input";
        std::memcpy(a.sun_path, n, sizeof n - 1);
        if (bind(ls, reinterpret_cast<sockaddr*>(&a), socklen_t(offsetof(sockaddr_un, sun_path) + sizeof n - 1)) != 0) {
            std::fprintf(stderr, "s4-input: already running\n");
            return 0;
        }
        listen(ls, 16);
        h_ = s4in::open(true);
        if (!h_) {
            std::fprintf(stderr, "s4-input: cannot open %s\n", kPath);
            return 1;
        }
        nextId_ = uint32_t(nowMs()) | 1;  // not the ids of an earlier run: a reader may still hold buttons for those
        st(h_->daemonPid, uint32_t(getpid()));
        publish();
        const int ev = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
        std::thread([this, ev] {  // presses: from the futex to something poll() can wait for
            uint32_t seen = ld(h_->evSeq);
            for (;;) {
                timespec t{1, 0};
                futex(&h_->evSeq, FUTEX_WAIT, seen, &t);
                const uint32_t now = ld(h_->evSeq);
                if (now == seen) continue;
                seen = now;
                const uint64_t one = 1;
                (void)!write(ev, &one, 8);
            }
        }).detach();
        seen_ = ld(h_->evSeq);
        while (!gQuit) {
            st(h_->daemonMs, nowMs());
            std::vector<pollfd> p{{ls, POLLIN, 0}, {ev, POLLIN, 0}};
            for (auto& c : conns_) p.push_back({c->fd, POLLIN, 0});
            poll(p.data(), p.size(), 250);
            st(h_->daemonMs, nowMs());
            if (p[1].revents) {
                uint64_t v;
                (void)!read(ev, &v, 8);
            }
            events();  // before new requests: a press belongs to the claims there were
            front();
            for (size_t i = 2; i < p.size(); ++i)
                if (p[i].revents) serve(*conns_[i - 2]);
            if (p[0].revents) {
                const int fd = accept4(ls, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK);
                if (fd >= 0) {
                    auto c = std::make_unique<Conn>();
                    c->fd = fd;
                    c->id = nextId();
                    ucred u{};
                    socklen_t l = sizeof u;
                    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &u, &l) == 0) c->pid = uint32_t(u.pid);
                    c->name = "pid " + std::to_string(c->pid);
                    conns_.push_back(std::move(c));
                }
            }
            bool gone = false;
            for (size_t i = 0; i < conns_.size();) {
                if (!conns_[i]->dead) {
                    ++i;
                    continue;
                }
                for (Source s : {conns_[i]->top, conns_[i]->below}) {
                    s.held = 0;
                    if (s.turned) retired_.push_back({s, nowMs() + 200});
                }
                ::close(conns_[i]->fd);
                conns_.erase(conns_.begin() + long(i));
                gone = true;
            }
            if (std::erase_if(retired_, [](const Retired& r) { return nowMs() >= r.until; })) gone = true;
            if (gone) publish();
        }
        conns_.clear();
        publish();
        st(h_->daemonMs, uint64_t(0));
        return 0;
    }

private:
    void say(Conn& c, const std::string& s) {
        // a client that doesn't read is dropped, or its claims would swallow presses
        if (send(c.fd, s.data(), s.size(), MSG_DONTWAIT | MSG_NOSIGNAL) < 0) c.dead = true;
    }
    struct Retired {  // turns of a client that has gone, until the program in front has surely read them
        Source s;
        uint64_t until;
    };
    void publish() {
        Table t{};
        size_t n = 0, m = 0;
        for (auto& c : conns_) {
            if (c->dead) continue;
            for (auto& k : c->claims) t.claims[n++] = k.c;
            for (const Source* s : {&c->top, &c->below})
                if ((s->held || s->turned) && m < kMaxSources) t.sources[m++] = *s;
        }
        for (const Retired& r : retired_)
            if (m < kMaxSources) t.sources[m++] = r.s;
        const uint32_t s = ld(h_->tableSeq) | 1u;
        st(h_->tableSeq, s);
        std::atomic_thread_fence(std::memory_order_seq_cst);
        std::memcpy(&h_->table, &t, sizeof t);
        st(h_->tableSeq, s + 1);
    }
    std::string sourceName(uint32_t id) const {
        if (!id) return "panel";
        for (auto& c : conns_)
            if (c->top.id == id) return c->name;
        return "app";
    }
    void events() {
        const uint32_t now = ld(h_->evSeq);
        if (now - seen_ > kEvents) seen_ = now - kEvents;
        for (; seen_ != now; ++seen_) {
            const Event e = h_->ev[seen_ % kEvents];
            const bool turn = e.control >= kTurn0 && e.control < kTurn0 + kTurns;
            if (e.control >= kControls && !turn) continue;
            char amount[24] = "";
            if (turn) std::snprintf(amount, sizeof amount, " %+g", e.turned / 4.0);
            const std::string what = turn ? std::string("turn ") + kTurnNames[e.control - kTurn0] + amount
                                          : std::string(e.down ? "down " : "up ") + kNames[e.control];
            const std::string rest = " from=" + sourceName(e.source) + " ms=" + std::to_string(e.ms);
            std::string to = e.claim == kPrompt ? "prompt" : "front";
            for (auto& c : conns_)
                for (auto& k : c->claims)
                    if (e.claim == k.c.id) {
                        to = c->name;
                        say(*c, what + " claim=" + std::to_string(k.number) + rest);
                    }
            if (e.claim && e.claim != kPrompt && to == "front") to = "dropped";  // its claim is gone
            for (auto& c : conns_)
                if (c->watch) say(*c, what + " to=" + to + rest);
        }
    }
    std::string frontName() const {
        return nowMs() - ld(h_->readerMs) < 1000 && h_->front[0] ? std::string(h_->front, strnlen(h_->front, 16)) : "none";
    }
    void front() {
        const std::string f = frontName();
        if (f == front_) return;
        front_ = f;
        for (auto& c : conns_) say(*c, "front " + f);
    }
    std::string claim(Conn& c, int number, std::stringstream& in) {
        const std::string n = std::to_string(number);
        std::string names, w, bad;
        in >> names;
        Claim k{};
        if (!parseControls(names, k.controls, bad) || !k.controls) return "error " + n + " unknown control " + bad;
        while (in >> w) {
            if (w == "any") k.any = 1;
            else if (w.rfind("with=", 0) == 0) {
                if (!parseControls(w.substr(5), k.with, bad) || (k.with & ~kPresses)) return "error " + n + " unknown control " + bad;
            } else if (w.rfind("front=", 0) == 0) std::snprintf(k.front, sizeof k.front, "%s", w.c_str() + 6);
            else return "error " + n + " unknown option " + w;
        }
        size_t total = 0;
        for (auto& o : conns_)
            for (auto& x : o->claims) {
                if (o.get() == &c && x.number == number) continue;  // replaced below
                ++total;
                const bool sameFront = !k.front[0] || !x.c.front[0] || std::strcmp(k.front, x.c.front) == 0;
                const uint64_t both = k.controls & x.c.controls;
                if (both && sameFront && (k.any || x.c.any || k.with == x.c.with))
                    return "busy " + n + " " + controlNames(both) + " " + o->name;
            }
        if (total >= kMaxClaims) return "error " + n + " too many claims";
        std::erase_if(c.claims, [&](const ClientClaim& x) { return x.number == number; });
        k.id = nextId();
        k.client = c.id;
        c.claims.push_back({number, k});
        publish();
        return "ok " + n;
    }
    void serve(Conn& c) {
        for (;;) {
            char b[512];
            const ssize_t n = recv(c.fd, b, sizeof b, MSG_DONTWAIT);
            if (n < 0 && (errno == EAGAIN || errno == EINTR)) return;
            if (n <= 0) {
                c.dead = true;
                return;
            }
            std::stringstream in(std::string(b, size_t(n)));
            std::string cmd, w, bad;
            in >> cmd;
            if (cmd == "hello") {
                std::getline(in >> std::ws, c.name);
                say(c, "ok hello 1");
                say(c, "front " + frontName());
            } else if (cmd == "watch") {
                c.watch = true;
                say(c, "ok watch");
            } else if (cmd == "claim" || cmd == "release") {
                int number = 0;
                if (!(in >> number)) {
                    say(c, "error 0 no number");
                } else if (cmd == "claim") {
                    say(c, claim(c, number, in));
                } else {
                    std::erase_if(c.claims, [&](const ClientClaim& x) { return x.number == number; });
                    publish();
                    say(c, "ok " + std::to_string(number));
                }
            } else if (cmd == "hold") {  // hold CONTROLS|- [below]: the buttons this client holds from now on
                std::string opt;
                in >> w >> opt;
                uint64_t m = 0;
                if (w != "-" && (!parseControls(w, m, bad) || (m & ~kPresses))) {
                    say(c, "error hold unknown control " + bad);
                    continue;
                }
                Source& s = opt == "below" ? c.below : c.top;
                if (!s.id) s.id = nextId();
                s.client = c.id;
                s.below = opt == "below";
                s.held = m;
                publish();
                say(c, "ok hold");
            } else if (cmd == "turn") {  // turn KNOB AMOUNT [below] [fast]
                std::string opt;
                double amount = 0;
                bool below = false, fast = false;
                in >> w >> amount;
                bool known = true;
                while (in >> opt) {
                    if (opt == "below") below = true;
                    else if (opt == "fast") fast = true;
                    else known = false;
                }
                int k = 0;
                while (k < kTurns && w != kTurnNames[k] && w != std::string("TURN_") + kTurnNames[k]) ++k;
                const double q = amount * 4;
                if (k == kTurns) {
                    say(c, "error turn unknown knob " + w);
                } else if (!known) {
                    say(c, "error turn unknown option");
                } else if (!(std::fabs(amount) <= 500) || q != std::floor(q) || q == 0 || (k == s4enc::kSelect && amount != std::floor(amount))) {
                    say(c, "error turn amount: up to 500, in steps of 0.25 (SELECT: whole clicks)");
                } else {
                    Source& s = below ? c.below : c.top;
                    if (!s.id) s.id = nextId();
                    s.client = c.id;
                    s.below = below;
                    s.turned = kTurned | (s.turned & ~(1u << k)) | uint32_t(fast) << k;
                    s.turns[k] = int32_t(uint32_t(s.turns[k]) + uint32_t(int32_t(q)));
                    publish();
                    say(c, "ok turn");
                }
            } else if (cmd == "status") {
                say(c, "front " + frontName());
                for (auto& o : conns_) {
                    for (auto& k : o->claims)
                        say(c, "claim " + controlNames(k.c.controls) + (k.c.any ? " any" : k.c.with ? " with=" + controlNames(k.c.with) : " alone") +
                                   (k.c.front[0] ? " front=" + std::string(k.c.front) : "") + " by " + o->name);
                    if (o->top.held | o->below.held) say(c, "held " + controlNames(o->top.held | o->below.held) + " by " + o->name);
                }
                say(c, "end");
            } else {
                say(c, "error unknown command");
            }
        }
    }
    uint32_t nextId() {
        do ++nextId_;
        while (!nextId_ || nextId_ == kPrompt);
        return nextId_;
    }
    Header* h_ = nullptr;
    std::vector<std::unique_ptr<Conn>> conns_;
    std::vector<Retired> retired_;
    uint32_t nextId_ = 1, seen_ = 0;
    std::string front_ = "none";
};

// Prints lines until `until` returns true or time runs out.
template <class F> bool lines(s4input::Client& c, int ms, F until) {
    const uint64_t end = nowMs() + uint64_t(ms);
    while (!gQuit && c.fd() >= 0 && (ms < 0 || nowMs() < end)) {
        pollfd p{c.fd(), POLLIN, 0};
        poll(&p, 1, 100);
        for (std::string l; c.receive(l);)
            if (until(l)) return true;
    }
    return false;
}

}  // namespace

int main(int argc, char** argv) {
    signal(SIGTERM, onSignal);
    signal(SIGINT, onSignal);
    signal(SIGPIPE, SIG_IGN);
    setvbuf(stdout, nullptr, _IOLBF, 0);
    const std::string cmd = argc > 1 ? argv[1] : "";
    if (cmd == "daemon") return Daemon().run();
    if (cmd == "feel") {  // the encoder curves of the S-4 app (Feel.h); it picks up a change within a second
        s4feel::Config c;
        s4feel::load(c);
        auto print = [](const char* name, const s4feel::Setting& s) {
            std::printf("%s = %s %g %g %g %g %g\n", name, s.on ? "on" : "off", s.shape.slow, s.shape.fast, s.shape.slowAt, s.shape.fastAt, s.shape.maxHeat);
        };
        if (argc == 2) {
            print("params", c.params);
            print("main", c.main);
            return 0;
        }
        const std::string group = argv[2], state = argc > 3 ? argv[3] : "";
        s4feel::Setting* s = group == "main" ? &c.main : group == "params" ? &c.params : nullptr;
        bool ok = s != nullptr;
        if (ok && argc == 4 && (state == "on" || state == "off")) {
            s->on = state == "on";
        } else if (ok && argc == 8) {
            float* const to[5] = {&s->shape.slow, &s->shape.fast, &s->shape.slowAt, &s->shape.fastAt, &s->shape.maxHeat};
            for (int i = 0; i < 5; ++i) *to[i] = float(std::atof(argv[3 + i]));
            s->on = true;
            ok = s4feel::valid(s->shape);
        } else {
            ok = false;
        }
        if (!ok) {
            std::fprintf(stderr, "usage: s4-input feel [params|main on | off | SLOW FAST SLOW_AT FAST_AT MAX_JUMP]\n"
                                 "  params: P1..P8   main: tempo and volume   off: the S-4's own feel\n");
            return 2;
        }
        if (s4feel::save(c)) return 0;
        std::fprintf(stderr, "cannot write %s (install Hotkeys and Encoders first)\n", s4feel::kConfPath);
        return 1;
    }
    if (cmd != "status" && cmd != "press" && cmd != "watch" && cmd != "claim" && cmd != "turn") {
        std::fprintf(stderr, "usage: s4-input status | press BUTTON[+BUTTON...] [MS] [below] | turn KNOB AMOUNT [below] [fast] | watch | claim CONTROL[+...] [any|with=...] [front=NAME] | feel ... | daemon\n"
                             "  KNOB: SELECT, P1..P8   CONTROL: a button, or TURN_SELECT, TURN_P1..TURN_P8\n");
        return 2;
    }
    s4input::Client c("s4-input " + cmd);
    if (!c.connect()) {
        std::fprintf(stderr, "s4-input: the input service isn't running\n");
        return 3;
    }
    auto show = [](const std::string& l) { std::printf("%s\n", l.c_str()); };
    if (cmd == "status") {
        c.send("status");
        bool started = false;
        return lines(c, 1000, [&](const std::string& l) {
            if (l == "end") return true;
            if (l.rfind("ok", 0) == 0) return false;
            if (l.rfind("front", 0) == 0 && started) return false;
            started = true;
            show(l);
            return false;
        }) ? 0 : 1;
    }
    if (cmd == "press" && argc > 2) {
        const bool below = std::strcmp(argv[argc - 1], "below") == 0;
        const int ms = argc > 3 && std::atoi(argv[3]) > 0 ? std::atoi(argv[3]) : 300;
        const std::string tail = below ? " below" : "";
        c.send("hold " + std::string(argv[2]) + tail);
        bool ok = false;
        lines(c, 1000, [&](const std::string& l) {
            ok = l == "ok hold";
            if (l.rfind("error", 0) == 0) std::fprintf(stderr, "%s\n", l.c_str());
            return ok || l.rfind("error", 0) == 0;
        });
        if (!ok) return 1;
        usleep(useconds_t(ms) * 1000);
        c.send("hold -" + tail);
        lines(c, 200, [](const std::string& l) { return l == "ok hold"; });
        usleep(30000);
        return 0;
    }
    if (cmd == "turn") {
        if (argc < 4) return 2;
        c.send("turn " + std::string(argv[2]) + " " + argv[3] + (argc > 4 ? std::string(" ") + argv[4] : "") + (argc > 5 ? std::string(" ") + argv[5] : ""));
        bool ok = false;
        lines(c, 1000, [&](const std::string& l) {
            ok = l == "ok turn";
            if (l.rfind("error", 0) == 0) std::fprintf(stderr, "%s\n", l.c_str());
            return ok || l.rfind("error", 0) == 0;
        });
        return ok ? 0 : 1;
    }
    std::string req = cmd == "watch" ? "watch" : "claim 1";
    for (int i = 2; i < argc; ++i) req += std::string(" ") + argv[i];
    c.send(req);
    lines(c, -1, [&](const std::string& l) {
        show(l);
        return l.rfind("busy", 0) == 0 || l.rfind("error", 0) == 0;
    });
    return 0;
}
