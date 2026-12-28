#pragma once

#include "esp_bootloader/app_switcher.hpp"
#include "esp_bootloader/installer.hpp"
#include "transfer_session.hpp"

namespace esp_bootloader {

/// Connects the transfer protocol to the flash of this device.
class DeviceStore : public AppStore {
public:
    int slotCount() override { return static_cast<int>(listApps().size()); }
    Slot slot(int index) override
    {
        AppInfo info = {};
        getApp(index, info);
        return {info.installed, info.running, static_cast<uint32_t>(info.capacity), info.name, info.version};
    }
    int begin(int slot, uint32_t size) override { return installer_.begin(slot, size); }
    int write(const uint8_t *data, size_t length) override { return installer_.write(data, length); }
    int finish() override { return installer_.finish(); }
    void abort() override { installer_.abort(); }
    int remove(int slot) override { return esp_bootloader::remove(slot); }
    int select(int slot) override { return esp_bootloader::select(slot); }

private:
    Installer installer_;
};

}  // namespace esp_bootloader
