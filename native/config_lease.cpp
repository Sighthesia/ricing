#include "config_lease.h"
#include "core/timer_manager.h"
#include "panel.h"
#include <chrono>
#include <cstdio>

namespace lazer {
void ConfigLease::send(std::string_view line) {
    fwrite(line.data(), 1, line.size(), stdout);
    fputc('\n', stdout);
    fflush(stdout);
}

void ConfigLease::enableV2() {
    if (v2)
        return;
    v2 = true;
    trace("config_lease_v2", "ready=1");
}

bool ConfigLease::request(Domain domain, Apply apply, Fallback fallback) {
    if (!v2)
        return false;
    auto &slot = slotFor(domain);
    if (slot.queue.size() >= 8)
        return false;
    slot.queue.push_back({std::move(apply), std::move(fallback)});
    if (!slot.requesting)
        start(slot, domain);
    return true;
}

void ConfigLease::start(Slot &slot, Domain domain) {
    slot.requesting = true;
    trace("config_lease", "request domain=%s", name(domain));
    send(std::string("config-lease:2:acquire:") + name(domain));
    slot.timer = TimerManager::instance().start(slot.timer, std::chrono::milliseconds(800), [this, domain] {
        timeout(slotFor(domain), domain);
    });
}

void ConfigLease::handleGranted(Domain domain) {
    auto &slot = slotFor(domain);
    if (!slot.requesting) {
        trace("config_lease", "stale_grant domain=%s", name(domain));
        send(std::string("config-lease:2:release:") + name(domain));
        return;
    }
    TimerManager::instance().cancel(slot.timer);
    slot.timer = 0;
    trace("config_lease", "granted domain=%s", name(domain));
    const bool ok = slot.queue.front().apply ? slot.queue.front().apply() : false;
    (void)ok;
    trace("config_lease", "released domain=%s", name(domain));
    send(std::string("config-lease:2:release:") + name(domain));
    slot.requesting = false;
    slot.queue.pop_front();
    if (!slot.queue.empty())
        start(slot, domain);
}

void ConfigLease::handleDenied(Domain domain) {
    auto &slot = slotFor(domain);
    if (!slot.requesting) {
        trace("config_lease", "stale_deny domain=%s", name(domain));
        return;
    }
    TimerManager::instance().cancel(slot.timer);
    slot.timer = 0;
    slot.requesting = false;
    trace("config_lease", "denied domain=%s", name(domain));
    auto fallback = std::move(slot.queue.front().fallback);
    slot.queue.pop_front();
    if (fallback)
        fallback();
    if (!slot.queue.empty())
        start(slot, domain);
}

void ConfigLease::timeout(Slot &slot, Domain domain) {
    if (!slot.requesting)
        return;
    slot.timer = 0;
    slot.requesting = false;
    trace("config_lease", "timeout domain=%s", name(domain));
    send(std::string("config-lease:2:cancel:") + name(domain));
    slot.queue.pop_front();
    if (!slot.queue.empty())
        start(slot, domain);
}
} // namespace lazer
