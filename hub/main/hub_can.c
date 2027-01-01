/*
 * hub_can -- see hub_can.h.
 */
#include "hub_can.h"

#include <inttypes.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include "driver/twai.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "sdkconfig.h"

#include "can_recovery.h"
#include "firefly_dgn.h"

static const char *TAG = "hub_can";

#define CAN_CORE      0
#define RX_PRIO       12
#define TX_PRIO       11
#define TX_QUEUE_LEN  16
#define TANK_SLOTS    8u
#define TANK_STALE_MS 60000u
#define G6_STALE_MS   5000u
#define OUR_SA        ((uint8_t)CONFIG_FIREFLY_HUB_SOURCE_ADDR)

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
    uint8_t  percent;
    bool     valid;
    bool     known;
    uint32_t ms;
    uint8_t  raw[8];           /* the frame, for the phone */
} tank_state_t;

/* The gateway's block, 0FFC0-0FFCF: the last frame of each, and how many. */
typedef struct {
    uint8_t  data[8];
    uint32_t ms;
    uint32_t count;
} dgn_state_t;

static QueueHandle_t     s_tx_queue;
static bool              s_up;
static dimmer_state_t    s_dimmers[256];
static tank_state_t      s_tanks[TANK_SLOTS];
static dgn_state_t       s_dgns[16];
static volatile uint32_t s_g6_ms;
static volatile bool     s_g6_heard;

static volatile uint32_t s_rx;
static volatile uint32_t s_tx_ok;
static volatile uint32_t s_tx_fail;
static volatile uint32_t s_tx_refused;
static volatile uint32_t s_clash;   /* frames from another node using our address */
static hub_can_listener_t s_listener;
#define GATEWAY_STALE_MS 15000u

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
    const hub_can_listener_t fn = s_listener;
    if (changed && fn != NULL) {
        const uint8_t v[8] = { st.operating_level, st.load_on ? 1u : 0u };
        fn(HUB_CAN_LIGHT, st.instance, v);
    }
}

static void on_tank_status(const twai_message_t *m)
{
    rvc_tank_status_t st;
    if (!rvc_decode_tank_status(m->data, m->data_length_code, &st) || st.instance >= TANK_SLOTS) {
        return;
    }
    tank_state_t *tk = &s_tanks[st.instance];
    const bool changed = !tk->known || m->data_length_code != 8 || memcmp(tk->raw, m->data, 8) != 0;
    tk->percent = st.percent;
    tk->valid = st.valid;
    tk->ms = now_ms();
    tk->known = true;
    if (m->data_length_code == 8) {
        memcpy(tk->raw, m->data, 8);
    }
    const hub_can_listener_t fn = s_listener;
    if (changed && fn != NULL && m->data_length_code == 8) {
        fn(HUB_CAN_TANK, st.instance, tk->raw);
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
            continue;   /* RV-C uses 29-bit data frames only */
        }
        s_rx++;
        const rvc_id_t id = rvc_id_unpack(m.identifier);
        if (id.source_addr == RVC_SA_G6) {
            s_g6_ms = now_ms();
            if (!s_g6_heard) {
                s_g6_heard = true;
                ESP_LOGW(TAG, "G6 heard -- sending enabled");
            }
        }
        if (id.source_addr == OUR_SA) {
            /* The controller never receives its own frames: this is another node. */
            if (s_clash++ == 0u) {
                ESP_LOGE(TAG, "another node is using our address 0x%02X (DGN %05" PRIX32 ")",
                         OUR_SA, id.dgn);
            }
        }
        if (id.dgn == RVC_DGN_DC_DIMMER_STATUS_3) {
            on_dimmer_status(&m);
        } else if (id.dgn == RVC_DGN_TANK_STATUS) {
            on_tank_status(&m);
        } else if (fdgn_is_ours(id.dgn) && m.data_length_code == 8) {
            dgn_state_t *g = &s_dgns[id.dgn - FDGN_FIRST];
            memcpy(g->data, m.data, 8);
            g->ms = now_ms();
            g->count++;
            const hub_can_listener_t fn = s_listener;
            if (fn != NULL) {
                fn(HUB_CAN_DGN, (uint8_t)(id.dgn & 0xFFu), m.data);
            }
        }
    }
}

/* ------------------------------------------------------------------ TX -- */

/* Every second, sending or not, so a hub with nothing to send recovers too. */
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
            ESP_LOGW(TAG, "CAN controller is back on the bus");
        }
    }
    switch (can_recovery_step(&s_rec, st, now_ms())) {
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
        twai_message_t m = { .identifier = it.id, .extd = 1, .data_length_code = 8 };
        memcpy(m.data, it.data, 8);
        if (twai_transmit(&m, pdMS_TO_TICKS(100)) == ESP_OK) {
            s_tx_ok++;
        } else {
            s_tx_fail++;
        }
    }
}

/* ----------------------------------------------------------------- API -- */

bool hub_can_g6_alive(void)
{
    return s_g6_heard && now_ms() - s_g6_ms < G6_STALE_MS;
}

bool hub_can_send_dimmer(uint8_t instance, rvc_dimmer_cmd_t cmd, uint8_t level)
{
    if (!s_up || !s_g6_heard) {   /* quiet start (#134) */
        s_tx_refused++;
        return false;
    }
    const rvc_dimmer_command_t rc = {
        .instance = instance,
        .group = RVC_FIELD_NA,
        .level = level,
        .command = cmd,
        .duration = RVC_FIELD_NA,
    };
    tx_item_t it = { .id = rvc_id_pack(RVC_PRIORITY_DEFAULT, RVC_DGN_DC_DIMMER_COMMAND_2, OUR_SA) };
    rvc_encode_dc_dimmer_command_2(&rc, it.data);
    if (xQueueSend(s_tx_queue, &it, 0) != pdTRUE) {
        s_tx_refused++;
        return false;
    }
    return true;
}

bool hub_can_send_dgn(uint32_t dgn, const uint8_t data[8])
{
    if (!s_up || !s_g6_heard || !fdgn_is_ours(dgn)) {
        s_tx_refused++;
        return false;
    }
    tx_item_t it = { .id = rvc_id_pack(RVC_PRIORITY_DEFAULT, dgn, OUR_SA) };
    memcpy(it.data, data, 8);
    if (xQueueSend(s_tx_queue, &it, 0) != pdTRUE) {
        s_tx_refused++;
        return false;
    }
    return true;
}

bool hub_can_gateway_alive(void)
{
    const dgn_state_t *hb = &s_dgns[FDGN_GW_HEARTBEAT - FDGN_FIRST];
    return hb->count > 0u && now_ms() - hb->ms < GATEWAY_STALE_MS;
}

void hub_can_set_listener(hub_can_listener_t fn)
{
    s_listener = fn;
}

void hub_can_snapshot(hub_can_listener_t fn)
{
    for (unsigned i = 1; i < 256u; i++) {
        const dimmer_state_t d = s_dimmers[i];
        if (d.known) {
            const uint8_t v[8] = { d.level, d.on ? 1u : 0u };
            fn(HUB_CAN_LIGHT, (uint8_t)i, v);
        }
    }
    for (unsigned i = 0; i < TANK_SLOTS; i++) {
        if (s_tanks[i].known) {
            uint8_t raw[8];
            memcpy(raw, s_tanks[i].raw, 8);
            fn(HUB_CAN_TANK, (uint8_t)i, raw);
        }
    }
    for (unsigned i = 0; i < 16u; i++) {
        if (s_dgns[i].count > 0u) {
            uint8_t raw[8];
            memcpy(raw, s_dgns[i].data, 8);
            fn(HUB_CAN_DGN, (uint8_t)((FDGN_FIRST + i) & 0xFFu), raw);
        }
    }
}

esp_err_t hub_can_start(void)
{
    s_tx_queue = xQueueCreate(TX_QUEUE_LEN, sizeof(tx_item_t));
    if (s_tx_queue == NULL) {
        return ESP_ERR_NO_MEM;
    }
    twai_general_config_t g = TWAI_GENERAL_CONFIG_DEFAULT(
        CONFIG_FIREFLY_HUB_CAN_TX_GPIO, CONFIG_FIREFLY_HUB_CAN_RX_GPIO, TWAI_MODE_NORMAL);
    g.rx_queue_len = 32;
    g.tx_queue_len = 8;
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
        xTaskCreatePinnedToCore(can_tx_task, "can_tx", 3072, NULL, TX_PRIO, NULL, CAN_CORE) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGW(TAG, "CAN at 250 kbps, source address 0x%02X, TX=GPIO%d RX=GPIO%d; silent until the G6 is heard",
             OUR_SA, CONFIG_FIREFLY_HUB_CAN_TX_GPIO, CONFIG_FIREFLY_HUB_CAN_RX_GPIO);
    return ESP_OK;
}

void hub_can_report(void)
{
    if (!s_up) {
        ESP_LOGW(TAG, "CAN: not running");
        return;
    }
    twai_status_info_t st = { 0 };
    twai_get_status_info(&st);
    const uint32_t now = now_ms();
    uint32_t known = 0;
    uint32_t lit = 0;
    for (uint32_t i = 0; i < 256; i++) {
        known += s_dimmers[i].known ? 1u : 0u;
        lit += s_dimmers[i].known && s_dimmers[i].on ? 1u : 0u;
    }
    ESP_LOGI(TAG, "CAN: G6 %s | state=%d rx=%" PRIu32 " buserr=%" PRIu32 " rxerr=%" PRIu32
                  " txerr=%" PRIu32 " | tx ok %" PRIu32 " fail %" PRIu32 " refused %" PRIu32
                  " | address clash %" PRIu32 " | lights %" PRIu32 " known, %" PRIu32 " on",
             hub_can_g6_alive() ? "heard" : (s_g6_heard ? "SILENT" : "not heard yet (sending nothing)"),
             (int)st.state, s_rx, st.bus_error_count, st.rx_error_counter, st.tx_error_counter,
             s_tx_ok, s_tx_fail, s_tx_refused, s_clash, known, lit);
    for (uint32_t i = 0; i < 256; i++) {
        if (s_dimmers[i].known && s_dimmers[i].on) {
            ESP_LOGI(TAG, "  light %3" PRIu32 " on, level %u", i, s_dimmers[i].level);
        }
    }
    for (uint32_t i = 0; i < TANK_SLOTS; i++) {
        const tank_state_t tk = s_tanks[i];
        if (tk.known) {
            ESP_LOGI(TAG, "  tank %" PRIu32 ": %u %%%s", i, tk.percent,
                     tk.valid && now - tk.ms < TANK_STALE_MS ? "" : " (stale)");
        }
    }
    for (uint32_t i = 0; i < 16u; i++) {
        const dgn_state_t d = s_dgns[i];
        if (d.count > 0u) {
            ESP_LOGI(TAG, "  DGN %05" PRIX32 ": %" PRIu32 " frames, last %" PRIu32 " s ago",
                     FDGN_FIRST + i, d.count, (now - d.ms) / 1000u);
        }
    }
}
