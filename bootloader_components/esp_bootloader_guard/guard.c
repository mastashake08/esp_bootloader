/*
 * Runs inside the second-stage bootloader, before it picks an app. See CONFIG_ESP_BOOTLOADER_GUARD.
 */

#include "sdkconfig.h"

/* Makes the linker keep this file: the bootloader's hooks are weak symbols. */
void bootloader_hooks_include(void)
{
}

#if CONFIG_ESP_BOOTLOADER_GUARD

#include <inttypes.h>

#include "bootloader_common.h"
#include "bootloader_flash_priv.h"
#include "bootloader_utility.h"
#include "esp_bootloader/guard_record.h"
#include "esp_image_format.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "soc/reset_reasons.h"

_Static_assert(CONFIG_BOOTLOADER_CUSTOM_RESERVE_RTC_SIZE >= sizeof(esp_bootloader_guard_record_t),
               "Set CONFIG_BOOTLOADER_CUSTOM_RESERVE_RTC_SIZE to 0x18 or more");

static const char *TAG = "guard";

void bootloader_after_init(void)
{
    /* After a power loss, ESP-IDF clears this memory later in the boot, and the record with it. Do it now
     * instead, which counts the first start twice in ESP-IDF's own reboot counter. That counter is 0 only
     * while the memory is not valid. */
    if (bootloader_common_get_rtc_retain_mem_reboot_counter() == 0) {
        bootloader_common_update_rtc_retain_mem(NULL, true);
    }

    esp_bootloader_guard_record_t *record =
        (esp_bootloader_guard_record_t *)bootloader_common_get_rtc_retain_mem()->custom;

    bootloader_state_t bs = {0};
    esp_ota_select_entry_t otadata[2];
    if (!bootloader_utility_load_partition_table(&bs) || bs.app_count == 0 || bs.factory.offset == 0 ||
        bs.ota_info.offset == 0 || bootloader_common_read_otadata(&bs.ota_info, otadata) != ESP_OK) {
        return;
    }

    uint32_t tripped_slot = ESP_BOOTLOADER_GUARD_NO_SLOT;
    uint32_t boots = 0;
    uint32_t counted_seq = 0;
    if (esp_bootloader_guard_valid(record)) {
        tripped_slot = record->tripped_slot;
        boots = record->boots;
        counted_seq = record->ota_seq;
    }

    const int active = bootloader_common_get_active_otadata(otadata);
    if (active < 0) {
        /* The launcher is next. Keep tripped_slot so that it can say what went wrong. */
        esp_bootloader_guard_set(record, 0, 0, tripped_slot);
        return;
    }

    const uint32_t seq = otadata[active].ota_seq;
    if (seq != counted_seq) {
        boots = 0;
    }
    /* Waking from deep sleep is the app working as intended. */
    if (esp_rom_get_reset_reason(0) != RESET_REASON_CORE_DEEP_SLEEP) {
        boots++;
    }

    const uint32_t slot = (seq - 1) % bs.app_count;
    if (boots > CONFIG_ESP_BOOTLOADER_GUARD_MAX_BOOTS) {
        ESP_LOGE(TAG, "app in slot %" PRIu32 " never confirmed in %d starts, returning to the launcher", slot,
                 CONFIG_ESP_BOOTLOADER_GUARD_MAX_BOOTS);
        if (bootloader_flash_erase_range(bs.ota_info.offset, bs.ota_info.size) == ESP_OK) {
            esp_bootloader_guard_set(record, 0, 0, slot);
        }
        return;
    }
    esp_bootloader_guard_set(record, seq, boots, ESP_BOOTLOADER_GUARD_NO_SLOT);
}

#endif /* CONFIG_ESP_BOOTLOADER_GUARD */
