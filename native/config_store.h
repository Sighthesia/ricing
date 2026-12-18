#pragma once
#include <nlohmann/json.hpp>
#include <functional>
#include <string>
#include <string_view>

// Merge writer for the -c afloat configuration bucket. Keeps unknown keys,
// key order, array order and duplicate instance entries; writes a versioned
// backup of the original bytes and replaces the target atomically. Managed
// mode still has Quick as the only writer; this is for standalone/offline use.
class ConfigStore {
  public:
    // Thrown by a mutator to reject the write with a short stable reason.
    struct MutationRejected {
        std::string reason;
    };
    struct Result {
        bool ok = false;
        int code = 0;
        bool created = false;
        std::string backup;
        std::string error;
    };
    static Result set(std::string_view file, std::string_view path, std::string_view jsonText);
    static Result update(std::string_view file, const std::function<void(nlohmann::ordered_json &)> &mutate);
    static int cli(const char *file, const char *path, const char *jsonText);
};
