#include "launch_history.h"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <glib.h>
#include <limits>
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <system_error>

namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;

namespace {
enum class LoadState { Missing, Loaded, Invalid };

struct Document {
    Json data = Json::object();
    LoadState state = LoadState::Missing;
};

struct RankEntry {
    std::uint64_t count = 0;
    std::int64_t lastUsed = 0;
};

// Match native/config_snapshot.cpp: hash the registered shell entry path rather
// than a resolved symlink or working directory.
fs::path quickHistoryPath() {
    auto file = fs::path(g_get_user_config_dir()) / "quickshell/afloat/shell.qml";
    g_autofree auto *id = g_compute_checksum_for_string(G_CHECKSUM_MD5, file.c_str(), -1);
    if (!id)
        return {};
    return fs::path(g_get_user_cache_dir()) / "quickshell/by-shell" / id / "launch-counts.json";
}

fs::path nativeHistoryPath() {
    if (const char *dir = g_getenv("AFLOAT_STATE_DIR"); dir && *dir)
        return fs::path(dir) / "launch-history.json";
    return fs::path(g_get_user_state_dir()) / "afloat/native/launch-history.json";
}

std::optional<std::uint64_t> parseNonNegativeU64(const Json &value) {
    if (value.is_number_unsigned())
        return value.get<std::uint64_t>();
    if (value.is_number_integer()) {
        const auto n = value.get<std::int64_t>();
        if (n >= 0)
            return static_cast<std::uint64_t>(n);
    }
    return std::nullopt;
}

std::optional<std::int64_t> parseTimestamp(const Json &value) {
    constexpr auto kMaxMs = std::numeric_limits<std::int64_t>::max();
    if (value.is_number_unsigned()) {
        const auto n = value.get<std::uint64_t>();
        return n > static_cast<std::uint64_t>(kMaxMs) ? kMaxMs : static_cast<std::int64_t>(n);
    }
    if (value.is_number_integer()) {
        const auto n = value.get<std::int64_t>();
        if (n >= 0)
            return n;
    }
    return std::nullopt;
}

std::uint64_t saturateAddU64(std::uint64_t a, std::uint64_t b) {
    constexpr auto kMax = std::numeric_limits<std::uint64_t>::max();
    return a > kMax - b ? kMax : a + b;
}

int saturateToInt(std::uint64_t n) {
    constexpr auto kMax = std::numeric_limits<int>::max();
    return n > static_cast<std::uint64_t>(kMax) ? kMax : static_cast<int>(n);
}

// Never log raw entry IDs or user paths.
Document readDocument(const fs::path &file, bool followSymlinks, const char *label) {
    if (file.empty())
        return {Json::object(), LoadState::Invalid};
    std::error_code ec;
    const auto st = fs::symlink_status(file, ec);
    if ((!ec && st.type() == fs::file_type::not_found) || ec == std::errc::no_such_file_or_directory)
        return {Json::object(), LoadState::Missing};
    bool regular = false;
    if (!ec) {
        if (st.type() == fs::file_type::regular)
            regular = true;
        else if (followSymlinks && st.type() == fs::file_type::symlink)
            regular = fs::is_regular_file(file, ec) && !ec;
    }
    if (regular) {
        std::ifstream stream(file, std::ios::binary);
        if (stream) {
            auto value = Json::parse(stream, nullptr, false);
            if (value.is_object() && !stream.bad())
                return {std::move(value), LoadState::Loaded};
        }
    }
    std::fprintf(stderr, "history: cannot read %s as a JSON object\n", label);
    return {Json::object(), LoadState::Invalid};
}

bool validateNativeDocument(const Json &doc) {
    if (!doc.is_object())
        return false;
    if (auto it = doc.find("launchCounts"); it != doc.end()) {
        if (!it->is_object())
            return false;
        for (const auto &[id, value] : it->items()) {
            (void)id;
            if (!parseNonNegativeU64(value))
                return false;
        }
    }
    if (auto it = doc.find("lastLaunches"); it != doc.end()) {
        if (!it->is_object())
            return false;
        for (const auto &[id, value] : it->items()) {
            (void)id;
            if (!parseTimestamp(value))
                return false;
        }
    }
    return true;
}

void mergeDocument(const Json &doc, std::map<std::string, RankEntry> &merged, const char *label) {
    if (auto it = doc.find("launchCounts"); it != doc.end()) {
        if (it->is_object()) {
            for (const auto &[id, value] : it->items()) {
                if (id.empty())
                    continue;
                if (const auto count = parseNonNegativeU64(value))
                    merged[id].count = saturateAddU64(merged[id].count, *count);
            }
        } else {
            std::fprintf(stderr, "history: invalid launchCounts in %s\n", label);
        }
    }
    if (auto it = doc.find("lastLaunches"); it != doc.end()) {
        if (it->is_object()) {
            for (const auto &[id, value] : it->items()) {
                if (id.empty())
                    continue;
                if (const auto ms = parseTimestamp(value)) {
                    auto &slot = merged[id].lastUsed;
                    slot = std::max(slot, *ms);
                }
            }
        } else {
            std::fprintf(stderr, "history: invalid lastLaunches in %s\n", label);
        }
    }
}
} // namespace

std::string LaunchHistory::snapshot() {
    std::map<std::string, RankEntry> merged;

    if (const auto quick = readDocument(quickHistoryPath(), true, "launch-counts.json");
        quick.state == LoadState::Loaded)
        mergeDocument(quick.data, merged, "launch-counts.json");

    if (const auto native = readDocument(nativeHistoryPath(), false, "launch-history.json");
        native.state == LoadState::Loaded)
        mergeDocument(native.data, merged, "launch-history.json");

    nlohmann::json result = nlohmann::json::object();
    for (const auto &[id, entry] : merged) {
        if (entry.count == 0 && entry.lastUsed == 0)
            continue;
        result[id] = nlohmann::json::array({saturateToInt(entry.count), entry.lastUsed});
    }
    return result.dump();
}

bool LaunchHistory::record(const std::string &id, long long nowMs) {
    if (id.empty() || !g_utf8_validate(id.data(), static_cast<gssize>(id.size()), nullptr))
        return false;

    const auto path = nativeHistoryPath();
    auto doc = readDocument(path, false, "launch-history.json");
    if (doc.state == LoadState::Invalid)
        return false;
    if (doc.state == LoadState::Loaded && !validateNativeDocument(doc.data)) {
        std::fprintf(stderr, "history: refusing to overwrite malformed launch-history.json\n");
        return false;
    }

    auto &counts = doc.data["launchCounts"];
    if (counts.is_null())
        counts = Json::object();
    std::uint64_t nextCount = 1;
    if (auto it = counts.find(id); it != counts.end()) {
        const auto current = parseNonNegativeU64(*it);
        if (!current)
            return false;
        nextCount = saturateAddU64(*current, 1);
    }
    counts[id] = nextCount;

    const std::int64_t clampedNow = nowMs > 0 ? static_cast<std::int64_t>(nowMs) : 0;
    auto &last = doc.data["lastLaunches"];
    if (last.is_null())
        last = Json::object();
    std::int64_t nextLast = clampedNow;
    if (auto it = last.find(id); it != last.end()) {
        const auto current = parseTimestamp(*it);
        if (!current)
            return false;
        nextLast = std::max(*current, clampedNow);
    }
    last[id] = nextLast;

    const auto parent = path.parent_path();
    if (!parent.empty() && g_mkdir_with_parents(parent.c_str(), 0700) != 0) {
        std::fprintf(stderr, "history: cannot create state directory for launch-history.json\n");
        return false;
    }

    const std::string payload = doc.data.dump() + "\n";
    g_autoptr(GError) error = nullptr;
    if (!g_file_set_contents_full(path.c_str(), payload.data(), static_cast<gssize>(payload.size()),
                                  G_FILE_SET_CONTENTS_CONSISTENT, 0600, &error)) {
        std::fprintf(stderr, "history: cannot write launch-history.json\n");
        return false;
    }
    return true;
}
