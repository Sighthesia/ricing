#pragma once
#include <filesystem>
#include <nlohmann/json.hpp>

// Keep source objects separate from the projected UI. In particular, projecting
// a layout must never sort the source array or discard disabled/unknown entries.
struct ConfigSnapshot {
    struct Document {
        nlohmann::ordered_json data = nlohmann::ordered_json::object();
        enum State { Missing, Loaded, Invalid } state = Missing;
        const char *status() const;
    };
    Document settings, layout, launcher;
    static std::filesystem::path directory();
    static ConfigSnapshot read();
    static int stage(const char *destination);
    static bool readRail();
    bool railExpanded() const;
    bool valid() const;
    int inspect() const;
};
