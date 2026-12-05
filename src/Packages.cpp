#include "Packages.h"

#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <sstream>

namespace launcher {

std::string rootDir() {
    static const std::string r = [] {
        const char* e = std::getenv("LAUNCHER_ROOT");
        return std::string(e && *e ? e : "/opt/launcher");
    }();
    return r;
}

int compareVersions(const std::string& a, const std::string& b) {
    size_t i = 0, j = 0;
    while (i < a.size() || j < b.size()) {
        long x = 0, y = 0;
        while (i < a.size() && a[i] != '.') x = x * 10 + (isdigit(static_cast<unsigned char>(a[i])) ? a[i] - '0' : 0), ++i;
        while (j < b.size() && b[j] != '.') y = y * 10 + (isdigit(static_cast<unsigned char>(b[j])) ? b[j] - '0' : 0), ++j;
        if (x != y) return x < y ? -1 : 1;
        ++i, ++j;
    }
    return 0;
}

static std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

static std::vector<std::string> splitList(const std::string& s) {
    std::vector<std::string> out;
    std::stringstream ss(s);
    std::string item;
    while (std::getline(ss, item, ',')) {
        item = trim(item);
        if (!item.empty()) out.push_back(item);
    }
    return out;
}

bool parseManifest(const std::string& text, Manifest& m, std::string* error) {
    std::istringstream in(text);
    std::string line;
    bool inBlock = false, found = false;
    while (std::getline(in, line)) {
        line = trim(line);
        if (!inBlock) {
            if (line.rfind("# === LAUNCHER APP ===", 0) == 0) inBlock = found = true;
            continue;
        }
        if (line.rfind("# === END ===", 0) == 0 || line.empty() || line[0] != '#') break;
        line = trim(line.substr(1));
        const size_t colon = line.find(':');
        if (colon == std::string::npos) continue;
        const std::string k = trim(line.substr(0, colon)), v = trim(line.substr(colon + 1));
        if (k == "id") m.id = v;
        else if (k == "name") m.name = v;
        else if (k == "version") m.version = v;
        else if (k == "type") m.type = v;
        else if (k == "description") m.description += (m.description.empty() ? "" : " ") + v;
        else if (k == "author") m.author = v;
        else if (k == "exec") m.exec = v;
        else if (k == "stop") m.stop = v;
        else if (k == "mode") m.mode = v;
        else if (k == "install") m.install = v;
        else if (k == "uninstall") m.uninstall = v;
        else if (k == "source") m.source = v;
        else if (k == "sha256") m.sha256 = v;
        else if (k == "size") m.size = v;
        else if (k == "homepage") m.homepage = v;
        else if (k == "system") m.system = v == "yes" || v == "1" || v == "true";
        else if (k == "services") m.services = splitList(v);
        else if (k == "action") {
            std::vector<std::string> f;
            std::stringstream ss(v);
            std::string part;
            while (std::getline(ss, part, '|')) f.push_back(trim(part));
            if (f.size() >= 3 && !f[0].empty() && !f[2].empty())
                m.actions.push_back({f[0], f[1].empty() ? f[0] : f[1], f[2], f.size() > 3 && !f[3].empty() ? f[3] : "always"});
        }
        else if (k == "requires")
            for (const auto& r : splitList(v)) {
                const size_t ge = r.find(">=");
                m.needs.push_back(ge == std::string::npos ? Requirement{r, ""}
                                                             : Requirement{trim(r.substr(0, ge)), trim(r.substr(ge + 2))});
            }
    }
    auto bad = [&](const std::string& e) {
        if (error) *error = e;
        return false;
    };
    if (!found) return bad("no '# === LAUNCHER APP ===' header");
    if (m.id.empty() || m.name.empty() || m.version.empty()) return bad("header needs id, name and version");
    for (char c : m.id)
        if (!(islower(static_cast<unsigned char>(c)) || isdigit(static_cast<unsigned char>(c)) || c == '-' || c == '_' || c == '.'))
            return bad("id '" + m.id + "' may only use a-z 0-9 - _ .");
    if (m.type != "app" && m.type != "library") return bad("type must be app or library");
    if (m.type == "app" && m.exec.empty()) return bad("apps need an exec: line");
    return true;
}

static bool endsWith(const std::string& s, const std::string& e) {
    return s.size() >= e.size() && s.compare(s.size() - e.size(), e.size(), e) == 0;
}

static std::string readFile(const std::string& path, size_t limit = 64 * 1024) {
    std::ifstream f(path, std::ios::binary);
    std::string s(limit, '\0');
    f.read(s.data(), std::streamsize(limit));
    s.resize(size_t(f.gcount()));
    return s;
}

bool readManifest(const std::string& path, Manifest& m, std::string* error) {
    std::string text;
    struct stat st{};
    if (stat(path.c_str(), &st) != 0) {
        if (error) *error = "not found";
        return false;
    }
    if (S_ISDIR(st.st_mode)) {
        text = readFile(path + "/app.sh");
    } else if (endsWith(path, ".sh")) {
        text = readFile(path);
    } else if (endsWith(path, ".tar.gz") || endsWith(path, ".tgz")) {
        // busybox tar on the S-4 has no -z
        const std::string cmd = "gunzip -c " + shellQuote(path) + " | tar -xOf - app.sh 2>/dev/null || gunzip -c " +
                                shellQuote(path) + " | tar -xOf - ./app.sh 2>/dev/null";
        if (FILE* p = popen(cmd.c_str(), "r")) {
            char buf[4096];
            size_t n;
            while ((n = fread(buf, 1, sizeof buf, p)) > 0 && text.size() < 64 * 1024) text.append(buf, n);
            pclose(p);
        }
    } else {
        if (error) *error = "unknown package type";
        return false;
    }
    m = Manifest{};
    m.path = path;
    return parseManifest(text, m, error);
}

// ---- Config --------------------------------------------------------------------------------------

void Config::load() {
    std::ifstream f(rootDir() + "/launcher.conf");
    std::string line;
    while (std::getline(f, line)) {
        const size_t eq = line.find('=');
        if (line.empty() || line[0] == '#' || eq == std::string::npos) continue;
        const std::string k = trim(line.substr(0, eq)), v = trim(line.substr(eq + 1));
        if (k == "default") defaultApp = v.empty() ? "factory" : v;
        else if (k == "timeout") timeout = std::max(0, std::atoi(v.c_str()));
        else if (k == "fast_boot") fastBoot = v == "1";
        else if (k == "server") server = v;
        else if (k == "order") order = splitList(v);
    }
}

bool Config::save() const {
    const std::string path = rootDir() + "/launcher.conf", tmp = path + ".tmp";
    {
        std::ofstream f(tmp);
        if (!f) return false;
        f << "# Launcher settings (edited by the Launcher)\n";
        f << "default=" << defaultApp << "\ntimeout=" << timeout << "\nfast_boot=" << (fastBoot ? 1 : 0)
          << "\nserver=" << server << "\norder=";
        for (size_t i = 0; i < order.size(); ++i) f << (i ? "," : "") << order[i];
        f << "\n";
        if (!f) return false;
    }
    if (rename(tmp.c_str(), path.c_str()) != 0) return false;
    sync();
    return true;
}

// ---- Catalog -------------------------------------------------------------------------------------

std::vector<std::string> Catalog::readMounts() {
    std::vector<std::string> out;
    std::ifstream f("/proc/mounts");
    std::string dev, mp, rest;
    while (f >> dev >> mp && std::getline(f, rest))
        if (dev.rfind("/dev/sd", 0) == 0 && mp.rfind("/mnt/", 0) == 0) out.push_back(mp);
    std::sort(out.begin(), out.end());
    const char* extra = std::getenv("LAUNCHER_USB");  // testing: an extra directory treated as a USB drive
    if (extra && *extra) out.push_back(extra);
    return out;
}

bool Catalog::mountsChanged() const { return readMounts() != mounts; }

static std::vector<std::string> listDir(const std::string& dir) {
    std::vector<std::string> out;
    if (DIR* d = opendir(dir.c_str())) {
        while (dirent* e = readdir(d))
            if (e->d_name[0] != '.') out.push_back(dir + "/" + e->d_name);
        closedir(d);
    }
    std::sort(out.begin(), out.end());
    return out;
}

void Catalog::scan() {
    installed.clear();
    usb.clear();
    usbDirs.clear();
    problems.clear();
    usbLauncherVersion.clear();
    usbLauncherDir.clear();
    for (const auto& p : listDir(rootDir() + "/apps")) {
        Manifest m;
        std::string err;
        if (readManifest(p, m, &err)) installed.push_back(m);
        else problems.push_back(p + ": " + err);
    }
    mounts = readMounts();
    for (const auto& mp : mounts) {
        // a Launcher package (for self-update)
        const std::string ver = trim(readFile(mp + "/launcher/VERSION", 64));
        if (!ver.empty() && access((mp + "/launcher/install.sh").c_str(), R_OK) == 0 &&
            (usbLauncherVersion.empty() || compareVersions(ver, usbLauncherVersion) > 0)) {
            usbLauncherVersion = ver;
            usbLauncherDir = mp + "/launcher";
        }
        const std::string dirs[] = {mp + "/apps", mp + "/launcher/apps"};
        for (const auto& dir : dirs) {
            struct stat st{};
            if (stat(dir.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) continue;
            usbDirs.push_back(dir);
            for (const auto& p : listDir(dir)) {
                Manifest m;
                std::string err;
                struct stat ps{};
                stat(p.c_str(), &ps);
                const bool candidate = S_ISDIR(ps.st_mode) ? access((p + "/app.sh").c_str(), R_OK) == 0
                                                          : endsWith(p, ".sh") || endsWith(p, ".tar.gz") || endsWith(p, ".tgz");
                if (!candidate) continue;
                if (!readManifest(p, m, &err)) {
                    problems.push_back(p + ": " + err);
                    continue;
                }
                auto it = std::find_if(usb.begin(), usb.end(), [&](const Manifest& u) { return u.id == m.id; });
                if (it == usb.end()) usb.push_back(m);
                else if (compareVersions(m.version, it->version) > 0) *it = m;
            }
        }
    }
    if (!usbLauncherVersion.empty() && compareVersions(usbLauncherVersion, LAUNCHER_VERSION) <= 0) {
        usbLauncherVersion.clear();
        usbLauncherDir.clear();
    }
}

const Manifest* Catalog::findInstalled(const std::string& id) const {
    for (const auto& m : installed)
        if (m.id == id) return &m;
    return nullptr;
}

const Manifest* Catalog::findUsb(const std::string& id) const {
    for (const auto& m : usb)
        if (m.id == id) return &m;
    return nullptr;
}

bool Catalog::updateAvailable(const std::string& id) const {
    const Manifest* i = findInstalled(id);
    const Manifest* u = findUsb(id);
    return i && u && compareVersions(u->version, i->version) > 0;
}

std::vector<std::string> Catalog::users(const std::string& id, const std::string& except) const {
    std::vector<std::string> out;
    for (const auto& m : installed) {
        if (m.id == except || m.id == id) continue;
        for (const auto& r : m.needs)
            if (r.id == id) out.push_back(m.name);
    }
    return out;
}

// ---- misc ----------------------------------------------------------------------------------------

void log(const std::string& msg) {
    char ts[32];
    const time_t t = time(nullptr);
    strftime(ts, sizeof ts, "%Y-%m-%d %H:%M:%S", localtime(&t));
    fprintf(stderr, "%s %s\n", ts, msg.c_str());
    const std::string dir = rootDir() + "/log", path = dir + "/launcher.log";
    mkdir(dir.c_str(), 0755);
    struct stat st{};
    if (stat(path.c_str(), &st) == 0 && st.st_size > 256 * 1024) rename(path.c_str(), (path + ".1").c_str());
    if (FILE* f = fopen(path.c_str(), "a")) {
        fprintf(f, "%s launcher: %s\n", ts, msg.c_str());
        fclose(f);
    }
}

std::string shellQuote(const std::string& s) {
    std::string out = "'";
    for (char c : s) out += c == '\'' ? std::string("'\\''") : std::string(1, c);
    return out + "'";
}

}  // namespace launcher
