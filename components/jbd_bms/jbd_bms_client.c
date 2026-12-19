/*
 * jbd_bms_client — Bluedroid GATT-client central role, up to
 * JBD_BMS_MAX_BATTERIES fixed peripherals. Each slot is its own GATTC
 * "app" (one esp_gattc_app_register() per battery, app_id == slot index)
 * connected directly by known BLE address (no scanning -- the MACs are
 * fixed via Kconfig, same v1 scoping as components/espnow_link's single
 * fixed ESP-NOW peer). Once connected: discover service (0xFF00) ->
 * discover characteristics (notify 0xFF01, write 0xFF02) -> register for
 * notify -> discover + write the notify characteristic's CCCD -> ready,
 * then periodic write-request/parse-notify. Modeled directly on
 * Espressif's Bluedroid `gatt_client` example
 * (examples/bluetooth/bluedroid/ble/gatt_client/main/gattc_demo.c).
 *
 * TODO(bench, unverified without real hardware):
 *   - Peer BLE address type: JBD_BMS_ADDR_TYPE below is a guess
 *     (BLE_ADDR_TYPE_PUBLIC). If connections never establish, try
 *     BLE_ADDR_TYPE_RANDOM instead -- easy to see with a phone BLE
 *     scanner app against the actual module.
 *   - Service/characteristic UUIDs (0xFF00/0xFF01/0xFF02) are the values
 *     commonly used by JBD/Xiaoxiang BLE UART modules across the open
 *     ecosystem (ESPHome's jbd_bms component and others), not yet
 *     confirmed against these specific batteries.
 *   - Whether the write characteristic wants write-with-response or
 *     write-without-response; this uses write-without-response
 *     (ESP_GATT_WRITE_TYPE_NO_RSP), the more common case for this class
 *     of module.
 */
#include "jbd_bms_client.h"

#include <string.h>

#include "ble_host.h"
#include "esp_bt.h"
#include "esp_bt_main.h"
#include "esp_gap_ble_api.h"
#include "esp_gatt_defs.h"
#include "esp_gattc_api.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

static const char *TAG = "jbd_bms_client";

#define JBD_BMS_ADDR_TYPE BLE_ADDR_TYPE_PUBLIC

#define JBD_SVC_UUID        0xFF00
#define JBD_CHR_NOTIFY_UUID 0xFF01
#define JBD_CHR_WRITE_UUID  0xFF02

#define JBD_TASK_STACK        4096
#define JBD_TASK_PRIO         9
#define JBD_TASK_PERIOD_MS    1000
#define JBD_RECONNECT_MS      5000
/* Staleness window for jbd_bms_healthy(), derived from the poll interval
 * rather than fixed: it must always exceed the interval, or every pack
 * reads "unhealthy" in the gap between polls. 3x tolerates a missed poll
 * or two before a pack is declared offline. (This was a hardcoded 15000,
 * which silently became shorter than the poll interval when the default
 * moved to 30 s -- see the Kconfig help text.) */
#define JBD_HEALTHY_WINDOW_MS (3 * CONFIG_FIREFLY_BATTERY_POLL_INTERVAL_MS)
/* Time limits on getting a pack connected (#135). Waiting for a turn can take
 * ble_host's 35 s limit for each client ahead; once linked, setup takes a few
 * seconds. Without these a pack that stalled kept every other pack waiting. */
#define JBD_CONNECT_LIMIT_MS  180000
#define JBD_SETUP_LIMIT_MS    20000
#define JBD_ATTR_RESULT_MAX    2   /* JBD peripherals expose exactly one of each -- small margin */

typedef enum {
    SLOT_DISABLED = 0,   /* placeholder MAC -- never touched */
    SLOT_IDLE,            /* app registered, waiting to (re)connect */
    SLOT_CONNECTING,       /* esp_ble_gattc_open() called, discovering service/chars */
    SLOT_READY,            /* subscribed, polling on schedule */
} slot_state_t;

typedef struct {
    bool             enabled;
    esp_bd_addr_t    bda;
    esp_gatt_if_t    gattc_if;
    slot_state_t     state;
    bool             linked;       /* CONNECTING: the peer answered, setup is running */
    TickType_t       deadline;     /* CONNECTING: give up then */
    uint16_t         conn_id;
    uint16_t         svc_start_handle;
    uint16_t         svc_end_handle;
    uint16_t         notify_char_handle;
    uint16_t         write_char_handle;

    jbd_bms_reasm_t reasm;

    TickType_t next_action_tick;   /* reconnect backoff / next poll time */

    jbd_bms_status_t status;
    bool             status_valid;
    TickType_t       last_valid_tick;
} jbd_slot_t;

static jbd_slot_t s_slots[JBD_BMS_MAX_BATTERIES];
static SemaphoreHandle_t s_status_mutex;
static uint32_t s_poll_interval_ms = CONFIG_FIREFLY_BATTERY_POLL_INTERVAL_MS;

static const esp_bt_uuid_t k_svc_uuid = {
    .len = ESP_UUID_LEN_16,
    .uuid = { .uuid16 = JBD_SVC_UUID },
};
static const esp_bt_uuid_t k_notify_char_uuid = {
    .len = ESP_UUID_LEN_16,
    .uuid = { .uuid16 = JBD_CHR_NOTIFY_UUID },
};
static const esp_bt_uuid_t k_write_char_uuid = {
    .len = ESP_UUID_LEN_16,
    .uuid = { .uuid16 = JBD_CHR_WRITE_UUID },
};
static const esp_bt_uuid_t k_cccd_uuid = {
    .len = ESP_UUID_LEN_16,
    .uuid = { .uuid16 = ESP_GATT_UUID_CHAR_CLIENT_CONFIG },
};

static bool parse_mac(const char *str, uint8_t mac[6])
{
    unsigned b[6];
    if (sscanf(str, "%x:%x:%x:%x:%x:%x",
              &b[0], &b[1], &b[2], &b[3], &b[4], &b[5]) != 6) {
        return false;
    }
    for (int i = 0; i < 6; i++) {
        mac[i] = (uint8_t)b[i];
    }
    return true;
}

static void reset_slot_for_retry(jbd_slot_t *slot)
{
    slot->state = SLOT_IDLE;
    slot->linked = false;
    jbd_bms_reasm_reset(&slot->reasm);
    slot->next_action_tick = xTaskGetTickCount() + pdMS_TO_TICKS(JBD_RECONNECT_MS);
}

/* ---------------------------------------------------------- notify data - */

static uint8_t slot_index(const jbd_slot_t *slot);

static void on_notify_data(jbd_slot_t *slot, const uint8_t *data, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        const size_t n = jbd_bms_reasm_push(&slot->reasm, data[i]);
        if (n == 0) {
            continue;
        }
        jbd_bms_status_t parsed;
        if (jbd_bms_parse_basic_info(slot->reasm.buf, n, &parsed)) {
            xSemaphoreTake(s_status_mutex, portMAX_DELAY);
            slot->status = parsed;
            slot->status_valid = true;
            slot->last_valid_tick = xTaskGetTickCount();
            xSemaphoreGive(s_status_mutex);
        } else {
            ESP_LOGW(TAG, "battery %u: %u-byte frame failed to parse", slot_index(slot) + 1,
                     (unsigned)n);
        }
    }
}

/* ----------------------------------------------------------- GATTC event- */

static uint8_t slot_index(const jbd_slot_t *slot)
{
    return (uint8_t)(slot - s_slots);
}

static void on_gattc_event(jbd_slot_t *slot, esp_gattc_cb_event_t event,
                           esp_ble_gattc_cb_param_t *p)
{
    switch (event) {
    case ESP_GATTC_OPEN_EVT:
        /* A failed direct-connect attempt (peer never responds, timeout,
         * etc.) surfaces here, NOT as ESP_GATTC_DISCONNECT_EVT -- without
         * this case a failed slot stayed stuck in SLOT_CONNECTING forever,
         * which (via the one-attempt-at-a-time serialization in
         * jbd_bms_task) permanently blocked every other slot from ever
         * getting a turn. Confirmed on real hardware: only the first
         * configured battery ever connected until this was added. Same
         * foreign-peer guard as ESP_GATTC_CONNECT_EVT below -- ignore
         * (don't reset a slot that never actually tried to connect). */
        if (memcmp(p->open.remote_bda, slot->bda, sizeof(esp_bd_addr_t)) != 0) {
            break;
        }
        if (p->open.status != ESP_GATT_OK) {
            ESP_LOGW(TAG, "battery %u: open failed, status %d", slot_index(slot) + 1,
                     p->open.status);
            reset_slot_for_retry(slot);
        }
        break;

    case ESP_GATTC_CONNECT_EVT:
        /* Bluedroid quirk (documented behavior, confirmed on real hardware
         * here): when ANY registered GATTC app's connection comes up,
         * every OTHER registered app also gets a "virtual connection"
         * ESP_GATTC_CONNECT_EVT for that SAME peer, not just the app that
         * actually opened it. Without this check, battery 2/3's apps
         * accepted battery 1's connection as their own the moment it
         * connected, got permanently stuck in SLOT_CONNECTING (no real
         * connection behind it, so discovery never progressed), and their
         * one-connect-attempt-at-a-time gate never freed up for a real
         * attempt. Only accept this event if the connected peer is
         * actually the address this slot was told to connect to. */
        if (memcmp(p->connect.remote_bda, slot->bda, sizeof(esp_bd_addr_t)) != 0) {
            break;
        }
        slot->conn_id = p->connect.conn_id;
        slot->svc_start_handle = 0;
        slot->svc_end_handle = 0;
        slot->notify_char_handle = 0;
        slot->write_char_handle = 0;
        jbd_bms_reasm_reset(&slot->reasm);
        slot->linked = true;
        slot->deadline = xTaskGetTickCount() + pdMS_TO_TICKS(JBD_SETUP_LIMIT_MS);
        slot->state = SLOT_CONNECTING;
        esp_ble_gattc_send_mtu_req(slot->gattc_if, slot->conn_id);
        break;

    case ESP_GATTC_DIS_SRVC_CMPL_EVT:
        if (p->dis_srvc_cmpl.status != ESP_GATT_OK) {
            ESP_LOGW(TAG, "service discovery failed, status %d", p->dis_srvc_cmpl.status);
            esp_ble_gattc_close(slot->gattc_if, slot->conn_id);
            break;
        }
        esp_ble_gattc_search_service(slot->gattc_if, slot->conn_id, (esp_bt_uuid_t *)&k_svc_uuid);
        break;

    case ESP_GATTC_SEARCH_RES_EVT:
        if (p->search_res.srvc_id.uuid.len == ESP_UUID_LEN_16 &&
            p->search_res.srvc_id.uuid.uuid.uuid16 == JBD_SVC_UUID) {
            slot->svc_start_handle = p->search_res.start_handle;
            slot->svc_end_handle = p->search_res.end_handle;
        }
        break;

    case ESP_GATTC_SEARCH_CMPL_EVT: {
        if (p->search_cmpl.status != ESP_GATT_OK || slot->svc_start_handle == 0) {
            ESP_LOGW(TAG, "JBD service (0xFF00) not found -- terminating connection");
            esp_ble_gattc_close(slot->gattc_if, slot->conn_id);
            break;
        }

        esp_gattc_char_elem_t chars[JBD_ATTR_RESULT_MAX];
        uint16_t count = JBD_ATTR_RESULT_MAX;
        if (esp_ble_gattc_get_char_by_uuid(slot->gattc_if, slot->conn_id,
                                           slot->svc_start_handle, slot->svc_end_handle,
                                           k_notify_char_uuid, chars, &count) == ESP_GATT_OK &&
            count > 0) {
            slot->notify_char_handle = chars[0].char_handle;
        }

        count = JBD_ATTR_RESULT_MAX;
        if (esp_ble_gattc_get_char_by_uuid(slot->gattc_if, slot->conn_id,
                                           slot->svc_start_handle, slot->svc_end_handle,
                                           k_write_char_uuid, chars, &count) == ESP_GATT_OK &&
            count > 0) {
            slot->write_char_handle = chars[0].char_handle;
        }

        if (slot->notify_char_handle == 0 || slot->write_char_handle == 0) {
            ESP_LOGW(TAG, "JBD notify/write characteristic not found -- terminating connection");
            esp_ble_gattc_close(slot->gattc_if, slot->conn_id);
            break;
        }
        esp_ble_gattc_register_for_notify(slot->gattc_if, slot->bda, slot->notify_char_handle);
        break;
    }

    case ESP_GATTC_REG_FOR_NOTIFY_EVT: {
        if (p->reg_for_notify.status != ESP_GATT_OK) {
            ESP_LOGW(TAG, "notify registration failed, status %d", p->reg_for_notify.status);
            esp_ble_gattc_close(slot->gattc_if, slot->conn_id);
            break;
        }
        esp_gattc_descr_elem_t descrs[JBD_ATTR_RESULT_MAX];
        uint16_t count = JBD_ATTR_RESULT_MAX;
        if (esp_ble_gattc_get_descr_by_char_handle(slot->gattc_if, slot->conn_id,
                                                    p->reg_for_notify.handle, k_cccd_uuid,
                                                    descrs, &count) != ESP_GATT_OK ||
            count == 0) {
            ESP_LOGW(TAG, "no CCCD found on notify characteristic -- giving up on this connection");
            esp_ble_gattc_close(slot->gattc_if, slot->conn_id);
            break;
        }
        uint8_t enable[2] = { 0x01, 0x00 };
        esp_ble_gattc_write_char_descr(slot->gattc_if, slot->conn_id, descrs[0].handle,
                                       sizeof(enable), enable,
                                       ESP_GATT_WRITE_TYPE_RSP, ESP_GATT_AUTH_REQ_NONE);
        slot->state = SLOT_READY;
        slot->next_action_tick = xTaskGetTickCount();   /* poll ASAP */
        ESP_LOGI(TAG, "battery %u: ready, subscribed to notify", slot_index(slot) + 1);
        break;
    }

    case ESP_GATTC_NOTIFY_EVT:
        on_notify_data(slot, p->notify.value, p->notify.value_len);
        break;

    case ESP_GATTC_DISCONNECT_EVT:
        /* Same foreign-peer guard as CONNECT_EVT/OPEN_EVT -- a slot that
         * never connected shouldn't have its idle backoff reset just
         * because some OTHER slot's peer disconnected. */
        if (memcmp(p->disconnect.remote_bda, slot->bda, sizeof(esp_bd_addr_t)) != 0) {
            break;
        }
        ESP_LOGW(TAG, "battery %u: disconnected, reason 0x%02x", slot_index(slot) + 1,
                 p->disconnect.reason);
        reset_slot_for_retry(slot);
        break;

    default:
        break;
    }
}

static void gattc_event_handler(esp_gattc_cb_event_t event, esp_gatt_if_t gattc_if,
                                esp_ble_gattc_cb_param_t *param)
{
    if (event == ESP_GATTC_REG_EVT) {
        /* Registration events fan out to every client on the node, so a
         * battery slot must claim only its own app_id -- otherwise this
         * client would capture the Power Watchdog's gattc_if and the two
         * would fight over the same connection. */
        const int slot_id = (int)param->reg.app_id - BLE_HOST_APP_ID_BATTERY_BASE;
        if (slot_id < 0 || slot_id >= JBD_BMS_MAX_BATTERIES) {
            return;
        }
        const uint16_t app_id = (uint16_t)slot_id;
        jbd_slot_t *slot = &s_slots[app_id];
        if (param->reg.status != ESP_GATT_OK) {
            ESP_LOGW(TAG, "battery %u: app register failed, status %d", app_id + 1,
                     param->reg.status);
            return;
        }
        slot->gattc_if = gattc_if;
        slot->state = SLOT_IDLE;
        slot->next_action_tick = xTaskGetTickCount();
        ESP_LOGI(TAG, "battery %u: app registered, gattc_if %d", app_id + 1, gattc_if);
        return;
    }

    for (uint8_t i = 0; i < JBD_BMS_MAX_BATTERIES; i++) {
        if (s_slots[i].enabled && s_slots[i].gattc_if == gattc_if) {
            on_gattc_event(&s_slots[i], event, param);
            return;
        }
    }
}

static void try_connect(jbd_slot_t *slot)
{
    ESP_LOGI(TAG, "battery %u: connecting...", slot_index(slot) + 1);

    /* Through ble_host's connect arbiter: one LE connection attempt per node,
     * shared with the Watchdog, solar and EasyTouch clients. It also owns the
     * BLE 4.2/5.0 open-API choice that used to be made here. */
    /* State first: the answer arrives on another task. */
    slot->linked = false;
    slot->deadline = xTaskGetTickCount() + pdMS_TO_TICKS(JBD_CONNECT_LIMIT_MS);
    slot->state = SLOT_CONNECTING;
    esp_err_t err = ble_host_open(slot->gattc_if, slot->bda, JBD_BMS_ADDR_TYPE);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "gattc open failed, err=%s", esp_err_to_name(err));
        reset_slot_for_retry(slot);
        return;
    }
}

static void give_up(jbd_slot_t *slot)
{
    ESP_LOGW(TAG, "battery %u: %s took too long -- starting over", slot_index(slot) + 1,
             slot->linked ? "setup" : "connecting");
    if (slot->linked) {
        esp_ble_gattc_close(slot->gattc_if, slot->conn_id);
    } else {
        ble_host_open_cancel(slot->gattc_if, slot->bda);
    }
    reset_slot_for_retry(slot);
}

static void try_poll(jbd_slot_t *slot)
{
    uint8_t req[JBD_BMS_REQUEST_LEN];
    jbd_bms_build_request(JBD_BMS_REG_BASIC_INFO, req, sizeof(req));
    jbd_bms_reasm_reset(&slot->reasm);
    esp_err_t err = esp_ble_gattc_write_char(slot->gattc_if, slot->conn_id, slot->write_char_handle,
                                             sizeof(req), req,
                                             ESP_GATT_WRITE_TYPE_NO_RSP, ESP_GATT_AUTH_REQ_NONE);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "poll write failed, err=%s", esp_err_to_name(err));
    }
    slot->next_action_tick = xTaskGetTickCount() + pdMS_TO_TICKS(s_poll_interval_ms);
}

/* ------------------------------------------------------------- own task -- */

static void jbd_bms_task(void *arg)
{
    (void)arg;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(JBD_TASK_PERIOD_MS));
        const TickType_t now = xTaskGetTickCount();

        /* The BLE controller can only have one LE connection attempt in
         * flight at a time -- starting a second one while the first is
         * still connecting fails outright ("L2CAP - LE - cannot start new
         * connection", seen on real hardware with all 3 batteries kicked
         * off in the same tick). Only ever start one new connect per pass,
         * and skip entirely if a connection attempt is already pending. */
        bool connect_in_flight = false;
        for (uint8_t i = 0; i < JBD_BMS_MAX_BATTERIES; i++) {
            if (s_slots[i].enabled && s_slots[i].state == SLOT_CONNECTING) {
                if ((int32_t)(now - s_slots[i].deadline) >= 0) {
                    give_up(&s_slots[i]);
                    continue;
                }
                connect_in_flight = true;
                break;
            }
        }

        for (uint8_t i = 0; i < JBD_BMS_MAX_BATTERIES; i++) {
            jbd_slot_t *slot = &s_slots[i];
            if (!slot->enabled) {
                continue;
            }
            if (!connect_in_flight && slot->state == SLOT_IDLE &&
                (int32_t)(now - slot->next_action_tick) >= 0) {
                try_connect(slot);
                connect_in_flight = true;
            } else if (slot->state == SLOT_READY && (int32_t)(now - slot->next_action_tick) >= 0) {
                try_poll(slot);
            }
        }
    }
}

/* ------------------------------------------------------------- lifecycle - */

esp_err_t jbd_bms_client_start(void)
{
    s_status_mutex = xSemaphoreCreateMutex();
    if (s_status_mutex == NULL) {
        return ESP_ERR_NO_MEM;
    }

    const char *macs[JBD_BMS_MAX_BATTERIES] = {
        CONFIG_FIREFLY_BATTERY_1_MAC,
        CONFIG_FIREFLY_BATTERY_2_MAC,
        CONFIG_FIREFLY_BATTERY_3_MAC,
    };
    uint8_t enabled_count = 0;
    for (uint8_t i = 0; i < JBD_BMS_MAX_BATTERIES; i++) {
        uint8_t mac[6];
        if (!parse_mac(macs[i], mac)) {
            ESP_LOGW(TAG, "battery %u: bad MAC '%s', skipping", i + 1, macs[i]);
            continue;
        }
        static const uint8_t placeholder[6] = { 0, 0, 0, 0, 0, 0 };
        if (memcmp(mac, placeholder, sizeof(mac)) == 0) {
            ESP_LOGI(TAG, "battery %u: MAC unconfigured, skipping", i + 1);
            continue;
        }
        memcpy(s_slots[i].bda, mac, sizeof(esp_bd_addr_t));
        s_slots[i].enabled = true;
        s_slots[i].gattc_if = ESP_GATT_IF_NONE;
        enabled_count++;
    }
    if (enabled_count == 0) {
        ESP_LOGI(TAG, "no batteries configured -- BLE client idle until MACs are set");
    }

    /* The Bluedroid stack may already be up: on the basement proxy the
     * Power Watchdog client shares it. ble_host owns the one-shot bring-up
     * and the single GAP/GATTC callback slots, and fans events out to every
     * client -- registering our own callbacks directly here would silently
     * unhook whichever client registered first. */
    ESP_ERROR_CHECK(ble_host_add_gattc_observer(gattc_event_handler));
    ESP_ERROR_CHECK(ble_host_start());

    for (uint8_t i = 0; i < JBD_BMS_MAX_BATTERIES; i++) {
        if (s_slots[i].enabled) {
            /* app_id is the slot index, offset into this node's shared
             * GATTC app-ID namespace -- see BLE_HOST_APP_ID_* in
             * ble_host.h. It has to stay unique across every BLE client on
             * the node, not just within this one. */
            esp_err_t reg_err =
                esp_ble_gattc_app_register(BLE_HOST_APP_ID_BATTERY_BASE + i);
            if (reg_err != ESP_OK) {
                ESP_LOGW(TAG, "battery %u: app register call failed: %s", i + 1,
                         esp_err_to_name(reg_err));
            }
        }
    }

    const BaseType_t ok = xTaskCreate(jbd_bms_task, "jbd_bms", JBD_TASK_STACK, NULL,
                                      JBD_TASK_PRIO, NULL);
    if (ok != pdPASS) {
        return ESP_ERR_NO_MEM;
    }

    ESP_LOGI(TAG, "JBD-BMS client started (%u batteries configured)", enabled_count);
    return ESP_OK;
}

bool jbd_bms_get_status(uint8_t index, jbd_bms_status_t *out)
{
    if (index >= JBD_BMS_MAX_BATTERIES || out == NULL || s_status_mutex == NULL) {
        return false;
    }
    jbd_slot_t *slot = &s_slots[index];
    if (!slot->enabled) {
        return false;
    }

    xSemaphoreTake(s_status_mutex, portMAX_DELAY);
    const bool valid = slot->status_valid;
    if (valid) {
        *out = slot->status;
    }
    xSemaphoreGive(s_status_mutex);
    return valid;
}

bool jbd_bms_slot_configured(uint8_t index)
{
    return index < JBD_BMS_MAX_BATTERIES && s_slots[index].enabled;
}

bool jbd_bms_healthy(uint8_t index)
{
    if (index >= JBD_BMS_MAX_BATTERIES) {
        return false;
    }
    jbd_slot_t *slot = &s_slots[index];
    if (!slot->enabled || !slot->status_valid) {
        return false;
    }
    return (xTaskGetTickCount() - slot->last_valid_tick) < pdMS_TO_TICKS(JBD_HEALTHY_WINDOW_MS);
}
