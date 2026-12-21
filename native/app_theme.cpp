#include "app_theme.h"
#include "panel.h"
#include "resources.h"
#include <algorithm>
#include <cstdio>
#include <glib.h>
#include <sys/wait.h>

using namespace std;

namespace {
string themeScript() {
    return (resources::root() / "scripts/theming/apply_app_themes.py").string();
}

string homePrefix() {
    const char *value = g_getenv("AFLOAT_APP_THEME_PREFIX");
    return value ? value : "";
}

void appendPrefixArg(vector<string> &args) {
    const string prefix = homePrefix();
    if (!prefix.empty()) {
        args.emplace_back("--home-prefix");
        args.push_back(prefix);
    }
}

vector<string> scriptArgs() {
    return {"python3", "-B", themeScript()};
}
} // namespace

AppThemeService::AppThemeService() : worker_([this] { workerLoop(); }) {}

AppThemeService::~AppThemeService() {
    {
        lock_guard lock(mutex_);
        stopping_ = true;
        pending_.clear();
    }
    cv_.notify_all();
    if (worker_.joinable())
        worker_.join();
}

void AppThemeService::update(const State &state) {
    string fullKey;
    if (state.syncAppThemes && state.paletteReady && !state.mode.empty()) {
        fullKey = state.mode + "|";
        fullKey += state.presetActive ? "preset:" + state.presetScheme : "palette:" + state.palettePath;
        fullKey += state.terminalClearText ? "|clear" : "|dim";
        fullKey += "|r";
        fullKey += to_string(state.paletteRevision);
    }
    if (fullKey != lastFull_) {
        lastFull_ = fullKey;
        if (!fullKey.empty())
            enqueueFull(state);
    }

    const string systemKey = state.syncSystemTheme && !state.mode.empty() ? state.mode : string();
    if (systemKey != lastSystem_) {
        lastSystem_ = systemKey;
        if (!systemKey.empty())
            enqueueSystem(state);
    }

    const string kittyKey = state.mode.empty()
                                ? string()
                                : state.mode + (state.terminalClearText ? "|clear" : "|dim");
    if (!kittySeen_) {
        kittySeen_ = true;
        lastKitty_ = kittyKey;
    } else if (kittyKey != lastKitty_) {
        lastKitty_ = kittyKey;
        if (!kittyKey.empty())
            enqueueKittyText(state);
    }
}

void AppThemeService::enqueueFull(const State &state) {
    vector<string> args = scriptArgs();
    if (state.presetActive) {
        args.emplace_back("--scheme-name");
        args.push_back(state.presetScheme);
    } else {
        args.emplace_back("--palette");
        args.push_back(state.palettePath);
    }
    args.emplace_back("--mode");
    args.push_back(state.mode);
    if (!state.terminalClearText)
        args.emplace_back("--no-terminal-clear-text");
    appendPrefixArg(args);
    enqueue({"full", state.mode, std::move(args)});
}

void AppThemeService::enqueueSystem(const State &state) {
    vector<string> args = scriptArgs();
    args.emplace_back("--mode");
    args.push_back(state.mode);
    args.emplace_back("--only-system-theme");
    appendPrefixArg(args);
    enqueue({"system", state.mode, std::move(args)});
}

void AppThemeService::enqueueKittyText(const State &state) {
    vector<string> args = scriptArgs();
    args.emplace_back("--mode");
    args.push_back(state.mode);
    args.emplace_back("--only-kitty-text");
    if (!state.terminalClearText)
        args.emplace_back("--no-terminal-clear-text");
    appendPrefixArg(args);
    enqueue({"kitty", state.mode, std::move(args)});
}

void AppThemeService::enqueue(Command command) {
    {
        lock_guard lock(mutex_);
        if (stopping_)
            return;
        auto it = find_if(pending_.begin(), pending_.end(),
                          [&](const Command &queued) { return queued.kind == command.kind; });
        if (it != pending_.end())
            *it = std::move(command);
        else
            pending_.push_back(std::move(command));
    }
    cv_.notify_all();
}

void AppThemeService::workerLoop() {
    for (;;) {
        Command command;
        {
            unique_lock lock(mutex_);
            cv_.wait(lock, [this] { return stopping_ || !pending_.empty(); });
            if (stopping_)
                return;
            command = std::move(pending_.front());
            pending_.pop_front();
        }
        run(command);
    }
}

void AppThemeService::run(const Command &command) {
    vector<gchar *> argv;
    argv.reserve(command.argv.size() + 1);
    for (const auto &arg : command.argv)
        argv.push_back(const_cast<gchar *>(arg.c_str()));
    argv.push_back(nullptr);

    // The release bundle is immutable; keep Python from writing __pycache__
    // beside scripts/theming/lib (apply_app_themes spawns the processor too).
    gchar **env = g_get_environ();
    env = g_environ_setenv(env, "PYTHONDONTWRITEBYTECODE", "1", TRUE);

    gchar *out = nullptr;
    gchar *err = nullptr;
    gint status = 0;
    GError *error = nullptr;
    const gboolean spawned = g_spawn_sync(nullptr, argv.data(), env, GSpawnFlags(G_SPAWN_SEARCH_PATH), nullptr,
                                          nullptr, &out, &err, &status, &error);
    g_strfreev(env);
    g_free(out);
    g_free(err);
    if (!spawned) {
        trace("app_theme_failed", "kind=%s reason=spawn", command.kind.c_str());
        if (error)
            g_error_free(error);
        return;
    }
    if (error) {
        g_error_free(error);
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        const int code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
        trace("app_theme_failed", "kind=%s mode=%s rc=%d", command.kind.c_str(), command.mode.c_str(), code);
        return;
    }
    trace("app_theme_done", "kind=%s mode=%s", command.kind.c_str(), command.mode.c_str());
}
