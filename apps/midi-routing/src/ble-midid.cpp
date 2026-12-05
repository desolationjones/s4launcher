// ble-midid: BLE MIDI for the S-4, as a central (connects to BLE MIDI devices such as the OP-1 Field).
//
// Uses the kernel Bluetooth stack directly (no BlueZ daemon, no D-Bus):
//  - the management socket (HCI_CHANNEL_CONTROL) to power the controller on in LE mode, scan, and confirm
//    "Just Works" pairing;
//  - an L2CAP LE socket on the ATT channel as a GATT client: find the MIDI service, enable notifications on the MIDI
//    I/O characteristic, read it once (BLE MIDI spec), and raise security if the device asks for encryption.
// Incoming BLE MIDI packets become plain MIDI messages, which go to:
//  - an ALSA sequencer port "BLE MIDI" (any program can subscribe, e.g. aseqdump);
//  - the S-4 app, through the unix datagram socket "@s4-midi-inject" of libs4midi.so (if it is loaded there).
// Config: $APP_DATA/ble.conf (enabled=1, target=auto|NAME-SUBSTRING|AA:BB:CC:DD:EE:FF). SIGHUP reloads it,
// SIGUSR1 disconnects and scans again. Status: /tmp/ble-midi.status; BLE MIDI devices seen: /tmp/ble-midi.devices
// ("ADDRESS|NAME" per line). Log: /tmp/ble-midi.log.
#include <alsa/asoundlib.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <map>
#include <string>
#include <vector>

namespace {

// ---- Bluetooth definitions (from the kernel's uapi; BlueZ headers are not needed) ---------------------------
constexpr int kAfBluetooth = 31, kBtprotoL2cap = 0, kBtprotoHci = 1, kSolBluetooth = 274, kBtSecurity = 4;
constexpr uint16_t kHciDevNone = 0xffff, kHciChannelControl = 3;
struct BdAddr {
    uint8_t b[6];
};
struct SockaddrHci {
    sa_family_t family;
    uint16_t dev, channel;
};
struct SockaddrL2 {
    sa_family_t family;
    uint16_t psm;
    BdAddr bdaddr;
    uint16_t cid;
    uint8_t bdaddrType;
};
struct BtSecurity {
    uint8_t level, keySize;
};
constexpr uint8_t kBdaddrLePublic = 1, kBdaddrLeRandom = 2;
constexpr uint8_t kSecurityMedium = 2;

// management opcodes and events
enum : uint16_t {
    kOpReadInfo = 0x0004, kOpSetPowered = 0x0005, kOpSetBondable = 0x0009, kOpSetLe = 0x000D, kOpSetLocalName = 0x000F,
    kOpUserConfirmReply = 0x001C, kOpSetIoCap = 0x0018, kOpStartDiscovery = 0x0023, kOpStopDiscovery = 0x0024,
};
enum : uint16_t {
    kEvCmdComplete = 0x0001, kEvCmdStatus = 0x0002, kEvDeviceConnected = 0x000B, kEvDeviceDisconnected = 0x000C,
    kEvUserConfirmRequest = 0x000F, kEvDeviceFound = 0x0012, kEvDiscovering = 0x0013,
};

// BLE MIDI service and characteristic UUIDs, little-endian as on the air
constexpr uint8_t kMidiService[16] = {0x00, 0xC7, 0xC4, 0x4E, 0xE3, 0x6C, 0x51, 0xA7, 0x33, 0x4B, 0xE8, 0xED, 0x5A, 0x0E, 0xB8, 0x03};
constexpr uint8_t kMidiChar[16] = {0xF3, 0x6B, 0x10, 0x9D, 0x66, 0xF2, 0xA9, 0xA1, 0x12, 0x41, 0x68, 0x38, 0xDB, 0xE5, 0x72, 0x77};

volatile sig_atomic_t gQuit = 0, gReload = 0, gReconnect = 0;
void onSignal(int s) {
    if (s == SIGHUP) gReload = 1;
    else if (s == SIGUSR1) gReconnect = 1;
    else gQuit = 1;
}
FILE* gLog = stderr;

void logf(const char* fmt, ...) {
    char ts[16];
    const time_t t = time(nullptr);
    strftime(ts, sizeof ts, "%H:%M:%S", localtime(&t));
    fprintf(gLog, "%s ", ts);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(gLog, fmt, ap);
    va_end(ap);
    fputc('\n', gLog);
    fflush(gLog);
}

uint64_t nowMs() {
    using namespace std::chrono;
    return uint64_t(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

std::string addrStr(const BdAddr& a) {  // stored little-endian
    char s[18];
    snprintf(s, sizeof s, "%02X:%02X:%02X:%02X:%02X:%02X", a.b[5], a.b[4], a.b[3], a.b[2], a.b[1], a.b[0]);
    return s;
}

// ---- management socket ----------------------------------------------------------------------------------------
class Mgmt {
public:
    bool open() {
        fd_ = socket(kAfBluetooth, SOCK_RAW | SOCK_CLOEXEC | SOCK_NONBLOCK, kBtprotoHci);
        if (fd_ < 0) return false;
        SockaddrHci a{};
        a.family = kAfBluetooth;
        a.dev = kHciDevNone;
        a.channel = kHciChannelControl;
        return bind(fd_, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0;
    }
    int fd() const { return fd_; }
    void send(uint16_t op, const void* params = nullptr, uint16_t len = 0, uint16_t index = 0) {
        uint8_t buf[512];
        std::memcpy(buf, &op, 2);
        std::memcpy(buf + 2, &index, 2);
        std::memcpy(buf + 4, &len, 2);
        if (len) std::memcpy(buf + 6, params, len);
        if (write(fd_, buf, 6 + len) < 0) logf("mgmt write 0x%04x: %s", op, strerror(errno));
    }
    void sendByte(uint16_t op, uint8_t v) { send(op, &v, 1); }
    // reads one event; returns false if none
    bool read(uint16_t& ev, std::vector<uint8_t>& params) {
        uint8_t buf[1024];
        const ssize_t n = ::read(fd_, buf, sizeof buf);
        if (n < 6) return false;
        uint16_t len;
        std::memcpy(&ev, buf, 2);
        std::memcpy(&len, buf + 4, 2);
        params.assign(buf + 6, buf + 6 + std::min<size_t>(len, size_t(n - 6)));
        return true;
    }

private:
    int fd_ = -1;
};

// ---- MIDI: BLE packet decoding and message assembly ------------------------------------------------------------
// Assembles a raw MIDI byte stream into complete messages (running status, SysEx, real-time bytes).
class MidiAssembler {
public:
    template <class F> void feed(uint8_t b, F&& emit) {
        if (b >= 0xF8) {  // real-time: may appear anywhere, passes through on its own
            emit(std::vector<uint8_t>{b});
            return;
        }
        if (b & 0x80) {
            if (b == 0xF7) {  // end of SysEx
                if (inSysex_) {
                    msg_.push_back(b);
                    emit(msg_);
                }
                inSysex_ = false;
                msg_.clear();
                return;
            }
            inSysex_ = b == 0xF0;
            msg_.assign(1, b);
            if (b < 0xF0) running_ = b;
            else running_ = 0;  // system common cancels running status
            need_ = dataLen(b);
            if (!inSysex_ && need_ == 0) {
                emit(msg_);
                msg_.clear();
            }
            return;
        }
        if (inSysex_) {
            msg_.push_back(b);
            return;
        }
        if (msg_.empty()) {  // running status
            if (!running_) return;
            msg_.assign(1, running_);
            need_ = dataLen(running_);
        }
        msg_.push_back(b);
        if (int(msg_.size()) - 1 >= need_) {
            emit(msg_);
            msg_.clear();
        }
    }
    void reset() {
        msg_.clear();
        running_ = 0;
        inSysex_ = false;
    }

private:
    static int dataLen(uint8_t s) {
        switch (s & 0xF0) {
        case 0xC0: case 0xD0: return 1;
        case 0xF0:
            switch (s) {
            case 0xF1: case 0xF3: return 1;
            case 0xF2: return 2;
            default: return 0;
            }
        default: return 2;
        }
    }
    std::vector<uint8_t> msg_;
    uint8_t running_ = 0;
    int need_ = 0;
    bool inSysex_ = false;
};

// Strips the BLE MIDI framing (header and timestamp bytes) and feeds the MIDI bytes to `out`.
template <class F> void decodeBlePacket(const uint8_t* d, size_t n, bool& inSysex, F&& out) {
    if (n < 2 || !(d[0] & 0x80)) return;  // header byte has bit 7 set
    size_t i = 1;
    bool expectTs = !inSysex || (d[1] & 0x80);  // a SysEx continuation packet starts with data bytes
    while (i < n) {
        const uint8_t b = d[i];
        if (expectTs && (b & 0x80)) {  // timestamp low byte
            ++i;
            expectTs = false;
            if (i < n && !(d[i] & 0x80) && !inSysex) {  // timestamp then data: running status continues
                // fall through to data handling below
            }
            continue;
        }
        if (b & 0x80) {  // status
            out(b);
            if (b == 0xF0) inSysex = true;
            else if (b == 0xF7) inSysex = false;
            ++i;
            // after a status, data follows; the next byte with bit 7 set is a timestamp
            expectTs = true;
            continue;
        }
        out(b);  // data byte
        ++i;
        expectTs = true;  // the next byte with bit 7 set is a timestamp (or running-status data follows)
    }
}

// ---- outputs ---------------------------------------------------------------------------------------------------
class Outputs {
public:
    bool open() {
        if (snd_seq_open(&seq_, "default", SND_SEQ_OPEN_OUTPUT, SND_SEQ_NONBLOCK) < 0) return false;
        snd_seq_set_client_name(seq_, "BLE MIDI");
        port_ = snd_seq_create_simple_port(seq_, "BLE MIDI", SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_SUBS_READ,
                                           SND_SEQ_PORT_TYPE_MIDI_GENERIC | SND_SEQ_PORT_TYPE_APPLICATION);
        snd_midi_event_new(1024, &enc_);
        sock_ = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
        return port_ >= 0;
    }
    void send(const std::vector<uint8_t>& m) {
        ++count;
        // ALSA sequencer
        snd_seq_event_t ev;
        snd_midi_event_reset_encode(enc_);
        for (uint8_t b : m) {
            if (snd_midi_event_encode_byte(enc_, b, &ev) == 1) {
                snd_seq_ev_set_source(&ev, port_);
                snd_seq_ev_set_subs(&ev);
                snd_seq_ev_set_direct(&ev);
                snd_seq_event_output_direct(seq_, &ev);
            }
        }
        // the S-4 app (libs4midi.so), if it listens
        sockaddr_un a{};
        a.sun_family = AF_UNIX;
        static const char name[] = "\0s4-midi-inject";
        std::memcpy(a.sun_path, name, sizeof name - 1);
        sendto(sock_, m.data(), m.size(), MSG_DONTWAIT, reinterpret_cast<sockaddr*>(&a),
               socklen_t(offsetof(sockaddr_un, sun_path) + sizeof name - 1));
    }
    uint64_t count = 0;

private:
    snd_seq_t* seq_ = nullptr;
    snd_midi_event_t* enc_ = nullptr;
    int port_ = -1, sock_ = -1;
};

// ---- GATT client over the ATT channel --------------------------------------------------------------------------
class Gatt {
public:
    ~Gatt() { close(); }
    void close() {
        if (fd_ >= 0) ::close(fd_);
        fd_ = -1;
        ready = false;
    }
    int fd() const { return fd_; }
    bool ready = false;      // notifications enabled
    uint16_t valueHandle = 0;

    bool connect(const BdAddr& peer, uint8_t type) {
        fd_ = socket(kAfBluetooth, SOCK_SEQPACKET | SOCK_CLOEXEC, kBtprotoL2cap);
        if (fd_ < 0) return false;
        SockaddrL2 local{};
        local.family = kAfBluetooth;
        local.cid = 4;  // ATT
        local.bdaddrType = kBdaddrLePublic;
        if (bind(fd_, reinterpret_cast<sockaddr*>(&local), sizeof local) < 0) return fail("bind");
        SockaddrL2 remote{};
        remote.family = kAfBluetooth;
        remote.bdaddr = peer;
        remote.cid = 4;
        remote.bdaddrType = type;
        timeval tv{10, 0};
        setsockopt(fd_, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
        if (::connect(fd_, reinterpret_cast<sockaddr*>(&remote), sizeof remote) < 0) return fail("connect");
        return true;
    }

    // Discovers the MIDI characteristic and enables notifications. Blocking, with timeouts.
    bool setup(std::string* why) {
        uint8_t rsp[512];
        int n;
        // MTU
        const uint8_t mtu[3] = {0x02, 247, 0};
        if ((n = request(mtu, 3, 0x03, rsp)) >= 3) logf("ATT MTU %u", rsp[1] | rsp[2] << 8);
        // MIDI service: Find By Type Value (primary service UUID 0x2800 = the MIDI service)
        uint8_t fbtv[7 + 16] = {0x06, 0x01, 0x00, 0xFF, 0xFF, 0x00, 0x28};
        std::memcpy(fbtv + 7, kMidiService, 16);
        n = request(fbtv, sizeof fbtv, 0x07, rsp);
        if (n < 5) return set(why, "no MIDI service");
        const uint16_t sStart = uint16_t(rsp[1] | rsp[2] << 8), sEnd = uint16_t(rsp[3] | rsp[4] << 8);
        // characteristics in the service: Read By Type 0x2803
        uint16_t start = sStart;
        while (start <= sEnd && !valueHandle) {
            const uint8_t rbt[7] = {0x08, uint8_t(start), uint8_t(start >> 8), uint8_t(sEnd), uint8_t(sEnd >> 8), 0x03, 0x28};
            n = request(rbt, 7, 0x09, rsp);
            if (n < 2) break;
            const int len = rsp[1];
            for (int off = 2; off + len <= n; off += len) {
                const uint16_t h = uint16_t(rsp[off] | rsp[off + 1] << 8);
                if (len == 21 && std::memcmp(rsp + off + 5, kMidiChar, 16) == 0) valueHandle = uint16_t(rsp[off + 3] | rsp[off + 4] << 8);
                start = uint16_t(h + 1);
            }
        }
        if (!valueHandle) return set(why, "no MIDI characteristic");
        // CCCD: Find Information after the value handle
        uint16_t cccd = 0;
        const uint16_t fiStart = uint16_t(valueHandle + 1);
        const uint8_t fi[5] = {0x04, uint8_t(fiStart), uint8_t(fiStart >> 8), uint8_t(sEnd), uint8_t(sEnd >> 8)};
        n = request(fi, 5, 0x05, rsp);
        if (n >= 2 && rsp[1] == 1)
            for (int off = 2; off + 4 <= n; off += 4)
                if (rsp[off + 2] == 0x02 && rsp[off + 3] == 0x29) {
                    cccd = uint16_t(rsp[off] | rsp[off + 1] << 8);
                    break;
                }
        if (!cccd) cccd = uint16_t(valueHandle + 1);  // usual layout
        // enable notifications; if the device needs encryption, pair (Just Works) and try again
        for (int attempt = 0; attempt < 2; ++attempt) {
            const uint8_t wr[5] = {0x12, uint8_t(cccd), uint8_t(cccd >> 8), 0x01, 0x00};
            n = request(wr, 5, 0x13, rsp);
            if (n >= 1 && rsp[0] == 0x13) break;
            if (n >= 5 && rsp[0] == 0x01 && (rsp[4] == 0x05 || rsp[4] == 0x0F || rsp[4] == 0x08) && attempt == 0) {
                logf("device asks for encryption (ATT error 0x%02x): pairing", rsp[4]);
                BtSecurity sec{kSecurityMedium, 0};
                if (setsockopt(fd_, kSolBluetooth, kBtSecurity, &sec, sizeof sec) < 0) return set(why, "security failed");
                continue;
            }
            return set(why, n >= 5 ? "enabling notifications failed (ATT error)" : "enabling notifications failed");
        }
        // BLE MIDI spec: read the characteristic once (some devices start sending only after this)
        const uint8_t rd[3] = {0x0A, uint8_t(valueHandle), uint8_t(valueHandle >> 8)};
        request(rd, 3, 0x0B, rsp);
        ready = true;
        return true;
    }

    // Handles one incoming ATT PDU (after setup). Notifications go to `notify`; requests from the device get an
    // answer so it doesn't stall (we offer no services of our own).
    template <class F> bool handle(F&& notify) {
        uint8_t pdu[600];
        const ssize_t n = recv(fd_, pdu, sizeof pdu, MSG_DONTWAIT);
        if (n == 0 || (n < 0 && errno != EAGAIN)) return false;  // disconnected
        if (n <= 0) return true;
        handlePdu(pdu, size_t(n), notify);
        return true;
    }

private:
    bool fail(const char* what) {
        logf("%s: %s", what, strerror(errno));
        close();
        return false;
    }
    static bool set(std::string* why, const char* s) {
        if (why) *why = s;
        return false;
    }
    template <class F> void handlePdu(const uint8_t* pdu, size_t n, F&& notify) {
        const uint8_t op = pdu[0];
        if (op == 0x1B && n >= 3) {  // Handle Value Notification
            const uint16_t h = uint16_t(pdu[1] | pdu[2] << 8);
            if (h == valueHandle) notify(pdu + 3, n - 3);
        } else if (op == 0x1D && n >= 3) {  // Indication: confirm
            const uint8_t c = 0x1E;
            ::send(fd_, &c, 1, 0);
        } else if (op == 0x02) {  // the device exchanges MTU with us
            const uint8_t r[3] = {0x03, 247, 0};
            ::send(fd_, r, 3, 0);
        } else if (op < 0x1B && (op & 1) == 0 && op != 0x52) {  // any other request: nothing here
            const uint8_t r[5] = {0x01, op, n >= 3 ? pdu[1] : uint8_t(0), n >= 3 ? pdu[2] : uint8_t(0),
                                  uint8_t((op == 0x08 || op == 0x10 || op == 0x04 || op == 0x06) ? 0x0A : 0x06)};
            ::send(fd_, r, 5, 0);
        }
    }
    // Sends a request and waits (5 s) for `rspOp` or an Error Response; other PDUs meanwhile are handled.
    int request(const uint8_t* req, size_t len, uint8_t rspOp, uint8_t* rsp) {
        if (::send(fd_, req, len, 0) < 0) return -1;
        const uint64_t end = nowMs() + 5000;
        while (nowMs() < end) {
            pollfd p{fd_, POLLIN, 0};
            if (poll(&p, 1, 200) <= 0) continue;
            const ssize_t n = recv(fd_, rsp, 512, 0);
            if (n <= 0) return -1;
            if (rsp[0] == rspOp || (rsp[0] == 0x01 && n >= 2 && rsp[1] == req[0])) return int(n);
            handlePdu(rsp, size_t(n), [](const uint8_t*, size_t) {});
        }
        return -1;
    }
    int fd_ = -1;
};

struct Config {
    bool enabled = true;
    std::string target = "auto";
    void load(const std::string& path) {
        enabled = true;
        target = "auto";
        std::ifstream f(path);
        std::string l;
        while (std::getline(f, l)) {
            const size_t eq = l.find('=');
            if (l.empty() || l[0] == '#' || eq == std::string::npos) continue;
            std::string k = l.substr(0, eq), v = l.substr(eq + 1);
            while (!v.empty() && (v.back() == ' ' || v.back() == '\r')) v.pop_back();
            while (!v.empty() && v.front() == ' ') v.erase(0, 1);
            while (!k.empty() && k.back() == ' ') k.pop_back();
            if (k == "enabled") enabled = v == "1";
            else if (k == "target") target = v.empty() ? "auto" : v;
        }
    }
};

}  // namespace

int main(int argc, char** argv) {
    if (FILE* f = fopen(argc > 1 ? argv[1] : "/tmp/ble-midi.log", "a")) gLog = f;
    signal(SIGTERM, onSignal);
    signal(SIGINT, onSignal);
    signal(SIGHUP, onSignal);
    signal(SIGUSR1, onSignal);
    signal(SIGPIPE, SIG_IGN);
    const char* data = getenv("APP_DATA");
    const std::string confPath = std::string(data && *data ? data : "/opt/launcher/data/midi-routing") + "/ble.conf";
    Config cfg;
    cfg.load(confPath);

    Mgmt mg;
    if (!mg.open()) {
        logf("no Bluetooth management socket (%s): is Bluetooth enabled?", strerror(errno));
        return 1;
    }
    Outputs out;
    if (!out.open()) logf("no ALSA sequencer");
    logf("start (pid %d), target %s", int(getpid()), cfg.target.c_str());

    // controller setup: LE only, Just Works pairing, bondable
    mg.sendByte(kOpSetPowered, 0);
    mg.sendByte(kOpSetLe, 1);
    mg.sendByte(kOpSetIoCap, 0x03);  // NoInputNoOutput
    mg.sendByte(kOpSetBondable, 1);
    uint8_t name[249 + 11]{};  // name[249] + short_name[11]
    std::snprintf(reinterpret_cast<char*>(name), 249, "S-4");
    std::snprintf(reinterpret_cast<char*>(name) + 249, 11, "S-4");
    mg.send(kOpSetLocalName, name, sizeof name);
    mg.sendByte(kOpSetPowered, 1);

    enum class St { Idle, Scanning, Connecting, Connected } st = St::Idle;
    Gatt gatt;
    MidiAssembler midi;
    bool inSysex = false;
    BdAddr peer{};
    uint8_t peerType = 0;
    std::string peerName, lastError;
    std::map<std::string, std::string> names;     // address -> name seen while scanning
    std::map<std::string, std::string> seenMidi;  // BLE MIDI devices seen
    uint64_t nextScan = nowMs() + 1000, lastStatus = 0, scanStarted = 0;

    auto writeStatus = [&] {
        if (FILE* f = fopen("/tmp/ble-midi.status.tmp", "w")) {
            const char* s = st == St::Connected ? "connected" : st == St::Connecting ? "connecting" : st == St::Scanning ? "scanning" : cfg.enabled ? "waiting" : "off";
            fprintf(f, "state=%s\npeer=%s\naddress=%s\nmessages=%llu\nerror=%s\npid=%d\n", s, peerName.c_str(),
                    st == St::Connected ? addrStr(peer).c_str() : "", (unsigned long long)out.count, lastError.c_str(), int(getpid()));
            fclose(f);
            rename("/tmp/ble-midi.status.tmp", "/tmp/ble-midi.status");
        }
    };
    auto matches = [&](const std::string& addr, const std::string& nm) {
        if (cfg.target == "auto") return true;
        if (cfg.target.size() == 17 && cfg.target[2] == ':') return strcasecmp(cfg.target.c_str(), addr.c_str()) == 0;
        return nm.find(cfg.target) != std::string::npos;
    };

    while (!gQuit) {
        if (gReconnect) {
            gReconnect = 0;
            logf("reconnect requested");
            if (st == St::Connected) gatt.close();
            st = St::Idle;
            nextScan = nowMs() + 500;
        }
        if (gReload) {
            gReload = 0;
            cfg.load(confPath);
            logf("config: enabled=%d target=%s", cfg.enabled, cfg.target.c_str());
            if (!cfg.enabled && st == St::Connected) gatt.close(), st = St::Idle;
        }
        pollfd p[2] = {{mg.fd(), POLLIN, 0}, {gatt.fd(), POLLIN, 0}};
        poll(p, gatt.fd() >= 0 ? 2 : 1, 200);
        uint16_t ev;
        std::vector<uint8_t> prm;
        while (mg.read(ev, prm)) {
            if (ev == kEvDeviceFound && prm.size() >= 14 && st == St::Scanning) {
                BdAddr a;
                std::memcpy(a.b, prm.data(), 6);
                const uint8_t type = prm[6];
                const size_t eirLen = std::min<size_t>(size_t(prm[12] | prm[13] << 8), prm.size() - 14);
                const uint8_t* eir = prm.data() + 14;
                bool midiSvc = false;
                std::string nm;
                for (size_t i = 0; i + 1 < eirLen;) {
                    const uint8_t l = eir[i];
                    if (!l || i + 1 + l > eirLen) break;
                    const uint8_t t = eir[i + 1];
                    if ((t == 0x06 || t == 0x07))
                        for (int k = 0; k + 16 <= l - 1; k += 16)
                            if (std::memcmp(eir + i + 2 + k, kMidiService, 16) == 0) midiSvc = true;
                    if (t == 0x08 || t == 0x09) nm.assign(reinterpret_cast<const char*>(eir + i + 2), l - 1);
                    i += 1 + l;
                }
                const std::string as = addrStr(a);
                if (!nm.empty()) names[as] = nm;
                if (midiSvc && !seenMidi.count(as)) {  // remember BLE MIDI devices for the settings screen
                    seenMidi[as] = names.count(as) ? names[as] : nm;
                    if (FILE* f = fopen("/tmp/ble-midi.devices", "w")) {
                        for (const auto& [ad, n2] : seenMidi) fprintf(f, "%s|%s\n", ad.c_str(), n2.c_str());
                        fclose(f);
                    }
                }
                if (getenv("BLE_DEBUG") && (!nm.empty() || midiSvc))
                    logf("seen %s rssi %d %s%s", as.c_str(), int(int8_t(prm[7])), nm.c_str(), midiSvc ? " [MIDI]" : "");
                {
                    const std::string shown = names.count(as) ? names[as] : nm;
                    // a MIDI device, or (when a target name is set) any device with that name: some devices only
                    // list the MIDI service in their scan response
                    const bool byName = cfg.target != "auto" && !shown.empty();
                    if ((midiSvc || byName) && matches(as, shown)) {
                        logf("found BLE MIDI device %s (%s, %s)", as.c_str(), shown.empty() ? "?" : shown.c_str(), type == 1 ? "public" : "random");
                        peer = a;
                        peerType = type == 1 ? kBdaddrLePublic : kBdaddrLeRandom;
                        peerName = shown;
                        const uint8_t t6 = 0x06;
                        mg.send(kOpStopDiscovery, &t6, 1);
                        st = St::Connecting;
                    }
                }
            } else if (ev == kEvUserConfirmRequest && prm.size() >= 7) {  // Just Works: accept
                logf("pairing with %s: confirming", addrStr(*reinterpret_cast<const BdAddr*>(prm.data())).c_str());
                mg.send(kOpUserConfirmReply, prm.data(), 7);
            } else if (ev == kEvDeviceDisconnected && prm.size() >= 7 && st == St::Connected &&
                       std::memcmp(prm.data(), peer.b, 6) == 0) {
                logf("%s disconnected (reason %u)", peerName.c_str(), prm.size() > 7 ? prm[7] : 0);
            } else if (ev == kEvDiscovering && prm.size() >= 2 && !prm[1] && st == St::Scanning) {
                nextScan = nowMs() + 500;  // the kernel stopped scanning: start again
                st = St::Idle;
            }
        }
        if (st == St::Connecting) {
            usleep(300000);  // let discovery stop
            logf("connecting to %s ...", addrStr(peer).c_str());
            std::string why;
            if (gatt.connect(peer, peerType) && gatt.setup(&why)) {
                st = St::Connected;
                midi.reset();
                inSysex = false;
                lastError.clear();
                logf("connected to %s: MIDI notifications on (handle 0x%04x)", peerName.c_str(), gatt.valueHandle);
            } else {
                lastError = why.empty() ? "could not connect" : why;
                logf("%s: %s", peerName.c_str(), lastError.c_str());
                gatt.close();
                st = St::Idle;
                nextScan = nowMs() + 3000;
            }
        }
        if (st == St::Connected) {
            const bool alive = gatt.handle([&](const uint8_t* d, size_t n) {
                decodeBlePacket(d, n, inSysex, [&](uint8_t b) { midi.feed(b, [&](const std::vector<uint8_t>& m) { out.send(m); }); });
            });
            if (!alive) {
                logf("connection to %s closed", peerName.c_str());
                gatt.close();
                st = St::Idle;
                nextScan = nowMs() + 1000;
            }
        }
        if (st == St::Idle && cfg.enabled && nowMs() >= nextScan) {
            const uint8_t types = 0x06;  // LE public + random
            mg.send(kOpStartDiscovery, &types, 1);
            st = St::Scanning;
            scanStarted = nowMs();
        }
        if (st == St::Scanning && nowMs() - scanStarted > 20000) {  // restart discovery now and then
            const uint8_t t6 = 0x06;
            mg.send(kOpStopDiscovery, &t6, 1);
            st = St::Idle;
            nextScan = nowMs() + 500;
        }
        if (nowMs() - lastStatus > 1000) {
            lastStatus = nowMs();
            writeStatus();
        }
    }
    gatt.close();
    mg.sendByte(kOpSetPowered, 0);
    logf("stop");
    unlink("/tmp/ble-midi.status");
    return 0;
}
