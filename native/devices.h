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
    void toggleWifi();
    void scanWifi();
    void connectWifi(std::string ssid, std::string password = {});
    void disconnectWifi(std::string ssid);
    void toggleBluetooth();
    void scanBluetooth();
    void toggleBluetoothDevice(std::string address);

  private:
    struct Backend;
    std::unique_ptr<Backend> backend;
};
