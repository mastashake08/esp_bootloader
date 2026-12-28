#include "guard.hpp"

#include "sdkconfig.h"

#if CONFIG_ESP_BOOTLOADER_GUARD

#include "bootloader_common.h"
#include "esp_bootloader/guard_record.h"
#include "esp_ipc.h"
#include "esp_log.h"

static_assert(CONFIG_BOOTLOADER_CUSTOM_RESERVE_RTC_SIZE >= sizeof(esp_bootloader_guard_record_t),
              "Set CONFIG_BOOTLOADER_CUSTOM_RESERVE_RTC_SIZE to 0x18 or more");

namespace esp_bootloader::guard {
namespace {

esp_bootloader_guard_record_t *record()
{
    return reinterpret_cast<esp_bootloader_guard_record_t *>(bootloader_common_get_rtc_retain_mem()->custom);
}

// Only core 0 of the original ESP32 can reach RTC fast memory.
void onCore0(void (*function)(void *), void *arg)
{
#if CONFIG_FREERTOS_UNICORE
    function(arg);
#else
    esp_ipc_call_blocking(0, function, arg);
#endif
}

}  // namespace

void reset()
{
    bool ran = false;
    onCore0(
        [](void *out) {
            *static_cast<bool *>(out) = esp_bootloader_guard_valid(record());
            esp_bootloader_guard_set(record(), 0, 0, ESP_BOOTLOADER_GUARD_NO_SLOT);
        },
        &ran);
    if (!ran) {
        // The guard writes a record on every start.
        ESP_LOGW("esp_bootloader", "CONFIG_ESP_BOOTLOADER_GUARD is on, but the flashed bootloader has no guard");
    }
}

int trippedSlot()
{
    int slot = -1;
    onCore0(
        [](void *out) {
            if (esp_bootloader_guard_valid(record()) && record()->tripped_slot != ESP_BOOTLOADER_GUARD_NO_SLOT) {
                *static_cast<int *>(out) = static_cast<int>(record()->tripped_slot);
            }
        },
        &slot);
    return slot;
}

}  // namespace esp_bootloader::guard

#else

namespace esp_bootloader::guard {

void reset() {}
int trippedSlot() { return -1; }

}  // namespace esp_bootloader::guard

#endif
