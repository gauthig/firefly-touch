/*
 * firefly-hub -- the services hub (#140, step 2).
 *
 * Remote firmware updates: a laptop joins the hub's own WPA2 network (off
 * until someone turns it on), uploads a signed image (hub_web.c), and the hub
 * passes it to the device over the signed coach radio (hub_send.c), or
 * installs it on itself.
 *
 * The update network is on only when asked for (owner's decision 2026-12-27):
 *   1. for 30 min after the hub powers up (FIREFLY_HUB_BOOT_WINDOW_MIN);
 *   2. "net on" typed over the USB cable (hub_usb_task; "net off", "reboot");
 *   3. from main_cabinet (#140 step 5): a signed NET_CMD; the hub answers with
 *      NET_STATE, and repeats it every 5 s while on and 30 s while off;
 *   4. later, from the Android app (#142).
 * The board's BOOT button also works where it can be reached. The network
 * goes off by itself under the rules in components/fw_update (fw_window_*).
 */
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "driver/gpio.h"
#include "hal/usb_serial_jtag_ll.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "nvs.h"
#include "sdkconfig.h"

#include "espnow_auth.h"
#include "espnow_link.h"
#include "fw_update.h"
#include "hub.h"
#include "hub_can.h"

static const char *TAG = "hub";

#define TICK_MS        100u
#define BUTTON_HOLD_MS 2000u
#define REPORT_MS      30000u
#define NET_STATE_ON_MS  5000u    /* NET_STATE while the network is on... */
#define NET_STATE_OFF_MS 30000u   /* ...and while it is off */

static uint8_t     s_key[ESPNOW_AUTH_KEY_LEN];
static bool        s_key_ok;
static fw_window_t s_window;
static portMUX_TYPE s_window_mux = portMUX_INITIALIZER_UNLOCKED;
static bool        s_ap_on;
static bool        s_ap_ok;
static volatile bool s_state_now;   /* send NET_STATE at the next tick */

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

const uint8_t *hub_key(void)
{
    return s_key_ok ? s_key : NULL;
}

const char *hub_role_name(uint8_t role)
{
    switch (role) {
    case FW_ROLE_GATEWAY:        return "gateway";
    case FW_ROLE_VALVES:         return "valves";
    case FW_ROLE_MID_COACH:      return "mid_coach";
    case FW_ROLE_BEDROOM_REMOTE: return "bedroom_remote";
    case FW_ROLE_MAIN_CABINET:   return "main_cabinet";
    case FW_ROLE_HUB:            return "hub";
    default:                     return "unknown";
    }
}

/* ------------------------------------------------------- update network -- */

void hub_window_upload(bool busy)
{
    portENTER_CRITICAL(&s_window_mux);
    fw_window_upload(&s_window, busy, now_ms());
    portEXIT_CRITICAL(&s_window_mux);
}

uint32_t hub_window_minutes_left(void)
{
    portENTER_CRITICAL(&s_window_mux);
    const uint32_t m = fw_window_minutes_left(&s_window, now_ms());
    portEXIT_CRITICAL(&s_window_mux);
    return m;
}

static void window_open(uint32_t max_ms, const char *why)
{
    portENTER_CRITICAL(&s_window_mux);
    fw_window_open(&s_window, now_ms(), max_ms);
    const uint32_t m = fw_window_minutes_left(&s_window, now_ms());
    portEXIT_CRITICAL(&s_window_mux);
    ESP_LOGW(TAG, "update network ON for %" PRIu32 " min (%s)", m, why);
}

static void window_close(const char *why)
{
    portENTER_CRITICAL(&s_window_mux);
    fw_window_close(&s_window);
    portEXIT_CRITICAL(&s_window_mux);
    ESP_LOGW(TAG, "update network OFF (%s)", why);
}

static void window_toggle(const char *why)
{
    portENTER_CRITICAL(&s_window_mux);
    fw_window_toggle(&s_window, now_ms());
    const bool open = fw_window_is_open(&s_window, now_ms());
    portEXIT_CRITICAL(&s_window_mux);
    ESP_LOGW(TAG, "update network %s (%s)", open ? "ON" : "OFF", why);
}

/* A panel asks for the network (#140 step 5). Runs in the link's receive task,
 * only for a signed command from a recently heard sender. */
static void net_rx(uint8_t type, const uint8_t *payload, size_t len, void *ctx)
{
    (void)ctx;
    if (type == ESPNOW_FW_FRAME_PAIR_CMD) {
        fw_pair_cmd_t pc;
        if (fw_wire_read_pair_cmd(payload, (uint32_t)len, &pc)) {
            ESP_LOGI(TAG, "pairing request %u from %s", pc.action, hub_role_name(pc.role));
            hub_ble_pair_cmd(&pc);
        }
        return;
    }
    fw_net_cmd_t c;
    if (type != ESPNOW_FW_FRAME_NET_CMD || !fw_wire_read_net_cmd(payload, (uint32_t)len, &c)) {
        return;
    }
    if (c.action == FW_NET_ON) {
        window_open(0u, hub_role_name(c.role));
    } else {
        window_close(hub_role_name(c.role));
    }
    s_state_now = true;
}

/* Tells every panel whether the network is on, and for how long. */
static void net_state_send(bool open)
{
    fw_net_state_t s = { .on = open, .busy = hub_send_busy(), .minutes_left = 0 };
    if (open) {
        const uint32_t m = hub_window_minutes_left();
        s.minutes_left = (uint16_t)(m > 0xFFFFu ? 0xFFFFu : m);
    }
    uint8_t buf[FW_NET_STATE_LEN];
    espnow_link_send_fw(ESPNOW_FW_FRAME_NET_STATE, buf, fw_wire_net_state(&s, buf));
}

/* The access point shares the ESP-NOW channel, so the coach radio carries on
 * while it is up. */
static void ap_set(bool on)
{
    if (on == s_ap_on || !s_ap_ok) {
        return;
    }
    if (on) {
        wifi_config_t ap = { 0 };
        strlcpy((char *)ap.ap.ssid, CONFIG_FIREFLY_HUB_AP_SSID, sizeof(ap.ap.ssid));
        strlcpy((char *)ap.ap.password, CONFIG_FIREFLY_HUB_AP_PASSWORD, sizeof(ap.ap.password));
        ap.ap.ssid_len = (uint8_t)strlen(CONFIG_FIREFLY_HUB_AP_SSID);
        ap.ap.channel = CONFIG_FIREFLY_ESPNOW_CHANNEL;
        ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
        ap.ap.max_connection = 2;
        ap.ap.pmf_cfg.capable = true;
        esp_err_t err = esp_wifi_set_mode(WIFI_MODE_APSTA);
        if (err == ESP_OK) {
            err = esp_wifi_set_config(WIFI_IF_AP, &ap);
        }
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "update network failed to start: %s", esp_err_to_name(err));
            esp_wifi_set_mode(WIFI_MODE_STA);
            return;
        }
        ESP_LOGW(TAG, "update network up: \"%s\", channel %d, http://192.168.4.1",
                 CONFIG_FIREFLY_HUB_AP_SSID, CONFIG_FIREFLY_ESPNOW_CHANNEL);
    } else {
        esp_wifi_set_mode(WIFI_MODE_STA);
        esp_wifi_set_channel(CONFIG_FIREFLY_ESPNOW_CHANNEL, WIFI_SECOND_CHAN_NONE);
        ESP_LOGW(TAG, "update network down");
    }
    s_ap_on = on;
}

static void ap_prepare(void)
{
    const size_t n = strlen(CONFIG_FIREFLY_HUB_AP_PASSWORD);
    if (n < 8u || n > 63u) {
        ESP_LOGE(TAG, "FIREFLY_HUB_AP_PASSWORD must be 8-63 characters: update network disabled");
        return;
    }
    if (strncmp(CONFIG_FIREFLY_HUB_AP_PASSWORD, "TEST-ONLY", 9) == 0) {
        ESP_LOGE(TAG, "FIREFLY_HUB_AP_PASSWORD is the PUBLIC TEST value -- set your own in hub/sdkconfig");
    }
    esp_netif_create_default_wifi_ap();
    s_ap_ok = true;
}

static void tick_task(void *arg)
{
    (void)arg;
    const int pin = CONFIG_FIREFLY_HUB_BUTTON_GPIO;
    if (pin >= 0) {
        const gpio_config_t io = {
            .pin_bit_mask = 1ULL << pin,
            .mode = GPIO_MODE_INPUT,
            .pull_up_en = GPIO_PULLUP_ENABLE,
        };
        gpio_config(&io);
    }
    uint32_t held_ms = 0;
    bool fired = false;
    bool was_open = false;
    uint32_t state_ms = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(TICK_MS));
        if (pin >= 0) {
            if (gpio_get_level(pin) == 0) {
                held_ms += TICK_MS;
                if (held_ms >= BUTTON_HOLD_MS && !fired) {
                    fired = true;
                    window_toggle("hub button");
                }
            } else {
                held_ms = 0;
                fired = false;
            }
        }
        portENTER_CRITICAL(&s_window_mux);
        const bool open = fw_window_is_open(&s_window, now_ms());
        portEXIT_CRITICAL(&s_window_mux);
        ap_set(open);

        const uint32_t now = now_ms();
        if (s_state_now || open != was_open ||
            now - state_ms >= (open ? NET_STATE_ON_MS : NET_STATE_OFF_MS)) {
            s_state_now = false;
            was_open = open;
            state_ms = now;
            net_state_send(open);
        }
    }
}

/* ------------------------------------------------------ USB commands -- */

/* Lines typed over the USB cable (the console port): someone with a cable
 * at the board can turn the network on as surely as with its button. Read
 * straight from the USB-Serial/JTAG FIFO, as the bus-survey build does. */
static void usb_command(const char *line)
{
    if (strcmp(line, "net on") == 0) {
        window_open(0u, "USB");
    } else if (strcmp(line, "net off") == 0) {
        window_close("USB");
    } else if (strcmp(line, "reboot") == 0) {
        ESP_LOGW(TAG, "restarting (USB)");
        vTaskDelay(pdMS_TO_TICKS(200));
        esp_restart();
    } else if (strcmp(line, "ble pair") == 0) {
        hub_ble_pair_usb(false);
    } else if (strcmp(line, "ble forget") == 0) {
        hub_ble_pair_usb(true);
    } else if (strncmp(line, "ble power ", 10) == 0) {
        hub_ble_set_power(atoi(line + 10));
    } else if (strcmp(line, "can") == 0) {
        hub_can_report();
    } else if (strncmp(line, "light ", 6) == 0) {
        /* Test only (#152): "light <instance> on|off", the frame a panel sends. */
        char *end = NULL;
        const long inst = strtol(line + 6, &end, 10);
        const bool on = end != NULL && strcmp(end, " on") == 0;
        const bool off = end != NULL && strcmp(end, " off") == 0;
        if (inst < 0 || inst > 250 || (!on && !off)) {
            ESP_LOGW(TAG, "usage: light <instance> on|off");
        } else {
            const bool ok = hub_can_send_dimmer((uint8_t)inst,
                                                on ? RVC_DIMMER_CMD_ON_DELAY : RVC_DIMMER_CMD_OFF,
                                                RVC_LEVEL_MAX);
            ESP_LOGW(TAG, "light %ld %s: %s", inst, on ? "ON" : "OFF",
                     ok ? "sent" : "NOT sent (G6 not heard yet, or CAN down)");
        }
    } else if (line[0] != '\0') {
        ESP_LOGW(TAG, "USB commands: net on | net off | reboot | can | light <n> on|off | ble power <dBm> | ble pair | ble forget");
    }
}

static void usb_task(void *arg)
{
    (void)arg;
    char line[32];
    size_t n = 0;
    for (;;) {
        uint8_t b;
        while (usb_serial_jtag_ll_rxfifo_data_available() &&
               usb_serial_jtag_ll_read_rxfifo(&b, 1) == 1) {
            if (b == '\r' || b == '\n') {
                line[n] = '\0';
                usb_command(line);
                n = 0;
            } else if (n < sizeof(line) - 1u) {
                line[n++] = (char)b;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}

/* ------------------------------------------------------------- the hub -- */

#define NVS_NS     "hub"
#define NVS_FW_CTR "fwctr"

static uint32_t last_counter(void)
{
    nvs_handle_t h;
    uint32_t v = 0;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        nvs_get_u32(h, NVS_FW_CTR, &v);
        nvs_close(h);
    }
    return v;
}

fw_check_t hub_self_check(const fw_manifest_t *m)
{
    const esp_partition_t *spare = esp_ota_get_next_update_partition(NULL);
    const fw_device_t me = {
        .role = FW_ROLE_HUB,
        .ver_major = HUB_FW_MAJOR,
        .ver_minor = HUB_FW_MINOR,
        .slot_size = spare != NULL ? (uint32_t)spare->size : 0u,
        .last_counter = last_counter(),
    };
    return fw_update_check(m, &me);
}

static void restart_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(1000));   /* let the HTTP answer go out */
    esp_restart();
}

esp_err_t hub_self_install(const fw_manifest_t *m, const uint8_t *image)
{
    const esp_partition_t *spare = esp_ota_get_next_update_partition(NULL);
    if (spare == NULL) {
        return ESP_ERR_NOT_FOUND;
    }
    esp_ota_handle_t h;
    esp_err_t err = esp_ota_begin(spare, m->size, &h);
    if (err == ESP_OK) {
        err = esp_ota_write(h, image, m->size);
        if (err != ESP_OK) {
            esp_ota_abort(h);
        } else {
            err = esp_ota_end(h);   /* also checks the image's own format */
        }
    }
    if (err == ESP_OK) {
        /* The image must call itself the hub, at the manifest's version
         * (PROJECT_VER in hub/CMakeLists.txt; #140 review ARCH-7). */
        esp_app_desc_t d;
        char want[sizeof(d.version)];
        snprintf(want, sizeof(want), "hub-%u.%02u", m->ver_major, m->ver_minor);
        if (esp_ota_get_partition_description(spare, &d) != ESP_OK ||
            strncmp(d.version, want, sizeof(d.version)) != 0) {
            ESP_LOGE(TAG, "self-update refused: the image is not %s", want);
            err = ESP_ERR_INVALID_VERSION;
        }
    }
    if (err == ESP_OK) {
        err = esp_ota_set_boot_partition(spare);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "self-update failed: %s", esp_err_to_name(err));
        return err;
    }
    nvs_handle_t nh;
    if (nvs_open(NVS_NS, NVS_READWRITE, &nh) == ESP_OK) {
        nvs_set_u32(nh, NVS_FW_CTR, m->counter);
        nvs_commit(nh);
        nvs_close(nh);
    }
    ESP_LOGW(TAG, "self-update to v%u.%02u written to %s: restarting", m->ver_major, m->ver_minor,
             spare->label);
    xTaskCreate(restart_task, "hub_restart", 2048, NULL, 5, NULL);
    return ESP_OK;
}

/*
 * A new image keeps itself only once it has run 30 s with everything the next
 * update needs: radio, sender and web server up, the update network up if this
 * build opens it at power-up, and a signed frame verified from another node
 * (the key and channel work). Not there by 90 s: it rolls back at once
 * (#140 review ARCH-6; it used to confirm the moment it booted). On the coach
 * the gateway's HELLOs arrive every 3 s; a hub updated on a bench with no
 * other node powered will roll back.
 */
#define CONFIRM_AFTER_MS 30000u
#define CONFIRM_LIMIT_MS 90000u

static bool s_parts_ok;

static void confirm_task(void *arg)
{
    (void)arg;
    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t st = ESP_OTA_IMG_UNDEFINED;
    esp_ota_get_state_partition(running, &st);
    if (st == ESP_OTA_IMG_NEW) {
        ESP_LOGE(TAG, "this unit's bootloader has no rollback: USB-flash it (flash_args writes it)");
    }
    if (st != ESP_OTA_IMG_PENDING_VERIFY) {
        vTaskDelete(NULL);
    }
    vTaskDelay(pdMS_TO_TICKS(CONFIRM_AFTER_MS));
    for (;;) {
        espnow_link_auth_stats_t a;
        espnow_link_get_auth_stats(&a);
        const bool ap = CONFIG_FIREFLY_HUB_BOOT_WINDOW_MIN == 0 || s_ap_on;
        const bool heard = a.rx_signed_ok > 0u;
        if (s_parts_ok && ap && heard && hub_ble_up()) {
            esp_ota_mark_app_valid_cancel_rollback();
            ESP_LOGW(TAG, "new image confirmed (%s)", running->label);
            break;
        }
        if (now_ms() >= CONFIRM_LIMIT_MS) {
            ESP_LOGE(TAG, "new image not healthy after %u s (%s%s%s): rolling back",
                     (unsigned)(CONFIRM_LIMIT_MS / 1000u), s_parts_ok && hub_ble_up() ? "" : "radio/sender/web/Bluetooth down ",
                     ap ? "" : "update network down ", heard ? "" : "no signed frame heard");
            esp_ota_mark_app_invalid_rollback_and_reboot();   /* does not return */
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
    vTaskDelete(NULL);
}

void app_main(void)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    ESP_LOGW(TAG, "firefly-hub v%u.%02u : remote updates (#140), running from %s",
             HUB_FW_MAJOR, HUB_FW_MINOR, running != NULL ? running->label : "?");

    /* espnow_link brings up NVS, WiFi (station, no network joined) and the key. */
    const esp_err_t link = espnow_link_init();
    if (link != ESP_OK) {
        ESP_LOGE(TAG, "radio link failed (%s): nothing can be sent", esp_err_to_name(link));
    }
    bool is_test = true;
    s_key_ok = espnow_auth_parse_key(CONFIG_FIREFLY_ESPNOW_NET_KEY, s_key, &is_test) && !is_test;
    if (!s_key_ok) {
        ESP_LOGE(TAG, "no real network key: every upload will be refused");
    }

    espnow_link_set_net_rx_cb(net_rx, NULL);
    /* espnow_link turns radio power saving off; Wi-Fi and Bluetooth together
     * need it on (coexistence), as on the gateway. */
    esp_wifi_set_ps(WIFI_PS_MIN_MODEM);
    const bool ble = hub_ble_start() == ESP_OK;
    /* The hub runs without CAN too (bench, cable not fitted): it just hears nothing. */
    hub_can_start();
    ap_prepare();
    const bool sender = hub_send_start() == ESP_OK;
    const bool web = hub_web_start() == ESP_OK;
    if (CONFIG_FIREFLY_HUB_BOOT_WINDOW_MIN > 0) {
        window_open((uint32_t)CONFIG_FIREFLY_HUB_BOOT_WINDOW_MIN * 60000u, "power-up");
    }
    xTaskCreate(tick_task, "hub_tick", 3072, NULL, 5, NULL);
    xTaskCreate(usb_task, "hub_usb", 3072, NULL, 3, NULL);
    s_parts_ok = link == ESP_OK && sender && web && ble;
    xTaskCreate(confirm_task, "hub_confirm", 3072, NULL, 3, NULL);

    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(REPORT_MS));
        espnow_link_auth_stats_t st;
        espnow_link_get_auth_stats(&st);
        ESP_LOGI(TAG, "report @ %" PRIu32 " s | heap internal %u B (min %u), PSRAM %u B | update net %s"
                      " (%" PRIu32 " min) | radio tx %" PRIu32 " fail %" PRIu32 " rx %" PRIu32,
                 now_ms() / 1000u, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM), s_ap_on ? "ON" : "off",
                 hub_window_minutes_left(), st.tx_signed, st.tx_failed, st.rx_signed_ok);
        hub_ble_report();
        hub_can_report();
    }
}
