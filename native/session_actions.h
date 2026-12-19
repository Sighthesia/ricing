#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <sys/types.h>

// Runs one session-level command at a time (suspend / reboot / shutdown /
// logout) for the standalone shell. Commands mirror Quick SessionServiceLogic
// exactly and never pass through a shell; the lock screen and the launcher's
// confirmation cover are the only callers. Nothing here can release a lock.
class SessionActions {
  public:
    static bool known(const std::string &action);
    static bool available(const std::string &action);
    static std::string label(const std::string &action);
    static std::string commandLine(const std::string &action);

    bool execute(const std::string &action);
    void tick();
    bool running() const { return !current.empty(); }
    const std::string &runningAction() const { return current; }
    const std::string &resultText() const { return result; }
    const std::string &errorText() const { return error; }
    uint64_t serial() const { return finishedSerial; }
    const std::string &lastAction() const { return last; }
    std::function<void(const std::string &, bool)> onFinished;

  private:
    void finish(bool ok, int code);
    pid_t pid = -1;
    bool spawnFailed = false;
    std::string current, last, result, error;
    uint64_t finishedSerial = 0;
};
