#pragma once
#include <gio/gdesktopappinfo.h>
#include <memory>
#include <string>
#include <thread>
#include <vector>
#include <unordered_map>
#include <atomic>

struct App {
    std::shared_ptr<GAppInfo> info;
    std::string id, title, comment, search, sortKey, icon;
    int category = 0;
    int launches = 0;
    long lastUsed = 0;
};

std::string fold(const std::string &text);
std::string normalizedText(const std::string &text);
std::string categoryIcon(int index);

// Only the worker touches pending until the release/acquire handoff. The
// eventfd wakes poll even if no surfaces or frame callbacks exist.
class AppIndex {
  public:
    AppIndex();
    ~AppIndex();
    void refresh(bool includeTrayIcons = false);
    void collect();
    int fd;
    bool loaded = false, failed = false, managed = false, railExpanded = true;
    bool setRanks(const std::string &snapshot);
    bool setCommands(const std::string &snapshot);
    std::vector<App> commands;
    std::vector<App> apps;
    std::string iconPath(const std::string &name) const;

  private:
    std::string ranks;
    std::jthread worker;
    std::atomic<bool> ready{false};
    std::vector<App> pending;
    std::unordered_map<std::string, std::string> iconPaths, pendingIcons;
    bool pendingFailure = false;
};
