/*
 * gw_valve -- see gw_valve.h. The rules are components/valve_relay; this is
 * the one task that owns them, so nothing here needs a lock.
 *
 * Commands are taken from CAN only. No wireless panel has valve buttons, and
 * one that gets them reaches the valve node directly: signed frames are
 * broadcasts, so relaying them too would deliver each command twice.
 */
#include "gw_valve.h"

#include <inttypes.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "nvs.h"

#include "espnow_link.h"
#include "firefly_dgn.h"
#include "gw_can.h"
#include "valve_relay.h"

static const char *TAG = "gw_valve";

#define PUBLISH_MS   15000
#define TICK_IDLE_MS 1000
#define TICK_BUSY_MS 20

_Static_assert((int)FDGN_VALVE_ACT_OPEN == (int)ESPNOW_VALVE_ACTION_OPEN &&
               (int)FDGN_VALVE_ACT_CLOSE == (int)ESPNOW_VALVE_ACTION_CLOSE &&
               (int)FDGN_VALVE_CLOSED == (int)ESPNOW_VALVE_POS_CLOSED &&
               (int)FDGN_VALVE_OPEN == (int)ESPNOW_VALVE_POS_OPEN,
               "CAN and radio must number valve actions and positions alike");

typedef struct {
    bool     is_cmd;
    bool     is_restart;   /* the node's answer, in `value` */
    uint8_t  valve;
    uint8_t  value;     /* action or position */
    uint8_t  source;    /* CAN source address of a command */
    uint16_t id;
} event_t;

static QueueHandle_t s_q;
static valve_restart_t s_restart;      /* zero at every start, so each start asks once */
static valve_relay_t s_relay;          /* gw_valve task only; the report reads counters */
static bool          s_known;          /* a valve node has been heard, ever (NVS) */
static volatile bool s_fresh;
static uint32_t      s_published;

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static void post(const event_t *e)
{
    if (xQueueSend(s_q, e, 0) != pdTRUE) {
        ESP_LOGW(TAG, "queue full -- valve %s lost", e->is_cmd ? "command" : "status");
    }
}

static void can_cmd(const fdgn_valve_cmd_t *cmd, uint8_t sa, void *ctx)
{
    (void)ctx;
    const event_t e = { .is_cmd = true, .valve = cmd->valve, .value = cmd->action, .source = sa };
    post(&e);
}

static void radio_status(const espnow_valve_status_msg_t *msg, void *ctx)
{
    (void)ctx;
    const event_t e = { .valve = msg->valve, .value = msg->position, .id = msg->cmd_id };
    post(&e);
}

static void radio_restart(const espnow_valve_restart_msg_t *msg, void *ctx)
{
    (void)ctx;
    const event_t e = { .is_restart = true, .value = msg->code };
    post(&e);
}

/* Until a valve node has been heard for the first time the gateway says
 * nothing, and the panels show "no status" and not a failure. Remembered over
 * a restart, so a node that has died is reported as offline. */
static void remember_node(void)
{
    if (s_known) {
        return;
    }
    s_known = true;
    ESP_LOGI(TAG, "first report from a valve node");
    nvs_handle_t h;
    if (nvs_open("gw_valve", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u8(h, "known", 1);
        nvs_commit(h);
        nvs_close(h);
    }
}

static void publish(uint32_t now)
{
    for (uint8_t v = 0; v < VALVE_RELAY_VALVES; v++) {
        const valve_relay_slot_t *s = &s_relay.slot[v];
        /* Give the node its 45 s after our own start before calling it gone. */
        if (!s->fresh &&
            (!s_known || esp_timer_get_time() < (int64_t)VALVE_RELAY_FRESH_MS * 1000)) {
            continue;
        }
        const fdgn_valve_status_t st = {
            .valve = v,
            .position = s->fresh ? s->position : (uint8_t)FDGN_VALVE_UNKNOWN,
            .age_s = s->fresh ? (uint8_t)((now - s->heard_ms) / 1000u) : FDGN_U8_NA,
            .node_fresh = s->fresh,
        };
        uint8_t f[FDGN_LEN];
        fdgn_encode_valve_status(&st, f);
        if (gw_can_send_dgn(FDGN_VALVE_STATUS, f)) {
            s_published++;
        }
    }
}

static bool handle(const event_t *e, uint32_t now)
{
    if (e->is_restart) {
        if (valve_restart_answer(&s_restart, e->value)) {
            ESP_LOGI(TAG, "valve node %s", s_restart.starting ? "has restarted"
                                                             : "had only just started itself");
        } else if (!s_restart.done) {
            ESP_LOGI(TAG, "valve node: %s", e->value == VALVE_RESTART_STARTING
                                                ? "restarting" : "busy, asking again");
        }
        return false;
    }
    if (e->is_cmd) {
        const bool ok = valve_relay_submit(&s_relay, e->valve, e->value, now);
        ESP_LOGI(TAG, "valve %u %s from CAN 0x%02X%s", e->valve,
                 e->value == ESPNOW_VALVE_ACTION_OPEN ? "OPEN" : "CLOSE", e->source,
                 ok ? "" : " refused");
        return false;
    }
    remember_node();
    const uint32_t confirmed = s_relay.confirmed;
    const bool news = valve_relay_status(&s_relay, e->valve, e->value, e->id, now);
    if (s_relay.confirmed != confirmed) {
        ESP_LOGI(TAG, "valve %u: command %u received by the valve node", e->valve, e->id);
    }
    if (news) {
        ESP_LOGI(TAG, "valve %u position %u", e->valve, e->value);
    }
    /* For a wireless panel out of the valve node's reach. */
    const espnow_valve_status_msg_t m = { .valve = e->valve, .position = e->value,
                                          .cmd_id = e->id };
    espnow_link_send_valve_status(&m);
    return news;
}

static void valve_task(void *arg)
{
    (void)arg;
    uint32_t last_pub = now_ms();
    for (;;) {
        event_t e;
        const uint32_t wait = valve_relay_pending(&s_relay) ? TICK_BUSY_MS : TICK_IDLE_MS;
        bool news = false;
        if (xQueueReceive(s_q, &e, pdMS_TO_TICKS(wait)) == pdTRUE) {
            do {
                news |= handle(&e, now_ms());
            } while (xQueueReceive(s_q, &e, 0) == pdTRUE);
        }
        const uint32_t now = now_ms();

        valve_relay_cmd_t c;
        const uint32_t gave_up = s_relay.gave_up;
        while (valve_relay_poll(&s_relay, now, &c)) {
            const espnow_valve_cmd_msg_t m = { .valve = c.valve, .action = c.action, .id = c.id };
            espnow_link_send_valve_cmd(&m);
        }
        if (s_relay.gave_up != gave_up) {
            ESP_LOGW(TAG, "no answer from the valve node -- command dropped");
        }

        const bool settled = s_restart.done;
        if (valve_restart_poll(&s_restart, now, valve_relay_pending(&s_relay))) {
            const espnow_valve_restart_msg_t m = { .code = VALVE_RESTART_ASK };
            espnow_link_send_valve_restart(&m);
        }
        if (s_restart.done && !settled) {
            ESP_LOGW(TAG, "no restart confirmed by the valve node -- no longer asking");
        }

        if (valve_relay_expire(&s_relay, now)) {
            ESP_LOGW(TAG, "valve node silent for %u s", (unsigned)(VALVE_RELAY_FRESH_MS / 1000u));
            news = true;
        }
        s_fresh = s_relay.slot[0].fresh || s_relay.slot[1].fresh;

        if (news || now - last_pub >= PUBLISH_MS) {
            last_pub = now;
            publish(now);
        }
    }
}

esp_err_t gw_valve_start(void)
{
    nvs_handle_t h;
    if (nvs_open("gw_valve", NVS_READONLY, &h) == ESP_OK) {
        uint8_t known = 0;
        s_known = nvs_get_u8(h, "known", &known) == ESP_OK && known != 0;
        nvs_close(h);
    }
    valve_relay_init(&s_relay, (uint16_t)esp_random());
    s_q = xQueueCreate(8, sizeof(event_t));
    if (s_q == NULL || xTaskCreate(valve_task, "gw_valve", 4096, NULL, 7, NULL) != pdPASS) {
        ESP_LOGE(TAG, "not started");
        return ESP_ERR_NO_MEM;
    }
    gw_can_set_valve_cmd_cb(can_cmd, NULL);
    espnow_link_set_valve_status_rx_cb(radio_status, NULL);
    espnow_link_set_valve_restart_answer_rx_cb(radio_restart, NULL);
    ESP_LOGI(TAG, "valve relay on: 0FFCE -> valve node, positions -> 0FFCD (valve node %s)",
             s_known ? "known" : "not heard yet");
    return ESP_OK;
}

bool gw_valve_node_fresh(void)
{
    return s_fresh;
}

void gw_valve_report(void)
{
    ESP_LOGI(TAG, "valve node %s | commands %" PRIu32 " received %" PRIu32 " no answer %" PRIu32
                  " | 0FFCD sent %" PRIu32,
             s_fresh ? "up" : s_known ? "SILENT" : "not heard yet", s_relay.commands,
             s_relay.confirmed, s_relay.gave_up, s_published);
}
