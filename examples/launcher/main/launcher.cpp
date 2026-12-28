// Lists the installed apps, receives new ones over BLE, and starts the one you pick over the serial console.

#include <cinttypes>
#include <cstdio>

#include "esp_bootloader.hpp"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"

static void printMenu()
{
    printf("\nApps:\n");
    for (const auto &app : esp_bootloader::listApps()) {
        if (app.installed) {
            printf("  %d: %s %s\n", app.slot, app.name, app.version);
        } else {
            printf("  %d: (empty)\n", app.slot);
        }
    }
    printf("Type a number to start an app, or r to refresh.\n");
}

static void printLastFailure()
{
    const auto failure = esp_bootloader::lastFailure();
    switch (failure.reason) {
    case esp_bootloader::Failure::NotConfirmed:
        printf("The app in slot %d was reset before it confirmed that it works.\n", failure.slot);
        break;
    case esp_bootloader::Failure::KeptFailing:
        printf("The app in slot %d kept failing to start.\n", failure.slot);
        break;
    case esp_bootloader::Failure::None:
        break;
    }
}

extern "C" void app_main()
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

    esp_bootloader::BleTransferConfig ble;
    ble.deviceName = "ESP Launcher";
    ble.onPin = [](uint32_t pin) { printf("\nPIN for the BLE connection: %06" PRIu32 "\n", pin); };
    ESP_ERROR_CHECK(esp_bootloader::startBleTransfer(ble));

    printLastFailure();
    printMenu();
    while (true) {
        const int key = getchar();
        if (key >= '0' && key <= '9') {
            const int slot = key - '0';
            err = esp_bootloader::launch(slot);  // returns only on failure
            printf("Cannot start slot %d: %s\n", slot, esp_err_to_name(err));
        } else if (key == 'r') {
            printMenu();
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}
