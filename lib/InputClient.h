// Client of the Launcher's input service (s4-input), for apps that watch, claim or press front-panel buttons.
// Header-only, MIT: copy it into your app. Protocol and rules: docs/app-format.md, "Buttons and knobs of the front panel".
#pragma once

#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>

namespace s4input {

class Client {
public:
    explicit Client(std::string name) : name_(std::move(name)) {}
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;
    ~Client() { close(); }

    // Connects if needed (tried at most once a second). After a new connection, claims must be made again.
    bool connect(bool* fresh = nullptr) {
        if (fresh) *fresh = false;
        if (fd_ >= 0) return true;
        timespec t;
        clock_gettime(CLOCK_MONOTONIC, &t);
        if (tried_ && t.tv_sec - last_ < 1) return false;
        tried_ = true;
        last_ = t.tv_sec;
        fd_ = ::socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
        sockaddr_un a{};
        a.sun_family = AF_UNIX;
        static const char n[] = "\0s4-input";
        std::memcpy(a.sun_path, n, sizeof n - 1);
        if (fd_ < 0 || ::connect(fd_, reinterpret_cast<sockaddr*>(&a), socklen_t(offsetof(sockaddr_un, sun_path) + sizeof n - 1)) != 0) {
            close();
            return false;
        }
        send("hello " + name_);
        if (fresh) *fresh = true;
        return fd_ >= 0;
    }
    void close() {
        if (fd_ >= 0) ::close(fd_);
        fd_ = -1;
    }
    int fd() const { return fd_; }  // poll() it for reading; -1 while not connected
    bool send(const std::string& line) {
        if (fd_ < 0) return false;
        if (::send(fd_, line.data(), line.size(), MSG_NOSIGNAL | MSG_DONTWAIT) == ssize_t(line.size())) return true;
        close();
        return false;
    }
    // The next line from the service; false if there is none. Closes when the service is gone.
    bool receive(std::string& line) {
        if (fd_ < 0) return false;
        char b[512];
        const ssize_t n = ::recv(fd_, b, sizeof b, MSG_DONTWAIT);
        if (n > 0) {
            line.assign(b, size_t(n));
            return true;
        }
        if (n == 0 || (errno != EAGAIN && errno != EINTR)) close();
        return false;
    }

private:
    std::string name_;
    int fd_ = -1;
    time_t last_ = 0;
    bool tried_ = false;
};

// The value of KEY=VALUE in a line, or "".
inline std::string field(const std::string& line, const std::string& key) {
    const size_t i = line.find(" " + key + "=");
    if (i == std::string::npos) return "";
    const size_t s = i + key.size() + 2;
    return line.substr(s, line.find(' ', s) - s);
}

}  // namespace s4input
