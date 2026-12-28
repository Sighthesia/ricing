#pragma once
#include "device_state.h"
#include <cstdint>
#include <memory>
#include <string>

// Standalone-mode device backend. Constructed only when the shell owns its own
// services (!config.managed). A single worker thread gathers brightness,
// UPower/logind, NetworkManager and BlueZ state through bounded child
// processes and publishes immutable snapshots over eventfds.
class Devices {
  public:
    explicit Devices(int brightnessStep = 5);
    ~Devices();
    Devices(const Devices &) = delete;
    Devices &operator=(const Devices &) = delete;

    // Wayland thread only: poll fd for POLLIN, then drain() consumes it.
    int fd = -1;
    uint64_t revision = 0;
    DeviceState state;

    void drain();
    void setBrightness(int percent);
    void toggleLid();
    void refreshBatteryDetails();
    void setBatteryHistorySpan(int seconds);
    void setChargeThresholdEnabled(bool enabled);
    void setChargeLimitPercent(int percent);
    void setChargeSchedule(bool enabled, std::string start, std::string end);
    void setPowerProfile(std::string profile);
    void setPowerKeepOnReboot(bool keep);
    void syncPowerSettings();
    void notifyOutputsChanged();

    void toggleWifi();
    void scanWifi();
    void connectWifi(std::string ssid, std::string password = {}, bool hidden = false);
    void disconnectWifi(std::string ssid);
    void forgetWifi(std::string ssid);
    void clearWifiError();
    void toggleConnection(std::string uuid, bool activate);
    void updateProfile(std::string uuid, bool autoconnect, std::string ip4Method, std::string addresses,
                       std::string gateway, std::string dns);
    void deleteProfile(std::string uuid);

    void toggleBluetooth();
    void scanBluetooth();
    void toggleBluetoothDevice(std::string address);
    void pairBluetoothDevice(std::string address);
    void setBluetoothDiscoverable(bool enabled);
    void setBluetoothTrusted(std::string address, bool trusted);
    void setBluetoothBlocked(std::string address, bool blocked);
    void setBluetoothAlias(std::string address, std::string alias);
    void forgetBluetoothDevice(std::string address);

  private:
    struct Backend;
    std::unique_ptr<Backend> backend;
};
