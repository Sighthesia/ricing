#pragma once
#include <string>

// Standalone launcher history persistence. Merges Quickshell's read-only
// launch-counts.json with the native delta file without mutating Quick's cache.
class LaunchHistory {
  public:
    static std::string snapshot();
    static bool record(const std::string &id, long long nowMs);
};
