#pragma once

#include <charconv>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <string_view>

// stdin is ordered, private to one child, and discarded on process restart.
// Legacy hosts acknowledge "ready" with a bare '+'. New ones append a
// generation line, then a strictly increasing revision for each command.
class HostBridge {
    unsigned generation = 0;
    unsigned revision = 0;
    std::string pending;
    bool dropping = false;

    static bool number(std::string_view text, unsigned &out) {
        auto end = text.data() + text.size();
        auto result = std::from_chars(text.data(), end, out);
        return result.ec == std::errc{} && result.ptr == end && out != 0;
    }

    void receive(std::string &line, auto &apply) {
        if (!generation && line.starts_with("v1:")) {
            unsigned id{};
            if (!number(std::string_view(line).substr(3), id))
                throw std::runtime_error("invalid host generation");
            generation = id;
            return;
        }
        if (!generation) {
            apply(line);
            return;
        }

        const auto separator = line.find(':');
        unsigned current{};
        if (separator == line.npos || !number(std::string_view(line).substr(0, separator), current) ||
            current <= revision) {
            fprintf(stderr, "native bridge: stale or malformed revision\n");
            return;
        }
        revision = current;
        line.erase(0, separator + 1);
        const bool accepted = apply(line);
        printf("%s:%u:%u\n", accepted ? "ack" : "reject", generation, revision);
        fflush(stdout);
    }

  public:
    void feed(std::string_view bytes, auto &&apply) {
        while (!bytes.empty()) {
            const auto end = bytes.find('\n');
            if (!dropping) {
                pending.append(bytes.substr(0, end));
                // Only bounded snapshots may exceed a normal control line.
                std::string_view body(pending);
                if (generation && body.find(':') != body.npos)
                    body.remove_prefix(body.find(':') + 1);
                const size_t limit = body.starts_with("ranks:") ? 4 * 1024 * 1024 :
                                     body.starts_with("prefs:") ? 512 * 1024 :
                                     body.starts_with("bar-layout:") || body.starts_with("bar-fullscreen:") ||
                                     body.starts_with("bar-devices:") || body.starts_with("bar-hint:") ||
                                     body.starts_with("bar-notices:") || body.starts_with("bar-calendar:") ||
                                     body.starts_with("bar-media:") || body.starts_with("wallpaper:") ||
                                     body.starts_with("palette:") || body.starts_with("config-lease:") ? 64 * 1024 :
                                     body.starts_with("commands:") ? 32 * 1024 :
                                     body.starts_with("cover:") ? 4096 : 256;
                if (pending.size() > limit) {
                    dropping = true;
                    pending.clear();
                    fprintf(stderr, "native bridge: discarded oversized line\n");
                    if (generation) {
                        printf("oversize:%u\n", generation);
                        fflush(stdout);
                    }
                }
            }
            if (end == bytes.npos)
                return;
            if (!dropping)
                receive(pending, apply);
            pending.clear();
            dropping = false;
            bytes.remove_prefix(end + 1);
        }
    }
};
