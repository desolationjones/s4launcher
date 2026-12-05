#include "Routing.h"

#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace routing {

std::string usbOut(int ch) { return "usb-out:playback_" + std::to_string(ch); }
std::string usbIn(int ch) { return "usb-in:capture_" + std::to_string(ch); }

std::string confPath() {
    const char* d = std::getenv("APP_DATA");
    return std::string(d && *d ? d : "/opt/launcher/data/audio-routing") + "/routing.conf";
}

bool load(Table& t, const std::string& path) {
    t = Table{};
    std::ifstream f(path);
    if (!f) return false;
    std::string line;
    while (std::getline(f, line)) {
        std::istringstream in(line);
        std::string dir, port;
        int ch = 0;
        if (line.rfind("bridge ", 0) == 0) {
            t.betterBridge = line.find("factory") == std::string::npos;
            continue;
        }
        if (!(in >> dir >> ch >> port) || dir[0] == '#' || ch < 1 || ch > kChannels) continue;
        if (dir == "out") t.out[ch] = port;
        else if (dir == "in") t.in[ch] = port;
    }
    return true;
}

bool save(const Table& t, const std::string& path) {
    const std::string tmp = path + ".tmp";
    {
        std::ofstream f(tmp);
        if (!f) return false;
        f << "# Audio Routing table (edited by the Audio Routing app)\n"
             "# out N SOURCE: USB out N (to the computer) gets only SOURCE; '-' = silent\n"
             "# in N DEST: USB in N (from the computer) goes only to DEST; '-' = nowhere\n"
             "# channels not listed are left as the S-4 app connects them\n"
             "# bridge better|factory: how external USB audio interfaces are bridged into JACK\n";
        f << "bridge " << (t.betterBridge ? "better" : "factory") << "\n";
        for (auto& [ch, p] : t.out) f << "out " << ch << " " << p << "\n";
        for (auto& [ch, p] : t.in) f << "in " << ch << " " << p << "\n";
        if (!f) return false;
    }
    if (rename(tmp.c_str(), path.c_str()) != 0) return false;
    sync();
    return true;
}

std::vector<Preset> presets() {
    std::vector<Preset> v;
    Table tracksFirst;  // tracks 1-4 on USB 1-8, main mix on 9-10
    for (int ch = 1; ch <= 8; ++ch) tracksFirst.out[ch] = "mix:out_" + std::to_string(ch + 2);
    tracksFirst.out[9] = "mix:out_1";
    tracksFirst.out[10] = "mix:out_2";
    v.push_back({"Tracks first", "Tracks 1st", "USB out 1-8: tracks 1-4 (L/R), 9-10: main mix", tracksFirst});
    Table mainFirst;  // the factory layout, enforced
    for (int ch = 1; ch <= 10; ++ch) mainFirst.out[ch] = "mix:out_" + std::to_string(ch);
    v.push_back({"Main first", "Main 1st", "USB out 1-2: main mix, 3-10: tracks 1-4 (the factory layout, kept in place)", mainFirst});
    v.push_back({"Factory", "Factory", "Don't manage anything: the S-4 app's own connections", Table{}});
    return v;
}

std::string label(const std::string& port) {
    auto num = [&](const std::string& prefix) -> int {
        return port.rfind(prefix, 0) == 0 ? std::atoi(port.c_str() + prefix.size()) : 0;
    };
    if (port == "-") return "off";
    if (int n = num("mix:out_")) {
        if (n <= 2) return std::string("Main ") + (n == 1 ? "L" : "R");
        if (n <= 10) return "Track " + std::to_string((n - 1) / 2) + ((n % 2) ? " L" : " R");
    }
    // the codec's channels are swapped: capture_2 / playback_2 are the left jacks (the S-4 app wires them so)
    if (int n = num("system:capture_")) return std::string("S-4 input ") + (n == 2 ? "L" : n == 1 ? "R" : std::to_string(n));
    if (int n = num("system:playback_")) return std::string("S-4 output ") + (n == 2 ? "L" : n == 1 ? "R" : std::to_string(n));
    if (int n = num("usb-in:capture_")) return "USB in " + std::to_string(n);
    // trackN:out_1/2 = the track before the mix; trackN:in_1/2 audio in, 3/4 USB in, 5/6 clock
    for (int t = 1; t <= 4; ++t) {
        const std::string tr = "track" + std::to_string(t);
        if (int n = num(tr + ":out_")) return "Track " + std::to_string(t) + " direct " + (n == 1 ? "L" : "R");
        if (int n = num(tr + ":in_")) {
            static const char* kIn[] = {"", "in L", "in R", "USB in L", "USB in R", "clock 1", "clock 2"};
            return "Track " + std::to_string(t) + " " + (n <= 6 ? kIn[n] : ("in " + std::to_string(n)).c_str());
        }
    }
    if (port == "mix:in_11" || port == "mix:in_12") return std::string("Mix USB in ") + (port == "mix:in_11" ? "L" : "R");
    return port;
}

}  // namespace routing
