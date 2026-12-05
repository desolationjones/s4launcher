// Replaces the factory USB audio bridge for external interfaces.
//
// /usr/bin/S4-jack-utils (run by mdev when a USB audio device appears) starts alsa_in / alsa_out as JACK clients
// usb-in / usb-out with "-c 10 -q 1": 10 channels and resampling quality 1, which in this alsa_in/alsa_out build is
// zero-order hold (repeated samples). That suits the S-4's own 48 kHz USB gadget, but an external interface at another
// rate (the OP-1 Field runs at 44.1 kHz) sounds crushed: 8% of the samples are repeats.
//
// For an external interface, once the factory bridge has run for 2 s (mdev usually runs S4-jack-utils twice in a
// row), both are restarted, output first, with sinc resampling (-q 2), the device's channel count per direction and
// 3 x 512-frame periods.
// The S-4's own USB gadget (card id UAC2Gadget) is left alone. S4-jack-utils stop still stops it (by name).
#pragma once

#include <map>
#include <string>
#include <vector>

namespace routing {

class Bridge {
public:
    // Call about once a second. Returns a log line when it changed something, else "".
    std::string manage(bool enabled);
    std::string status() const { return status_; }  // e.g. "OP1 hw:4: in 8 ch, out 2 ch, sinc"

private:
    struct Proc {
        int pid;
        std::vector<std::string> args;  // without argv[0]
    };
    static std::vector<Proc> find(const std::string& name, const std::string& client);
    std::map<int, long long> firstSeen_;  // pid -> ms
    std::string status_;
    bool restoredFactory_ = false;
};

}  // namespace routing
