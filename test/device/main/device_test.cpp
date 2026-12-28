// Runs both as the launcher and as an app. run.py types the commands and checks what is printed.

#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "esp_bootloader.hpp"
#include "esp_err.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "soc/timer_group_reg.h"

using namespace esp_bootloader;

namespace {

void result(esp_err_t err) { printf("RESULT %s\n", esp_err_to_name(err)); }

const esp_partition_t *slotPartition(int slot)
{
    return esp_partition_find_first(ESP_PARTITION_TYPE_APP,
                                    static_cast<esp_partition_subtype_t>(ESP_PARTITION_SUBTYPE_APP_OTA_MIN + slot), nullptr);
}

/// Installs slot 0's image into another slot. `corrupt` flips one byte in the middle.
esp_err_t copyFromSlot0(int slot, size_t size, bool corrupt)
{
    static uint8_t buffer[1000];
    Installer installer;
    esp_err_t err = installer.begin(slot, size);
    for (size_t offset = 0; err == ESP_OK && offset < size; offset += sizeof(buffer)) {
        const size_t length = size - offset < sizeof(buffer) ? size - offset : sizeof(buffer);
        esp_partition_read(slotPartition(0), offset, buffer, length);
        if (corrupt && offset <= size / 2 && size / 2 < offset + length) {
            buffer[size / 2 - offset] ^= 1;
        }
        err = installer.write(buffer, length);
    }
    return err == ESP_OK ? installer.finish() : err;
}

void run(char *line)
{
    const char *command = strtok(line, " ");
    if (command == nullptr) {
        return;
    }
    const char *first = strtok(nullptr, " ");
    const char *second = strtok(nullptr, " ");
    const int slot = first != nullptr ? atoi(first) : -1;
    const size_t size = second != nullptr ? strtoul(second, nullptr, 10) : 0;

    if (strcmp(command, "list") == 0) {
        for (const AppInfo &app : listApps()) {
            printf("APP %d %s installed=%d running=%d name=%s\n", app.slot, app.label, app.installed, app.running, app.name);
        }
        result(ESP_OK);
    } else if (strcmp(command, "failure") == 0) {
        const LastFailure failure = lastFailure();
        printf("FAILURE %d %d\n", static_cast<int>(failure.reason), failure.slot);
        result(ESP_OK);
    } else if (strcmp(command, "launch") == 0) {
        result(launch(slot));
    } else if (strcmp(command, "home") == 0) {
        result(returnToLauncher());
    } else if (strcmp(command, "confirm") == 0) {
        result(confirm());
    } else if (strcmp(command, "remove") == 0) {
        result(esp_bootloader::remove(slot));
    } else if (strcmp(command, "copy") == 0) {
        result(copyFromSlot0(slot, size, false));
    } else if (strcmp(command, "corrupt") == 0) {
        result(copyFromSlot0(slot, size, true));
    } else if (strcmp(command, "reset") == 0) {
        esp_restart();
    } else if (strcmp(command, "crash") == 0) {
        abort();
    } else if (strcmp(command, "ble") == 0) {
        BleTransferConfig config;
        config.security = slot == 1 ? BleSecurity::Pin : BleSecurity::Open;
        config.onPin = [](uint32_t pin) { printf("PIN %06" PRIu32 "\n", pin); };
        result(startBleTransfer(config));
    } else {
        result(ESP_ERR_INVALID_ARG);
    }
}

}  // namespace

extern "C" void app_main()
{
    ESP_ERROR_CHECK(nvs_flash_init());
    // A restart resets the timers of a real chip. QEMU leaves them running, and an esp_timer alarm that goes off
    // during the next start crashes it before there is a handler. Any app that uses esp_timer shows this.
    ESP_ERROR_CHECK(esp_register_shutdown_handler([] { REG_CLR_BIT(TIMG_INT_ENA_TIMERS_REG(0), TIMG_LACT_INT_ENA); }));
    printf("READY slot=%d launcher=%d\n", runningSlot(), isLauncher());
    char line[64];
    size_t length = 0;
    while (true) {
        const int key = getchar();
        if (key == '\n') {
            line[length] = '\0';
            length = 0;
            run(line);
        } else if (key != EOF && length < sizeof(line) - 1) {
            line[length++] = static_cast<char>(key);
        } else {
            vTaskDelay(1);
        }
    }
}
