#include "session_actions.h"
#include "panel.h"

#include <cstdlib>
#include <fcntl.h>
#include <glib.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

using namespace std;

namespace {
string sessionId() {
    const char *id = g_getenv("XDG_SESSION_ID");
    return id ? id : "";
}
} // namespace

bool SessionActions::known(const string &action) {
    return action == "logout" || action == "suspend" || action == "reboot" || action == "shutdown";
}

bool SessionActions::available(const string &action) {
    return known(action) && (action != "logout" || !sessionId().empty());
}

string SessionActions::label(const string &action) {
    if (action == "logout")
        return "注销";
    if (action == "suspend")
        return "挂起";
    if (action == "reboot")
        return "重启";
    if (action == "shutdown")
        return "关机";
    return action;
}

string SessionActions::commandLine(const string &action) {
    if (action == "logout")
        return "loginctl terminate-session " + sessionId();
    if (action == "suspend")
        return "systemctl suspend";
    if (action == "reboot")
        return "systemctl reboot";
    if (action == "shutdown")
        return "systemctl poweroff";
    return {};
}

bool SessionActions::execute(const string &action) {
    if (running() || !available(action))
        return false;
    result.clear();
    error.clear();
    current = action;
    last = action;
    spawnFailed = false;

    string program;
    vector<string> args;
    if (action == "logout") {
        program = "loginctl";
        args = {"terminate-session", sessionId()};
    } else if (action == "suspend") {
        program = "systemctl";
        args = {"suspend"};
    } else if (action == "reboot") {
        program = "systemctl";
        args = {"reboot"};
    } else {
        program = "systemctl";
        args = {"poweroff"};
    }
    vector<char *> argv;
    argv.reserve(args.size() + 2);
    argv.push_back(const_cast<char *>(program.c_str()));
    for (auto &arg : args)
        argv.push_back(const_cast<char *>(arg.c_str()));
    argv.push_back(nullptr);

    // Same stdin/out/err isolation Quick's Process gives the action: a failing
    // command must not write into our trace stream or block on a terminal.
    posix_spawn_file_actions_t files;
    posix_spawn_file_actions_init(&files);
    posix_spawn_file_actions_addopen(&files, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_addopen(&files, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addopen(&files, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
    pid_t spawned = -1;
    const int rc = posix_spawnp(&spawned, program.c_str(), &files, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&files);
    if (rc != 0 || spawned <= 0) {
        pid = -1;
        spawnFailed = true;
        trace("session_action", "action=%s cmd=%s spawn_error=%d", action.c_str(), commandLine(action).c_str(), rc);
        return true;
    }
    pid = spawned;
    trace("session_action", "action=%s cmd=%s pid=%d", action.c_str(), commandLine(action).c_str(), int(pid));
    return true;
}

void SessionActions::tick() {
    if (spawnFailed) {
        spawnFailed = false;
        finish(false, -1);
        return;
    }
    if (pid <= 0)
        return;
    int status = 0;
    const pid_t done = waitpid(pid, &status, WNOHANG);
    if (done == 0)
        return;
    const int code = done > 0 && WIFEXITED(status) ? WEXITSTATUS(status) : (done < 0 ? -1 : 128 + WTERMSIG(status));
    pid = -1;
    finish(done > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0, code);
}

void SessionActions::finish(bool ok, int code) {
    const string action = current;
    current.clear();
    if (ok) {
        result = "已请求 " + label(action);
        error.clear();
    } else {
        error = "会话操作失败";
        result.clear();
    }
    ++finishedSerial;
    trace("session_action_done", "action=%s ok=%d code=%d", action.c_str(), ok ? 1 : 0, code);
    if (onFinished)
        onFinished(action, ok);
}
