/*
 * hub_ble -- the services hub's Bluetooth LE side (#142, NimBLE).
 *
 * Transmit power is the owner's to change at will (2027-01-01): stored in NVS,
 * set from the phone app (stage 2; for now the USB command "ble power <dBm>"),
 * applied at once. Kconfig FIREFLY_HUB_BLE_TX_POWER is only the starting value,
 * +9 dBm. The range walk was done at +20.
 *
 * Stage 0 (#151): the range test. The hub advertises as "firefly-hub-test"
 * and offers one readable characteristic
 * (version and uptime), so a scanner app on a phone can both see it and
 * connect. No pairing yet and nothing can be written: the link gives away the
 * hub's version and nothing else. While a phone is connected, the hub logs
 * the signal it hears from the phone every 2 s.
 *
 * Later stages (docs/SPEC-phone-app.md): bonding inside the ADD PHONE window,
 * the PIN, lights and readings, updates.
 */
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_bt.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "nvs.h"

#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

#include "hub.h"

static const char *TAG = "hub_ble";

#define BLE_NAME      "firefly-hub-test"
#define RSSI_EVERY_MS 2000u

/* The level the hub starts at when none is stored (Kconfig FIREFLY_HUB_BLE_TX_POWER). */
#if CONFIG_FIREFLY_HUB_BLE_TX_3DBM
#define TX_DBM_DEFAULT 3
#elif CONFIG_FIREFLY_HUB_BLE_TX_6DBM
#define TX_DBM_DEFAULT 6
#elif CONFIG_FIREFLY_HUB_BLE_TX_12DBM
#define TX_DBM_DEFAULT 12
#elif CONFIG_FIREFLY_HUB_BLE_TX_15DBM
#define TX_DBM_DEFAULT 15
#elif CONFIG_FIREFLY_HUB_BLE_TX_18DBM
#define TX_DBM_DEFAULT 18
#elif CONFIG_FIREFLY_HUB_BLE_TX_20DBM
#define TX_DBM_DEFAULT 20
#else
#define TX_DBM_DEFAULT 9
#endif

#define NVS_NS     "hub"
#define NVS_BLE_DBM "ble_dbm"

/* The levels the S3 sends at, in dBm. */
static const struct {
    int8_t            dbm;
    esp_power_level_t level;
} k_levels[] = {
    { 3, ESP_PWR_LVL_P3 },   { 6, ESP_PWR_LVL_P6 },   { 9, ESP_PWR_LVL_P9 },  { 12, ESP_PWR_LVL_P12 },
    { 15, ESP_PWR_LVL_P15 }, { 18, ESP_PWR_LVL_P18 }, { 20, ESP_PWR_LVL_P20 },
};

/* a6fda8e7-82bf-4256-a7e8-2ed806b9aa66, and ...aa67 for the characteristic. */
static const ble_uuid128_t k_svc_uuid = BLE_UUID128_INIT(
    0x66, 0xaa, 0xb9, 0x06, 0xd8, 0x2e, 0xe8, 0xa7, 0x56, 0x42, 0xbf, 0x82, 0xe7, 0xa8, 0xfd, 0xa6);
static const ble_uuid128_t k_info_uuid = BLE_UUID128_INIT(
    0x67, 0xaa, 0xb9, 0x06, 0xd8, 0x2e, 0xe8, 0xa7, 0x56, 0x42, 0xbf, 0x82, 0xe7, 0xa8, 0xfd, 0xa6);

static uint8_t           s_addr_type;
static volatile uint16_t s_conn = BLE_HS_CONN_HANDLE_NONE;
static volatile int8_t   s_last_rssi;
static volatile uint32_t s_connects;
static volatile bool     s_up;
static volatile int8_t   s_dbm = TX_DBM_DEFAULT;

static void advertise(void);

/* ------------------------------------------------------------ the service -- */

static int info_access(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn;
    (void)attr;
    (void)arg;
    if (ctxt->op != BLE_GATT_ACCESS_OP_READ_CHR) {
        return BLE_ATT_ERR_UNLIKELY;
    }
    char buf[64];
    const int n = snprintf(buf, sizeof(buf), "firefly hub v%u.%02u, up %" PRIu32 " s",
                           HUB_FW_MAJOR, HUB_FW_MINOR,
                           (uint32_t)(esp_timer_get_time() / 1000000));
    return os_mbuf_append(ctxt->om, buf, (uint16_t)n) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
}

static const struct ble_gatt_svc_def k_services[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &k_svc_uuid.u,
        .characteristics = (struct ble_gatt_chr_def[]) {
            { .uuid = &k_info_uuid.u, .access_cb = info_access, .flags = BLE_GATT_CHR_F_READ },
            { 0 },
        },
    },
    { 0 },
};

/* ------------------------------------------------------------ connection -- */

static void set_conn_power(uint16_t conn);

static int gap_event(struct ble_gap_event *ev, void *arg)
{
    (void)arg;
    switch (ev->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (ev->connect.status == 0) {
            s_conn = ev->connect.conn_handle;
            s_connects++;
            set_conn_power(ev->connect.conn_handle);
            ESP_LOGW(TAG, "phone connected (handle %u)", ev->connect.conn_handle);
        } else {
            ESP_LOGW(TAG, "connection attempt failed (%d)", ev->connect.status);
            advertise();
        }
        break;
    case BLE_GAP_EVENT_DISCONNECT:
        ESP_LOGW(TAG, "phone disconnected (reason 0x%03x), last signal %d dBm",
                 ev->disconnect.reason, s_last_rssi);
        s_conn = BLE_HS_CONN_HANDLE_NONE;
        advertise();
        break;
    case BLE_GAP_EVENT_ADV_COMPLETE:
        advertise();
        break;
    case BLE_GAP_EVENT_MTU:
        ESP_LOGI(TAG, "MTU %u", ev->mtu.value);
        break;
    default:
        break;
    }
    return 0;
}

static void advertise(void)
{
    struct ble_hs_adv_fields f = { 0 };
    f.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    f.name = (const uint8_t *)BLE_NAME;
    f.name_len = sizeof(BLE_NAME) - 1u;
    f.name_is_complete = 1;
    f.tx_pwr_lvl_is_present = 1;
    f.tx_pwr_lvl = BLE_HS_ADV_TX_PWR_LVL_AUTO;
    int rc = ble_gap_adv_set_fields(&f);
    if (rc == 0) {
        /* The 128-bit UUID does not fit beside the name: it goes in the scan response. */
        struct ble_hs_adv_fields r = { 0 };
        r.uuids128 = (ble_uuid128_t *)&k_svc_uuid;
        r.num_uuids128 = 1;
        r.uuids128_is_complete = 1;
        rc = ble_gap_adv_rsp_set_fields(&r);
    }
    if (rc == 0) {
        const struct ble_gap_adv_params p = {
            .conn_mode = BLE_GAP_CONN_MODE_UND,
            .disc_mode = BLE_GAP_DISC_MODE_GEN,
        };
        rc = ble_gap_adv_start(s_addr_type, NULL, BLE_HS_FOREVER, &p, gap_event, NULL);
    }
    if (rc != 0 && rc != BLE_HS_EALREADY) {
        ESP_LOGE(TAG, "advertising failed (%d)", rc);
    }
}

/* Sets the level for advertising, for connections still to come (DEFAULT), and
 * for the phone connected now. On the S3 a connection's own level exists only
 * while it is open, so the connect event applies it too (set_conn_power). */
static esp_power_level_t level_of(int8_t dbm, bool *found)
{
    for (size_t i = 0; i < sizeof(k_levels) / sizeof(k_levels[0]); i++) {
        if (k_levels[i].dbm == dbm) {
            *found = true;
            return k_levels[i].level;
        }
    }
    *found = false;
    return ESP_PWR_LVL_P9;
}

static void set_conn_power(uint16_t conn)
{
    bool found;
    const esp_power_level_t lvl = level_of(s_dbm, &found);
    if (conn != BLE_HS_CONN_HANDLE_NONE &&
        esp_ble_tx_power_set_enhanced(ESP_BLE_ENHANCED_PWR_TYPE_CONN, conn, lvl) != ESP_OK) {
        ESP_LOGE(TAG, "connection %u did not take +%d dBm", conn, s_dbm);
    }
}

static bool apply_power(int8_t dbm)
{
    bool found;
    const esp_power_level_t lvl = level_of(dbm, &found);
    if (!found) {
        return false;
    }
    const bool ok = esp_ble_tx_power_set_enhanced(ESP_BLE_ENHANCED_PWR_TYPE_DEFAULT, 0, lvl) == ESP_OK &&
                    esp_ble_tx_power_set_enhanced(ESP_BLE_ENHANCED_PWR_TYPE_ADV, 0, lvl) == ESP_OK &&
                    esp_ble_tx_power_get_enhanced(ESP_BLE_ENHANCED_PWR_TYPE_ADV, 0) == lvl;
    if (!ok) {
        ESP_LOGE(TAG, "the controller did not take +%d dBm", dbm);
        return false;
    }
    s_dbm = dbm;
    set_conn_power(s_conn);
    return true;
}

static void on_sync(void)
{
    if (ble_hs_util_ensure_addr(0) != 0 || ble_hs_id_infer_auto(0, &s_addr_type) != 0) {
        ESP_LOGE(TAG, "no Bluetooth address");
        return;
    }
    int8_t dbm = TX_DBM_DEFAULT;
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        nvs_get_i8(h, NVS_BLE_DBM, &dbm);   /* left at the default if never stored */
        nvs_close(h);
    }
    if (!apply_power(dbm)) {
        apply_power(TX_DBM_DEFAULT);        /* a stored value this build doesn't know */
    }
    advertise();
    s_up = true;
    ESP_LOGW(TAG, "advertising as \"%s\" at +%d dBm", BLE_NAME, s_dbm);
}

static void on_reset(int reason)
{
    ESP_LOGE(TAG, "Bluetooth host reset (%d)", reason);
}

static void host_task(void *arg)
{
    (void)arg;
    nimble_port_run();   /* returns only on nimble_port_stop() */
    nimble_port_freertos_deinit();
}

/* The signal the hub hears from the phone, every 2 s while connected. */
static void rssi_task(void *arg)
{
    (void)arg;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(RSSI_EVERY_MS));
        const uint16_t c = s_conn;
        int8_t rssi;
        if (c != BLE_HS_CONN_HANDLE_NONE && ble_gap_conn_rssi(c, &rssi) == 0) {
            s_last_rssi = rssi;
            ESP_LOGI(TAG, "phone signal %d dBm", rssi);
        }
    }
}

/* ------------------------------------------------------------------- API -- */

esp_err_t hub_ble_start(void)
{
    esp_err_t err = nimble_port_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "NimBLE init failed (%s)", esp_err_to_name(err));
        return err;
    }
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.reset_cb = on_reset;

    ble_svc_gap_init();
    ble_svc_gatt_init();
    int rc = ble_gatts_count_cfg(k_services);
    if (rc == 0) {
        rc = ble_gatts_add_svcs(k_services);
    }
    if (rc == 0) {
        rc = ble_svc_gap_device_name_set(BLE_NAME);
    }
    if (rc != 0) {
        ESP_LOGE(TAG, "service setup failed (%d)", rc);
        return ESP_FAIL;
    }
    nimble_port_freertos_init(host_task);
    xTaskCreate(rssi_task, "hub_rssi", 2560, NULL, 2, NULL);
    return ESP_OK;
}

bool hub_ble_set_power(int dbm)
{
    if (!s_up || dbm < 0 || dbm > 127 || !apply_power((int8_t)dbm)) {
        ESP_LOGW(TAG, "Bluetooth power +%d dBm refused (choices: 3 6 9 12 15 18 20)", dbm);
        return false;
    }
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i8(h, NVS_BLE_DBM, (int8_t)dbm);
        nvs_commit(h);
        nvs_close(h);
    }
    ESP_LOGW(TAG, "Bluetooth power now +%d dBm (kept across restarts)", dbm);
    return true;
}

int hub_ble_power_dbm(void)
{
    return s_dbm;
}

bool hub_ble_up(void)
{
    return s_up;
}

void hub_ble_report(void)
{
    ESP_LOGI(TAG, "Bluetooth: %s at +%d dBm | connections so far %" PRIu32 "%s",
             s_up ? "advertising" : "NOT UP", s_dbm, s_connects,
             s_conn != BLE_HS_CONN_HANDLE_NONE ? " | a phone is connected" : "");
}
