#include "espnow_link.h"

#include <inttypes.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_now.h"
#include "esp_wifi.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

/*
 * The named-peer Kconfig lives in each *project's* main/Kconfig.projbuild
 * (that is how FIREFLY_ESPNOW_PEER_MAC etc. have always worked -- proxy/ and
 * valves/ carry their own copies). Projects that don't need the thermostat
 * bridge just never define these three, so fall back to the placeholder,
 * which configured_mac() then rejects -- no peer is added, behaviour
 * unchanged.
 */
#ifndef CONFIG_FIREFLY_ESPNOW_HVAC_PEER_MAC
#define CONFIG_FIREFLY_ESPNOW_HVAC_PEER_MAC "AA:BB:CC:DD:EE:FF"
#endif
#ifndef CONFIG_FIREFLY_ESPNOW_RX_PEER_MAC_1
#define CONFIG_FIREFLY_ESPNOW_RX_PEER_MAC_1 "AA:BB:CC:DD:EE:FF"
#endif
#ifndef CONFIG_FIREFLY_ESPNOW_RX_PEER_MAC_2
#define CONFIG_FIREFLY_ESPNOW_RX_PEER_MAC_2 "AA:BB:CC:DD:EE:FF"
#endif

/*
 * Signed frames (epic #98). A project opts in by declaring
 * FIREFLY_ESPNOW_SIGNED in its Kconfig; the two LEGACY switches depend on it.
 * A project that never declares it (proxy/, valves/ today) keeps exactly the
 * old behaviour: legacy send, legacy accept, nothing signed.
 */
#ifdef CONFIG_FIREFLY_ESPNOW_SIGNED
#define LINK_SIGNED 1
#ifdef CONFIG_FIREFLY_ESPNOW_SEND_LEGACY
#define LINK_SEND_LEGACY 1
#else
#define LINK_SEND_LEGACY 0
#endif
#ifdef CONFIG_FIREFLY_ESPNOW_ACCEPT_LEGACY
#define LINK_ACCEPT_LEGACY 1
#else
#define LINK_ACCEPT_LEGACY 0
#endif
#else
#define LINK_SIGNED 0
#define LINK_SEND_LEGACY 1
#define LINK_ACCEPT_LEGACY 1
#endif

#if LINK_SIGNED
#include "esp_timer.h"
#include "freertos/semphr.h"
#include "freertos/timers.h"
#include "nvs.h"
#include "espnow_auth.h"
#endif

static const char *TAG = "espnow_link";

#define ESPNOW_TASK_CORE        0
#define ESPNOW_TASK_PRIO        10
#define ESPNOW_TASK_STACK       4096
#define RX_QUEUE_LEN            16
#define LINK_HEALTHY_WINDOW_MS  5000

typedef enum {
    ESPNOW_FRAME_CMD = 1,
    ESPNOW_FRAME_STATUS = 2,
    ESPNOW_FRAME_TELEMETRY = 3,
    ESPNOW_FRAME_HVAC_CMD = 4,
    /* 5/6, not 4/5: HVAC_CMD=4 already shipped on main, and expected_len()
     * switches on this value -- two frame kinds sharing 4 is a duplicate
     * case label. Nothing was deployed with the valve frames yet. */
    ESPNOW_FRAME_VALVE_CMD = 5,
    ESPNOW_FRAME_VALVE_STATUS = 6,
} espnow_frame_type_t;

/*
 * Control frame (command/status/hvac-command). ⚠️ ITS SIZE IS PART OF THE
 * WIRE FORMAT -- the RX path validates length, so growing this struct makes
 * new firmware incompatible with any node still running the old build,
 * silently (frames are just dropped). New command kinds go in the union as
 * long as they fit; telemetry stays in its own frame below. Don't merge them.
 */
typedef struct {
    uint8_t type;
    union {
        espnow_cmd_msg_t      cmd;
        espnow_status_msg_t   status;
        espnow_hvac_cmd_msg_t hvac_cmd;
    };
} espnow_frame_t;

/*
 * The control frame's size is load-bearing across firmware versions: panels
 * are flashed one at a time, and a size change makes an updated panel's
 * commands invisible to a panel still running the old build (the RX path
 * validates length, so they are dropped silently -- lights simply stop
 * responding, with no error on either side).
 *
 * Pin it. If this assert fires, you changed the wire format: either revert,
 * or accept that every node must be reflashed together and update the
 * expected size deliberately.
 */
_Static_assert(sizeof(espnow_frame_t) == 16,
               "espnow control frame size changed -- panels on older firmware "
               "will silently drop commands until they are all reflashed");

typedef struct {
    uint8_t type;               /* ESPNOW_FRAME_TELEMETRY */
    espnow_telem_msg_t telem;
} espnow_telem_frame_t;

/*
 * The telemetry frame's size is load-bearing for the same reason the
 * control frame's is, and the trap is easier to walk into: every producer
 * is a different physical node (the basement proxy broadcasts shore power,
 * batteries and solar; mid_coach broadcasts tanks), and they are flashed one
 * at a time. Widening the union to fit a new measurement would make every OLDER
 * producer's broadcasts fail this receiver's length check -- so adding
 * batteries would silently kill tank display until mid_coach was reflashed
 * too, with nothing logged anywhere.
 *
 * New measurements therefore have to fit the existing envelope. If this
 * assert fires, shrink the new struct rather than bumping the number.
 */
_Static_assert(sizeof(espnow_telem_frame_t) == 20,
               "espnow telemetry frame size changed -- broadcasts from nodes "
               "still on older firmware will be dropped as malformed");

/* The HVAC additions must NOT grow either frame: espnow_hvac_msg_t fits the
 * 16-byte telemetry union slot, espnow_hvac_cmd_msg_t fits the 16-byte
 * control frame. If either assert above fires after touching these, shrink
 * the new struct -- do not bump a frame size. */
_Static_assert(sizeof(espnow_hvac_msg_t) == 16, "espnow_hvac_msg_t must be 16 bytes");
_Static_assert(sizeof(espnow_hvac_cmd_msg_t) <= sizeof(espnow_cmd_msg_t),
               "espnow_hvac_cmd_msg_t must fit the existing control-frame union");

/*
 * Valve control frame. Its own struct/assert for the same reason telemetry
 * has one -- mid_coach and the valve node are flashed independently, so a
 * size change here would make an updated one's frames silently invisible
 * to the other until both are reflashed.
 */
typedef struct {
    uint8_t type;
    union {
        espnow_valve_cmd_msg_t    cmd;
        espnow_valve_status_msg_t status;
    };
} espnow_valve_frame_t;

_Static_assert(sizeof(espnow_valve_frame_t) == 3,
               "espnow valve frame size changed -- mid_coach and the valve "
               "node must be reflashed together");

/* Big enough for the largest frame; the queue carries raw bytes + length so
 * adding another frame type later doesn't require touching the queue. */
#define RX_ITEM_MAX 48
typedef struct {
    uint8_t len;
    uint8_t src[6];             /* sender MAC as the radio reported it */
    uint8_t data[RX_ITEM_MAX];
} rx_item_t;

#if LINK_SIGNED
_Static_assert(ESPNOW_AUTH_MAX_FRAME <= RX_ITEM_MAX, "rx item too small for a signed frame");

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
static espnow_auth_replay_t s_replay;   /* touched only by espnow_rx_task */
#endif

static espnow_link_auth_stats_t s_auth_stats;
static portMUX_TYPE             s_stats_mux = portMUX_INITIALIZER_UNLOCKED;

#define STAT_INC(field)                       \
    do {                                      \
        portENTER_CRITICAL(&s_stats_mux);     \
        s_auth_stats.field++;                 \
        portEXIT_CRITICAL(&s_stats_mux);      \
    } while (0)

static const uint8_t k_broadcast_mac[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };

static QueueHandle_t s_rx_queue;

/* Named unicast targets. Extra receive-only peers (RX_PEER_MAC_1/_2) are
 * added to the esp_now table but not tracked here -- nothing sends to them. */
static uint8_t s_cmd_peer[6];
static bool    s_have_cmd_peer;
static uint8_t s_hvac_peer[6];
static bool    s_have_hvac_peer;

/* mid_coach's SECOND peer (the valve node). Every other role leaves this
 * unused -- s_have_valve_peer stays false unless espnow_link_add_valve_peer()
 * is called. */
static uint8_t s_valve_peer_mac[6];
static bool    s_have_valve_peer;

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

/* 32-bit aligned tick write/read is atomic on Xtensa; no lock needed
 * (same pattern as state_manager_bus_healthy()). */
static volatile TickType_t s_last_rx_tick;
static volatile bool s_rx_seen;

/* Copies at most `len` bytes of a Kconfig string into a fixed-size key
 * buffer, zero-padding if shorter. Not strncpy(): the 16-byte PMK/LMK keys
 * are raw bytes, not C strings, and a 16-char default exactly fills the
 * buffer with no room for a NUL — strncpy() warns (-Werror=stringop-
 * truncation) about exactly that, correctly, since it's not what strncpy
 * is for. */
static void copy_key(uint8_t *dst, size_t len, const char *src)
{
    memset(dst, 0, len);
    memcpy(dst, src, strnlen(src, len));
}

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

/* True and fills `mac` only for a real, configured MAC -- not the
 * AA:BB:CC:DD:EE:FF placeholder and not all-zero. */
static bool configured_mac(const char *str, uint8_t mac[6])
{
    static const uint8_t placeholder[6] = { 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF };
    static const uint8_t zero[6] = { 0 };
    uint8_t tmp[6];
    if (!parse_mac(str, tmp)) {
        return false;
    }
    if (memcmp(tmp, placeholder, 6) == 0 || memcmp(tmp, zero, 6) == 0) {
        return false;
    }
    memcpy(mac, tmp, 6);
    return true;
}

static void add_encrypted_peer(const uint8_t mac[6])
{
    esp_now_peer_info_t peer = {0};
    memcpy(peer.peer_addr, mac, 6);
    peer.channel = CONFIG_FIREFLY_ESPNOW_CHANNEL;
    peer.ifidx = WIFI_IF_STA;
    peer.encrypt = true;
    copy_key(peer.lmk, sizeof(peer.lmk), CONFIG_FIREFLY_ESPNOW_LMK);
    const esp_err_t err = esp_now_add_peer(&peer);
    if (err != ESP_OK && err != ESP_ERR_ESPNOW_EXIST) {
        ESP_LOGW(TAG, "add_peer %02X:%02X:%02X:%02X:%02X:%02X failed: %s",
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5],
                 esp_err_to_name(err));
    }
}

/* Expected wire length for a legacy frame type, or 0 if the type is unknown. */
static size_t expected_len(uint8_t type)
{
    switch (type) {
    case ESPNOW_FRAME_CMD:
    case ESPNOW_FRAME_STATUS:
    case ESPNOW_FRAME_HVAC_CMD:
        return sizeof(espnow_frame_t);
    case ESPNOW_FRAME_TELEMETRY:
        return sizeof(espnow_telem_frame_t);
    case ESPNOW_FRAME_VALVE_CMD:
    case ESPNOW_FRAME_VALVE_STATUS:
        return sizeof(espnow_valve_frame_t);
    default:
        return 0;
    }
}

#if LINK_SIGNED
/* Payload size for an inner type -- the message struct itself, the same
 * bytes a legacy frame carries after its type byte. 0 if unknown. */
static size_t payload_len_for(uint8_t type)
{
    switch (type) {
    case ESPNOW_FRAME_CMD:          return sizeof(espnow_cmd_msg_t);
    case ESPNOW_FRAME_STATUS:       return sizeof(espnow_status_msg_t);
    case ESPNOW_FRAME_HVAC_CMD:     return sizeof(espnow_hvac_cmd_msg_t);
    case ESPNOW_FRAME_TELEMETRY:    return sizeof(espnow_telem_msg_t);
    case ESPNOW_FRAME_VALVE_CMD:    return sizeof(espnow_valve_cmd_msg_t);
    case ESPNOW_FRAME_VALVE_STATUS: return sizeof(espnow_valve_status_msg_t);
    default:                        return 0;
    }
}
#endif

/* Where the message starts inside a legacy frame. NOT simply 1: the control
 * frame's union holds an enum and is 4-byte aligned, the telemetry one is
 * 2-byte aligned -- so ask the compiler rather than assume. */
static size_t legacy_payload_offset(uint8_t type)
{
    switch (type) {
    case ESPNOW_FRAME_CMD:
    case ESPNOW_FRAME_STATUS:
    case ESPNOW_FRAME_HVAC_CMD:
        return offsetof(espnow_frame_t, cmd);
    case ESPNOW_FRAME_TELEMETRY:
        return offsetof(espnow_telem_frame_t, telem);
    case ESPNOW_FRAME_VALVE_CMD:
    case ESPNOW_FRAME_VALVE_STATUS:
        return offsetof(espnow_valve_frame_t, cmd);
    default:
        return 1;
    }
}

/* Runs in the WiFi driver's internal task context — never blocks, just
 * hands the frame to espnow_rx_task like twai_rx_task does for the bus. */
static void espnow_recv_cb(const esp_now_recv_info_t *info, const uint8_t *data, int len)
{
    if (len <= 0 || (size_t)len > RX_ITEM_MAX || info == NULL || info->src_addr == NULL) {
        return;
    }
#if LINK_SIGNED
    /* A signed frame is length-checked against its inner type after the tag
     * verifies, in espnow_rx_task; here only the envelope bounds. */
    const bool is_signed = data[0] == ESPNOW_AUTH_MARKER &&
                           (size_t)len >= ESPNOW_AUTH_OVERHEAD &&
                           (size_t)len <= ESPNOW_AUTH_MAX_FRAME;
#else
    const bool is_signed = false;
#endif
    if (!is_signed) {
        /* Validate length against what THIS type should be, rather than
         * against one global frame size -- that is what lets control and
         * telemetry frames have different sizes and coexist. An unknown type
         * is ignored quietly: a node running newer firmware may legitimately
         * be broadcasting something this build doesn't know about yet. */
        const size_t want = expected_len(data[0]);
        if (want == 0 || (size_t)len != want) {
            return;
        }
    }

    rx_item_t item;
    item.len = (uint8_t)len;
    memcpy(item.src, info->src_addr, 6);
    memcpy(item.data, data, (size_t)len);
    if (xQueueSend(s_rx_queue, &item, 0) != pdTRUE) {
        ESP_LOGW(TAG, "rx queue full, dropped frame type %u", data[0]);
    }
}

/*
 * Hands one message to its callback. `payload` is exactly payload_len_for()
 * bytes, from either a legacy frame (after its type byte) or a verified
 * signed frame -- the two paths share this so they can never disagree.
 */
static void dispatch(uint8_t type, const uint8_t *payload)
{
    /* Telemetry and valve frames are not evidence the PRIMARY peer is alive:
     * telemetry because it's a broadcast from an unrelated node, valve
     * traffic because on mid_coach it comes from the SECOND peer --
     * otherwise a dead bridge/valve link could each look "healthy" via the
     * other's traffic. */
    if (type == ESPNOW_FRAME_CMD || type == ESPNOW_FRAME_STATUS ||
        type == ESPNOW_FRAME_HVAC_CMD) {
        s_last_rx_tick = xTaskGetTickCount();
        s_rx_seen = true;
    }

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

#if LINK_SIGNED
static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

/* Frames that move something. Only these demand a recently synced sender. */
static bool is_actuating(uint8_t type)
{
    return type == ESPNOW_FRAME_CMD || type == ESPNOW_FRAME_HVAC_CMD ||
           type == ESPNOW_FRAME_VALVE_CMD;
}

static void handle_signed(const rx_item_t *item)
{
    espnow_auth_msg_t m;
    if (!espnow_auth_open(s_key, item->src, item->data, item->len, &m)) {
        STAT_INC(rx_bad_tag);
        return;
    }
    const bool hello = m.type == ESPNOW_AUTH_TYPE_HELLO;
    if (!hello && m.payload_len != payload_len_for(m.type)) {
        return;   /* unknown inner type from a newer node, or malformed */
    }
    switch (espnow_auth_replay_check(&s_replay, item->src, m.counter, is_actuating(m.type),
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
    STAT_INC(rx_signed_ok);
    if (hello) {
        STAT_INC(rx_hello);
        /* A live keyed node: the link is up even before any status flows. */
        s_last_rx_tick = xTaskGetTickCount();
        s_rx_seen = true;
        return;
    }
    dispatch(m.type, m.payload);
}
#endif

static void espnow_rx_task(void *arg)
{
    (void)arg;
    rx_item_t item;

    for (;;) {
        if (xQueueReceive(s_rx_queue, &item, portMAX_DELAY) != pdTRUE) {
            continue;
        }
#if LINK_SIGNED
        if (item.data[0] == ESPNOW_AUTH_MARKER) {
            handle_signed(&item);
            continue;
        }
#endif
        if (!LINK_ACCEPT_LEGACY) {
            STAT_INC(rx_legacy_dropped);
            continue;
        }
        STAT_INC(rx_legacy_ok);
        dispatch(item.data[0], &item.data[legacy_payload_offset(item.data[0])]);
    }
}

#if LINK_SIGNED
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
    uint8_t frame[ESPNOW_AUTH_MAX_FRAME];
    xSemaphoreTake(s_tx_lock, portMAX_DELAY);
    const uint32_t ctr = take_counter();
    const size_t n = espnow_auth_seal(s_key, s_my_mac, ctr, type, (const uint8_t *)payload, len,
                                      frame, sizeof(frame));
    /* Sent under the lock so counters reach the air in order; a receiver
     * drops anything not newer than what it last accepted. */
    const esp_err_t err = n ? esp_now_send(k_broadcast_mac, frame, n) : ESP_ERR_INVALID_SIZE;
    xSemaphoreGive(s_tx_lock);
    if (err != ESP_OK) {
        STAT_INC(tx_failed);
        ESP_LOGW(TAG, "signed send (type %u) failed: %s", type, esp_err_to_name(err));
        return false;
    }
    STAT_INC(tx_signed);
    return true;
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
        ESP_LOGE(TAG, "FIREFLY_ESPNOW_NET_KEY is empty -- signed frames disabled");
        return ESP_ERR_INVALID_ARG;
    }
    esp_wifi_get_mac(WIFI_IF_STA, s_my_mac);
    espnow_auth_replay_init(&s_replay);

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
    s_auth_stats.signed_enabled = true;
    s_auth_stats.test_key = s_key_is_test;
    ESP_LOGI(TAG, "signed frames ON (%s key), counter from %" PRIu32 ", legacy send %s, "
                  "legacy accept %s",
             s_key_is_test ? "TEST" : "local", s_counter, LINK_SEND_LEGACY ? "on" : "off",
             LINK_ACCEPT_LEGACY ? "on" : "off");
    if (s_key_is_test) {
        ESP_LOGE(TAG, "running on the PUBLIC TEST key -- set FIREFLY_ESPNOW_NET_KEY locally");
    }
    return ESP_OK;
}
#endif

static bool espnow_send_frame_to(const uint8_t *peer, bool have_peer,
                                 const espnow_frame_t *frame)
{
    if (!have_peer) {
        return false;
    }
    const esp_err_t err = esp_now_send(peer, (const uint8_t *)frame, sizeof(*frame));
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "esp_now_send failed: %s", esp_err_to_name(err));
        return false;
    }
    return true;
}

/* Signed copy first (when enabled), then the legacy frame while the fleet
 * changes over. True if either went out. */
#if LINK_SIGNED
#define SEND_SIGNED(type, msg) send_signed((type), (msg), sizeof(*(msg)))
#else
#define SEND_SIGNED(type, msg) false
#endif

bool espnow_link_send_telemetry(const espnow_telem_msg_t *msg)
{
    bool ok = SEND_SIGNED(ESPNOW_FRAME_TELEMETRY, msg);
    if (LINK_SEND_LEGACY) {
        espnow_telem_frame_t frame = { .type = ESPNOW_FRAME_TELEMETRY };
        frame.telem = *msg;
        const esp_err_t err = esp_now_send(k_broadcast_mac, (const uint8_t *)&frame,
                                           sizeof(frame));
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "telemetry broadcast failed: %s", esp_err_to_name(err));
        } else {
            ok = true;
        }
    }
    return ok;
}

bool espnow_link_send_cmd(const espnow_cmd_msg_t *msg)
{
    bool ok = SEND_SIGNED(ESPNOW_FRAME_CMD, msg);
    if (LINK_SEND_LEGACY) {
        espnow_frame_t frame = { .type = ESPNOW_FRAME_CMD };
        frame.cmd = *msg;
        ok |= espnow_send_frame_to(s_cmd_peer, s_have_cmd_peer, &frame);
    }
    return ok;
}

bool espnow_link_send_status(const espnow_status_msg_t *msg)
{
    bool ok = SEND_SIGNED(ESPNOW_FRAME_STATUS, msg);
    if (LINK_SEND_LEGACY) {
        espnow_frame_t frame = { .type = ESPNOW_FRAME_STATUS };
        frame.status = *msg;
        ok |= espnow_send_frame_to(s_cmd_peer, s_have_cmd_peer, &frame);
    }
    return ok;
}

bool espnow_link_send_hvac_cmd(const espnow_hvac_cmd_msg_t *msg)
{
    bool ok = SEND_SIGNED(ESPNOW_FRAME_HVAC_CMD, msg);
    if (LINK_SEND_LEGACY) {
        espnow_frame_t frame = { .type = ESPNOW_FRAME_HVAC_CMD };
        frame.hvac_cmd = *msg;
        ok |= espnow_send_frame_to(s_hvac_peer, s_have_hvac_peer, &frame);
    }
    return ok;
}

bool espnow_link_send_valve_cmd(const espnow_valve_cmd_msg_t *msg)
{
    bool ok = SEND_SIGNED(ESPNOW_FRAME_VALVE_CMD, msg);
    if (LINK_SEND_LEGACY && s_have_valve_peer) {   /* add_valve_peer() was called */
        espnow_valve_frame_t frame = { .type = ESPNOW_FRAME_VALVE_CMD };
        frame.cmd = *msg;
        const esp_err_t err = esp_now_send(s_valve_peer_mac, (const uint8_t *)&frame,
                                           sizeof(frame));
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "valve cmd send failed: %s", esp_err_to_name(err));
        } else {
            ok = true;
        }
    }
    return ok;
}

bool espnow_link_send_valve_status(const espnow_valve_status_msg_t *msg)
{
    bool ok = SEND_SIGNED(ESPNOW_FRAME_VALVE_STATUS, msg);
    /* The valve node's one legacy peer IS mid_coach, so this reuses the
     * normal primary-peer send path, unlike espnow_link_send_valve_cmd(). */
    if (LINK_SEND_LEGACY && s_have_cmd_peer) {
        espnow_valve_frame_t frame = { .type = ESPNOW_FRAME_VALVE_STATUS };
        frame.status = *msg;
        const esp_err_t err = esp_now_send(s_cmd_peer, (const uint8_t *)&frame, sizeof(frame));
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "valve status send failed: %s", esp_err_to_name(err));
        } else {
            ok = true;
        }
    }
    return ok;
}

void espnow_link_get_auth_stats(espnow_link_auth_stats_t *out)
{
    if (out == NULL) {
        return;
    }
    portENTER_CRITICAL(&s_stats_mux);
    *out = s_auth_stats;
    portEXIT_CRITICAL(&s_stats_mux);
#if LINK_SIGNED
    out->counter = s_counter;
#endif
}

bool espnow_link_healthy(void)
{
    if (!s_rx_seen) {
        return false;
    }
    return (xTaskGetTickCount() - s_last_rx_tick) < pdMS_TO_TICKS(LINK_HEALTHY_WINDOW_MS);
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

esp_err_t espnow_link_add_valve_peer(void)
{
    if (!parse_mac(CONFIG_FIREFLY_ESPNOW_VALVE_PEER_MAC, s_valve_peer_mac)) {
        ESP_LOGE(TAG, "bad CONFIG_FIREFLY_ESPNOW_VALVE_PEER_MAC '%s' (expected AA:BB:CC:DD:EE:FF)",
                 CONFIG_FIREFLY_ESPNOW_VALVE_PEER_MAC);
        return ESP_ERR_INVALID_ARG;
    }

    /* A unicast MAC has bit 0 of the first octet clear. A value with it set
     * (e.g. a mistyped "3f:..." from a per-machine sdkconfig) is a
     * multicast address the driver will reject -- catch it here rather than
     * letting esp_now_add_peer() fail an ESP_ERROR_CHECK and boot-loop an
     * installed panel over a config typo. */
    if (s_valve_peer_mac[0] & 0x01u) {
        ESP_LOGE(TAG, "CONFIG_FIREFLY_ESPNOW_VALVE_PEER_MAC '%s' is not a "
                      "unicast address (first octet is odd) -- valve control "
                      "disabled", CONFIG_FIREFLY_ESPNOW_VALVE_PEER_MAC);
        return ESP_ERR_INVALID_ARG;
    }

    esp_now_peer_info_t peer = {0};
    memcpy(peer.peer_addr, s_valve_peer_mac, sizeof(s_valve_peer_mac));
    peer.channel = CONFIG_FIREFLY_ESPNOW_CHANNEL;
    peer.ifidx = WIFI_IF_STA;
    peer.encrypt = true;
    copy_key(peer.lmk, sizeof(peer.lmk), CONFIG_FIREFLY_ESPNOW_VALVE_LMK);
    const esp_err_t err = esp_now_add_peer(&peer);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_now_add_peer(valve) failed: %s -- valve control disabled",
                 esp_err_to_name(err));
        return err;
    }
    s_have_valve_peer = true;

    ESP_LOGI(TAG, "valve peer added %02X:%02X:%02X:%02X:%02X:%02X, channel %d",
             s_valve_peer_mac[0], s_valve_peer_mac[1], s_valve_peer_mac[2],
             s_valve_peer_mac[3], s_valve_peer_mac[4], s_valve_peer_mac[5],
             CONFIG_FIREFLY_ESPNOW_CHANNEL);
    return ESP_OK;
}

static const char *role_str(espnow_role_t role)
{
    switch (role) {
    case ESPNOW_ROLE_BRIDGE:     return "bridge";
    case ESPNOW_ROLE_REMOTE:     return "remote";
    case ESPNOW_ROLE_TELEMETRY:  return "telemetry";
    case ESPNOW_ROLE_VALVE_NODE: return "valve_node";
    default:                     return "?";
    }
}

esp_err_t espnow_link_init(espnow_role_t role)
{
    /* Peers come from Kconfig MACs, not from `role`. A REMOTE panel genuinely
     * needs its dimmer bridge, so warn loudly if that one is unset; everyone
     * else may legitimately have no send-peer. */
    s_have_cmd_peer  = configured_mac(CONFIG_FIREFLY_ESPNOW_PEER_MAC, s_cmd_peer);
    s_have_hvac_peer = configured_mac(CONFIG_FIREFLY_ESPNOW_HVAC_PEER_MAC, s_hvac_peer);
    if (role == ESPNOW_ROLE_REMOTE && !s_have_cmd_peer) {
        ESP_LOGW(TAG, "role=remote but FIREFLY_ESPNOW_PEER_MAC is unset "
                      "('%s') -- dimmer commands will go nowhere",
                 CONFIG_FIREFLY_ESPNOW_PEER_MAC);
    }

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

    s_rx_queue = xQueueCreate(RX_QUEUE_LEN, sizeof(rx_item_t));
    if (s_rx_queue == NULL) {
        return ESP_ERR_NO_MEM;
    }

    ESP_ERROR_CHECK(esp_now_init());

    /* PMK/LMK are zero-padded/truncated to the required 16 raw bytes.
     * CHANGE THE DEFAULTS before deploying — these frames actuate real
     * loads. */
    uint8_t pmk[16];
    copy_key(pmk, sizeof(pmk), CONFIG_FIREFLY_ESPNOW_PMK);
    ESP_ERROR_CHECK(esp_now_set_pmk(pmk));
    ESP_ERROR_CHECK(esp_now_register_recv_cb(espnow_recv_cb));

    /* Every real unicast MAC becomes an encrypted peer: the two send targets
     * (cmd/hvac) plus up to two extra receive-only peers, so a bridge that
     * serves several panels can decrypt from all of them. */
    if (s_have_cmd_peer) {
        add_encrypted_peer(s_cmd_peer);
    }
    if (s_have_hvac_peer) {
        add_encrypted_peer(s_hvac_peer);
    }
    uint8_t rx_mac[6];
    if (configured_mac(CONFIG_FIREFLY_ESPNOW_RX_PEER_MAC_1, rx_mac)) {
        add_encrypted_peer(rx_mac);
    }
    if (configured_mac(CONFIG_FIREFLY_ESPNOW_RX_PEER_MAC_2, rx_mac)) {
        add_encrypted_peer(rx_mac);
    }

    /* Broadcast peer, needed to SEND telemetry. Receiving broadcasts needs
     * no peer entry, but every node registers it anyway so any of them can
     * become a producer later without another config change.
     * encrypt = false is mandatory, not a choice: ESP-NOW cannot encrypt
     * broadcast frames. */
    esp_now_peer_info_t bcast = {0};
    memcpy(bcast.peer_addr, k_broadcast_mac, sizeof(k_broadcast_mac));
    bcast.channel = CONFIG_FIREFLY_ESPNOW_CHANNEL;
    bcast.ifidx = WIFI_IF_STA;
    bcast.encrypt = false;
    ESP_ERROR_CHECK(esp_now_add_peer(&bcast));

#if LINK_SIGNED
    /* After the broadcast peer: signed frames (HELLO first) go out there. */
    if (signed_init() != ESP_OK) {
        ESP_LOGE(TAG, "signed frames unavailable -- this node sends and accepts only legacy");
    }
#endif

    const BaseType_t ok = xTaskCreatePinnedToCore(
        espnow_rx_task, "espnow_rx", ESPNOW_TASK_STACK, NULL,
        ESPNOW_TASK_PRIO, NULL, ESPNOW_TASK_CORE);
    if (ok != pdPASS) {
        return ESP_ERR_NO_MEM;
    }

    ESP_LOGI(TAG, "ESP-NOW up (%s), channel %d, cmd-peer %s, hvac-peer %s",
             role_str(role), CONFIG_FIREFLY_ESPNOW_CHANNEL,
             s_have_cmd_peer ? "set" : "-", s_have_hvac_peer ? "set" : "-");
    if (s_have_cmd_peer) {
        ESP_LOGI(TAG, "  cmd  -> %02X:%02X:%02X:%02X:%02X:%02X",
                 s_cmd_peer[0], s_cmd_peer[1], s_cmd_peer[2],
                 s_cmd_peer[3], s_cmd_peer[4], s_cmd_peer[5]);
    }
    if (s_have_hvac_peer) {
        ESP_LOGI(TAG, "  hvac -> %02X:%02X:%02X:%02X:%02X:%02X",
                 s_hvac_peer[0], s_hvac_peer[1], s_hvac_peer[2],
                 s_hvac_peer[3], s_hvac_peer[4], s_hvac_peer[5]);
    }
    return ESP_OK;
}
