/*
 * fw_receiver -- the device side of remote updates (#140, step 3). See
 * fw_receiver.h. The rules (manifest, accept check, in-order pieces, frame
 * layouts) are components/fw_update, host-tested; this file runs them against
 * the radio and the flash.
 *
 * Frames arrive on espnow_link's receive task and are copied into a small
 * queue, so flash writes (and the sector erases they bring) happen on this
 * component's own task, never the radio's.
 */
#include "fw_receiver.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "nvs.h"
#include "sdkconfig.h"

#include "espnow_auth.h"
#include "espnow_link.h"
#include "fw_update.h"

#if !CONFIG_FIREFLY_ESPNOW_FW_FRAMES
/* This build takes no updates (radio buffers too small for the pieces). */
esp_err_t fw_receiver_start(const fw_receiver_cfg_t *cfg)
{
    (void)cfg;
    return ESP_ERR_NOT_SUPPORTED;
}
void fw_receiver_confirm(bool healthy)
{
    (void)healthy;
}
void fw_receiver_describe(char *buf, unsigned cap)
{
    snprintf(buf, cap, "fw: off");
}
void fw_receiver_watch(bool (*extra_ok)(void))
{
    (void)extra_ok;
}
#else
#if !CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE
#error "fw_receiver needs CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y: a bad image must roll back by itself"
#endif

static const char *TAG = "fw_rx";

#define QUEUE_LEN        8
#define TASK_STACK       4096
#define TASK_PRIO        5
#define TICK_MS          100u
#define REPLY_REPEATS    3u          /* IMAGE_OK goes out this many times... */
#define REPLY_GAP_MS     100u        /* ...this far apart... */
#define REPLY_TRIES      40u         /* ...with up to this many attempts in all, */
#define REPLY_RETRY_MS   20u         /* this far apart when the radio queue refuses one */
#define RESTART_DELAY_MS 1000u
#define REPORT_EVERY_MS  2000u
#define REPORT_FOR_MS    30000u

#define NVS_NS      "fwrx"
#define NVS_COUNTER "ctr"            /* last installed manifest counter */
#define NVS_PENDING "pend"           /* version just installed, until reported: major << 8 | minor */

typedef struct {
    uint8_t type;
    uint8_t len;
    uint8_t data[FW_CHUNK_MAX_LEN];
} item_t;

_Static_assert(FW_CHUNK_MAX_LEN >= FW_MANIFEST_LEN && FW_CHUNK_MAX_LEN <= 255u, "item size");

static fw_receiver_cfg_t s_cfg;
static uint8_t           s_key[ESPNOW_AUTH_KEY_LEN];
static uint8_t           s_ckey[FW_CRYPT_KEY_LEN];   /* piece decryption */
static QueueHandle_t     s_q;
static const esp_partition_t *s_spare;

/* Owned by the receiver task. */
static fw_rx_t           s_rx;
static fw_manifest_t     s_m;
static esp_ota_handle_t  s_ota;
static bool              s_ota_open;
static uint32_t          s_quarter;     /* progress logging */

/* Set by fw_receiver_confirm(), read by the task. */
static volatile bool     s_report_armed;
static fw_report_t       s_report;
static uint32_t          s_report_t0;

/* For fw_receiver_describe(). */
static volatile uint32_t s_offers, s_installs, s_failures;

/* Transfer diagnostics (#140: bedroom_remote received ~30x slower than the
 * gateway). Logged every STATS_EVERY_MS while a transfer runs. */
#define STATS_EVERY_MS 2000u
typedef struct {
    uint32_t chunks, written, dup, ahead, q_full, reply_fail, acks;
    uint64_t write_us, handle_us;
    uint32_t write_max_us, gap_max_ms;
} rx_stats_t;
static rx_stats_t        s_st;
static volatile uint32_t s_q_full;      /* written by the radio task */
static uint32_t          s_last_chunk_ms;
static char              s_last[48] = "none";

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static uint32_t nvs_u32(const char *key)
{
    nvs_handle_t h;
    uint32_t v = 0;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        nvs_get_u32(h, key, &v);
        nvs_close(h);
    }
    return v;
}

static void nvs_set(const char *key, uint32_t v, bool erase)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    if (erase) {
        nvs_erase_key(h, key);
    } else {
        nvs_set_u32(h, key, v);
    }
    nvs_commit(h);
    nvs_close(h);
}

static bool reply(uint8_t code, uint32_t next)
{
    const fw_reply_t r = { .role = s_cfg.role, .xfer = s_m.counter, .code = code, .next = next };
    uint8_t buf[FW_REPLY_LEN];
    const uint32_t n = fw_wire_reply(&r, buf);
    if (!espnow_link_send_fw(ESPNOW_FW_FRAME_REPLY, buf, n)) {
        s_st.reply_fail++;
        return false;
    }
    return true;
}

/*
 * Piece acknowledgements (#140). Answering every piece, duplicates included,
 * locked bedroom_remote up for minutes: once a few answers were lost the hub
 * resent, every resent piece drew another answer, the radio's send queue
 * stayed full (ESP_ERR_ESPNOW_NO_MEM on ~85% of them) and the hub heard almost
 * nothing. Each answer is cumulative -- "I have everything before N" -- so only
 * the newest matters: it is held here and sent at most every ACK_GAP_MS, and a
 * send the queue refuses is retried with whatever is newest then, ACK_RETRY_MS
 * later, instead of piling up.
 */
#define ACK_GAP_MS   20u
#define ACK_RETRY_MS 5u

static bool     s_ack_pending;
static uint32_t s_ack_next;
static uint32_t s_ack_sent_ms;   /* last time one went out */
static uint32_t s_ack_try_ms;    /* last attempt, sent or refused */
static bool     s_ack_ever;

static void ack_note(uint32_t next)
{
    s_ack_pending = true;
    s_ack_next = next;
}

static void ack_flush(uint32_t now)
{
    if (!s_ack_pending || !s_rx.active) {
        s_ack_pending = false;
        return;
    }
    if (s_ack_ever && now - s_ack_sent_ms < ACK_GAP_MS) {
        return;
    }
    if (now - s_ack_try_ms < ACK_RETRY_MS) {
        return;
    }
    s_ack_try_ms = now;
    if (reply(FW_REPLY_RECEIVING, s_ack_next)) {
        s_ack_pending = false;
        s_ack_sent_ms = now;
        s_st.acks++;
        s_ack_ever = true;
    }
}

/* How long the task may sleep before the held answer is due. */
static TickType_t ack_wait(uint32_t now, TickType_t idle)
{
    if (!s_ack_pending) {
        return idle;
    }
    uint32_t due = 0;
    if (s_ack_ever && now - s_ack_sent_ms < ACK_GAP_MS) {
        due = ACK_GAP_MS - (now - s_ack_sent_ms);
    }
    if (now - s_ack_try_ms < ACK_RETRY_MS && ACK_RETRY_MS - (now - s_ack_try_ms) > due) {
        due = ACK_RETRY_MS - (now - s_ack_try_ms);
    }
    const TickType_t t = pdMS_TO_TICKS(due);
    return t > 0 ? t : 1;
}

static void close_ota(void)
{
    if (s_ota_open) {
        esp_ota_abort(s_ota);
        s_ota_open = false;
    }
    fw_rx_abort(&s_rx);
}

static void fail(uint8_t code, const char *why)
{
    close_ota();
    s_failures++;
    snprintf(s_last, sizeof(s_last), "v%u.%02u refused: %s", s_m.ver_major, s_m.ver_minor, why);
    ESP_LOGE(TAG, "update to v%u.%02u: %s", s_m.ver_major, s_m.ver_minor, why);
    reply(code, 0);
}

/* ---------------------------------------------------------------- offer -- */

static void on_offer(const uint8_t *p, uint32_t len)
{
    fw_manifest_t m;
    if (!fw_manifest_open(s_key, p, len, &m)) {
        return;                                   /* not signed with our key */
    }
    if (m.role != s_cfg.role) {
        return;                                   /* for another device: say nothing */
    }
    if (s_rx.active && m.counter == s_m.counter) {
        reply(FW_REPLY_RECEIVING, fw_rx_ack(&s_rx));   /* our answer was lost */
        return;
    }
    close_ota();                                  /* a newer offer replaces an old transfer */
    s_m = m;
    s_offers++;

    const fw_device_t me = {
        .role = s_cfg.role,
        .ver_major = s_cfg.ver_major,
        .ver_minor = s_cfg.ver_minor,
        .slot_size = (uint32_t)s_spare->size,
        .last_counter = nvs_u32(NVS_COUNTER),
    };
    const fw_check_t chk = fw_update_check(&m, &me);
    if (chk != FW_CHECK_OK) {
        static const char *const why[] = { "", "wrong device", "too large", "not newer", "replayed" };
        fail((uint8_t)chk, why[chk]);
        return;
    }
    if (s_cfg.can_update != NULL && !s_cfg.can_update()) {
        fail(FW_REPLY_BUSY, "busy");
        return;
    }
    const esp_err_t err = esp_ota_begin(s_spare, OTA_WITH_SEQUENTIAL_WRITES, &s_ota);
    if (err != ESP_OK) {
        fail(FW_REPLY_FLASH_ERR, esp_err_to_name(err));
        return;
    }
    s_ota_open = true;
    s_quarter = 0;
    s_last_chunk_ms = 0;
    s_ack_pending = false;
    s_ack_ever = false;
    fw_rx_begin(&s_rx, &m, now_ms());
    ESP_LOGW(TAG, "receiving v%u.%02u, %" PRIu32 " bytes, into %s", m.ver_major, m.ver_minor,
             m.size, s_spare->label);
    reply(FW_REPLY_RECEIVING, 0);
}

/* ---------------------------------------------------------------- piece -- */

/*
 * The image's own name and version, from its app description (PROJECT_VER,
 * "<device>-<major>.<minor>", set by each project's CMakeLists.txt), must be
 * this device's name and the manifest's version (#140 review ARCH-7): the
 * manifest's role comes from the laptop tool's command line, and every panel
 * builds to the same project name.
 */
static bool image_is_mine(void)
{
    esp_app_desc_t got;
    if (esp_ota_get_partition_description(s_spare, &got) != ESP_OK) {
        return false;
    }
    const char *mine = esp_app_get_description()->version;
    const char *dash = strrchr(mine, '-');
    if (dash == NULL) {
        ESP_LOGE(TAG, "running image's version \"%s\" has no device name", mine);
        return false;
    }
    char want[sizeof(got.version)];
    snprintf(want, sizeof(want), "%.*s-%u.%02u", (int)(dash - mine), mine, s_m.ver_major, s_m.ver_minor);
    got.version[sizeof(got.version) - 1] = '\0';
    if (strcmp(got.version, want) != 0) {
        ESP_LOGE(TAG, "image says \"%s\", expected \"%s\"", got.version, want);
        return false;
    }
    return true;
}

static void install(void)
{
    const fw_rx_finish_t f = fw_rx_finish(&s_rx);
    if (f == FW_RX_IMAGE_BAD) {
        fail(FW_REPLY_IMAGE_BAD, "SHA-256 mismatch");
        return;
    }
    s_ota_open = false;
    esp_err_t err = esp_ota_end(s_ota);            /* also checks the image's own format */
    if (err != ESP_OK) {
        fail(FW_REPLY_IMAGE_BAD, esp_err_to_name(err));
        return;
    }
    if (!image_is_mine()) {
        fail(FW_REPLY_IMAGE_BAD, "image built for another device or version");
        return;
    }
    err = esp_ota_set_boot_partition(s_spare);
    if (err != ESP_OK) {
        fail(FW_REPLY_IMAGE_BAD, esp_err_to_name(err));
        return;
    }
    nvs_set(NVS_COUNTER, s_m.counter, false);
    nvs_set(NVS_PENDING, ((uint32_t)s_m.ver_major << 8) | s_m.ver_minor, false);
    s_installs++;
    ESP_LOGW(TAG, "v%u.%02u verified and installed in %s: restarting", s_m.ver_major,
             s_m.ver_minor, s_spare->label);
    /* The hub waits for this; a send the radio queue refuses is tried again
     * (#140 review ARCH-2: three unchecked sends could all be lost). */
    uint32_t sent = 0;
    for (uint32_t i = 0; i < REPLY_TRIES && sent < REPLY_REPEATS; i++) {
        if (reply(FW_REPLY_IMAGE_OK, s_m.size)) {
            sent++;
            vTaskDelay(pdMS_TO_TICKS(REPLY_GAP_MS));
        } else {
            vTaskDelay(pdMS_TO_TICKS(REPLY_RETRY_MS));
        }
    }
    vTaskDelay(pdMS_TO_TICKS(RESTART_DELAY_MS));
    esp_restart();
}

static void on_chunk(const uint8_t *p, uint32_t len)
{
    fw_chunk_t c;
    if (!fw_wire_read_chunk(p, len, &c) || c.role != s_cfg.role || !s_rx.active ||
        c.xfer != s_m.counter) {
        return;
    }
    const uint32_t t_ms = now_ms();
    s_st.chunks++;
    if (s_last_chunk_ms != 0u && t_ms - s_last_chunk_ms > s_st.gap_max_ms) {
        s_st.gap_max_ms = t_ms - s_last_chunk_ms;
    }
    s_last_chunk_ms = t_ms;
    /* Pieces are encrypted on the air (#140 review ARCH-1). Only the piece
     * that will be written needs its plain bytes. */
    uint8_t plain[FW_CHUNK_LEN];
    const uint8_t *data = c.data;
    if (c.offset == s_rx.next && c.len <= sizeof(plain)) {
        memcpy(plain, c.data, c.len);
        fw_chunk_crypt(s_ckey, c.role, c.xfer, c.offset, plain, c.len);
        data = plain;
    }
    switch (fw_rx_chunk(&s_rx, c.offset, data, c.len, t_ms)) {
    case FW_RX_WRITE: {
        const int64_t w0 = esp_timer_get_time();
        const esp_err_t err = esp_ota_write(s_ota, data, c.len);
        const uint32_t wus = (uint32_t)(esp_timer_get_time() - w0);
        s_st.written++;
        s_st.write_us += wus;
        if (wus > s_st.write_max_us) {
            s_st.write_max_us = wus;
        }
        if (err != ESP_OK) {
            fail(FW_REPLY_FLASH_ERR, esp_err_to_name(err));
            return;
        }
        const uint32_t q = (uint32_t)((uint64_t)s_rx.next * 4u / s_rx.size);
        if (q != s_quarter && q < 4u) {
            s_quarter = q;
            ESP_LOGI(TAG, "%" PRIu32 "%% received", q * 25u);
        }
        if (s_rx.next >= s_rx.size) {
            /* Tell the hub every byte is here before the checks, which take a
             * moment: it then waits for IMAGE_OK, or for the restart report. */
            for (uint32_t i = 0; i < REPLY_TRIES && !reply(FW_REPLY_RECEIVING, s_rx.size); i++) {
                vTaskDelay(pdMS_TO_TICKS(REPLY_RETRY_MS));
            }
            install();                            /* restarts on success */
            return;
        }
        break;
    }
    case FW_RX_DUPLICATE:
        s_st.dup++;
        break;
    case FW_RX_AHEAD:
        s_st.ahead++;
        break;
    case FW_RX_BAD:
    default:
        return;
    }
    ack_note(fw_rx_ack(&s_rx));
}

/* ----------------------------------------------------------------- task -- */

static void on_rx(uint8_t type, const uint8_t *payload, size_t len, void *ctx)
{
    (void)ctx;
    if ((type != ESPNOW_FW_FRAME_OFFER && type != ESPNOW_FW_FRAME_CHUNK) || len > FW_CHUNK_MAX_LEN) {
        return;                                   /* replies and reports are for the hub */
    }
    item_t it = { .type = type, .len = (uint8_t)len };
    memcpy(it.data, payload, len);
    if (xQueueSend(s_q, &it, 0) != pdTRUE) {      /* full: the hub resends */
        s_q_full++;
    }
}

static void send_report(void)
{
    uint8_t buf[FW_REPORT_LEN];
    const uint32_t n = fw_wire_report(&s_report, buf);
    espnow_link_send_fw(ESPNOW_FW_FRAME_REPORT, buf, n);
}

static void rx_task(void *arg)
{
    (void)arg;
    item_t it;
    uint32_t last_report = 0;
    uint32_t last_stats = 0;
    espnow_link_auth_stats_t a0 = {0};
    for (;;) {
        const TickType_t wait = ack_wait(now_ms(), pdMS_TO_TICKS(TICK_MS));
        if (xQueueReceive(s_q, &it, wait) == pdTRUE) {
            const int64_t h0 = esp_timer_get_time();
            if (it.type == ESPNOW_FW_FRAME_OFFER) {
                on_offer(it.data, it.len);
            } else {
                on_chunk(it.data, it.len);
            }
            s_st.handle_us += (uint64_t)(esp_timer_get_time() - h0);
        }
        const uint32_t now = now_ms();
        ack_flush(now);
        if (now - last_stats >= STATS_EVERY_MS) {
            last_stats = now;
            espnow_link_auth_stats_t a;
            espnow_link_get_auth_stats(&a);
            if (s_rx.active || s_st.chunks != 0u) {
                const uint32_t qf = s_q_full;
                ESP_LOGW(TAG, "2s: at %" PRIu32 " | chunks %" PRIu32 " new %" PRIu32 " dup %" PRIu32
                              " ahead %" PRIu32 " | rxq full %" PRIu32 " fwq drop %" PRIu32
                              " replay %" PRIu32 " badtag %" PRIu32 " | write avg %" PRIu32
                              " max %" PRIu32 " us, busy %" PRIu32 " ms, gap max %" PRIu32
                              " ms | acks %" PRIu32 " tx fail %" PRIu32 " reply fail %" PRIu32,
                         s_rx.next, s_st.chunks, s_st.written, s_st.dup, s_st.ahead, qf,
                         a.rx_fw_dropped - a0.rx_fw_dropped, a.rx_replay - a0.rx_replay,
                         a.rx_bad_tag - a0.rx_bad_tag,
                         s_st.written ? (uint32_t)(s_st.write_us / s_st.written) : 0u,
                         s_st.write_max_us, (uint32_t)(s_st.handle_us / 1000u), s_st.gap_max_ms,
                         s_st.acks, a.tx_failed - a0.tx_failed, s_st.reply_fail);
                s_q_full = 0;
                memset(&s_st, 0, sizeof(s_st));
            }
            a0 = a;
        }
        if (s_rx.active && fw_rx_timed_out(&s_rx, now)) {
            s_failures++;
            snprintf(s_last, sizeof(s_last), "v%u.%02u: hub went quiet", s_m.ver_major, s_m.ver_minor);
            ESP_LOGE(TAG, "update to v%u.%02u abandoned: nothing from the hub for %u s",
                     s_m.ver_major, s_m.ver_minor, (unsigned)(FW_RX_IDLE_MS / 1000u));
            close_ota();
        }
        if (s_report_armed) {
            if (now - s_report_t0 >= REPORT_FOR_MS) {
                s_report_armed = false;
                nvs_set(NVS_PENDING, 0, true);
            } else if (now - last_report >= REPORT_EVERY_MS) {
                last_report = now;
                send_report();
            }
        }
    }
}

esp_err_t fw_receiver_start(const fw_receiver_cfg_t *cfg)
{
    s_cfg = *cfg;
    bool is_test = true;
    if (!espnow_auth_parse_key(CONFIG_FIREFLY_ESPNOW_NET_KEY, s_key, &is_test) || is_test) {
        ESP_LOGE(TAG, "no real network key: remote updates off");
        return ESP_ERR_INVALID_STATE;
    }
    fw_crypt_key(s_key, s_ckey);
    s_spare = esp_ota_get_next_update_partition(NULL);
    if (s_spare == NULL) {
        ESP_LOGE(TAG, "no spare app slot (one-slot partition table?): remote updates off");
        return ESP_ERR_NOT_FOUND;
    }
    s_q = xQueueCreate(QUEUE_LEN, sizeof(item_t));
    if (s_q == NULL || xTaskCreate(rx_task, "fw_rx", TASK_STACK, NULL, TASK_PRIO, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    espnow_link_set_fw_rx_cb(on_rx, NULL);
    ESP_LOGI(TAG, "remote updates on: role %u, v%u.%02u, spare slot %s", cfg->role, cfg->ver_major,
             cfg->ver_minor, s_spare->label);
    return ESP_OK;
}

void fw_receiver_confirm(bool healthy)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t st = ESP_OTA_IMG_UNDEFINED;
    const bool trial = running != NULL && esp_ota_get_state_partition(running, &st) == ESP_OK &&
                       st == ESP_OTA_IMG_PENDING_VERIFY;
    if (trial) {
        if (!healthy) {
            ESP_LOGE(TAG, "new image failed its checks: rolling back");
            esp_ota_mark_app_invalid_rollback_and_reboot();   /* does not return */
        }
        esp_ota_mark_app_valid_cancel_rollback();
        ESP_LOGW(TAG, "new image v%u.%02u confirmed (%s)", s_cfg.ver_major, s_cfg.ver_minor,
                 running->label);
    }
    const uint32_t pend = nvs_u32(NVS_PENDING);
    if (pend == 0u || s_q == NULL) {
        return;                                   /* no update to report */
    }
    const bool same = pend == (((uint32_t)s_cfg.ver_major << 8) | s_cfg.ver_minor);
    s_report = (fw_report_t){
        .role = s_cfg.role,
        .ver_major = s_cfg.ver_major,
        .ver_minor = s_cfg.ver_minor,
        .state = same ? FW_REPORT_CONFIRMED : FW_REPORT_ROLLED_BACK,
    };
    if (!same) {
        ESP_LOGE(TAG, "v%u.%02u did not keep running: rolled back to v%u.%02u",
                 (unsigned)(pend >> 8), (unsigned)(pend & 0xFFu), s_cfg.ver_major, s_cfg.ver_minor);
    }
    snprintf(s_last, sizeof(s_last), "v%u.%02u %s", (unsigned)(pend >> 8), (unsigned)(pend & 0xFFu),
             same ? "installed" : "rolled back");
    s_report_t0 = now_ms();
    s_report_armed = true;
}

/*
 * When to keep a new image (#140 review ARCH-3). Starting is not enough: an
 * image built from a regenerated sdkconfig carries the public test key, comes
 * up "healthy" and hears nobody, and the gateway would then strand the valves
 * until a USB flash. A new image is kept once it has run WATCH_AFTER_MS and has
 * verified at least one signed frame from another node (the key and channel
 * work), plus the device's own check; if that has not happened by
 * WATCH_LIMIT_MS it rolls back at once, rather than at some later reset.
 */
#define WATCH_AFTER_MS 30000u
#define WATCH_LIMIT_MS 90000u
#define WATCH_STEP_MS  1000u

static bool (*s_extra_ok)(void);

static void watch_task(void *arg)
{
    const bool trial = (bool)(uintptr_t)arg;
    if (!trial) {
        /* Not a new image: nothing to prove. If it is here because a new one
         * rolled back, say so now -- the hub is waiting (it stops at 180 s). */
        fw_receiver_confirm(true);
        vTaskDelete(NULL);
        return;
    }
    vTaskDelay(pdMS_TO_TICKS(WATCH_AFTER_MS));
    for (;;) {
        espnow_link_auth_stats_t a;
        espnow_link_get_auth_stats(&a);
        const bool heard = a.rx_signed_ok > 0u;
        const bool extra = s_extra_ok == NULL || s_extra_ok();
        if (heard && extra) {
            fw_receiver_confirm(true);
            break;
        }
        if (now_ms() >= WATCH_LIMIT_MS) {          /* time since boot */
            ESP_LOGE(TAG, "new image not healthy after %u s:%s%s", (unsigned)(WATCH_LIMIT_MS / 1000u),
                     heard ? "" : " no signed frame heard from another node (key? channel?)",
                     extra ? "" : " the device's own check failed");
            fw_receiver_confirm(false);           /* rolls back; does not return */
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(WATCH_STEP_MS));
    }
    vTaskDelete(NULL);
}

void fw_receiver_watch(bool (*extra_ok)(void))
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t st = ESP_OTA_IMG_UNDEFINED;
    if (running != NULL) {
        esp_ota_get_state_partition(running, &st);
    }
    if (st == ESP_OTA_IMG_NEW) {
        /* A rollback bootloader turns NEW into PENDING_VERIFY before the app
         * starts; seeing NEW means this unit's bootloader cannot roll back. */
        ESP_LOGE(TAG, "this unit's bootloader has no rollback: a bad remote update would not be "
                      "undone. USB-flash it (flash_args writes the bootloader too)");
    }
    s_extra_ok = extra_ok;
    const bool trial = st == ESP_OTA_IMG_PENDING_VERIFY;
    if (xTaskCreate(watch_task, "fw_watch", 3072, (void *)(uintptr_t)trial, 3, NULL) != pdPASS) {
        fw_receiver_confirm(true);                /* cannot watch: never strand a working unit */
    }
}

void fw_receiver_describe(char *buf, unsigned cap)
{
    snprintf(buf, cap, "fw: %s%s, offers %" PRIu32 ", last %s", s_q != NULL ? "on" : "off",
             s_rx.active ? " (receiving)" : "", s_offers, s_last);
}

#endif /* CONFIG_FIREFLY_ESPNOW_FW_FRAMES */
