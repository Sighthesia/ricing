#include "config_store.h"
#include "config_snapshot.h"
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <glib.h>
#include <optional>
#include <stdexcept>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;

namespace {
constexpr size_t keepBackups = 10;

struct Failure {
    std::string reason;
    int code = 1;
};

struct Segment {
    bool index = false;
    size_t value = 0;
    std::string key;
};

std::optional<std::string> fileNameOf(std::string_view name) {
    if (name == "settings")
        return "settings.json";
    if (name == "layout")
        return "layout.json";
    if (name == "launcher")
        return "launcher.json";
    return std::nullopt;
}

std::string displayName(std::string_view name) {
    std::string out;
    for (char c : name) {
        if (out.size() >= 40)
            break;
        const bool safe = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' ||
                          c == '_' || c == '-';
        out.push_back(safe ? c : '?');
    }
    return out.empty() ? "config" : out;
}

bool parsePath(std::string_view text, std::vector<Segment> &out) {
    if (text.empty())
        return false;
    size_t i = 0;
    while (i < text.size()) {
        if (text[i] == '.')
            return false;
        const size_t start = i;
        while (i < text.size() && text[i] != '.' && text[i] != '[' && text[i] != ']')
            ++i;
        if (i == start)
            return false;
        out.push_back({false, 0, std::string(text.substr(start, i - start))});
        while (i < text.size() && text[i] == '[') {
            const size_t close = text.find(']', i + 1);
            if (close == std::string_view::npos)
                return false;
            const auto digits = text.substr(i + 1, close - i - 1);
            if (digits.empty() || digits.size() > 9)
                return false;
            size_t value = 0;
            for (char c : digits) {
                if (c < '0' || c > '9')
                    return false;
                value = value * 10 + size_t(c - '0');
            }
            out.push_back({true, value, {}});
            i = close + 1;
        }
        if (i < text.size()) {
            if (text[i] != '.')
                return false;
            ++i;
            if (i == text.size())
                return false;
        }
    }
    return !out.empty();
}

void setPath(Json &root, const std::vector<Segment> &segments, Json value) {
    Json *current = &root;
    for (size_t i = 0; i < segments.size(); ++i) {
        const auto &segment = segments[i];
        const bool last = i + 1 == segments.size();
        if (segment.index) {
            if (!current->is_array())
                throw Failure{"path type mismatch", 2};
            if (segment.value >= current->size())
                throw Failure{"index out of range", 2};
            if (last) {
                (*current)[segment.value] = std::move(value);
                return;
            }
            current = &(*current)[segment.value];
        } else {
            if (!current->is_object())
                throw Failure{"path type mismatch", 2};
            if (last) {
                (*current)[segment.key] = std::move(value);
                return;
            }
            auto it = current->find(segment.key);
            if (it == current->end()) {
                const bool nextIndex = segments[i + 1].index;
                it = current->emplace(segment.key, nextIndex ? Json::array() : Json::object()).first;
            }
            current = &(*it);
        }
    }
}

void writeAll(int fd, const char *data, size_t size) {
    size_t offset = 0;
    while (offset < size) {
        const ssize_t written = ::write(fd, data + offset, size - offset);
        if (written < 0) {
            if (errno == EINTR)
                continue;
            throw Failure{"write failed", 1};
        }
        if (written == 0)
            throw Failure{"write failed", 1};
        offset += size_t(written);
    }
}

void syncDir(const fs::path &dir) {
    const int fd = ::open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0)
        return;
    ::fsync(fd);
    ::close(fd);
}

void readExisting(const fs::path &file, bool &exists, std::string &bytes, mode_t &mode) {
    exists = false;
    bytes.clear();
    mode = 0600;
    struct stat status{};
    if (::lstat(file.c_str(), &status) != 0) {
        if (errno == ENOENT)
            return;
        throw Failure{"cannot read", 1};
    }
    if (S_ISLNK(status.st_mode))
        throw Failure{"symlink refused", 1};
    if (!S_ISREG(status.st_mode))
        throw Failure{"not a regular file", 1};
    const int fd = ::open(file.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0)
        throw Failure{"cannot read", 1};
    struct stat opened{};
    if (::fstat(fd, &opened) != 0 || !S_ISREG(opened.st_mode)) {
        ::close(fd);
        throw Failure{"not a regular file", 1};
    }
    mode = opened.st_mode & 0777;
    char buffer[65536];
    for (;;) {
        const ssize_t got = ::read(fd, buffer, sizeof(buffer));
        if (got < 0) {
            if (errno == EINTR)
                continue;
            ::close(fd);
            throw Failure{"cannot read", 1};
        }
        if (got == 0)
            break;
        bytes.append(buffer, size_t(got));
    }
    ::close(fd);
    exists = true;
}

bool backupVersion(const std::string &name, const std::string &file, unsigned long long &version) {
    const std::string prefix = file + ".v";
    const std::string suffix = ".bak";
    if (name.size() <= prefix.size() + suffix.size() || !name.starts_with(prefix) || !name.ends_with(suffix))
        return false;
    const std::string digits = name.substr(prefix.size(), name.size() - prefix.size() - suffix.size());
    if (digits.size() < 4 || digits.size() > 12)
        return false;
    unsigned long long value = 0;
    for (char c : digits) {
        if (c < '0' || c > '9')
            return false;
        value = value * 10 + unsigned(c - '0');
        if (value > 4294967295ULL)
            return false;
    }
    version = value;
    return true;
}

void pruneBackups(const fs::path &dir, const std::string &file) {
    const fs::path backups = dir / "backups";
    std::vector<unsigned long long> versions;
    std::error_code error;
    for (const auto &entry : fs::directory_iterator(backups, error)) {
        unsigned long long version = 0;
        if (backupVersion(entry.path().filename().string(), file, version))
            versions.push_back(version);
    }
    if (versions.size() <= keepBackups)
        return;
    std::sort(versions.begin(), versions.end(), std::greater<unsigned long long>());
    for (size_t i = keepBackups; i < versions.size(); ++i) {
        char name[128];
        std::snprintf(name, sizeof(name), "%s.v%04llu.bak", file.c_str(), versions[i]);
        std::error_code ignored;
        fs::remove(backups / name, ignored);
    }
}

std::string writeBackup(const fs::path &dir, const std::string &file, const std::string &bytes) {
    const fs::path backups = dir / "backups";
    if (g_mkdir_with_parents(backups.c_str(), 0700) != 0)
        throw Failure{"backup failed", 1};
    unsigned long long maxVersion = 0;
    {
        std::error_code error;
        for (const auto &entry : fs::directory_iterator(backups, error)) {
            unsigned long long version = 0;
            if (backupVersion(entry.path().filename().string(), file, version))
                maxVersion = std::max(maxVersion, version);
        }
    }
    for (int attempt = 0; attempt < 100; ++attempt) {
        ++maxVersion;
        char name[128];
        std::snprintf(name, sizeof(name), "%s.v%04llu.bak", file.c_str(), maxVersion);
        const fs::path path = backups / name;
        const int fd = ::open(path.c_str(), O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0600);
        if (fd < 0) {
            if (errno == EEXIST)
                continue;
            throw Failure{"backup failed", 1};
        }
        try {
            writeAll(fd, bytes.data(), bytes.size());
            if (::fsync(fd) != 0)
                throw Failure{"backup failed", 1};
            ::close(fd);
        } catch (...) {
            ::close(fd);
            ::unlink(path.c_str());
            throw;
        }
        syncDir(backups);
        return "backups/" + std::string(name);
    }
    throw Failure{"backup failed", 1};
}

void writeAtomic(const fs::path &dir, const fs::path &target, const std::string &bytes, mode_t mode) {
    const std::string pattern = (dir / ".afloat-config-XXXXXX").string();
    std::vector<char> buffer(pattern.begin(), pattern.end());
    buffer.push_back('\0');
    const int fd = ::mkstemp(buffer.data());
    if (fd < 0)
        throw Failure{"write failed", 1};
    const std::string temp(buffer.data());
    bool open = true;
    try {
        ::fcntl(fd, F_SETFD, FD_CLOEXEC);
        if (::fchmod(fd, mode) != 0)
            throw Failure{"write failed", 1};
        writeAll(fd, bytes.data(), bytes.size());
        if (::fsync(fd) != 0)
            throw Failure{"write failed", 1};
        if (::close(fd) != 0) {
            open = false;
            throw Failure{"write failed", 1};
        }
        open = false;
        if (::rename(temp.c_str(), target.c_str()) != 0)
            throw Failure{"write failed", 1};
        syncDir(dir);
    } catch (...) {
        if (open)
            ::close(fd);
        ::unlink(temp.c_str());
        throw;
    }
}

struct Lock {
    int fd = -1;
    explicit Lock(const fs::path &dir) {
        const fs::path path = dir / ".config-write.lock";
        fd = ::open(path.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
        if (fd < 0)
            throw Failure{"cannot lock", 1};
        while (::flock(fd, LOCK_EX) != 0) {
            if (errno == EINTR)
                continue;
            ::close(fd);
            fd = -1;
            throw Failure{"cannot lock", 1};
        }
    }
    ~Lock() {
        if (fd >= 0)
            ::close(fd);
    }
    Lock(const Lock &) = delete;
    Lock &operator=(const Lock &) = delete;
};
} // namespace

ConfigStore::Result ConfigStore::update(std::string_view file,
                                        const std::function<void(nlohmann::ordered_json &)> &mutate) {
    Result result;
    const auto name = fileNameOf(file);
    if (!name) {
        result.code = 2;
        result.error = "unknown file";
        return result;
    }
    try {
        const fs::path dir = ConfigSnapshot::directory();
        if (g_mkdir_with_parents(dir.c_str(), 0700) != 0 && !fs::is_directory(dir))
            throw Failure{"cannot create directory", 1};
        Lock lock(dir);
        const fs::path target = dir / *name;
        bool exists = false;
        mode_t mode = 0600;
        std::string original;
        readExisting(target, exists, original, mode);
        Json document = Json::object();
        if (exists) {
            document = Json::parse(original, nullptr, false);
            if (document.is_discarded())
                throw Failure{"invalid json", 1};
            if (!document.is_object())
                throw Failure{"not an object", 1};
        }
        if (mutate) {
            try {
                mutate(document);
            } catch (const Failure &) {
                throw;
            } catch (const MutationRejected &rejected) {
                throw Failure{rejected.reason.empty() ? "mutation rejected" : rejected.reason, 2};
            } catch (...) {
                throw Failure{"mutation failed", 1};
            }
        }
        if (!document.is_object())
            throw Failure{"not an object", 1};
        std::string output = document.dump(2);
        output.push_back('\n');
        std::string backup;
        if (exists)
            backup = writeBackup(dir, *name, original);
        writeAtomic(dir, target, output, exists ? mode : 0600);
        if (exists)
            pruneBackups(dir, *name);
        result.ok = true;
        result.created = !exists;
        result.backup = std::move(backup);
    } catch (const Failure &failure) {
        result.ok = false;
        result.code = failure.code;
        result.error = failure.reason;
    } catch (...) {
        result.ok = false;
        result.code = 1;
        result.error = "write failed";
    }
    return result;
}

ConfigStore::Result ConfigStore::set(std::string_view file, std::string_view path, std::string_view jsonText) {
    Result invalid;
    std::vector<Segment> segments;
    if (!parsePath(path, segments)) {
        invalid.code = 2;
        invalid.error = "invalid path";
        return invalid;
    }
    Json value = Json::parse(jsonText, nullptr, false);
    if (value.is_discarded()) {
        invalid.code = 2;
        invalid.error = "invalid json value";
        return invalid;
    }
    return update(file, [&](Json &document) { setPath(document, segments, std::move(value)); });
}

int ConfigStore::cli(const char *file, const char *path, const char *jsonText) {
    const std::string_view requested = file ? file : "";
    const auto result = set(requested, path ? path : "", jsonText ? jsonText : "");
    if (result.ok) {
        const auto name = fileNameOf(requested);
        std::string line = "ok " + name.value_or(displayName(requested));
        if (result.created)
            line += " created=1";
        if (!result.backup.empty())
            line += " backup=" + result.backup;
        std::puts(line.c_str());
        return 0;
    }
    std::fprintf(stderr, "config-store: %s: %s\n", displayName(requested).c_str(), result.error.c_str());
    return result.code ? result.code : 1;
}
