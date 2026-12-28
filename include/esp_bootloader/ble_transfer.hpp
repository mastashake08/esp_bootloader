#pragma once

#include <cstdint>

#include "esp_err.h"

namespace esp_bootloader {

enum class BleSecurity {
    /// Each connection has to pair with a new random six-digit PIN that the device shows.
    Pin,
    /// Anyone in range can install and start apps. For development only.
    Open,
};

struct BleTransferConfig {
    const char *deviceName = "ESP Bootloader";
    BleSecurity security = BleSecurity::Pin;
    /// Shows the PIN to the person at the device. The PIN is written to the log when this is null.
    void (*onPin)(uint32_t pin) = nullptr;
};

/**
 * Starts advertising the BLE service that lists, installs, removes and launches apps.
 *
 * Starts the NimBLE stack, so the app must not have started it. NVS must be initialised first. The service
 * runs until the next restart. ESP_ERR_NOT_SUPPORTED without CONFIG_ESP_BOOTLOADER_BLE.
 */
esp_err_t startBleTransfer(const BleTransferConfig &config = {});

}  // namespace esp_bootloader
