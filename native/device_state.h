#pragma once

#include <algorithm>
#include <cstdint>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <vector>

// Host-published or standalone device snapshots for bar popups and right sidebar.
struct DeviceState {
    struct Brightness {
        bool known = false;
        bool available = false;
        int percent = -1;
        int step = 5;
        std::string device;
        std::string reason;
        bool operator==(const Brightness &) const = default;
    } brightness;

    struct BatteryHistoryPoint {
        int64_t ts = 0;
        double value = 0.0;
        int state = 0; // UPower state: 1=charging, 2=discharging, 4=fully-charged
        bool operator==(const BatteryHistoryPoint &) const = default;
    };

    struct Battery {
        bool known = false;
        bool available = false;
        bool ready = false;
        bool onAcPower = true;
        bool charging = false;
        bool full = false;
        bool pluggedIn = false;
        bool low = false;
        bool critical = false;
        int percent = -1;
        double rateW = 0.0;
        int timeSec = 0;
        bool lidAvailable = false;
        bool lidEnabled = false;
        std::string reason;
        std::string lidReason;
        // System power-profiles-daemon active profile ("power-saver" | "balanced" | "performance").
        bool powerProfileAvailable = false;
        std::string powerProfile;
        // apu-ac-cap governor mode ("auto" | "power-saver" | "performance"); auto follows AC state.
        std::string powerGovernorMode = "auto";
        // Keep the governor mode across reboots (false = reset to auto on boot).
        bool powerKeepOnReboot = false;
        // Extended UPower health & charge-limit telemetry
        std::string upowerPath;
        std::string vendor, model, technology;
        double healthPct = 0.0;
        double energy = 0.0, energyFull = 0.0, energyFullDesign = 0.0;
        double voltage = 0.0, voltageMinDesign = 0.0;
        int cycles = -1;
        bool chargeThresholdSupported = false;
        int chargeThresholdSettingsSupported = 0;
        bool chargeThresholdEnabled = false;
        int chargeStartThreshold = 0;
        int chargeEndThreshold = 0;
        int chargeLimitPercent = 0; // 0 = off, else 60..100
        int chargeDays = 79; // -1: legacy daily protection window
        bool fullOnce = false;
        bool chargeWriteFailed = false;
        bool chargeScheduleEnabled = false;
        std::string chargeScheduleStart = "22:00";
        std::string chargeScheduleEnd = "05:30";
        bool chargeScheduleInWindow = false;
        int historySpanSec = 86400;
        bool historyLoading = false;
        std::vector<BatteryHistoryPoint> history;
        bool operator==(const Battery &) const = default;
    } battery;

    struct WifiEntry {
        std::string ssid;
        int signal = 0;
        bool connected = false;
        bool secured = false;
        bool saved = false;
        std::string rate;
        std::string security;
        bool operator==(const WifiEntry &) const = default;
    };

    struct WiredProfile {
        std::string uuid, name, device;
        std::string ip4Method; // "auto" or "manual"
        std::string addresses, gateway, dns;
        bool active = false;
        bool autoconnect = true;
        bool operator==(const WiredProfile &) const = default;
    };

    struct WiredPort {
        std::string device, state;
        bool carrier = false;
        bool managed = true;
        bool connected = false;
        std::string activeConnection, ip, gateway;
        std::vector<std::string> dns;
        std::vector<WiredProfile> profiles;
        bool operator==(const WiredPort &) const = default;
    };

    struct SavedProfile {
        std::string uuid, name, kind, device; // kind: "wifi", "ethernet", "vpn", "wireguard", etc.
        std::string ip4Method;                // "auto" or "manual"
        std::string addresses, gateway, dns;
        bool active = false;
        bool autoconnect = true;
        bool isVpn = false;
        bool operator==(const SavedProfile &) const = default;
    };

    struct Network {
        bool known = false;
        bool wifiAvailable = false;
        bool wifiEnabled = false;
        bool wifiConnected = false;
        bool ethernetAvailable = false;
        bool ethernetConnected = false;
        bool connecting = false;
        bool scanning = false;
        int signal = 0;
        std::string ethernetName;
        std::string activeSsid;
        std::string connectingTo;
        std::string activeDevice;
        std::string ip;
        std::string gateway;
        std::vector<std::string> dns;
        std::string reason;
        std::string wifiError;
        std::string wifiErrorSsid;
        std::vector<WifiEntry> networks;
        std::vector<WiredPort> wiredPorts;
        std::vector<SavedProfile> savedProfiles;
        bool operator==(const Network &) const = default;
    } network;

    struct BtDevice {
        std::string address;
        std::string name;
        std::string alias;
        bool connected = false;
        bool paired = false;
        bool trusted = false;
        bool blocked = false;
        bool busy = false;
        int battery = -1;
        int rssi = -1000; // dBm, -1000 = unknown
        bool operator==(const BtDevice &) const = default;
    };

    struct Bluetooth {
        bool known = false;
        bool available = false;
        bool enabled = false;
        bool blocked = false;
        bool discoverable = false;
        bool scanning = false;
        std::string adapterPath;
        std::vector<BtDevice> devices;
        std::string reason;
        bool operator==(const Bluetooth &) const = default;
    } bluetooth;

    bool operator==(const DeviceState &) const = default;

    bool parse(std::string_view body) {
        auto data = nlohmann::json::parse(body, nullptr, false);
        if (!data.is_object())
            return false;
        DeviceState next;
        auto boolOf = [](const nlohmann::json &obj, const char *k, bool fb = false) {
            auto it = obj.find(k);
            return it != obj.end() && it->is_boolean() ? it->get<bool>() : fb;
        };
        auto intOf = [](const nlohmann::json &obj, const char *k, int fb = 0) {
            auto it = obj.find(k);
            return it != obj.end() && it->is_number() ? int(it->get<double>()) : fb;
        };
        auto doubleOf = [](const nlohmann::json &obj, const char *k, double fb = 0.0) {
            auto it = obj.find(k);
            return it != obj.end() && it->is_number() ? it->get<double>() : fb;
        };
        auto strOf = [](const nlohmann::json &obj, const char *k) -> std::string {
            auto it = obj.find(k);
            return it != obj.end() && it->is_string() ? it->get<std::string>() : std::string{};
        };

        if (auto it = data.find("brightness"); it != data.end() && it->is_object()) {
            auto &b = next.brightness;
            b.known = true;
            b.available = boolOf(*it, "available");
            b.percent = std::clamp(intOf(*it, "percent", -1), -1, 100);
            b.step = std::clamp(intOf(*it, "step", 5), 1, 25);
            b.device = strOf(*it, "device");
            b.reason = strOf(*it, "reason");
        }
        if (auto it = data.find("battery"); it != data.end() && it->is_object()) {
            auto &b = next.battery;
            b.known = true;
            b.available = boolOf(*it, "available");
            b.ready = boolOf(*it, "ready");
            b.charging = boolOf(*it, "charging");
            b.full = boolOf(*it, "full");
            b.pluggedIn = boolOf(*it, "pluggedIn");
            b.low = boolOf(*it, "low");
            b.critical = boolOf(*it, "critical");
            b.percent = std::clamp(intOf(*it, "percent", -1), -1, 100);
            b.rateW = std::max(0.0, doubleOf(*it, "rateW", 0.0));
            b.timeSec = std::max(0, intOf(*it, "timeSec", 0));
            b.lidAvailable = boolOf(*it, "lidAvailable");
            b.lidEnabled = boolOf(*it, "lidEnabled");
            b.reason = strOf(*it, "reason");
            b.lidReason = strOf(*it, "lidReason");
        }
        if (auto it = data.find("network"); it != data.end() && it->is_object()) {
            auto &n = next.network;
            n.known = true;
            n.wifiAvailable = boolOf(*it, "wifiAvailable");
            n.wifiEnabled = boolOf(*it, "wifiEnabled");
            n.wifiConnected = boolOf(*it, "wifiConnected");
            n.ethernetAvailable = boolOf(*it, "ethernetAvailable");
            n.ethernetConnected = boolOf(*it, "ethernetConnected");
            n.connecting = boolOf(*it, "connecting");
            n.scanning = boolOf(*it, "scanning");
            n.signal = std::clamp(intOf(*it, "signal", 0), 0, 100);
            n.ethernetName = strOf(*it, "ethernetName");
            n.activeSsid = strOf(*it, "activeSsid");
            n.connectingTo = strOf(*it, "connectingTo");
            n.ip = strOf(*it, "ip");
            n.reason = strOf(*it, "reason");
            if (auto list = it->find("networks"); list != it->end() && list->is_array()) {
                for (const auto &entry : *list) {
                    if (!entry.is_object() || n.networks.size() >= 12)
                        break;
                    auto ssid = strOf(entry, "ssid");
                    if (ssid.empty())
                        continue;
                    n.networks.push_back({std::move(ssid), std::clamp(intOf(entry, "signal", 0), 0, 100),
                                          boolOf(entry, "connected"), boolOf(entry, "secured"),
                                          boolOf(entry, "saved")});
                }
            }
        }
        if (auto it = data.find("bluetooth"); it != data.end() && it->is_object()) {
            auto &bt = next.bluetooth;
            bt.known = true;
            bt.available = boolOf(*it, "available");
            bt.enabled = boolOf(*it, "enabled");
            bt.scanning = boolOf(*it, "scanning");
            bt.reason = strOf(*it, "reason");
            if (auto list = it->find("devices"); list != it->end() && list->is_array()) {
                for (const auto &entry : *list) {
                    if (!entry.is_object() || bt.devices.size() >= 12)
                        break;
                    auto addr = strOf(entry, "address");
                    if (addr.empty())
                        continue;
                    bt.devices.push_back({std::move(addr), strOf(entry, "name"), {}, boolOf(entry, "connected"),
                                          boolOf(entry, "paired"), false, false, boolOf(entry, "busy"),
                                          std::clamp(intOf(entry, "battery", -1), -1, 100), -1000});
                }
            }
        }
        *this = std::move(next);
        return true;
    }
};

struct WindowHintState {
    struct Win {
        uint64_t id = 0;
        std::string title;
        std::string appId;
        std::string icon;
        bool focused = false;
        unsigned colIdx = 0;
        unsigned rowIdx = 0;
        bool operator==(const Win &) const = default;
    };
    bool held = false;
    bool ready = false;
    uint64_t revision = 0;
    uint64_t workspaceId = 0;
    int workspaceIndex = -1;
    int activeWorkspacePosition = -1;
    int previousActiveWorkspacePosition = -1;
    int workspaceTransitionRevision = 0;
    int bindToken = 0;
    bool bindIsNavigational = false;
    std::string bindLabel;
    std::string title;
    std::string summary;
    std::vector<Win> previousWindows;
    std::vector<Win> windows;
    std::vector<Win> nextWindows;
    // Ordered list of workspace indices on the active output (indexed by workspace position).
    std::vector<int> workspaceIndices;
    int prevCount = 0;
    int nextCount = 0;

    bool parse(std::string_view body) {
        auto data = nlohmann::json::parse(body, nullptr, false);
        if (!data.is_object() || !data["held"].is_boolean())
            return false;
        WindowHintState next;
        next.held = data["held"].get<bool>();
        auto intOf = [](const nlohmann::json &obj, const char *k, int fb = 0) {
            auto it = obj.find(k);
            return it != obj.end() && it->is_number() ? int(it->get<double>()) : fb;
        };
        auto strOf = [](const nlohmann::json &obj, const char *k) -> std::string {
            auto it = obj.find(k);
            return it != obj.end() && it->is_string() ? it->get<std::string>() : std::string{};
        };
        next.workspaceIndex = intOf(data, "workspaceIndex", -1);
        next.ready = next.workspaceIndex > 0;
        next.activeWorkspacePosition = next.workspaceIndex > 0 ? next.workspaceIndex - 1 : -1;
        next.bindToken = intOf(data, "bindToken", 0);
        next.title = strOf(data, "title");
        next.summary = strOf(data, "summary");
        next.prevCount = std::max(0, intOf(data, "prevCount", 0));
        next.nextCount = std::max(0, intOf(data, "nextCount", 0));
        if (auto list = data.find("windows"); list != data.end() && list->is_array()) {
            for (const auto &entry : *list) {
                if (!entry.is_object() || next.windows.size() >= 64)
                    break;
                uint64_t id = 0;
                if (auto idIt = entry.find("id"); idIt != entry.end()) {
                    if (idIt->is_number_unsigned())
                        id = idIt->get<uint64_t>();
                    else if (idIt->is_number_integer() && idIt->get<int64_t>() > 0)
                        id = uint64_t(idIt->get<int64_t>());
                    else if (idIt->is_string()) {
                        try {
                            id = std::stoull(idIt->get<std::string>());
                        } catch (...) {
                            id = 0;
                        }
                    }
                }
                bool focused = entry.contains("focused") && entry["focused"].is_boolean() && entry["focused"].get<bool>();
                next.windows.push_back(
                    {id, strOf(entry, "title"), strOf(entry, "appId"), strOf(entry, "icon"), focused, 0, 0});
            }
        }
        if (next.workspaceIndex > 0) {
            next.workspaceIndices.assign(size_t(next.workspaceIndex + 1), 0);
            for (int i = 0; i < int(next.workspaceIndices.size()); ++i)
                next.workspaceIndices[size_t(i)] = i + 1;
        }
        *this = std::move(next);
        return true;
    }
};

struct CalendarState {
    struct Event {
        std::string id, date, title, time;
        bool done = false;
        bool readOnly = false;
    };
    struct Weather {
        bool available = false, stale = false;
        float temperature = 0.f;
        std::string condition, location;
    };
    Weather weather;
    std::vector<std::string> zones;
    std::vector<Event> events;
    bool known = false;

    bool parse(std::string_view body) {
        auto data = nlohmann::json::parse(body, nullptr, false);
        if (!data.is_object())
            return false;
        CalendarState next;
        next.known = true;
        auto strOf = [](const nlohmann::json &obj, const char *k) -> std::string {
            auto it = obj.find(k);
            return it != obj.end() && it->is_string() ? it->get<std::string>() : std::string{};
        };
        auto boolOf = [](const nlohmann::json &obj, const char *k, bool fb = false) {
            auto it = obj.find(k);
            return it != obj.end() && it->is_boolean() ? it->get<bool>() : fb;
        };
        if (auto w = data.find("weather"); w != data.end() && w->is_object()) {
            next.weather.available = boolOf(*w, "available");
            next.weather.stale = boolOf(*w, "stale");
            if (auto t = w->find("temperature"); t != w->end() && t->is_number())
                next.weather.temperature = float(t->get<double>());
            next.weather.condition = strOf(*w, "condition");
            next.weather.location = strOf(*w, "location");
        }
        if (auto z = data.find("zones"); z != data.end() && z->is_array()) {
            for (const auto &item : *z) {
                if (next.zones.size() >= 6)
                    break;
                if (item.is_string() && !item.get_ref<const std::string &>().empty())
                    next.zones.push_back(item.get<std::string>());
            }
        }
        if (auto evs = data.find("events"); evs != data.end() && evs->is_array()) {
            for (const auto &item : *evs) {
                if (!item.is_object() || next.events.size() >= 120)
                    break;
                Event e;
                e.id = strOf(item, "id");
                e.date = strOf(item, "date");
                e.title = strOf(item, "title");
                e.time = strOf(item, "time");
                e.done = boolOf(item, "done");
                if (!e.date.empty() && !e.title.empty())
                    next.events.push_back(std::move(e));
            }
        }
        *this = std::move(next);
        return true;
    }
};
