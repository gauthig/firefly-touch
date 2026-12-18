/*
 * firefly-gateway — SIX-LINK + ESP-NOW test image (#98 steps 2b/2c, issues
 * #105 and #108).
 *
 *   - Board: chip, flash, PSRAM, MAC, so the hardware is what we think it is.
 *   - BLE: the four real clients, holding all six devices from one board --
 *     3 JBD packs, the Hughes Power Watchdog and the Renogy solar controller
 *     as held links, plus the EasyTouch thermostat poll-and-release. Every
 *     connect goes through ble_host's arbiter (one LE attempt per node).
 *     Each is enabled separately in Kconfig.
 *   - CAN: TWAI in LISTEN-ONLY mode -- never transmits, not even ACK bits --
 *     with the shared bus_survey core counting what it hears.
 *
 *   - ESP-NOW (step 2c): broadcasts the readings in the formats the panels
 *     already decode (the proxy's battery / shore / solar frames and
 *     hvac_panel's thermostat zones), with an optional synthetic load on top.
 *
 * It never transmits on CAN and accepts no commands. Its job is a log that
 * answers "does one board hold all six links, for hours, with ESP-NOW
 * transmitting alongside?".
 *
 * ⚠️ Run it with the basement proxy and hvac_panel POWERED OFF. The Watchdog
 * and the packs accept one central at a time, and two thermostat pollers
 * collide -- a link the gateway can't get because another node holds it
 * reads exactly like a link it can't hold.
 */
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "driver/twai.h"
#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_gap_ble_api.h"
#include "esp_gattc_api.h"
#include "esp_heap_caps.h"
#include "esp_idf_version.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

#include "ble_host.h"
#include "bus_survey.h"
#include "easytouch_client.h"
#include "espnow_link.h"
#include "hughes_wd_client.h"
#include "jbd_bms_client.h"
#include "renogy_solar_client.h"

static const char *TAG = "gw";

#define REPORT_MS     ((uint32_t)CONFIG_FIREFLY_GW_REPORT_S * 1000u)
#define SURVEY_CAP    256u

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

/* -------------------------------------------------------------- board -- */

static void report_board(void)
{
    esp_chip_info_t ci;
    esp_chip_info(&ci);
    uint32_t flash = 0;
    esp_flash_get_size(NULL, &flash);
    uint8_t mac[6] = { 0 };
    esp_read_mac(mac, ESP_MAC_WIFI_STA);

    ESP_LOGI(TAG, "BOARD ESP32-S3 rev v%d.%d, %d cores, flash %" PRIu32 " MB, PSRAM %u KB, IDF %s",
             ci.revision / 100, ci.revision % 100, ci.cores, flash / (1024u * 1024u),
             (unsigned)(heap_caps_get_total_size(MALLOC_CAP_SPIRAM) / 1024u), esp_get_idf_version());
    ESP_LOGI(TAG, "BOARD base MAC %02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3],
             mac[4], mac[5]);
}

/* ---------------------------------------------------------------- CAN -- */

static survey_t        s_sv;
static survey_entry_t *s_tab;
static bool            s_can_up;

static void can_task(void *arg)
{
    (void)arg;
    twai_message_t m;
    for (;;) {
        if (twai_receive(&m, pdMS_TO_TICKS(1000)) != ESP_OK) {
            continue;
        }
        if (!m.extd || m.rtr) {
            continue;
        }
        survey_note(&s_sv, now_ms(), (m.identifier >> 8) & 0x1FFFFu, (uint8_t)(m.identifier & 0xFFu),
                    m.data_length_code, m.data);
    }
}

static void can_start(void)
{
    s_tab = heap_caps_calloc(SURVEY_CAP, sizeof(survey_entry_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_tab == NULL) {
        ESP_LOGE(TAG, "CAN: no memory for the survey table");
        return;
    }
    survey_init(&s_sv, s_tab, SURVEY_CAP, now_ms());

    /* LISTEN_ONLY: the controller never drives the bus, not even ACK bits. */
    twai_general_config_t g = TWAI_GENERAL_CONFIG_DEFAULT(CONFIG_FIREFLY_GW_CAN_TX_GPIO,
                                                          CONFIG_FIREFLY_GW_CAN_RX_GPIO,
                                                          TWAI_MODE_LISTEN_ONLY);
    g.rx_queue_len = 32;
    const twai_timing_config_t t = TWAI_TIMING_CONFIG_250KBITS();
    const twai_filter_config_t f = TWAI_FILTER_CONFIG_ACCEPT_ALL();

    esp_err_t err = twai_driver_install(&g, &t, &f);
    if (err == ESP_OK) {
        err = twai_start();
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "CAN: start failed (%s)", esp_err_to_name(err));
        return;
    }
    s_can_up = true;
    xTaskCreatePinnedToCore(can_task, "can_rx", 4096, NULL, 10, NULL, 0);
    ESP_LOGI(TAG, "CAN: listen-only at 250 kbps, TX=GPIO%d RX=GPIO%d (never transmits)",
             CONFIG_FIREFLY_GW_CAN_TX_GPIO, CONFIG_FIREFLY_GW_CAN_RX_GPIO);
}

static void report_can(void)
{
    if (!s_can_up) {
        ESP_LOGW(TAG, "CAN: not running");
        return;
    }
    twai_status_info_t st = { 0 };
    twai_get_status_info(&st);
    ESP_LOGI(TAG, "CAN: state=%d frames=%" PRIu32 " keys=%u missed=%" PRIu32 " overrun=%" PRIu32
             " buserr=%" PRIu32 " rxerr=%" PRIu32,
             (int)st.state, s_sv.total_frames, (unsigned)s_sv.used, st.rx_missed_count,
             st.rx_overrun_count, st.bus_error_count, st.rx_error_counter);
    for (size_t i = 0; i < s_sv.used && i < 24u; i++) {
        const survey_entry_t *e = &s_tab[i];
        const uint32_t avg = (e->count > 1) ? (e->last_ms - e->first_ms) / (e->count - 1u) : 0u;
        ESP_LOGI(TAG, "  CAN %05" PRIX32 " sa=%02X b0=%02X n=%" PRIu32 " avg=%" PRIu32 "ms",
                 e->dgn, e->sa, e->b0, e->count, avg);
    }
}

/* ---------------------------------------------------------------- BLE -- *
 *
 * The four real clients do the work; this file only starts them and watches.
 * The watching is the point of this image (#98 step 2b): over hours, does one
 * board hold all six links -- and when a link drops, does it come back?
 */

typedef enum {
    D_PACK1 = 0, D_PACK2, D_PACK3, D_WATCHDOG, D_SOLAR, D_THERMOSTAT, D_COUNT,
} dev_t_;

static const char *const k_dev_name[D_COUNT] = {
    "pack 1", "pack 2", "pack 3", "watchdog", "solar", "thermostat",
};

typedef struct {
    bool          known;        /* bda learned */
    esp_bd_addr_t bda;
    bool          connected;
    uint32_t      connects;
    uint32_t      drops;
    int           last_reason;  /* -1 = none yet */
    int8_t        rssi;
    bool          rssi_valid;
    uint32_t      last_change_ms;
} link_stat_t;

static link_stat_t   s_link[D_COUNT];
static portMUX_TYPE  s_link_mux = portMUX_INITIALIZER_UNLOCKED;

static bool parse_mac(const char *s, uint8_t out[6])
{
    unsigned v[6];
    if (s == NULL || sscanf(s, "%x:%x:%x:%x:%x:%x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) != 6) {
        return false;
    }
    bool nonzero = false;
    for (int i = 0; i < 6; i++) {
        out[i] = (uint8_t)v[i];
        nonzero |= (v[i] != 0);
    }
    return nonzero;
}

/* The Watchdog and solar addresses are learned by their clients' scans, so
 * they are picked up from the clients' peer strings as they appear. */
static void learn_peer(dev_t_ d, const char *peer)
{
    esp_bd_addr_t bda;
    if (s_link[d].known || !parse_mac(peer, bda)) {
        return;
    }
    portENTER_CRITICAL(&s_link_mux);
    memcpy(s_link[d].bda, bda, sizeof(bda));
    s_link[d].known = true;
    portEXIT_CRITICAL(&s_link_mux);
}

/* Anything connecting that is not a pack, the Watchdog or solar is taken to
 * be the thermostat: it is the only other client on this node, and its
 * client has no peer accessor. Learned on its first connect -- which is only
 * sound because every other device's address is known before it connects
 * (packs, a pinned Watchdog and a fixed solar MAC are parsed at start-up). */
static int dev_for_bda(const uint8_t *bda, bool learn_unknown)
{
    for (int d = 0; d < D_COUNT; d++) {
        if (s_link[d].known && memcmp(s_link[d].bda, bda, sizeof(esp_bd_addr_t)) == 0) {
            return d;
        }
    }
    if (learn_unknown && !s_link[D_THERMOSTAT].known) {
        memcpy(s_link[D_THERMOSTAT].bda, bda, sizeof(esp_bd_addr_t));
        s_link[D_THERMOSTAT].known = true;
        return D_THERMOSTAT;
    }
    return -1;
}

/*
 * Connection bookkeeping. Bluedroid delivers CONNECT/DISCONNECT once per
 * registered GATTC app ("virtual connection"), i.e. six copies per event on
 * this node -- so counting is on state TRANSITIONS, never per event.
 */
static void gattc_stats_observer(esp_gattc_cb_event_t event, esp_gatt_if_t gattc_if,
                                 esp_ble_gattc_cb_param_t *p)
{
    (void)gattc_if;
    if (event == ESP_GATTC_CONNECT_EVT) {
        portENTER_CRITICAL(&s_link_mux);
        const int d = dev_for_bda(p->connect.remote_bda, true);
        if (d >= 0 && !s_link[d].connected) {
            s_link[d].connected = true;
            s_link[d].connects++;
            s_link[d].last_change_ms = now_ms();
        }
        portEXIT_CRITICAL(&s_link_mux);
    } else if (event == ESP_GATTC_DISCONNECT_EVT) {
        portENTER_CRITICAL(&s_link_mux);
        const int d = dev_for_bda(p->disconnect.remote_bda, false);
        if (d >= 0 && s_link[d].connected) {
            s_link[d].connected = false;
            s_link[d].drops++;
            s_link[d].last_reason = (int)p->disconnect.reason;
            s_link[d].rssi_valid = false;
            s_link[d].last_change_ms = now_ms();
        }
        portEXIT_CRITICAL(&s_link_mux);
    }
}

static void gap_rssi_observer(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *p)
{
    if (event != ESP_GAP_BLE_READ_RSSI_COMPLETE_EVT ||
        p->read_rssi_cmpl.status != ESP_BT_STATUS_SUCCESS) {
        return;
    }
    portENTER_CRITICAL(&s_link_mux);
    const int d = dev_for_bda(p->read_rssi_cmpl.remote_addr, false);
    if (d >= 0 && s_link[d].connected) {
        s_link[d].rssi = p->read_rssi_cmpl.rssi;
        s_link[d].rssi_valid = true;
    }
    portEXIT_CRITICAL(&s_link_mux);
}

/* Ask for a fresh RSSI on every live link; answers land in the observer and
 * show up in the next report. */
static void request_rssi(void)
{
    for (int d = 0; d < D_COUNT; d++) {
        esp_bd_addr_t bda;
        portENTER_CRITICAL(&s_link_mux);
        const bool live = s_link[d].connected;
        memcpy(bda, s_link[d].bda, sizeof(bda));
        portEXIT_CRITICAL(&s_link_mux);
        if (live) {
            esp_ble_gap_read_rssi(bda);
        }
    }
}

static void ble_start(void)
{
    /* Observers first, so not even the first connection is missed. ble_host
     * accepts them before the stack is up. */
    ESP_ERROR_CHECK(ble_host_add_gattc_observer(gattc_stats_observer));
    ESP_ERROR_CHECK(ble_host_add_gap_observer(gap_rssi_observer));

    for (int d = 0; d < D_COUNT; d++) {
        s_link[d].last_reason = -1;
    }

#if CONFIG_FIREFLY_BATTERY_ENABLED
    const char *macs[3] = {
        CONFIG_FIREFLY_BATTERY_1_MAC, CONFIG_FIREFLY_BATTERY_2_MAC, CONFIG_FIREFLY_BATTERY_3_MAC,
    };
    for (int i = 0; i < 3; i++) {
        s_link[D_PACK1 + i].known = parse_mac(macs[i], s_link[D_PACK1 + i].bda);
    }
    ESP_ERROR_CHECK(jbd_bms_client_start());
#endif
#if CONFIG_FIREFLY_WD_ENABLED
    s_link[D_WATCHDOG].known = parse_mac(CONFIG_FIREFLY_WD_MAC, s_link[D_WATCHDOG].bda);
    ESP_ERROR_CHECK(hughes_wd_client_start());
#endif
#if CONFIG_FIREFLY_SOLAR_ENABLED
    /* Known up front when the MAC is fixed. It must be: solar can connect
     * before the first report learns it from the client, and the observer
     * would otherwise file that connect under the thermostat. */
    s_link[D_SOLAR].known = parse_mac(CONFIG_FIREFLY_SOLAR_MAC, s_link[D_SOLAR].bda);
    ESP_ERROR_CHECK(renogy_solar_client_start());
#endif
#if CONFIG_FIREFLY_EASYTOUCH_ENABLED
    ESP_ERROR_CHECK(easytouch_client_start());
#endif
}

/* One line per device: link state from the observer, plus the client's own
 * view (healthy = a reading fresher than its staleness window). */
static void report_ble(void)
{
#if CONFIG_FIREFLY_WD_ENABLED
    learn_peer(D_WATCHDOG, hughes_wd_peer_str());
#endif
#if CONFIG_FIREFLY_SOLAR_ENABLED
    learn_peer(D_SOLAR, renogy_solar_peer_str());
#endif

    link_stat_t snap[D_COUNT];
    portENTER_CRITICAL(&s_link_mux);
    memcpy(snap, s_link, sizeof(snap));
    portEXIT_CRITICAL(&s_link_mux);

    const uint32_t t = now_ms();
    bool enabled[D_COUNT] = { false };
    bool healthy[D_COUNT] = { false };
    char detail[D_COUNT][96];
    memset(detail, 0, sizeof(detail));

#if CONFIG_FIREFLY_BATTERY_ENABLED
    for (uint8_t i = 0; i < 3; i++) {
        enabled[D_PACK1 + i] = jbd_bms_slot_configured(i);
        jbd_bms_status_t st;
        healthy[D_PACK1 + i] = jbd_bms_get_status(i, &st) && jbd_bms_healthy(i);
        if (healthy[D_PACK1 + i]) {
            snprintf(detail[D_PACK1 + i], sizeof(detail[0]), "%u%% %.2fV %.2fA",
                     (unsigned)st.soc_percent, (double)st.voltage_v, (double)st.current_a);
        }
    }
#endif
#if CONFIG_FIREFLY_WD_ENABLED
    enabled[D_WATCHDOG] = true;
    healthy[D_WATCHDOG] = hughes_wd_healthy();
    if (healthy[D_WATCHDOG]) {
        int n = 0;
        for (uint8_t line = 1; line <= HUGHES_WD_MAX_LINES; line++) {
            hughes_wd_reading_t r;
            if (hughes_wd_get_reading(line, &r) && n < (int)sizeof(detail[0])) {
                n += snprintf(detail[D_WATCHDOG] + n, sizeof(detail[0]) - (size_t)n,
                              "L%u %.1fV %.1fA ", (unsigned)line, (double)r.voltage_v,
                              (double)r.current_a);
            }
        }
    }
#endif
#if CONFIG_FIREFLY_SOLAR_ENABLED
    enabled[D_SOLAR] = renogy_solar_configured();
    renogy_solar_status_t ss;
    healthy[D_SOLAR] = renogy_solar_get_status(&ss) && renogy_solar_healthy();
    if (healthy[D_SOLAR]) {
        snprintf(detail[D_SOLAR], sizeof(detail[0]), "batt %.1fV PV %.1fV %uW %s",
                 (double)ss.battery_voltage_v, (double)ss.pv_voltage_v, (unsigned)ss.pv_power_w,
                 renogy_charge_state_str(ss.charge_state));
    }
#endif
#if CONFIG_FIREFLY_EASYTOUCH_ENABLED
    enabled[D_THERMOSTAT] = true;
    static easytouch_status_t es;   /* large: keep it off the stack */
    healthy[D_THERMOSTAT] = easytouch_client_get_status(&es) && easytouch_client_healthy();
    if (healthy[D_THERMOSTAT]) {
        int n = snprintf(detail[D_THERMOSTAT], sizeof(detail[0]), "%u zone(s):",
                         (unsigned)es.zone_count);
        for (uint8_t z = 0; z < EASYTOUCH_MAX_ZONES && n < (int)sizeof(detail[0]); z++) {
            if (es.zones[z].present) {
                n += snprintf(detail[D_THERMOSTAT] + n, sizeof(detail[0]) - (size_t)n,
                              " %dF/m%u", (int)es.zones[z].inside_f, (unsigned)es.zones[z].mode);
            }
        }
    }
#endif

    int up = 0;
    int total = 0;
    for (int d = 0; d < D_COUNT; d++) {
        if (!enabled[d]) {
            ESP_LOGI(TAG, "  %-10s disabled / not configured", k_dev_name[d]);
            continue;
        }
        total++;
        up += healthy[d] ? 1 : 0;
        const link_stat_t *s = &snap[d];
        char rssi[12] = "--";
        if (s->rssi_valid) {
            snprintf(rssi, sizeof(rssi), "%d", s->rssi);
        }
        char reason[12] = "-";
        if (s->last_reason >= 0) {
            snprintf(reason, sizeof(reason), "0x%02X", (unsigned)s->last_reason);
        }
        const char *link = s->connected ? "LINK" : "----";
        /* The thermostat is poll-and-release: "----" between polls is normal,
         * health is judged by its readings, not by a held link. */
        ESP_LOGI(TAG, "  %-10s %s %s rssi %4s conn %3" PRIu32 " drop %3" PRIu32 " last %s %4" PRIu32
                      "s ago | %s",
                 k_dev_name[d], healthy[d] ? "OK  " : "DOWN", link, rssi, s->connects, s->drops,
                 reason, s->last_change_ms ? (t - s->last_change_ms) / 1000u : 0u, detail[d]);
    }

    ble_host_conn_stats_t cs;
    ble_host_conn_get_stats(&cs);
    ESP_LOGI(TAG, "BLE: %d/%d devices healthy | opens %" PRIu32 " queued %" PRIu32 " failed %" PRIu32
                  " timeouts %" PRIu32 " | now %s, %u waiting",
             up, total, cs.started, cs.queued, cs.failed, cs.timeouts, cs.busy ? "connecting" : "idle",
             (unsigned)cs.queue_depth);

    request_rssi();
}

/* ------------------------------------------------------------ ESP-NOW -- *
 *
 * #98 step 2c (issue #108): broadcast what the six links read, in the formats
 * the panels already decode -- the proxy's battery / shore / solar frames
 * (proxy/main/proxy_main.c) and hvac_panel's per-zone thermostat frames
 * (main/main.c hvac_pump_timer_cb). Same channel, same cadences, so the
 * panels show the gateway's data with no reflash of their own.
 *
 * The point of the step is the radio: does BLE stay healthy with WiFi
 * transmitting alongside? So everything here is counted, and an optional
 * synthetic load re-sends copies of the real frames at a fixed rate to
 * imitate the light-status traffic the gateway takes over in step 5.
 * Re-sending a real reading is harmless to a panel: it is just a fresh copy.
 */
#if CONFIG_FIREFLY_GW_ESPNOW_ENABLED

/* Only defined while the synthetic load is configured on. */
#ifndef CONFIG_FIREFLY_GW_ESPNOW_STRESS_AFTER_S
#define CONFIG_FIREFLY_GW_ESPNOW_STRESS_AFTER_S 0
#endif

/* Clamp to the wire's scaled integers -- copied from proxy_main.c. */
static uint16_t scale_u16(float value, float scale)
{
    const float v = value * scale;
    if (v <= 0.0f) {
        return 0;
    }
    if (v >= 65535.0f) {
        return 65535;
    }
    return (uint16_t)(v + 0.5f);
}

static int16_t scale_i16(float value, float scale)
{
    const float v = value * scale;
    if (v <= -32768.0f) {
        return -32768;
    }
    if (v >= 32767.0f) {
        return 32767;
    }
    return (int16_t)(v < 0.0f ? v - 0.5f : v + 0.5f);
}

/* Per-kind counters, plus a cache of the latest frame of each stream for
 * the synthetic load to replay. Kinds are small integers (ESPNOW_TELEM_*). */
#define TX_KINDS      8u
#define TX_CACHE_LEN  12u   /* 3 packs + shore + solar + up to 4 zones, with room */

typedef struct {
    uint32_t sent[TX_KINDS];
    uint32_t failed;
    uint32_t stress_sent;
    uint32_t stress_failed;
} tx_stats_t;

static tx_stats_t         s_tx;
static espnow_telem_msg_t s_cache[TX_CACHE_LEN];
static uint8_t            s_cache_n;
static portMUX_TYPE       s_tx_mux = portMUX_INITIALIZER_UNLOCKED;
static bool               s_espnow_up;

/* Identity of a stream: kind plus the slot/zone it describes. */
static uint16_t stream_key(const espnow_telem_msg_t *m)
{
    uint8_t sub = 0;
    if (m->kind == ESPNOW_TELEM_BATTERY) {
        sub = m->battery.slot;
    } else if (m->kind == ESPNOW_TELEM_HVAC) {
        sub = m->hvac.zone;
    }
    return (uint16_t)((m->kind << 8) | sub);
}

static void tx(const espnow_telem_msg_t *msg)
{
    const bool ok = espnow_link_send_telemetry(msg);
    portENTER_CRITICAL(&s_tx_mux);
    if (ok) {
        if (msg->kind < TX_KINDS) {
            s_tx.sent[msg->kind]++;
        }
    } else {
        s_tx.failed++;
    }
    /* Remember the latest frame of this stream for the synthetic load. */
    const uint16_t key = stream_key(msg);
    uint8_t i = 0;
    while (i < s_cache_n && stream_key(&s_cache[i]) != key) {
        i++;
    }
    if (i < TX_CACHE_LEN) {
        s_cache[i] = *msg;
        if (i == s_cache_n) {
            s_cache_n++;
        }
    }
    portEXIT_CRITICAL(&s_tx_mux);
}

#if CONFIG_FIREFLY_WD_ENABLED
/* Nothing valid: stay quiet -- a frame of zeroes would render as a real 0 V. */
static void broadcast_shore_power(void)
{
    espnow_telem_msg_t msg = { .kind = ESPNOW_TELEM_SHORE_POWER };
    espnow_shore_power_t *sp = &msg.shore;
    uint8_t lines = 0;
    for (uint8_t line = 1; line <= HUGHES_WD_MAX_LINES; line++) {
        hughes_wd_reading_t r;
        if (!hughes_wd_get_reading(line, &r)) {
            continue;
        }
        const uint8_t idx = line - 1;
        sp->volts_dv[idx] = scale_u16(r.voltage_v, 10.0f);
        sp->amps_da[idx]  = scale_u16(r.current_a, 10.0f);
        sp->watts[idx]    = scale_u16(r.power_w, 1.0f);
        sp->frequency_chz = scale_u16(r.frequency_hz, 100.0f);
        if (r.error_code != 0) {
            sp->error_code = r.error_code;
        }
        lines++;
    }
    if (lines == 0) {
        return;
    }
    sp->line_count = lines;
    tx(&msg);
}
#endif

#if CONFIG_FIREFLY_BATTERY_ENABLED
/* One frame per pack, never a pre-combined bank (the panels run
 * jbd_bms_combine()); a configured-but-offline pack goes out flagged
 * offline so a panel can tell "pack dropped" from "gateway gone". */
static void broadcast_batteries(void)
{
    for (uint8_t slot = 0; slot < JBD_BMS_MAX_BATTERIES; slot++) {
        if (!jbd_bms_slot_configured(slot)) {
            continue;
        }
        espnow_telem_msg_t msg = { .kind = ESPNOW_TELEM_BATTERY };
        espnow_battery_msg_t *b = &msg.battery;
        b->slot = slot;

        jbd_bms_status_t st;
        if (!jbd_bms_get_status(slot, &st) || !jbd_bms_healthy(slot)) {
            tx(&msg);   /* flags == 0: offline */
            continue;
        }
        b->flags = ESPNOW_BATTERY_FLAG_ONLINE;
        b->soc_percent = st.soc_percent;
        b->volts_cv = scale_u16(st.voltage_v, 100.0f);
        b->current_da = scale_i16(st.current_a, 10.0f);
        b->residual_dah = scale_u16(st.residual_ah, 10.0f);
        b->full_dah = scale_u16(st.full_capacity_ah, 10.0f);
        if (st.temp_count > 0) {
            float lo = st.temp_c[0];
            float hi = st.temp_c[0];
            for (uint8_t i = 1; i < st.temp_count; i++) {
                lo = st.temp_c[i] < lo ? st.temp_c[i] : lo;
                hi = st.temp_c[i] > hi ? st.temp_c[i] : hi;
            }
            b->flags |= ESPNOW_BATTERY_FLAG_TEMP_VALID;
            b->temp_min_dc = scale_i16(lo, 10.0f);
            b->temp_max_dc = scale_i16(hi, 10.0f);
        }
        tx(&msg);
    }
}
#endif

#if CONFIG_FIREFLY_SOLAR_ENABLED
/* Offline-flagged when unreachable, like the batteries; degrees F converted
 * here, once, at the single producer. */
static void broadcast_solar(void)
{
    espnow_telem_msg_t msg = { .kind = ESPNOW_TELEM_SOLAR };
    espnow_solar_msg_t *sol = &msg.solar;
    renogy_solar_status_t st;
    if (!renogy_solar_get_status(&st) || !renogy_solar_healthy()) {
        tx(&msg);   /* flags == 0: offline */
        return;
    }
    sol->flags = ESPNOW_SOLAR_FLAG_ONLINE;
    sol->charge_state = st.charge_state;
    sol->battery_soc = st.battery_soc;
    sol->battery_volts_cv = scale_u16(st.battery_voltage_v, 100.0f);
    sol->pv_volts_cv      = scale_u16(st.pv_voltage_v, 100.0f);
    sol->pv_current_ca    = scale_u16(st.pv_current_a, 100.0f);
    sol->pv_watts         = scale_u16((float)st.pv_power_w, 1.0f);
    sol->controller_temp_df = scale_i16(renogy_c_to_f(st.controller_temp_c), 10.0f);
    sol->battery_temp_df    = scale_i16(renogy_c_to_f(st.battery_temp_c), 10.0f);
    tx(&msg);
}
#endif

#if CONFIG_FIREFLY_EASYTOUCH_ENABLED
/* One frame per present zone -- hvac_panel's hvac_pump_timer_cb, verbatim in
 * substance. Silent with no status, exactly like hvac_panel: a viewing panel
 * ages the zones out on silence. */
static void broadcast_hvac(void)
{
    static easytouch_status_t st;   /* large: keep it off the task stack */
    if (!easytouch_client_get_status(&st)) {
        return;
    }
    for (uint8_t z = 0; z < EASYTOUCH_MAX_ZONES; z++) {
        const easytouch_zone_t *src = &st.zones[z];
        if (!src->present) {
            continue;
        }
        espnow_telem_msg_t msg = { .kind = ESPNOW_TELEM_HVAC };
        msg.hvac.zone = z;
        msg.hvac.flags = ESPNOW_HVAC_FLAG_PRESENT;
        msg.hvac.mode = src->mode;
        msg.hvac.current_mode = src->current_mode;
        switch (src->mode) {
        case EASYTOUCH_MODE_COOL:     msg.hvac.fan = src->cool_fan; break;
        case EASYTOUCH_MODE_HEAT:
        case EASYTOUCH_MODE_AQUA_HOT: msg.hvac.fan = src->heat_fan; break;
        case EASYTOUCH_MODE_AUTO:     msg.hvac.fan = src->auto_fan; break;
        case EASYTOUCH_MODE_FAN:      msg.hvac.fan = src->fan_only; break;
        default:                      msg.hvac.fan = 0; break;
        }
        msg.hvac.inside_f = src->inside_f;
        msg.hvac.cool_sp = src->cool_sp;
        msg.hvac.heat_sp = src->heat_sp;
        msg.hvac.auto_heat_sp = src->auto_heat_sp;
        msg.hvac.auto_cool_sp = src->auto_cool_sp;
        tx(&msg);
    }
}
#endif

/* Own task, not a timer callback: same reason as the proxy (float formatting
 * and real work do not belong on the shared Tmr Svc stack). */
#define TELEM_MS CONFIG_FIREFLY_TELEMETRY_INTERVAL_MS
#define EVERY(ms) (((uint32_t)(ms) + TELEM_MS - 1u) / TELEM_MS)

static void telemetry_task(void *arg)
{
    (void)arg;
#if CONFIG_FIREFLY_BATTERY_ENABLED
    uint32_t battery_tick = 0;
#endif
#if CONFIG_FIREFLY_SOLAR_ENABLED
    uint32_t solar_tick = 0;
#endif
#if CONFIG_FIREFLY_EASYTOUCH_ENABLED
    uint32_t hvac_tick = 0;
#endif
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(TELEM_MS));
#if CONFIG_FIREFLY_WD_ENABLED
        broadcast_shore_power();
#endif
#if CONFIG_FIREFLY_BATTERY_ENABLED
        if (++battery_tick >= EVERY(CONFIG_FIREFLY_BATTERY_POLL_INTERVAL_MS)) {
            battery_tick = 0;
            broadcast_batteries();
        }
#endif
#if CONFIG_FIREFLY_SOLAR_ENABLED
        if (++solar_tick >= EVERY(CONFIG_FIREFLY_SOLAR_POLL_INTERVAL_MS)) {
            solar_tick = 0;
            broadcast_solar();
        }
#endif
#if CONFIG_FIREFLY_EASYTOUCH_ENABLED
        if (++hvac_tick >= EVERY(CONFIG_FIREFLY_HVAC_BROADCAST_INTERVAL_MS)) {
            hvac_tick = 0;
            broadcast_hvac();
        }
#endif
    }
}

#if CONFIG_FIREFLY_GW_ESPNOW_STRESS_HZ > 0
/* Synthetic load: replays the cached real frames round-robin at
 * FIREFLY_GW_ESPNOW_STRESS_HZ, starting FIREFLY_GW_ESPNOW_STRESS_AFTER_S after
 * boot -- so one capture covers the normal rate first and the loaded rate
 * second without touching the board. */
static void stress_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS((uint32_t)CONFIG_FIREFLY_GW_ESPNOW_STRESS_AFTER_S * 1000u));
    ESP_LOGW(TAG, "ESP-NOW: synthetic load ON, %d frames/s on top of the real broadcasts",
             CONFIG_FIREFLY_GW_ESPNOW_STRESS_HZ);
    const TickType_t period = pdMS_TO_TICKS(1000u / CONFIG_FIREFLY_GW_ESPNOW_STRESS_HZ);
    TickType_t wake = xTaskGetTickCount();
    uint32_t next = 0;
    for (;;) {
        vTaskDelayUntil(&wake, period > 0 ? period : 1);
        espnow_telem_msg_t msg;
        bool have = false;
        portENTER_CRITICAL(&s_tx_mux);
        if (s_cache_n > 0) {
            msg = s_cache[next++ % s_cache_n];
            have = true;
        }
        portEXIT_CRITICAL(&s_tx_mux);
        if (!have) {
            continue;
        }
        const bool ok = espnow_link_send_telemetry(&msg);
        portENTER_CRITICAL(&s_tx_mux);
        if (ok) {
            s_tx.stress_sent++;
        } else {
            s_tx.stress_failed++;
        }
        portEXIT_CRITICAL(&s_tx_mux);
    }
}
#endif

/* Before BLE: espnow_link brings WiFi up, and the coexistence manager prefers
 * WiFi to be running before Bluedroid starts (as on the proxy). */
static void espnow_start(void)
{
    const esp_err_t err = espnow_link_init(ESPNOW_ROLE_TELEMETRY);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "ESP-NOW: init failed (%s) -- continuing BLE + CAN only",
                 esp_err_to_name(err));
        return;
    }
    s_espnow_up = true;
}

/* After BLE is up, so the first broadcasts have readings to send. */
static void espnow_start_tasks(void)
{
    if (!s_espnow_up) {
        return;
    }
    xTaskCreate(telemetry_task, "gw_telem", 4096, NULL, 5, NULL);
#if CONFIG_FIREFLY_GW_ESPNOW_STRESS_HZ > 0
    xTaskCreate(stress_task, "gw_stress", 3072, NULL, 4, NULL);
#endif
    ESP_LOGI(TAG, "ESP-NOW: broadcasting on channel %d -- shore every %d ms, batteries %d ms, "
                  "solar %d ms, thermostat %d ms; synthetic load %d/s after %d s",
             CONFIG_FIREFLY_ESPNOW_CHANNEL, CONFIG_FIREFLY_TELEMETRY_INTERVAL_MS,
             CONFIG_FIREFLY_BATTERY_POLL_INTERVAL_MS, CONFIG_FIREFLY_SOLAR_POLL_INTERVAL_MS,
             CONFIG_FIREFLY_HVAC_BROADCAST_INTERVAL_MS, CONFIG_FIREFLY_GW_ESPNOW_STRESS_HZ,
             CONFIG_FIREFLY_GW_ESPNOW_STRESS_AFTER_S);
}

static void report_espnow(void)
{
    if (!s_espnow_up) {
        ESP_LOGW(TAG, "ESP-NOW: not running");
        return;
    }
    static tx_stats_t prev;
    static uint32_t prev_ms;
    tx_stats_t now;
    portENTER_CRITICAL(&s_tx_mux);
    now = s_tx;
    portEXIT_CRITICAL(&s_tx_mux);

    uint32_t real = 0;
    uint32_t real_prev = 0;
    for (unsigned k = 0; k < TX_KINDS; k++) {
        real += now.sent[k];
        real_prev += prev.sent[k];
    }
    const uint32_t t = now_ms();
    const uint32_t dt = (prev_ms != 0 && t > prev_ms) ? t - prev_ms : 0;
    const uint32_t delta = (real - real_prev) + (now.stress_sent - prev.stress_sent);
    ESP_LOGI(TAG, "ESP-NOW: sent %" PRIu32 " (shore %" PRIu32 " batt %" PRIu32 " solar %" PRIu32
                  " hvac %" PRIu32 ") failed %" PRIu32 " | load sent %" PRIu32 " failed %" PRIu32
                  " | %.1f frames/s",
             real, now.sent[ESPNOW_TELEM_SHORE_POWER], now.sent[ESPNOW_TELEM_BATTERY],
             now.sent[ESPNOW_TELEM_SOLAR], now.sent[ESPNOW_TELEM_HVAC], now.failed,
             now.stress_sent, now.stress_failed,
             dt ? (double)delta * 1000.0 / (double)dt : 0.0);
    prev = now;
    prev_ms = t;
}

#endif /* CONFIG_FIREFLY_GW_ESPNOW_ENABLED */

/* --------------------------------------------------------------- main -- */

void app_main(void)
{
    ESP_LOGW(TAG, "firefly-gateway SIX-LINK + ESP-NOW test image (#98 step 2c): BLE clients "
                  "live, CAN listen-only, ESP-NOW telemetry broadcast");
    report_board();

    esp_err_t err = nvs_flash_init();   /* Bluedroid needs NVS; ble_host does not init it */
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

    can_start();
#if CONFIG_FIREFLY_GW_ESPNOW_ENABLED
    espnow_start();
#endif
    ble_start();
#if CONFIG_FIREFLY_GW_ESPNOW_ENABLED
    espnow_start_tasks();
#endif

    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(REPORT_MS));
        ESP_LOGI(TAG, "---- report @ %" PRIu32 " s | heap internal %u B (min %u), PSRAM %u B ----",
                 now_ms() / 1000u, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
        report_ble();
#if CONFIG_FIREFLY_GW_ESPNOW_ENABLED
        report_espnow();
#endif
        report_can();
    }
}
