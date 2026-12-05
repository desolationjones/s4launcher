// Hotkeys: shared between the service (hotkeysd) and the settings screen.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "Packages.h"

namespace hotkeys {

// Chords offered in the settings screen: buttons that only open views in the S-4 app, so pressing them together
// does nothing worse there than change the page (see launcher/README.md, Hotkeys).
const std::vector<std::string>& candidateChords();

// "PROJECT+CONFIG" -> bit mask over Overlay.h's kButtonIds (0 if a name is unknown)
uint32_t chordMask(const std::string& chord);

std::string confPath();  // $APP_DATA/hotkeys.conf
std::map<std::string, std::string> load();  // chord -> action reference
bool save(const std::map<std::string, std::string>& m);

// An action reference: "launcher:home", "launch:APPID", or "APPID:ACTIONID" (an app's "action:" line).
struct Resolved {
    bool ok = false;
    std::string label, command, dir, appId, when = "always";
};
Resolved resolve(const std::string& ref, const launcher::Catalog& cat);

// Everything that can be assigned: (reference, label)
std::vector<std::pair<std::string, std::string>> choices(const launcher::Catalog& cat);

}  // namespace hotkeys
