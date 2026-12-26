/*
 * gw_can — see gw_can.h.
 */
#include "gw_can.h"

#include <inttypes.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include "driver/twai.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "sdkconfig.h"

#include "bus_survey.h"
#include "can_recovery.h"

static const char *TAG = "gw_can";

#define CAN_CORE        0
#define RX_PRIO         12
#define TX_PRIO         11
#define TX_QUEUE_LEN    32
#define SURVEY_CAP      256u
#define TANK_SLOTS      32u
#define TANK_STALE_MS   60000u   /* the SeeLevel repeats every couple of seconds */
#define G6_STALE_MS     5000u

#ifdef CONFIG_FIREFLY_GW_CAN_PUBLISH
#define CAN_TRANSMITS 1
#else
#define CAN_TRANSMITS 0
#endif

/* One queued frame: identifier already packed, 8 data bytes. */
typedef struct {
    uint32_t id;
    uint8_t  data[8];
} tx_item_t;

typedef struct {
    uint8_t level;
    bool    on;
    bool    known;
} dimmer_state_t;

typedef struct {
    uint8_t percent;
    bool    valid;
    bool    known;
    uint32_t ms;
} tank_state_t;

static QueueHandle_t   s_tx_queue;
static bool            s_up;
static survey_t        s_sv;
static survey_entry_t *s_tab;

/* Written only by can_rx; read by the resync/telemetry callers. A torn read
 * of one 3-byte entry at worst re-sends a stale value once, so no lock. */
static dimmer_state_t  s_dimmers[256];
static tank_state_t    s_tanks[TANK_SLOTS];
static volatile uint32_t s_g6_ms;
static volatile bool   s_g6_heard;

static gw_can_status_cb_t   s_status_cb;
static void                *s_status_ctx;
static gw_can_hvac_cmd_cb_t s_hvac_cb;
static void                *s_hvac_ctx;
static gw_can_valve_cmd_cb_t s_valve_cb;
static void                *s_valve_ctx;

static volatile uint32_t s_tx_ok;
static volatile uint32_t s_tx_fail;
static volatile uint32_t s_tx_dropped;
static volatile uint32_t s_hvac_cmds;

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

/* ------------------------------------------------------------------ RX -- */

static void on_dimmer_status(const twai_message_t *m)
{
    rvc_dimmer_status_t st;
    if (!rvc_decode_dc_dimmer_status_3(m->data, m->data_length_code, &st)) {
        return;
    }
    dimmer_state_t *d = &s_dimmers[st.instance];
    const bool changed = !d->known || d->level != st.operating_level || d->on != st.load_on;
    d->level = st.operating_level;
    d->on = st.load_on;
    d->known = true;
    if (changed && s_status_cb != NULL) {
        s_status_cb(st.instance, st.operating_level, st.load_on, s_status_ctx);
    }
}

static void on_tank_status(const twai_message_t *m)
{
    rvc_tank_status_t st;
    if (!rvc_decode_tank_status(m->data, m->data_length_code, &st) || st.instance >= TANK_SLOTS) {
        return;
    }
    s_tanks[st.instance].percent = st.percent;
    s_tanks[st.instance].valid = st.valid;
    s_tanks[st.instance].ms = now_ms();
    s_tanks[st.instance].known = true;
}

static void on_hvac_cmd(const twai_message_t *m, uint8_t sa)
{
    fdgn_hvac_cmd_t cmd;
    if (!fdgn_decode_hvac_cmd(m->data, m->data_length_code, &cmd)) {
        ESP_LOGW(TAG, "malformed 0FFCA from 0x%02X ignored", sa);
        return;
    }
    s_hvac_cmds++;
    if (s_hvac_cb != NULL) {
        s_hvac_cb(&cmd, sa, s_hvac_ctx);
    }
}

static void on_valve_cmd(const twai_message_t *m, uint8_t sa)
{
    fdgn_valve_cmd_t cmd;
    if (!fdgn_decode_valve_cmd(m->data, m->data_length_code, &cmd)) {
        ESP_LOGW(TAG, "malformed 0FFCE from 0x%02X ignored", sa);
        return;
    }
    if (s_valve_cb != NULL) {
        s_valve_cb(&cmd, sa, s_valve_ctx);
    }
}

static void can_rx_task(void *arg)
{
    (void)arg;
    twai_message_t m;
    for (;;) {
        if (twai_receive(&m, portMAX_DELAY) != ESP_OK) {
            continue;
        }
        if (!m.extd || m.rtr) {
            continue;   /* RV-C uses 29-bit data frames exclusively */
        }
        const rvc_id_t id = rvc_id_unpack(m.identifier);
        if (id.source_addr == RVC_SA_G6) {
            s_g6_ms = now_ms();
            if (!s_g6_heard) {
                s_g6_heard = true;
                ESP_LOGI(TAG, "G6 heard -- sending enabled");
            }
        }
        survey_note(&s_sv, now_ms(), id.dgn, id.source_addr, m.data_length_code, m.data);

        if (id.dgn == RVC_DGN_DC_DIMMER_STATUS_3) {
            on_dimmer_status(&m);
        } else if (id.dgn == RVC_DGN_TANK_STATUS) {
            on_tank_status(&m);
        } else if (id.dgn == FDGN_HVAC_CMD) {
            on_hvac_cmd(&m, id.source_addr);
        } else if (id.dgn == FDGN_VALVE_CMD) {
            on_valve_cmd(&m, id.source_addr);
        }
    }
}

/* ------------------------------------------------------------------ TX -- */

/* Runs every second whether or not anything is being sent, so a gateway with
 * nothing to send recovers too. The schedule is can_recovery.c's. */
static void check_controller(void)
{
    static can_recovery_t s_rec;
    static bool s_was_down;
    twai_status_info_t info;
    if (twai_get_status_info(&info) != ESP_OK) {
        return;
    }
    can_link_state_t st = CAN_LINK_RUNNING;
    switch (info.state) {
    case TWAI_STATE_BUS_OFF:    st = CAN_LINK_BUS_OFF; break;
    case TWAI_STATE_RECOVERING: st = CAN_LINK_RECOVERING; break;
    case TWAI_STATE_STOPPED:    st = CAN_LINK_STOPPED; break;
    default: break;
    }
    if ((st != CAN_LINK_RUNNING) != s_was_down) {
        s_was_down = st != CAN_LINK_RUNNING;
        if (s_was_down) {
            ESP_LOGE(TAG, "CAN controller is off the bus");
        } else {
            ESP_LOGI(TAG, "CAN controller is back on the bus");
        }
    }
    switch (can_recovery_step(&s_rec, st, (uint32_t)(esp_timer_get_time() / 1000))) {
    case CAN_DO_RECOVER:
        ESP_LOGW(TAG, "bus-off -- recovery try");
        twai_initiate_recovery();
        break;
    case CAN_DO_START:
        twai_start();
        break;
    default:
        break;
    }
}

static void can_tx_task(void *arg)
{
    (void)arg;
    tx_item_t it;
    for (;;) {
        const bool have = xQueueReceive(s_tx_queue, &it, pdMS_TO_TICKS(1000)) == pdTRUE;
        check_controller();
        if (!have) {
            continue;
        }
        twai_message_t m = {
            .identifier = it.id,
            .extd = 1,
            .data_length_code = 8,
        };
        memcpy(m.data, it.data, 8);
        const esp_err_t err = twai_transmit(&m, pdMS_TO_TICKS(100));
        if (err == ESP_OK) {
            s_tx_ok++;
        } else {
            s_tx_fail++;
            ESP_LOGW(TAG, "TX failed (%s) id=0x%08" PRIX32, esp_err_to_name(err), it.id);
        }
    }
}

static bool enqueue(uint32_t dgn, const uint8_t data[8])
{
    if (!CAN_TRANSMITS || !s_up || s_tx_queue == NULL) {
        return false;
    }
    /* Quiet start (#134): the main switch powers the whole coach at once, and
     * nothing here speaks before the G6 has. */
    if (!s_g6_heard) {
        return false;
    }
    tx_item_t it = {
        .id = rvc_id_pack(RVC_PRIORITY_DEFAULT, dgn, (uint8_t)CONFIG_FIREFLY_GW_SOURCE_ADDR),
    };
    memcpy(it.data, data, 8);
    if (xQueueSend(s_tx_queue, &it, 0) != pdTRUE) {
        s_tx_dropped++;
        return false;
    }
    return true;
}

/* ----------------------------------------------------------------- API -- */

bool gw_can_can_transmit(void)
{
    return CAN_TRANSMITS && s_up;
}

bool gw_can_send_dgn(uint32_t dgn, const uint8_t data[FDGN_LEN])
{
    return enqueue(dgn, data);
}

bool gw_can_send_dimmer(uint8_t instance, rvc_dimmer_cmd_t cmd, uint8_t level, uint8_t duration)
{
    const rvc_dimmer_command_t rc = {
        .instance = instance,
        .group = RVC_FIELD_NA,   /* instance-addressed: no group */
        .level = level,
        .command = cmd,
        .duration = duration,
    };
    uint8_t data[8];
    rvc_encode_dc_dimmer_command_2(&rc, data);
    return enqueue(RVC_DGN_DC_DIMMER_COMMAND_2, data);
}

void gw_can_set_status_cb(gw_can_status_cb_t cb, void *ctx)
{
    s_status_ctx = ctx;
    s_status_cb = cb;
}

void gw_can_set_valve_cmd_cb(gw_can_valve_cmd_cb_t cb, void *ctx)
{
    s_valve_ctx = ctx;
    s_valve_cb = cb;
}

void gw_can_set_hvac_cmd_cb(gw_can_hvac_cmd_cb_t cb, void *ctx)
{
    s_hvac_ctx = ctx;
    s_hvac_cb = cb;
}

bool gw_can_g6_alive(void)
{
    return s_g6_heard && now_ms() - s_g6_ms < G6_STALE_MS;
}

bool gw_can_get_dimmer(uint8_t instance, bool *on)
{
    const dimmer_state_t d = s_dimmers[instance];
    if (!d.known || !gw_can_g6_alive()) {
        return false;
    }
    *on = d.on;
    return true;
}

void gw_can_for_each_status(gw_can_status_cb_t cb, void *ctx)
{
    /* With the G6 silent these are memories, not states: say nothing, and the
     * wireless panel shows its lights as unknown. */
    if (cb == NULL || !gw_can_g6_alive()) {
        return;
    }
    for (uint32_t i = 0; i < 256; i++) {
        const dimmer_state_t d = s_dimmers[i];
        if (d.known) {
            cb((uint8_t)i, d.level, d.on, ctx);
        }
    }
}

void gw_can_for_each_tank(gw_can_tank_cb_t cb, void *ctx)
{
    if (cb == NULL) {
        return;
    }
    for (uint32_t i = 0; i < TANK_SLOTS; i++) {
        const tank_state_t t = s_tanks[i];
        if (t.known) {
            cb((uint8_t)i, t.percent, t.valid && now_ms() - t.ms < TANK_STALE_MS, ctx);
        }
    }
}

esp_err_t gw_can_start(void)
{
    s_tab = heap_caps_calloc(SURVEY_CAP, sizeof(survey_entry_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_tab == NULL) {
        ESP_LOGE(TAG, "no memory for the survey table");
        return ESP_ERR_NO_MEM;
    }
    survey_init(&s_sv, s_tab, SURVEY_CAP, now_ms());

    s_tx_queue = xQueueCreate(TX_QUEUE_LEN, sizeof(tx_item_t));
    if (s_tx_queue == NULL) {
        return ESP_ERR_NO_MEM;
    }

    /* Listen-only unless publishing: then the controller never drives the
     * bus, not even ACK bits. */
    twai_general_config_t g = TWAI_GENERAL_CONFIG_DEFAULT(
        CONFIG_FIREFLY_GW_CAN_TX_GPIO, CONFIG_FIREFLY_GW_CAN_RX_GPIO,
        CAN_TRANSMITS ? TWAI_MODE_NORMAL : TWAI_MODE_LISTEN_ONLY);
    g.rx_queue_len = 32;
    g.tx_queue_len = 16;
    const twai_timing_config_t t = TWAI_TIMING_CONFIG_250KBITS();
    const twai_filter_config_t f = TWAI_FILTER_CONFIG_ACCEPT_ALL();

    esp_err_t err = twai_driver_install(&g, &t, &f);
    if (err == ESP_OK) {
        err = twai_start();
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "start failed (%s)", esp_err_to_name(err));
        return err;
    }
    s_up = true;

    if (xTaskCreatePinnedToCore(can_rx_task, "can_rx", 4096, NULL, RX_PRIO, NULL, CAN_CORE) != pdPASS ||
        xTaskCreatePinnedToCore(can_tx_task, "can_tx", 4096, NULL, TX_PRIO, NULL, CAN_CORE) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    if (CAN_TRANSMITS) {
        ESP_LOGI(TAG, "CAN: NORMAL mode at 250 kbps, source address 0x%02X, TX=GPIO%d RX=GPIO%d",
                 (unsigned)CONFIG_FIREFLY_GW_SOURCE_ADDR, CONFIG_FIREFLY_GW_CAN_TX_GPIO,
                 CONFIG_FIREFLY_GW_CAN_RX_GPIO);
    } else {
        ESP_LOGI(TAG, "CAN: LISTEN-ONLY at 250 kbps (publishing disabled), TX=GPIO%d RX=GPIO%d",
                 CONFIG_FIREFLY_GW_CAN_TX_GPIO, CONFIG_FIREFLY_GW_CAN_RX_GPIO);
    }
    return ESP_OK;
}

void gw_can_report(void)
{
    if (!s_up) {
        ESP_LOGW(TAG, "CAN: not running");
        return;
    }
    twai_status_info_t st = { 0 };
    twai_get_status_info(&st);
    uint32_t dimmers = 0;
    for (uint32_t i = 0; i < 256; i++) {
        dimmers += s_dimmers[i].known ? 1u : 0u;
    }
    if (!gw_can_g6_alive()) {
        ESP_LOGW(TAG, "CAN: G6 %s", s_g6_heard ? "has gone silent"
                                                : "not heard yet -- sending nothing");
    }
    ESP_LOGI(TAG, "CAN: state=%d rx=%" PRIu32 " keys=%u missed=%" PRIu32 " overrun=%" PRIu32
                  " buserr=%" PRIu32 " rxerr=%" PRIu32 " txerr=%" PRIu32 " | tx ok %" PRIu32
                  " fail %" PRIu32 " dropped %" PRIu32 " | dimmers %" PRIu32 " | hvac cmds %" PRIu32,
             (int)st.state, s_sv.total_frames, (unsigned)s_sv.used, st.rx_missed_count,
             st.rx_overrun_count, st.bus_error_count, st.rx_error_counter, st.tx_error_counter,
             s_tx_ok, s_tx_fail, s_tx_dropped, dimmers, s_hvac_cmds);
    for (size_t i = 0; i < s_sv.used && i < 32u; i++) {
        const survey_entry_t *e = &s_tab[i];
        const uint32_t avg = (e->count > 1) ? (e->last_ms - e->first_ms) / (e->count - 1u) : 0u;
        ESP_LOGI(TAG, "  CAN %05" PRIX32 " sa=%02X b0=%02X n=%" PRIu32 " avg=%" PRIu32 "ms",
                 e->dgn, e->sa, e->b0, e->count, avg);
    }
}
