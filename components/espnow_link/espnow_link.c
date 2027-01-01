#include "espnow_link.h"

#include "sdkconfig.h"

/* Off unless the project's Kconfig turns it on (only the hub, for now). */
#ifndef CONFIG_FIREFLY_ESPNOW_FW_FRAMES
#define CONFIG_FIREFLY_ESPNOW_FW_FRAMES 0
#endif

#include <inttypes.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "freertos/timers.h"

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_now.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

#include "espnow_auth.h"

static const char *TAG = "espnow_link";

#define ESPNOW_TASK_CORE        0
#define ESPNOW_TASK_PRIO        10
#define ESPNOW_TASK_STACK       4096
#define RX_QUEUE_LEN            16
/* Update frames (#140) get their own queue and task: on a panel the main
 * receive task waits for the display lock whenever it hands a reading to the
 * screen, and update pieces queued behind it were dropped, slowing a transfer
 * to a crawl (bedroom_remote, 2026-12-27: ~0.6 KB/s against the gateway's
 * ~20 KB/s). */
#define FW_QUEUE_LEN            16
#define FW_TASK_PRIO            9

typedef enum {
    ESPNOW_FRAME_CMD = 1,
    ESPNOW_FRAME_STATUS = 2,
    ESPNOW_FRAME_TELEMETRY = 3,
    ESPNOW_FRAME_HVAC_CMD = 4,
    ESPNOW_FRAME_VALVE_CMD = 5,
    ESPNOW_FRAME_VALVE_STATUS = 6,
    /* 7 is ESPNOW_AUTH_TYPE_HELLO. */
    ESPNOW_FRAME_VALVE_RESTART = 8,
    ESPNOW_FRAME_VALVE_RESTART_ANSWER = 9,
    /* 10..15: firmware-update frames, ESPNOW_FW_FRAME_* in espnow_link.h */
} espnow_frame_type_t;

_Static_assert(ESPNOW_FW_FRAME_OFFER == ESPNOW_FRAME_VALVE_RESTART_ANSWER + 1u,
               "update frame types must follow the fixed-size ones");

/*
 * The payload sizes are part of the wire format: a frame whose payload is not
 * exactly the expected size is dropped, silently, so a node still running the
 * old size goes deaf with no error on either side. If one of these fires, make
 * the new field fit, or reflash every radio node together.
 */
_Static_assert(sizeof(espnow_cmd_msg_t) == 12 && sizeof(espnow_status_msg_t) == 3 &&
               sizeof(espnow_hvac_cmd_msg_t) == 4 && sizeof(espnow_telem_msg_t) == 18,
               "light, thermostat or telemetry payload size changed");
_Static_assert(sizeof(espnow_valve_cmd_msg_t) == 4 && sizeof(espnow_valve_status_msg_t) == 4 &&
               sizeof(espnow_valve_restart_msg_t) == 4,
               "valve payload size changed");

/* Big enough for the largest frame this node takes. Update pieces (#140) are
 * ~220 bytes; a node that does not take updates keeps the small buffers, so
 * its RX queue and its senders' stacks (the HELLO timer among them) are
 * unchanged. */
#if CONFIG_FIREFLY_ESPNOW_FW_FRAMES
#define LINK_MAX_FRAME ESPNOW_AUTH_MAX_FRAME
#else
#define LINK_MAX_FRAME (ESPNOW_AUTH_OVERHEAD + 32u)
#endif
#define RX_ITEM_MAX LINK_MAX_FRAME
typedef struct {
    uint8_t len;
    uint8_t src[6];             /* sender MAC as the radio reported it */
    uint8_t data[RX_ITEM_MAX];
} rx_item_t;

_Static_assert(ESPNOW_AUTH_OVERHEAD + sizeof(espnow_telem_msg_t) <= RX_ITEM_MAX,
               "rx item too small for the largest fixed-size frame");
_Static_assert(RX_ITEM_MAX <= ESPNOW_AUTH_MAX_FRAME && RX_ITEM_MAX <= 250u,
               "rx item larger than a frame can be");

/* A node HELLOs often enough that a receiver's liveness window (5 s) and the
 * replay sync window (30 s) both stay satisfied by HELLOs alone. */
#define HELLO_PERIOD_MS         3000u
/* Counter persistence: reserve this many counters per NVS write. On boot the
 * stored value is the start and stored + block is written back, so a reset
 * can only ever skip counters forward, never reuse one. */
#define COUNTER_BLOCK           16384u
#define TEST_KEY_NAG_MS         60000u

static uint8_t           s_key[ESPNOW_AUTH_KEY_LEN];
static bool              s_key_is_test;
static uint8_t           s_my_mac[6];
static uint32_t          s_counter;
static uint32_t          s_counter_ceiling;
static SemaphoreHandle_t s_tx_lock;
static nvs_handle_t      s_nvs;
static bool              s_nvs_ok;
/* Each receive task keeps its own replay table, so each sees one sender's
 * counters in the order they were sent. A shared table let a HELLO handled on
 * one task mark update pieces still queued for the other as replays. A
 * sender's counter rises across all its frames, so it also rises within each
 * task's share; HELLOs go to both, so both stay in sync. */
typedef struct {
    QueueHandle_t        q;
    espnow_auth_replay_t replay;
} rx_lane_t;
static rx_lane_t     s_main_lane;
static rx_lane_t     s_fw_lane;
static QueueHandle_t s_fw_queue;   /* update frames, when CONFIG_FIREFLY_ESPNOW_FW_FRAMES */

static espnow_link_auth_stats_t s_auth_stats;
static portMUX_TYPE             s_stats_mux = portMUX_INITIALIZER_UNLOCKED;

#define STAT_INC(field)                       \
    do {                                      \
        portENTER_CRITICAL(&s_stats_mux);     \
        s_auth_stats.field++;                 \
        portEXIT_CRITICAL(&s_stats_mux);      \
    } while (0)

static const uint8_t k_broadcast_mac[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };

/* Send-failure recovery (#145). The gateway once spent hours with every
 * broadcast failing after 16 h up, and nothing noticed. A run of failures with
 * no success in between restarts ESP-NOW after TX_STUCK_RADIO_MS, and again
 * every TX_STUCK_RADIO_MS while it lasts (a node with no stuck callback must not
 * stay deaf after one failed restart); if that does not cure it, the
 * application's stuck callback (if any) is called once, after TX_STUCK_APP_MS.
 * Times compared as differences, so the 49.7-day wrap is safe. */
#define TX_STUCK_RADIO_MS   30000u
#define TX_STUCK_APP_MS     60000u
#define TX_FAIL_LOG_MS      10000u
#define HEALTH_CHECK_MS     1000u

static bool                   s_tx_failing;       /* in a run of failures */
static uint32_t               s_tx_fail_start_ms;
static uint32_t               s_tx_fail_log_ms;
static bool                   s_radio_restarted;  /* already tried in this run */
static uint32_t               s_radio_restart_ms; /* last try */
static bool                   s_app_called;       /* stuck callback already called in this run */
static espnow_link_stuck_cb_t s_stuck_cb;

static QueueHandle_t s_rx_queue;

static espnow_cmd_rx_cb_t s_cmd_cb;
static void *s_cmd_cb_ctx;
static espnow_status_rx_cb_t s_status_cb;
static void *s_status_cb_ctx;
static espnow_telem_rx_cb_t s_telem_cb;
static void *s_telem_cb_ctx;
static espnow_hvac_cmd_rx_cb_t s_hvac_cmd_cb;
static void *s_hvac_cmd_cb_ctx;
static espnow_valve_cmd_rx_cb_t s_valve_cmd_cb;
static void *s_valve_cmd_cb_ctx;
static espnow_valve_status_rx_cb_t s_valve_status_cb;
static void *s_valve_status_cb_ctx;
static espnow_valve_restart_rx_cb_t s_valve_restart_cb;
static void *s_valve_restart_cb_ctx;
static espnow_valve_restart_rx_cb_t s_valve_restart_answer_cb;
static void *s_valve_restart_answer_cb_ctx;
static espnow_fw_rx_cb_t s_fw_cb;
static void *s_fw_cb_ctx;
static espnow_fw_rx_cb_t s_net_cb;
static void *s_net_cb_ctx;

static bool is_fw_type(uint8_t type)
{
    return type >= ESPNOW_FW_FRAME_OFFER && type <= ESPNOW_FW_FRAME_PAIR_STATE;
}

static bool is_net_type(uint8_t type)
{
    return type >= ESPNOW_FW_FRAME_NET_CMD && type <= ESPNOW_FW_FRAME_PAIR_STATE;
}

/* Payload size for a frame type, 0 if unknown. */
static size_t payload_len_for(uint8_t type)
{
    switch (type) {
    case ESPNOW_FRAME_CMD:          return sizeof(espnow_cmd_msg_t);
    case ESPNOW_FRAME_STATUS:       return sizeof(espnow_status_msg_t);
    case ESPNOW_FRAME_HVAC_CMD:     return sizeof(espnow_hvac_cmd_msg_t);
    case ESPNOW_FRAME_TELEMETRY:    return sizeof(espnow_telem_msg_t);
    case ESPNOW_FRAME_VALVE_CMD:    return sizeof(espnow_valve_cmd_msg_t);
    case ESPNOW_FRAME_VALVE_STATUS: return sizeof(espnow_valve_status_msg_t);
    case ESPNOW_FRAME_VALVE_RESTART:
    case ESPNOW_FRAME_VALVE_RESTART_ANSWER: return sizeof(espnow_valve_restart_msg_t);
    default:                        return 0;
    }
}

/* Runs in the WiFi driver's internal task context — never blocks, just
 * hands the frame to espnow_rx_task like twai_rx_task does for the bus. */
static void espnow_recv_cb(const esp_now_recv_info_t *info, const uint8_t *data, int len)
{
    if (info == NULL || info->src_addr == NULL || len < (int)ESPNOW_AUTH_OVERHEAD ||
        len > (int)RX_ITEM_MAX || data[0] != ESPNOW_AUTH_MARKER) {
        return;   /* not one of ours; the tag is checked in espnow_rx_task */
    }

    rx_item_t item;
    item.len = (uint8_t)len;
    memcpy(item.src, info->src_addr, 6);
    memcpy(item.data, data, (size_t)len);
    /* Byte 1 is the inner type; it is only a routing hint until the tag is
     * checked, so a forged one just lands in the other queue and fails there. */
    if (s_fw_queue != NULL && (is_fw_type(data[1]) || data[1] == ESPNOW_AUTH_TYPE_HELLO)) {
        if (xQueueSend(s_fw_queue, &item, 0) != pdTRUE) {
            STAT_INC(rx_fw_dropped);
        }
        if (data[1] != ESPNOW_AUTH_TYPE_HELLO) {
            return;
        }
    }
    if (xQueueSend(s_rx_queue, &item, 0) != pdTRUE) {
        ESP_LOGW(TAG, "rx queue full, dropped a frame");
    }
}

/* Hands one verified message to its callback. */
static void dispatch(uint8_t type, const uint8_t *payload)
{
    switch (type) {
    case ESPNOW_FRAME_TELEMETRY:
        if (s_telem_cb != NULL) {
            espnow_telem_msg_t m;
            memcpy(&m, payload, sizeof(m));
            s_telem_cb(&m, s_telem_cb_ctx);
        }
        break;
    case ESPNOW_FRAME_VALVE_CMD:
        if (s_valve_cmd_cb != NULL) {
            espnow_valve_cmd_msg_t m;
            memcpy(&m, payload, sizeof(m));
            s_valve_cmd_cb(&m, s_valve_cmd_cb_ctx);
        }
        break;
    case ESPNOW_FRAME_VALVE_STATUS:
        if (s_valve_status_cb != NULL) {
            espnow_valve_status_msg_t m;
            memcpy(&m, payload, sizeof(m));
            s_valve_status_cb(&m, s_valve_status_cb_ctx);
        }
        break;
    case ESPNOW_FRAME_VALVE_RESTART:
        if (s_valve_restart_cb != NULL) {
            espnow_valve_restart_msg_t m;
            memcpy(&m, payload, sizeof(m));
            s_valve_restart_cb(&m, s_valve_restart_cb_ctx);
        }
        break;
    case ESPNOW_FRAME_VALVE_RESTART_ANSWER:
        if (s_valve_restart_answer_cb != NULL) {
            espnow_valve_restart_msg_t m;
            memcpy(&m, payload, sizeof(m));
            s_valve_restart_answer_cb(&m, s_valve_restart_answer_cb_ctx);
        }
        break;
    case ESPNOW_FRAME_CMD:
        if (s_cmd_cb != NULL) {
            espnow_cmd_msg_t m;
            memcpy(&m, payload, sizeof(m));
            s_cmd_cb(&m, s_cmd_cb_ctx);
        }
        break;
    case ESPNOW_FRAME_STATUS:
        if (s_status_cb != NULL) {
            espnow_status_msg_t m;
            memcpy(&m, payload, sizeof(m));
            s_status_cb(&m, s_status_cb_ctx);
        }
        break;
    case ESPNOW_FRAME_HVAC_CMD:
        if (s_hvac_cmd_cb != NULL) {
            espnow_hvac_cmd_msg_t m;
            memcpy(&m, payload, sizeof(m));
            s_hvac_cmd_cb(&m, s_hvac_cmd_cb_ctx);
        }
        break;
    default:
        break;
    }
}

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

/* Frames that make a node do something. Only these demand a recently synced sender. */
static bool is_actuating(uint8_t type)
{
    return type == ESPNOW_FRAME_CMD || type == ESPNOW_FRAME_HVAC_CMD ||
           type == ESPNOW_FRAME_VALVE_CMD || type == ESPNOW_FRAME_VALVE_RESTART ||
           type == ESPNOW_FW_FRAME_OFFER || type == ESPNOW_FW_FRAME_CHUNK ||
           type == ESPNOW_FW_FRAME_NET_CMD || type == ESPNOW_FW_FRAME_PAIR_CMD;
}

static void handle_signed(const rx_item_t *item, espnow_auth_replay_t *replay)
{
    espnow_auth_msg_t m;
    if (!espnow_auth_open(s_key, item->src, item->data, item->len, &m)) {
        STAT_INC(rx_bad_tag);
        return;
    }
    const bool hello = m.type == ESPNOW_AUTH_TYPE_HELLO;
    const bool fw = is_fw_type(m.type);
    if (fw && !CONFIG_FIREFLY_ESPNOW_FW_FRAMES) {
        return;   /* this node takes no updates */
    }
    if (!hello && !fw && m.payload_len != payload_len_for(m.type)) {
        return;   /* unknown inner type from a newer node, or malformed */
    }
    switch (espnow_auth_replay_check(replay, item->src, m.counter, is_actuating(m.type),
                                     now_ms())) {
    case ESPNOW_AUTH_ACCEPT:
        break;
    case ESPNOW_AUTH_REPLAY:
        STAT_INC(rx_replay);
        return;
    case ESPNOW_AUTH_UNSYNCED:
    default:
        STAT_INC(rx_unsynced);
        return;
    }
    if (hello) {
        if (replay == &s_main_lane.replay) {   /* the fw lane gets a copy: count once */
            STAT_INC(rx_signed_ok);
            STAT_INC(rx_hello);
        }
        return;
    }
    STAT_INC(rx_signed_ok);
    if (fw && is_net_type(m.type)) {
        if (s_net_cb != NULL) {
            s_net_cb(m.type, m.payload, m.payload_len, s_net_cb_ctx);
        }
        return;
    }
    if (fw) {
        if (s_fw_cb != NULL) {
            s_fw_cb(m.type, m.payload, m.payload_len, s_fw_cb_ctx);
        }
        return;
    }
    dispatch(m.type, m.payload);
}

static void tx_health_check(void);

static void espnow_rx_task(void *arg)
{
    rx_lane_t *lane = (rx_lane_t *)arg;
    const bool main_lane = (lane == &s_main_lane);
    rx_item_t item;
    uint32_t last_check = now_ms();

    for (;;) {
        /* The main lane also runs the send-health check about once a second,
         * so it must not wait forever when nothing arrives. */
        const TickType_t wait = main_lane ? pdMS_TO_TICKS(HEALTH_CHECK_MS) : portMAX_DELAY;
        if (xQueueReceive(lane->q, &item, wait) == pdTRUE) {
            handle_signed(&item, &lane->replay);
        }
        if (main_lane && now_ms() - last_check >= HEALTH_CHECK_MS) {
            last_check = now_ms();
            tx_health_check();
        }
    }
}

/* Next counter, persisting a fresh block to NVS when the current one runs
 * out. Caller holds s_tx_lock. */
static uint32_t take_counter(void)
{
    if (s_counter >= s_counter_ceiling) {
        s_counter_ceiling = s_counter + COUNTER_BLOCK;
        if (s_nvs_ok) {
            nvs_set_u32(s_nvs, "ctr", s_counter_ceiling);
            nvs_commit(s_nvs);
        }
    }
    return s_counter++;
}

/* Signs one message and broadcasts it. Every signed frame is a broadcast:
 * any keyed node may need it, and none has to be told who the others are. */
static bool send_signed(uint8_t type, const void *payload, size_t len)
{
    if (s_tx_lock == NULL) {
        return false;   /* espnow_link_init() not run */
    }
    uint8_t frame[LINK_MAX_FRAME];
    xSemaphoreTake(s_tx_lock, portMAX_DELAY);
    const uint32_t ctr = take_counter();
    const size_t n = espnow_auth_seal(s_key, s_my_mac, ctr, type, (const uint8_t *)payload, len,
                                      frame, sizeof(frame));
    /* Sent under the lock so counters reach the air in order; a receiver
     * drops anything not newer than what it last accepted. */
    const esp_err_t err = n ? esp_now_send(k_broadcast_mac, frame, n) : ESP_ERR_INVALID_SIZE;
    const uint32_t t = now_ms();
    bool log_it = false;
    bool recovered = false;
    uint32_t run_ms = 0;
    if (err != ESP_OK) {
        if (!s_tx_failing) {
            s_tx_failing = true;
            s_tx_fail_start_ms = t;
            s_radio_restarted = false;
            s_app_called = false;
            log_it = true;
        } else if (t - s_tx_fail_log_ms >= TX_FAIL_LOG_MS) {
            log_it = true;
        }
        if (log_it) {
            s_tx_fail_log_ms = t;
        }
        run_ms = t - s_tx_fail_start_ms;
    } else if (s_tx_failing) {
        s_tx_failing = false;
        recovered = true;
        run_ms = t - s_tx_fail_start_ms;
    }
    xSemaphoreGive(s_tx_lock);
    if (err != ESP_OK) {
        portENTER_CRITICAL(&s_stats_mux);
        s_auth_stats.tx_failed++;
        s_auth_stats.tx_last_err = (int32_t)err;
        portEXIT_CRITICAL(&s_stats_mux);
        if (log_it) {
            ESP_LOGW(TAG, "signed send (type %u) failed: %s (0x%x), failing for %" PRIu32 " ms",
                     type, esp_err_to_name(err), (unsigned)err, run_ms);
        }
        return false;
    }
    if (recovered) {
        ESP_LOGW(TAG, "sends working again after %" PRIu32 " ms of failures", run_ms);
    }
    STAT_INC(tx_signed);
    return true;
}

/* Tears ESP-NOW down and brings it back on the same channel, with the same
 * broadcast peer and receive callback. Wi-Fi itself is left running. Called
 * with s_tx_lock held, so no send is in flight. */
static esp_err_t radio_restart_locked(void)
{
    esp_now_unregister_recv_cb();
    esp_now_deinit();                      /* an error here (already down) is no reason to stop */
    esp_err_t err = esp_now_init();
    if (err == ESP_OK) {
        /* Only if it moved: with the hub's update network up, setting the
         * channel may be refused, and the channel is already right. */
        uint8_t ch = 0;
        wifi_second_chan_t second;
        if (esp_wifi_get_channel(&ch, &second) != ESP_OK || ch != CONFIG_FIREFLY_ESPNOW_CHANNEL) {
            const esp_err_t cerr = esp_wifi_set_channel(CONFIG_FIREFLY_ESPNOW_CHANNEL,
                                                        WIFI_SECOND_CHAN_NONE);
            if (cerr != ESP_OK) {
                ESP_LOGW(TAG, "radio restart: channel %d not set: %s", CONFIG_FIREFLY_ESPNOW_CHANNEL,
                         esp_err_to_name(cerr));
            }
        }
    }
    if (err == ESP_OK) {
        esp_now_peer_info_t bcast = {0};
        memcpy(bcast.peer_addr, k_broadcast_mac, sizeof(k_broadcast_mac));
        bcast.channel = CONFIG_FIREFLY_ESPNOW_CHANNEL;
        bcast.ifidx = WIFI_IF_STA;
        bcast.encrypt = false;
        err = esp_now_add_peer(&bcast);
    }
    if (err == ESP_OK) {
        err = esp_now_register_recv_cb(espnow_recv_cb);
    }
    return err;
}

/* About once a second, from the main receive task. */
static void tx_health_check(void)
{
    if (s_tx_lock == NULL) {
        return;
    }
    bool restart_radio = false;
    bool call_app = false;
    uint32_t run_ms = 0;
    esp_err_t rerr = ESP_OK;

    xSemaphoreTake(s_tx_lock, portMAX_DELAY);
    if (s_tx_failing) {
        run_ms = now_ms() - s_tx_fail_start_ms;
        const uint32_t t = now_ms();
        if (run_ms >= TX_STUCK_RADIO_MS &&
            (!s_radio_restarted || t - s_radio_restart_ms >= TX_STUCK_RADIO_MS)) {
            s_radio_restarted = true;
            s_radio_restart_ms = t;
            restart_radio = true;
            rerr = radio_restart_locked();
        } else if (s_radio_restarted && !s_app_called && run_ms >= TX_STUCK_APP_MS) {
            s_app_called = true;
            call_app = true;
        }
    }
    xSemaphoreGive(s_tx_lock);

    if (restart_radio) {
        STAT_INC(radio_restarts);
        if (rerr == ESP_OK) {
            ESP_LOGE(TAG, "sends failing for %" PRIu32 " ms -- ESP-NOW restarted", run_ms);
        } else {
            ESP_LOGE(TAG, "sends failing for %" PRIu32 " ms -- ESP-NOW restart failed: %s",
                     run_ms, esp_err_to_name(rerr));
        }
    }
    if (call_app) {
        ESP_LOGE(TAG, "sends still failing after %" PRIu32 " ms and a radio restart", run_ms);
        if (s_stuck_cb != NULL) {
            s_stuck_cb(run_ms);
        }
    }
}

void espnow_link_set_stuck_cb(espnow_link_stuck_cb_t cb)
{
    s_stuck_cb = cb;
}

uint32_t espnow_link_tx_failing_ms(void)
{
    if (s_tx_lock == NULL) {
        return 0;
    }
    xSemaphoreTake(s_tx_lock, portMAX_DELAY);
    const uint32_t ms = s_tx_failing ? now_ms() - s_tx_fail_start_ms : 0;
    xSemaphoreGive(s_tx_lock);
    return ms;
}

static void hello_timer_cb(TimerHandle_t t)
{
    (void)t;
    send_signed(ESPNOW_AUTH_TYPE_HELLO, NULL, 0);
    if (s_key_is_test) {
        static uint32_t ticks;
        if ((ticks++ % (TEST_KEY_NAG_MS / HELLO_PERIOD_MS)) == 0) {
            ESP_LOGE(TAG, "FIREFLY_ESPNOW_NET_KEY is the PUBLIC TEST key -- any copy of this "
                          "code can command this node. Set your own key locally "
                          "(docs/FLASHING.md -> Local machine setup).");
        }
    }
}

/* Loads the key, the counter and the HELLO timer. Called from
 * espnow_link_init() once ESP-NOW is up. */
static esp_err_t signed_init(void)
{
    if (!espnow_auth_parse_key(CONFIG_FIREFLY_ESPNOW_NET_KEY, s_key, &s_key_is_test)) {
        ESP_LOGE(TAG, "FIREFLY_ESPNOW_NET_KEY is empty -- the radio link stays off");
        return ESP_ERR_INVALID_ARG;
    }
    esp_wifi_get_mac(WIFI_IF_STA, s_my_mac);
    espnow_auth_replay_init(&s_main_lane.replay);
    espnow_auth_replay_init(&s_fw_lane.replay);

    s_tx_lock = xSemaphoreCreateMutex();
    if (s_tx_lock == NULL) {
        return ESP_ERR_NO_MEM;
    }

    uint32_t stored = 0;
    s_nvs_ok = nvs_open("espnow_auth", NVS_READWRITE, &s_nvs) == ESP_OK;
    if (s_nvs_ok) {
        nvs_get_u32(s_nvs, "ctr", &stored);   /* absent on first boot: stays 0 */
    } else {
        /* Without persistence a reboot would reuse counters and every
         * receiver would drop this node's frames until it caught up. Start
         * from the clock instead; it still beats nothing. */
        ESP_LOGE(TAG, "NVS unavailable -- send counter not persisted");
        stored = (uint32_t)(esp_timer_get_time() & 0x7FFFFFFF);
    }
    s_counter = stored;
    s_counter_ceiling = stored;   /* forces a fresh block to be reserved now */
    xSemaphoreTake(s_tx_lock, portMAX_DELAY);
    (void)take_counter();
    xSemaphoreGive(s_tx_lock);

    TimerHandle_t t = xTimerCreate("espnow_hello", pdMS_TO_TICKS(HELLO_PERIOD_MS), pdTRUE, NULL,
                                   hello_timer_cb);
    if (t == NULL || xTimerStart(t, 0) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    s_auth_stats.up = true;
    s_auth_stats.test_key = s_key_is_test;
    ESP_LOGI(TAG, "signed frames ON (%s key), counter from %" PRIu32,
             s_key_is_test ? "TEST" : "local", s_counter);
    if (s_key_is_test) {
        ESP_LOGE(TAG, "running on the PUBLIC TEST key -- set FIREFLY_ESPNOW_NET_KEY locally");
    }
    return ESP_OK;
}

bool espnow_link_send_telemetry(const espnow_telem_msg_t *msg)
{
    return send_signed(ESPNOW_FRAME_TELEMETRY, msg, sizeof(*msg));
}

bool espnow_link_send_cmd(const espnow_cmd_msg_t *msg)
{
    return send_signed(ESPNOW_FRAME_CMD, msg, sizeof(*msg));
}

bool espnow_link_send_status(const espnow_status_msg_t *msg)
{
    return send_signed(ESPNOW_FRAME_STATUS, msg, sizeof(*msg));
}

bool espnow_link_send_hvac_cmd(const espnow_hvac_cmd_msg_t *msg)
{
    return send_signed(ESPNOW_FRAME_HVAC_CMD, msg, sizeof(*msg));
}

bool espnow_link_send_valve_cmd(const espnow_valve_cmd_msg_t *msg)
{
    return send_signed(ESPNOW_FRAME_VALVE_CMD, msg, sizeof(*msg));
}

bool espnow_link_send_valve_status(const espnow_valve_status_msg_t *msg)
{
    return send_signed(ESPNOW_FRAME_VALVE_STATUS, msg, sizeof(*msg));
}

bool espnow_link_send_valve_restart(const espnow_valve_restart_msg_t *msg)
{
    return send_signed(ESPNOW_FRAME_VALVE_RESTART, msg, sizeof(*msg));
}

bool espnow_link_send_valve_restart_answer(const espnow_valve_restart_msg_t *msg)
{
    return send_signed(ESPNOW_FRAME_VALVE_RESTART_ANSWER, msg, sizeof(*msg));
}

void espnow_link_get_auth_stats(espnow_link_auth_stats_t *out)
{
    if (out == NULL) {
        return;
    }
    portENTER_CRITICAL(&s_stats_mux);
    *out = s_auth_stats;
    portEXIT_CRITICAL(&s_stats_mux);
    out->counter = s_counter;
}

void espnow_link_set_cmd_rx_cb(espnow_cmd_rx_cb_t cb, void *ctx)
{
    s_cmd_cb = cb;
    s_cmd_cb_ctx = ctx;
}

void espnow_link_set_status_rx_cb(espnow_status_rx_cb_t cb, void *ctx)
{
    s_status_cb = cb;
    s_status_cb_ctx = ctx;
}

void espnow_link_set_telem_rx_cb(espnow_telem_rx_cb_t cb, void *ctx)
{
    s_telem_cb = cb;
    s_telem_cb_ctx = ctx;
}

void espnow_link_set_hvac_cmd_rx_cb(espnow_hvac_cmd_rx_cb_t cb, void *ctx)
{
    s_hvac_cmd_cb = cb;
    s_hvac_cmd_cb_ctx = ctx;
}

void espnow_link_set_valve_cmd_rx_cb(espnow_valve_cmd_rx_cb_t cb, void *ctx)
{
    s_valve_cmd_cb = cb;
    s_valve_cmd_cb_ctx = ctx;
}

void espnow_link_set_valve_status_rx_cb(espnow_valve_status_rx_cb_t cb, void *ctx)
{
    s_valve_status_cb = cb;
    s_valve_status_cb_ctx = ctx;
}

void espnow_link_set_valve_restart_rx_cb(espnow_valve_restart_rx_cb_t cb, void *ctx)
{
    s_valve_restart_cb = cb;
    s_valve_restart_cb_ctx = ctx;
}

void espnow_link_set_valve_restart_answer_rx_cb(espnow_valve_restart_rx_cb_t cb, void *ctx)
{
    s_valve_restart_answer_cb = cb;
    s_valve_restart_answer_cb_ctx = ctx;
}

bool espnow_link_send_fw(uint8_t type, const void *payload, size_t len)
{
    if (!CONFIG_FIREFLY_ESPNOW_FW_FRAMES || !is_fw_type(type)) {
        return false;
    }
    return send_signed(type, payload, len);
}

void espnow_link_set_fw_rx_cb(espnow_fw_rx_cb_t cb, void *ctx)
{
    s_fw_cb = cb;
    s_fw_cb_ctx = ctx;
}

void espnow_link_set_net_rx_cb(espnow_fw_rx_cb_t cb, void *ctx)
{
    s_net_cb = cb;
    s_net_cb_ctx = ctx;
}

/* Radio power saving (#140). While stuck, bedroom_remote got only ~10 sends
 * a second out -- about the beacon rate -- with the rest failing NO_MEM, which
 * looks like power save holding the queue. ESP-NOW nodes here are all on
 * vehicle power, so the radio stays awake. A node that also runs Bluetooth
 * (the gateway) must turn it back on: Wi-Fi/BLE coexistence needs it. */
static void set_power_save(void)
{
    wifi_ps_type_t before = WIFI_PS_NONE;
    esp_wifi_get_ps(&before);
    const esp_err_t err = esp_wifi_set_ps(WIFI_PS_NONE);
    wifi_ps_type_t after = before;
    esp_wifi_get_ps(&after);
    static const char *const name[] = { "none", "min modem", "max modem" };
    ESP_LOGI(TAG, "radio power save: was %s, now %s%s%s",
             (unsigned)before < 3u ? name[before] : "?", (unsigned)after < 3u ? name[after] : "?",
             err == ESP_OK ? "" : " -- not changed: ", err == ESP_OK ? "" : esp_err_to_name(err));
}

esp_err_t espnow_link_init(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    const wifi_init_config_t wifi_cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&wifi_cfg));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_ERROR_CHECK(esp_wifi_set_channel(CONFIG_FIREFLY_ESPNOW_CHANNEL, WIFI_SECOND_CHAN_NONE));
    set_power_save();

    s_rx_queue = xQueueCreate(RX_QUEUE_LEN, sizeof(rx_item_t));
    s_main_lane.q = s_rx_queue;
    if (s_rx_queue == NULL) {
        return ESP_ERR_NO_MEM;
    }

    ESP_ERROR_CHECK(esp_now_init());

    /* Every frame is a broadcast, which ESP-NOW cannot encrypt: the tag
     * proves who sent it, and nothing here is secret. */
    esp_now_peer_info_t bcast = {0};
    memcpy(bcast.peer_addr, k_broadcast_mac, sizeof(k_broadcast_mac));
    bcast.channel = CONFIG_FIREFLY_ESPNOW_CHANNEL;
    bcast.ifidx = WIFI_IF_STA;
    bcast.encrypt = false;
    ESP_ERROR_CHECK(esp_now_add_peer(&bcast));

    /* Without a key this node neither sends nor listens. */
    err = signed_init();
    if (err != ESP_OK) {
        return err;
    }

    BaseType_t ok = xTaskCreatePinnedToCore(
        espnow_rx_task, "espnow_rx", ESPNOW_TASK_STACK, &s_main_lane,
        ESPNOW_TASK_PRIO, NULL, ESPNOW_TASK_CORE);
    if (ok != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
#if CONFIG_FIREFLY_ESPNOW_FW_FRAMES
    QueueHandle_t fwq = xQueueCreate(FW_QUEUE_LEN, sizeof(rx_item_t));
    if (fwq == NULL) {
        return ESP_ERR_NO_MEM;
    }
    s_fw_lane.q = fwq;
    ok = xTaskCreatePinnedToCore(espnow_rx_task, "espnow_fw", ESPNOW_TASK_STACK, &s_fw_lane,
                                 FW_TASK_PRIO, NULL, ESPNOW_TASK_CORE);
    if (ok != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    s_fw_queue = fwq;   /* only now may the receive callback route to it */
#endif
    ESP_ERROR_CHECK(esp_now_register_recv_cb(espnow_recv_cb));

    ESP_LOGI(TAG, "ESP-NOW up, channel %d", CONFIG_FIREFLY_ESPNOW_CHANNEL);
    return ESP_OK;
}
