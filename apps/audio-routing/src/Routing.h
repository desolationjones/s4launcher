// Audio Routing: the routing table shared by the UI and the service.
//
// routing.conf (in the app's data folder), one line per USB channel the service manages:
//   out 1 mix:out_3        USB out 1 (to the computer) is fed by mix:out_3 only
//   out 9 -                USB out 9 is silent (no connections)
//   in 3 track2:in_3       USB in 3 (from the computer) feeds track2:in_3 only
// Channels without a line are left as the S-4 app connects them ("factory").
#pragma once

#include <map>
#include <string>
#include <vector>

namespace routing {

constexpr int kChannels = 10;
constexpr const char* kPidFile = "/var/run/audio-routing.pid";
constexpr const char* kStatusFile = "/tmp/audio-routing.status";

struct Table {
    std::map<int, std::string> out;  // usb-out channel -> source port ("-" = none)
    std::map<int, std::string> in;   // usb-in channel -> destination port ("-" = none)
    // External USB audio interfaces: replace the factory bridge (zero-order-hold resampling, 10 channels) with
    // one using sinc resampling and the device's real channel counts. "bridge factory" in routing.conf turns it off.
    bool betterBridge = true;
    bool operator==(const Table& o) const { return out == o.out && in == o.in && betterBridge == o.betterBridge; }
};

std::string usbOut(int ch);  // "usb-out:playback_N" (a JACK input port)
std::string usbIn(int ch);   // "usb-in:capture_N" (a JACK output port)
std::string confPath();      // $APP_DATA/routing.conf, or /opt/launcher/data/audio-routing/routing.conf
bool load(Table& t, const std::string& path);
bool save(const Table& t, const std::string& path);

struct Preset {
    std::string name, shortName, description;
    Table table;
};
std::vector<Preset> presets();
// Friendly name for a port: "Track 1 L", "Main R", "S-4 input L", ... or the port name itself.
std::string label(const std::string& port);

}  // namespace routing
