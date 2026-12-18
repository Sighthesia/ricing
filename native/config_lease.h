#pragma once
#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <string_view>

namespace lazer {
// Managed config write handoff (config-lease:2). One short-lived lease per
// domain action: acquire, wait for the host to pause its writer/watch, apply
// through ConfigStore, then release. Without a host ready line nothing is
// requested and callers keep their legacy intent path.
class ConfigLease {
  public:
    enum class Domain { Settings, Layout };
    using Apply = std::function<bool()>;
    using Fallback = std::function<void()>;

    static constexpr const char *name(Domain domain) { return domain == Domain::Settings ? "settings" : "layout"; }

    void enableV2();
    bool ready() const { return v2; }
    bool request(Domain domain, Apply apply, Fallback fallback = {});
    void handleGranted(Domain domain);
    void handleDenied(Domain domain);

  private:
    struct Pending {
        Apply apply;
        Fallback fallback;
    };
    struct Slot {
        std::deque<Pending> queue;
        uint64_t timer = 0;
        bool requesting = false;
    };
    void start(Slot &slot, Domain domain);
    void timeout(Slot &slot, Domain domain);
    static void send(std::string_view line);

    bool v2 = false;
    Slot settings, layout;
    Slot &slotFor(Domain domain) { return domain == Domain::Settings ? settings : layout; }
};
} // namespace lazer
