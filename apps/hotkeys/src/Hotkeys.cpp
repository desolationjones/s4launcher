#include "Hotkeys.h"

#include <unistd.h>

#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>

#include "Overlay.h"

namespace hotkeys {

const std::vector<std::string>& candidateChords() {
    static const std::vector<std::string> v = {
        "PROJECT+CONFIG+PERFORM", "PROJECT+CONFIG+MATERIAL", "PROJECT+CONFIG+GRANULAR", "PROJECT+CONFIG+FILTER",
        "PROJECT+CONFIG+COLOR",   "PROJECT+CONFIG+SPACE",    "PROJECT+CONFIG",          "PROJECT+PERFORM",
        "CONFIG+PERFORM",         "MATERIAL+SPACE",          "GRANULAR+COLOR",          "PERFORM+MATERIAL",
        "PERFORM+SPACE",
    };
    return v;
}

static std::string trim(const std::string& s) {
    const size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

uint32_t chordMask(const std::string& chord) {
    uint32_t m = 0;
    std::stringstream ss(chord);
    std::string name;
    while (std::getline(ss, name, '+')) {
        name = trim(name);
        int found = -1;
        for (int i = 0; i < 21; ++i)
            if (name == s4ov::kButtonIds[i]) found = i;
        if (found < 0) return 0;
        m |= 1u << found;
    }
    return m;
}

std::string confPath() {
    const char* d = std::getenv("APP_DATA");
    return std::string(d && *d ? d : "/opt/launcher/data/hotkeys") + "/hotkeys.conf";
}

std::map<std::string, std::string> load() {
    std::map<std::string, std::string> m;
    std::ifstream f(confPath());
    std::string line;
    while (std::getline(f, line)) {
        const size_t eq = line.find('=');
        if (line.empty() || line[0] == '#' || eq == std::string::npos) continue;
        const std::string k = trim(line.substr(0, eq)), v = trim(line.substr(eq + 1));
        if (chordMask(k) && !v.empty()) m[k] = v;
    }
    return m;
}

bool save(const std::map<std::string, std::string>& m) {
    const std::string path = confPath(), tmp = path + ".tmp";
    {
        std::ofstream f(tmp);
        if (!f) return false;
        f << "# Hotkeys: CHORD = action (launcher:home, launch:APPID, or APPID:ACTIONID from an app's action: lines)\n";
        for (const auto& [k, v] : m) f << k << " = " << v << "\n";
        if (!f) return false;
    }
    if (rename(tmp.c_str(), path.c_str()) != 0) return false;
    sync();
    return true;
}

Resolved resolve(const std::string& ref, const launcher::Catalog& cat) {
    Resolved r;
    const std::string bin = launcher::rootDir() + "/bin/launcher-ctl";
    if (ref == "launcher:home") {
        r = {true, "Go to the Launcher", bin + " home", "/", "", "always"};
        return r;
    }
    if (ref == "launcher:switcher") {
        r = {true, "Task switcher", launcher::rootDir() + "/bin/s4-overlay switcher", "/", "", "always"};
        return r;
    }
    const size_t colon = ref.find(':');
    if (colon == std::string::npos) return r;
    const std::string a = ref.substr(0, colon), b = ref.substr(colon + 1);
    if (a == "launch") {
        if (const launcher::Manifest* m = cat.findInstalled(b))
            r = {true, "Open " + m->name, bin + " launch " + b, "/", b, "always"};
        return r;
    }
    if (const launcher::Manifest* m = cat.findInstalled(a))
        for (const auto& act : m->actions)
            if (act.id == b) r = {true, m->name + ": " + act.label, act.command, m->path, m->id, act.when};
    return r;
}

std::vector<std::pair<std::string, std::string>> choices(const launcher::Catalog& cat) {
    std::vector<std::pair<std::string, std::string>> v = {
        {"", "(none)"}, {"launcher:switcher", "Task switcher"}, {"launcher:home", "Go to the Launcher"}};
    for (const auto& m : cat.installed)
        if (!m.isLibrary()) v.push_back({"launch:" + m.id, "Open " + m.name});
    for (const auto& m : cat.installed)
        for (const auto& act : m.actions) v.push_back({m.id + ":" + act.id, m.name + ": " + act.label});
    return v;
}

}  // namespace hotkeys
