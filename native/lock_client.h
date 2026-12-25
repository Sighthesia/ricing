#pragma once

#include "lock.h"
#include "lock_protocol.h"
#include "panel.h"
#include "style.h"
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <functional>
#include <nlohmann/json.hpp>
#include <poll.h>
#include <spawn.h>
#include <string>
#include <string_view>
#include <sys/socket.h>
#include <unistd.h>
#include <unordered_map>

extern char **environ;

// Shell-side client for the detached afloat-native-lock daemon.
// Closing or destroying this client NEVER signals or stops the daemon, so
// shell restarts, crashes, and upgrades cannot drop an active session lock.
class LockClient {
  public:
    std::function<void(bool active, bool photograph)> onStandby;
    std::function<void(bool active, bool locked, bool holds)> onState;

    LockClient() = default;
    ~LockClient() { disconnect(); }
    LockClient(const LockClient &) = delete;
    LockClient &operator=(const LockClient &) = delete;

    bool active() const { return active_; }
    bool locked() const { return locked_; }
    bool holdsDesktop() const { return holds_; }
    bool connected() const { return fd_ >= 0; }
    int fd() const { return fd_; }

    int timeoutMs() const {
        if (fd_ >= 0)
            return -1;
        if (!nextConnectAt_)
            return -1;
        const long long now = micros();
        return now >= nextConnectAt_ ? 0 : int((nextConnectAt_ - now + 999) / 1000);
    }

    void start() {
        if (!tryConnect())
            ensureDaemon();
    }

    void setBackdrop(const LockScreen::Backdrop &b) {
        nlohmann::json doc = {
            {"light", b.light},
            {"adapt", b.adapt},
            {"flashGlow", b.flashGlow},
            {"lockClockAutoPlacement", b.lockClockAutoPlacement},
            {"wallpaper", b.wallpaper},
            {"monoFontFamily", b.monoFontFamily},
            {"uiFontFamily", b.uiFontFamily},
            {"reducedMotion", lazer::reducedMotion()},
            {"palette", lockproto::encodePalette(b.palette)},
        };
        lastBackdrop_ = "backdrop " + doc.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) + "\n";
        if (fd_ >= 0)
            queueLine(lastBackdrop_);
    }

    void sendStandbyClear() {
        if (fd_ >= 0)
            queueLine("standby_clear\n");
    }

    void addPoll(std::vector<pollfd> &fds) const {
        if (fd_ < 0)
            return;
        short ev = POLLIN;
        if (!outBuf_.empty())
            ev |= POLLOUT;
        fds.push_back({fd_, ev, 0});
    }

    void tick() {
        if (fd_ < 0 && nextConnectAt_ && micros() >= nextConnectAt_)
            tryConnect();
        if (fd_ >= 0 && !outBuf_.empty())
            flushWrite();
    }

    void dispatch(const std::vector<pollfd> &fds) {
        if (fd_ < 0)
            return;
        for (const auto &p : fds) {
            if (p.fd != fd_)
                continue;
            if (p.revents & POLLOUT)
                flushWrite();
            if (fd_ >= 0 && (p.revents & (POLLIN | POLLHUP | POLLERR)))
                readAvailable();
            break;
        }
    }

    // Synchronous bounded request used for lock IPC (lock/unlock/isLocked).
    // Returns "ok", "ok <detail>", or "error <code>".
    std::string request(std::string_view cmd, int timeoutMs = 1500) {
        if (fd_ < 0) {
            if (!tryConnect()) {
                ensureDaemon();
                const long long deadline = micros() + 1000LL * timeoutMs;
                while (fd_ < 0 && micros() < deadline) {
                    if (tryConnect())
                        break;
                    usleep(20000);
                }
            }
            if (fd_ < 0)
                return "error unavailable";
        }
        const uint64_t id = ++nextReqId_;
        const std::string line = "req " + std::to_string(id) + " " + std::string(cmd) + "\n";
        queueLine(line);
        flushWrite();
        const long long deadline = micros() + 1000LL * timeoutMs;
        while (fd_ >= 0) {
            if (auto it = acks_.find(id); it != acks_.end()) {
                std::string reply = std::move(it->second);
                acks_.erase(it);
                return reply;
            }
            const long long remUs = deadline - micros();
            if (remUs <= 0)
                break;
            pollfd p{fd_, short(POLLIN | (outBuf_.empty() ? 0 : POLLOUT)), 0};
            const int rc = poll(&p, 1, int((remUs + 999) / 1000));
            if (rc < 0 && errno == EINTR)
                continue;
            if (rc <= 0)
                break;
            if (p.revents & POLLOUT)
                flushWrite();
            if (fd_ >= 0 && (p.revents & (POLLIN | POLLHUP | POLLERR)))
                readAvailable();
        }
        if (auto it = acks_.find(id); it != acks_.end()) {
            std::string reply = std::move(it->second);
            acks_.erase(it);
            return reply;
        }
        return "error unavailable";
    }

  private:
    int fd_ = -1;
    long long nextConnectAt_ = 0;
    uint64_t nextReqId_ = 0;
    std::string inBuf_;
    std::string outBuf_;
    std::string lastBackdrop_;
    std::unordered_map<uint64_t, std::string> acks_;
    bool active_ = false;
    bool locked_ = false;
    bool holds_ = false;
    bool standby_ = false;

    static std::string daemonPath() {
        namespace fs = std::filesystem;
        std::error_code ec;
        const auto self = fs::read_symlink("/proc/self/exe", ec);
        if (ec)
            return {};
        const auto candidate = self.parent_path() / "afloat-native-lock";
        if (access(candidate.c_str(), X_OK) == 0)
            return candidate.string();
        return {};
    }

    void ensureDaemon() {
        const std::string bin = daemonPath();
        if (bin.empty()) {
            trace("lock_daemon_missing");
            return;
        }
        const char *rt = std::getenv("XDG_RUNTIME_DIR");
        const std::string logPath = (rt && *rt == '/') ? (std::string(rt) + "/afloat-native-lock.log")
                                                       : std::string("/tmp/afloat-native-lock.log");
        posix_spawn_file_actions_t fa;
        posix_spawn_file_actions_init(&fa);
        posix_spawn_file_actions_addopen(&fa, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
        posix_spawn_file_actions_addopen(&fa, STDOUT_FILENO, logPath.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0600);
        posix_spawn_file_actions_addopen(&fa, STDERR_FILENO, logPath.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0600);
        posix_spawnattr_t attr;
        posix_spawnattr_init(&attr);
        posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSID);
        char *argv[] = {const_cast<char *>(bin.c_str()), nullptr};
        pid_t pid = -1;
        const int rc = posix_spawn(&pid, bin.c_str(), &fa, &attr, argv, environ);
        posix_spawnattr_destroy(&attr);
        posix_spawn_file_actions_destroy(&fa);
        if (rc == 0)
            trace("lock_daemon_spawn", "pid=%d", int(pid));
        else
            trace("lock_daemon_spawn_failed", "errno=%d", rc);
    }

    bool tryConnect() {
        try {
            const auto addr = lockproto::endpoint();
            int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
            if (s < 0)
                return false;
            if (connect(s, reinterpret_cast<const sockaddr *>(&addr), sizeof(addr)) < 0 && errno != EINPROGRESS) {
                close(s);
                nextConnectAt_ = micros() + 250000;
                return false;
            }
            fd_ = s;
            nextConnectAt_ = 0;
            inBuf_.clear();
            outBuf_.clear();
            queueLine("hello\n");
            if (!lastBackdrop_.empty())
                queueLine(lastBackdrop_);
            flushWrite();
            trace("lock_client_connected");
            return true;
        } catch (...) {
            nextConnectAt_ = micros() + 1000000;
            return false;
        }
    }

    void disconnect() {
        if (fd_ >= 0) {
            close(fd_);
            fd_ = -1;
        }
        inBuf_.clear();
        outBuf_.clear();
        nextConnectAt_ = micros() + 500000;
        // Clear standby only if daemon exited cleanly; if we are reconnecting
        // during a live lock, daemon immediately re-sends state+standby on hello.
    }

    void queueLine(const std::string &line) {
        if (outBuf_.size() + line.size() > 65536)
            return;
        outBuf_.append(line);
    }

    void flushWrite() {
        while (fd_ >= 0 && !outBuf_.empty()) {
            const ssize_t n = send(fd_, outBuf_.data(), outBuf_.size(), MSG_NOSIGNAL);
            if (n > 0) {
                outBuf_.erase(0, size_t(n));
                continue;
            }
            if (n < 0 && errno == EINTR)
                continue;
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
                return;
            disconnect();
            return;
        }
    }

    void readAvailable() {
        char buf[8192];
        while (fd_ >= 0) {
            const ssize_t n = recv(fd_, buf, sizeof(buf), 0);
            if (n > 0) {
                inBuf_.append(buf, size_t(n));
                size_t pos = 0;
                while (true) {
                    const size_t nl = inBuf_.find('\n', pos);
                    if (nl == std::string::npos)
                        break;
                    handleLine(std::string_view(inBuf_).substr(pos, nl - pos));
                    pos = nl + 1;
                }
                if (pos > 0)
                    inBuf_.erase(0, pos);
                if (inBuf_.size() > 65536)
                    inBuf_.clear();
                continue;
            }
            if (n < 0 && errno == EINTR)
                continue;
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
                return;
            const bool hadStandby = standby_;
            disconnect();
            if (hadStandby) {
                standby_ = active_ = locked_ = holds_ = false;
                if (onStandby)
                    onStandby(false, false);
                if (onState)
                    onState(false, false, false);
            }
            return;
        }
    }

    void handleLine(std::string_view line) {
        if (line.starts_with("state ")) {
            int a = 0, l = 0, h = 0;
            if (std::sscanf(std::string(line).c_str(), "state %d %d %d", &a, &l, &h) == 3) {
                active_ = a != 0;
                locked_ = l != 0;
                holds_ = h != 0;
                if (onState)
                    onState(active_, locked_, holds_);
            }
            return;
        }
        if (line.starts_with("standby ")) {
            int a = 0, p = 0;
            if (std::sscanf(std::string(line).c_str(), "standby %d %d", &a, &p) == 2) {
                standby_ = a != 0;
                if (onStandby)
                    onStandby(standby_, p != 0);
            }
            return;
        }
        if (line.starts_with("ack ")) {
            line.remove_prefix(4);
            const size_t sp = line.find(' ');
            if (sp == std::string_view::npos)
                return;
            const uint64_t id = std::strtoull(std::string(line.substr(0, sp)).c_str(), nullptr, 10);
            acks_[id] = std::string(line.substr(sp + 1));
        }
    }
};
