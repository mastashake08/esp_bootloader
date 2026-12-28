#pragma once

/*
 * State shared by the bootloader guard and the running app. It lives in the RTC memory that
 * CONFIG_BOOTLOADER_CUSTOM_RESERVE_RTC sets aside, so it survives a reset but not a power loss.
 */

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ESP_BOOTLOADER_GUARD_MAGIC 0x45424744u /* "EBGD" */
#define ESP_BOOTLOADER_GUARD_NO_SLOT 0xFFFFFFFFu

typedef struct {
    uint32_t magic;
    uint32_t ota_seq;      /* otadata sequence number of the app being counted; 0 for none */
    uint32_t boots;        /* starts since the app last confirmed */
    uint32_t tripped_slot; /* slot the guard last gave up on, or ESP_BOOTLOADER_GUARD_NO_SLOT */
    uint32_t check;
    uint32_t reserved;
} esp_bootloader_guard_record_t;

static inline uint32_t esp_bootloader_guard_check(const esp_bootloader_guard_record_t *r)
{
    return ~(r->magic ^ (r->ota_seq * 31u) ^ (r->boots * 131u) ^ (r->tripped_slot * 257u));
}

static inline bool esp_bootloader_guard_valid(const esp_bootloader_guard_record_t *r)
{
    return r->magic == ESP_BOOTLOADER_GUARD_MAGIC && r->check == esp_bootloader_guard_check(r);
}

static inline void esp_bootloader_guard_set(esp_bootloader_guard_record_t *r, uint32_t ota_seq, uint32_t boots,
                                            uint32_t tripped_slot)
{
    r->magic = ESP_BOOTLOADER_GUARD_MAGIC;
    r->ota_seq = ota_seq;
    r->boots = boots;
    r->tripped_slot = tripped_slot;
    r->reserved = 0;
    r->check = esp_bootloader_guard_check(r);
}

#ifdef __cplusplus
}
#endif
