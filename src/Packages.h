// App manifests (the "LAUNCHER APP" header block in a package's app.sh), installed apps, USB packages, config.
// The format is documented in launcher/docs/app-format.md.
#pragma once

#include <map>
#include <string>
#include <vector>

namespace launcher {

std::string rootDir();  // /opt/launcher, or $LAUNCHER_ROOT
int compareVersions(const std::string& a, const std::string& b);  // <0, 0, >0 (dotted numbers)

struct Requirement {
    std::string id, minVersion;  // minVersion empty = any
    std::string str() const { return minVersion.empty() ? id : id + ">=" + minVersion; }
};

// An action an app offers to other tools (the Hotkeys app): "# action: id | Label | command | running|always"
struct Action {
    std::string id, label, command, when = "always";
};

struct Manifest {
    std::string id, name, version, type = "app", description, author, exec, stop, mode = "foreground";
    std::string install, uninstall, source, sha256, size, homepage;
    std::vector<Requirement> needs;  // the "requires:" field
    std::vector<std::string> services;
    std::vector<Action> actions;  // repeatable "action:" lines
    bool system = false;
    std::string path;  // installed: app dir; USB: the package (dir, .sh or .tar.gz)
    bool isLibrary() const { return type == "library"; }
    bool background() const { return mode == "background"; }
};

// Reads the header block from text. Returns false (with *error) if required fields are missing.
bool parseManifest(const std::string& text, Manifest& m, std::string* error);
// path: a package directory (reads app.sh), a single-file .sh installer, or a .tar.gz with app.sh at its root.
bool readManifest(const std::string& path, Manifest& m, std::string* error);

struct Config {
    std::string defaultApp = "factory";
    int timeout = 5;  // seconds, 0 = never
    bool fastBoot = false;
    std::string server;
    std::vector<std::string> order;  // installed app ids, user order
    void load();
    bool save() const;
};

class Catalog {
public:
    std::vector<Manifest> installed;  // apps + libraries under <root>/apps
    std::vector<Manifest> usb;        // newest package per id found on USB drives
    std::vector<std::string> usbDirs;  // directories scanned (for launcher-pkg's requirement search)
    std::vector<std::string> mounts;   // USB mount points
    std::string usbLauncherVersion, usbLauncherDir;  // a newer Launcher package on USB, if any
    std::vector<std::string> problems;  // packages that could not be read

    void scan();  // installed + USB
    bool mountsChanged() const;  // USB drives added/removed since the last scan
    const Manifest* findInstalled(const std::string& id) const;
    const Manifest* findUsb(const std::string& id) const;
    bool updateAvailable(const std::string& id) const;  // USB has a newer version than installed
    std::vector<std::string> users(const std::string& id, const std::string& except = "") const;  // installed packages requiring id

private:
    static std::vector<std::string> readMounts();
};

void log(const std::string& msg);  // <root>/log/launcher.log + stderr
std::string shellQuote(const std::string& s);

}  // namespace launcher
