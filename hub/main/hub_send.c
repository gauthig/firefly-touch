/*
 * hub_send -- passes one image to one device over the signed coach radio
 * (#140). The transfer rules (window, resends, in-order pieces) are
 * components/fw_update; this file runs them and keeps the state the laptop
 * tool reads from /status.
 *
 *   OFFER   the manifest, every 500 ms for 15 s, until the device answers
 *   SEND    pieces, driven by the device's acknowledgements
 *   RESULT  the device checks the whole image and says IMAGE_OK or why not
 *   REPORT  it restarts into the new image and reports whether it kept it
 */
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"

#include "espnow_link.h"
#include "fw_update.h"
#include "hub.h"

static const char *TAG = "hub_send";

#define OFFER_EVERY_MS   500u
#define OFFER_FOR_MS     15000u
#define RESULT_FOR_MS    20000u
#define REPORT_FOR_MS    180000u   /* a rolled-back image reports ~100 s after the last piece (restart, 90 s trial, restart); 120 s was too short */
#define POLL_MS          2u

typedef enum {
    ST_IDLE = 0,
    ST_OFFER,
    ST_SEND,
    ST_RESULT,
    ST_REPORT,
    ST_DONE,
    ST_FAILED,
} state_t;

static const char *const k_state_names[] = {
    "idle", "offering", "sending", "checking", "restarting", "done", "failed",
};

typedef struct {
    uint8_t type;
    union {
        fw_reply_t  reply;
        fw_report_t report;
    };
} rx_msg_t;

static SemaphoreHandle_t s_lock;
static QueueHandle_t     s_rx;

/* Guarded by s_lock. */
static state_t       s_state;
static fw_manifest_t s_m;
static uint8_t       s_offer[FW_MANIFEST_LEN];
static uint8_t      *s_img;
static fw_tx_t       s_tx;
static uint32_t      s_state_ms;
static uint32_t      s_last_offer_ms;
static uint32_t      s_t0;
static uint8_t       s_ckey[FW_CRYPT_KEY_LEN];   /* piece encryption, from the network key */
static char          s_result[120];

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static void on_rx(uint8_t type, const uint8_t *payload, size_t len, void *ctx)
{
    (void)ctx;
    rx_msg_t msg = { .type = type };
    if (type == ESPNOW_FW_FRAME_REPLY) {
        if (!fw_wire_read_reply(payload, (uint32_t)len, &msg.reply)) {
            return;
        }
    } else if (type == ESPNOW_FW_FRAME_REPORT) {
        if (!fw_wire_read_report(payload, (uint32_t)len, &msg.report)) {
            return;
        }
    } else {
        return;   /* offers and pieces are for devices, not the hub */
    }
    xQueueSend(s_rx, &msg, 0);
}

/* Caller holds s_lock. */
static void finish(state_t st, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void finish(state_t st, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s_result, sizeof(s_result), fmt, ap);
    va_end(ap);
    s_state = st;
    heap_caps_free(s_img);
    s_img = NULL;
    hub_window_upload(false);
    if (st == ST_DONE) {
        ESP_LOGW(TAG, "%s: %s", hub_role_name(s_m.role), s_result);
    } else {
        ESP_LOGE(TAG, "%s: %s", hub_role_name(s_m.role), s_result);
    }
}

static void enter(state_t st, uint32_t now)
{
    s_state = st;
    s_state_ms = now;
}

static const char *refusal(uint8_t code)
{
    switch (code) {
    case FW_CHECK_WRONG_ROLE: return "refused: image is for another device";
    case FW_CHECK_BAD_SIZE:   return "refused: image too large for its slot";
    case FW_CHECK_DOWNGRADE:  return "refused: not newer than what it runs (use --allow-downgrade)";
    case FW_CHECK_REPLAY:     return "refused: this upload is older than its last install";
    case FW_REPLY_BUSY:       return "refused: busy (a valve may be moving); try again shortly";
    case FW_REPLY_IMAGE_BAD:  return "image arrived damaged (hash mismatch); nothing installed";
    case FW_REPLY_FLASH_ERR:  return "device could not write its spare slot; nothing installed";
    default:                  return "refused (unknown reason)";
    }
}

/* Caller holds s_lock. */
static void handle(const rx_msg_t *msg, uint32_t now)
{
    if (msg->type == ESPNOW_FW_FRAME_REPORT) {
        const fw_report_t *p = &msg->report;
        if (s_state != ST_REPORT || p->role != s_m.role) {
            return;
        }
        if (p->state == FW_REPORT_CONFIRMED &&
            p->ver_major == s_m.ver_major && p->ver_minor == s_m.ver_minor) {
            finish(ST_DONE, "running v%u.%02u and confirmed, %" PRIu32 " s in all",
                   p->ver_major, p->ver_minor, (now - s_t0) / 1000u);
        } else if (p->state == FW_REPORT_ROLLED_BACK) {
            finish(ST_FAILED, "the new image failed its own checks: back on v%u.%02u",
                   p->ver_major, p->ver_minor);
        }
        return;
    }
    const fw_reply_t *r = &msg->reply;
    if (r->role != s_m.role || r->xfer != s_m.counter) {
        return;   /* another device, or an old transfer */
    }
    switch (s_state) {
    case ST_OFFER:
        if (r->code == FW_REPLY_RECEIVING) {
            fw_tx_begin(&s_tx, s_m.size, now);
            fw_tx_ack(&s_tx, r->next, now);
            enter(ST_SEND, now);
            ESP_LOGI(TAG, "%s accepted, sending %" PRIu32 " bytes", hub_role_name(s_m.role), s_m.size);
        } else {
            finish(ST_FAILED, "%s", refusal(r->code));
        }
        break;
    case ST_SEND:
    case ST_RESULT:
        if (r->code == FW_REPLY_RECEIVING) {
            fw_tx_ack(&s_tx, r->next, now);
        } else if (r->code == FW_REPLY_IMAGE_OK) {
            enter(ST_REPORT, now);
            ESP_LOGI(TAG, "%s verified the image and is restarting", hub_role_name(s_m.role));
        } else {
            finish(ST_FAILED, "%s", refusal(r->code));
        }
        break;
    default:
        break;
    }
}

/* Caller holds s_lock. */
static void step(uint32_t now)
{
    switch (s_state) {
    case ST_OFFER:
        if (now - s_state_ms >= OFFER_FOR_MS) {
            finish(ST_FAILED, "no answer from %s: is it powered, and on firmware that takes "
                              "remote updates?", hub_role_name(s_m.role));
        } else if (now - s_last_offer_ms >= OFFER_EVERY_MS) {
            s_last_offer_ms = now;
            espnow_link_send_fw(ESPNOW_FW_FRAME_OFFER, s_offer, sizeof(s_offer));
        }
        break;
    case ST_SEND: {
        uint32_t off, len;
        uint8_t frame[FW_CHUNK_MAX_LEN];
        while (fw_tx_poll(&s_tx, now, &off, &len)) {
            const uint32_t n = fw_wire_chunk(s_m.role, s_m.counter, off, &s_img[off], len, frame);
            /* Encrypted on the air: the image holds the network key (#140 review ARCH-1). */
            fw_chunk_crypt(s_ckey, s_m.role, s_m.counter, off, &frame[FW_CHUNK_HDR_LEN], len);
            if (!espnow_link_send_fw(ESPNOW_FW_FRAME_CHUNK, frame, n)) {
                fw_tx_unsend(&s_tx, off);   /* radio queue full: this piece goes first next time */
                break;
            }
        }
        if (s_tx.state == FW_TX_DONE) {
            enter(ST_RESULT, now);
        } else if (s_tx.state == FW_TX_FAILED && s_tx.high == s_m.size) {
            /* Every piece went out at least once, so the device may have the
             * whole image and only its last answers were lost (#140 review
             * ARCH-2): its report after the restart settles it. */
            enter(ST_REPORT, now);
            ESP_LOGW(TAG, "%s stopped answering after the last piece: waiting for its restart report",
                     hub_role_name(s_m.role));
        } else if (s_tx.state == FW_TX_FAILED) {
            finish(ST_FAILED, "link lost at %" PRIu32 " of %" PRIu32 " bytes; nothing installed",
                   s_tx.acked, s_m.size);
        }
        break;
    }
    case ST_RESULT:
        /* Every byte is acknowledged; the device is checking it. If its answer
         * is lost, its restart report still settles the outcome. */
        if (now - s_state_ms >= RESULT_FOR_MS) {
            enter(ST_REPORT, now);
        }
        break;
    case ST_REPORT:
        if (now - s_state_ms >= REPORT_FOR_MS) {
            finish(ST_FAILED, "image sent, but %s never reported running it: "
                              "look at the device", hub_role_name(s_m.role));
        }
        break;
    default:
        break;
    }
}

static void send_task(void *arg)
{
    (void)arg;
    rx_msg_t msg;
    for (;;) {
        const bool got = xQueueReceive(s_rx, &msg, pdMS_TO_TICKS(POLL_MS)) == pdTRUE;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        const uint32_t now = now_ms();
        if (got) {
            handle(&msg, now);
        }
        step(now);
        xSemaphoreGive(s_lock);
    }
}

esp_err_t hub_send_start(void)
{
    s_lock = xSemaphoreCreateMutex();
    s_rx = xQueueCreate(32, sizeof(rx_msg_t));
    if (s_lock == NULL || s_rx == NULL) {
        return ESP_ERR_NO_MEM;
    }
    espnow_link_set_fw_rx_cb(on_rx, NULL);
    if (xTaskCreate(send_task, "hub_send", 4096, NULL, 6, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

bool hub_send_busy(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const bool busy = s_state != ST_IDLE && s_state != ST_DONE && s_state != ST_FAILED;
    xSemaphoreGive(s_lock);
    return busy;
}

bool hub_send_begin(const uint8_t manifest[FW_MANIFEST_LEN], const fw_manifest_t *m, uint8_t *image)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const bool busy = s_state != ST_IDLE && s_state != ST_DONE && s_state != ST_FAILED;
    if (!busy) {
        const uint32_t now = now_ms();
        s_m = *m;
        memcpy(s_offer, manifest, FW_MANIFEST_LEN);
        fw_crypt_key(hub_key(), s_ckey);   /* uploads are accepted only with the real key */
        s_img = image;
        s_t0 = now;
        s_last_offer_ms = now - OFFER_EVERY_MS;   /* offer at once */
        s_result[0] = '\0';
        memset(&s_tx, 0, sizeof(s_tx));
        s_tx.state = FW_TX_IDLE;
        enter(ST_OFFER, now);
        ESP_LOGW(TAG, "offering v%u.%02u (%" PRIu32 " bytes) to %s", m->ver_major, m->ver_minor,
                 m->size, hub_role_name(m->role));
    }
    xSemaphoreGive(s_lock);
    return !busy;
}

void hub_send_status_json(char *buf, size_t cap)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const bool any = s_state != ST_IDLE;
    snprintf(buf, cap,
             "{\"hub\":\"%u.%02u\",\"window_minutes\":%" PRIu32 ",\"state\":\"%s\","
             "\"target\":\"%s\",\"version\":\"%u.%02u\",\"size\":%" PRIu32 ",\"acked\":%" PRIu32 ","
             "\"pieces\":%" PRIu32 ",\"result\":\"%s\"}",
             HUB_FW_MAJOR, HUB_FW_MINOR, hub_window_minutes_left(), k_state_names[s_state],
             any ? hub_role_name(s_m.role) : "", any ? s_m.ver_major : 0u, any ? s_m.ver_minor : 0u,
             any ? s_m.size : 0u, s_state == ST_SEND || s_state == ST_RESULT ? s_tx.acked
                                  : (s_state == ST_REPORT || s_state == ST_DONE ? s_m.size : 0u),
             any ? s_tx.pieces : 0u, s_result);
    xSemaphoreGive(s_lock);
}
