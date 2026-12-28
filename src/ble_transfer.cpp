#include "esp_bootloader/ble_transfer.hpp"

#include "sdkconfig.h"

#if !CONFIG_ESP_BOOTLOADER_BLE

esp_err_t esp_bootloader::startBleTransfer(const BleTransferConfig &)
{
    return ESP_ERR_NOT_SUPPORTED;
}

#else

#include <atomic>
#include <cinttypes>
#include <cstring>

#include "device_store.hpp"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/message_buffer.h"
#include "freertos/task.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#include "transfer_session.hpp"

namespace esp_bootloader {
namespace {

const char *TAG = "ble_transfer";

constexpr uint32_t kWindow = 8 * 1024;
constexpr size_t kMaxValue = BLE_ATT_ATTR_MAX_LEN;
// Even at the smallest MTU, packet headers add less to a full window than the window itself.
constexpr size_t kBufferSize = 2 * kWindow;
constexpr uint32_t kWorkerStack = 6 * 1024;
constexpr TickType_t kLaunchDelay = pdMS_TO_TICKS(500);

// d9f5000X-6c1b-4b0e-9c39-3a5d8e7f2b10, least significant byte first.
#define ESP_BOOTLOADER_UUID(n) \
    BLE_UUID128_INIT(0x10, 0x2b, 0x7f, 0x8e, 0x5d, 0x3a, 0x39, 0x9c, 0x0e, 0x4b, 0x1b, 0x6c, n, 0x00, 0xf5, 0xd9)

const ble_uuid128_t kServiceUuid = ESP_BOOTLOADER_UUID(1);
const ble_uuid128_t kControlUuid = ESP_BOOTLOADER_UUID(2);
const ble_uuid128_t kDataUuid = ESP_BOOTLOADER_UUID(3);
const ble_uuid128_t kStatusUuid = ESP_BOOTLOADER_UUID(4);

// The NimBLE host task queues what it receives here, and a worker task does the slow flash writes.
enum class Source : uint8_t { Control, Data };
MessageBufferHandle_t s_queue;
std::atomic<bool> s_disconnected{false};
std::atomic<uint16_t> s_connection{BLE_HS_CONN_HANDLE_NONE};
uint16_t s_statusHandle;
uint8_t s_addressType;
BleTransferConfig s_config;

void notify(const uint8_t *data, size_t length)
{
    // Sending can fail for a moment while the radio's buffers are full.
    for (int attempt = 0; attempt < 100; attempt++) {
        const uint16_t connection = s_connection;
        if (connection == BLE_HS_CONN_HANDLE_NONE) {
            return;
        }
        os_mbuf *buffer = ble_hs_mbuf_from_flat(data, length);
        if (buffer != nullptr) {
            const int rc = ble_gatts_notify_custom(connection, s_statusHandle, buffer);
            if (rc == 0) {
                return;
            }
            if (rc != BLE_HS_ENOMEM) {
                ESP_LOGW(TAG, "notification failed: %d", rc);
                return;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    ESP_LOGW(TAG, "notification dropped: no buffers");
}

void worker(void *)
{
    DeviceStore store;
    TransferSession session(store, kWindow, notify);
    static uint8_t message[1 + kMaxValue];
    while (true) {
        const size_t length = xMessageBufferReceive(s_queue, message, sizeof(message), pdMS_TO_TICKS(200));
        // Checked after receiving, so that a new client's first command never lands in the old session.
        if (s_disconnected.exchange(false)) {
            session.reset();
        }
        if (length == 0) {
            continue;
        }
        if (static_cast<Source>(message[0]) == Source::Data) {
            session.onData(message + 1, length - 1);
        } else {
            session.onControl(message + 1, length - 1);
        }
        if (session.launchRequested()) {
            vTaskDelay(kLaunchDelay);  // let the reply reach the client
            esp_restart();
        }
    }
}

int onAccess(uint16_t, uint16_t, ble_gatt_access_ctxt *context, void *arg)
{
    if (context->op != BLE_GATT_ACCESS_OP_WRITE_CHR) {
        return BLE_ATT_ERR_UNLIKELY;
    }
    static uint8_t message[1 + kMaxValue];
    message[0] = static_cast<uint8_t>(reinterpret_cast<uintptr_t>(arg));
    uint16_t length = 0;
    if (ble_hs_mbuf_to_flat(context->om, message + 1, kMaxValue, &length) != 0) {
        return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    }
    // A data packet that does not fit is dropped. The session notices the gap and asks for it again.
    if (xMessageBufferSend(s_queue, message, 1 + length, 0) == 0) {
        return BLE_ATT_ERR_INSUFFICIENT_RES;
    }
    return 0;
}

int onGapEvent(ble_gap_event *event, void *);

void advertise()
{
    ble_hs_adv_fields fields = {};
    fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    fields.uuids128 = &kServiceUuid;
    fields.num_uuids128 = 1;
    fields.uuids128_is_complete = 1;
    int rc = ble_gap_adv_set_fields(&fields);

    // The name goes in the scan response: it does not fit next to a 128-bit UUID.
    ble_hs_adv_fields response = {};
    const char *name = ble_svc_gap_device_name();
    const size_t length = strlen(name);
    response.name = reinterpret_cast<const uint8_t *>(name);
    response.name_len = length < 29 ? length : 29;
    response.name_is_complete = length <= 29;
    if (rc == 0) {
        rc = ble_gap_adv_rsp_set_fields(&response);
    }

    ble_gap_adv_params params = {};
    params.conn_mode = BLE_GAP_CONN_MODE_UND;
    params.disc_mode = BLE_GAP_DISC_MODE_GEN;
    if (rc == 0) {
        rc = ble_gap_adv_start(s_addressType, nullptr, BLE_HS_FOREVER, &params, onGapEvent, nullptr);
    }
    if (rc != 0) {
        ESP_LOGE(TAG, "advertising failed: %d", rc);
    }
}

void showPin(uint16_t connection)
{
    ble_sm_io io = {};
    io.action = BLE_SM_IOACT_DISP;
    io.passkey = esp_random() % 1000000;
    if (s_config.onPin != nullptr) {
        s_config.onPin(io.passkey);
    } else {
        ESP_LOGI(TAG, "PIN: %06" PRIu32, io.passkey);
    }
    ble_sm_inject_io(connection, &io);
}

int onGapEvent(ble_gap_event *event, void *)
{
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status != 0) {
            advertise();
            break;
        }
        s_connection = event->connect.conn_handle;
        if (s_config.security == BleSecurity::Pin) {
            ble_gap_security_initiate(event->connect.conn_handle);
        }
        break;
    case BLE_GAP_EVENT_DISCONNECT:
        s_connection = BLE_HS_CONN_HANDLE_NONE;
        s_disconnected = true;
        advertise();
        break;
    case BLE_GAP_EVENT_ADV_COMPLETE:
        advertise();
        break;
    case BLE_GAP_EVENT_PASSKEY_ACTION:
        if (event->passkey.params.action == BLE_SM_IOACT_DISP) {
            showPin(event->passkey.conn_handle);
        }
        break;
    default:
        break;
    }
    return 0;
}

int registerService()
{
    // NimBLE keeps pointers to these tables.
    static ble_gatt_chr_def characteristics[4] = {};
    static ble_gatt_svc_def services[2] = {};

    const bool pin = s_config.security == BleSecurity::Pin;
    const ble_gatt_chr_flags writeSecurity = pin ? BLE_GATT_CHR_F_WRITE_ENC | BLE_GATT_CHR_F_WRITE_AUTHEN : 0;
    const ble_gatt_chr_flags notifySecurity =
        pin ? BLE_GATT_CHR_F_NOTIFY_INDICATE_ENC | BLE_GATT_CHR_F_NOTIFY_INDICATE_AUTHEN : 0;

    characteristics[0].uuid = &kControlUuid.u;
    characteristics[0].access_cb = onAccess;
    characteristics[0].arg = reinterpret_cast<void *>(static_cast<uintptr_t>(Source::Control));
    characteristics[0].flags = BLE_GATT_CHR_F_WRITE | writeSecurity;

    characteristics[1].uuid = &kDataUuid.u;
    characteristics[1].access_cb = onAccess;
    characteristics[1].arg = reinterpret_cast<void *>(static_cast<uintptr_t>(Source::Data));
    characteristics[1].flags = BLE_GATT_CHR_F_WRITE_NO_RSP | writeSecurity;

    characteristics[2].uuid = &kStatusUuid.u;
    characteristics[2].access_cb = onAccess;
    characteristics[2].val_handle = &s_statusHandle;
    characteristics[2].flags = BLE_GATT_CHR_F_NOTIFY | notifySecurity;

    services[0].type = BLE_GATT_SVC_TYPE_PRIMARY;
    services[0].uuid = &kServiceUuid.u;
    services[0].characteristics = characteristics;

    const int rc = ble_gatts_count_cfg(services);
    return rc != 0 ? rc : ble_gatts_add_svcs(services);
}

void onReset(int reason)
{
    ESP_LOGW(TAG, "BLE stack restarting, reason %d", reason);
}

void onSync()
{
    int rc = ble_hs_util_ensure_addr(0);
    if (rc == 0) {
        rc = ble_hs_id_infer_auto(0, &s_addressType);
    }
    if (rc != 0) {
        ESP_LOGE(TAG, "no usable BLE address: %d", rc);
        return;
    }
    advertise();
}

}  // namespace

esp_err_t startBleTransfer(const BleTransferConfig &config)
{
    if (s_queue != nullptr) {
        return ESP_ERR_INVALID_STATE;
    }
    const esp_err_t err = nimble_port_init();
    if (err != ESP_OK) {
        return err;
    }
    s_config = config;

    ble_hs_cfg.sync_cb = onSync;
    ble_hs_cfg.reset_cb = onReset;
    ble_hs_cfg.sm_bonding = 0;  // every connection pairs again, with a new PIN
    ble_hs_cfg.sm_sc = 1;
    if (config.security == BleSecurity::Pin) {
        ble_hs_cfg.sm_io_cap = BLE_HS_IO_DISPLAY_ONLY;
        ble_hs_cfg.sm_mitm = 1;
        // The PIN of older "legacy" pairing can be worked out by listening in.
        ble_hs_cfg.sm_sc_only = 1;
    }

    ble_svc_gap_init();
    ble_svc_gatt_init();
    if (registerService() != 0 || ble_svc_gap_device_name_set(config.deviceName) != 0) {
        nimble_port_deinit();
        return ESP_ERR_INVALID_ARG;
    }

    s_queue = xMessageBufferCreate(kBufferSize);
    if (s_queue == nullptr || xTaskCreate(worker, "ble_transfer", kWorkerStack, nullptr, 5, nullptr) != pdPASS) {
        nimble_port_deinit();
        return ESP_ERR_NO_MEM;
    }
    nimble_port_freertos_init([](void *) {
        nimble_port_run();
        nimble_port_freertos_deinit();
    });
    return ESP_OK;
}

}  // namespace esp_bootloader

#endif  // CONFIG_ESP_BOOTLOADER_BLE
