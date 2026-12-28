#include "gw_cargo.h"

#include <inttypes.h>
#include <stdbool.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_log.h"
#include "esp_timer.h"
#include "sdkconfig.h"

#include "gw_can.h"
#include "light_timer.h"
#include "rvc_protocol.h"

static const char *TAG = "gw_cargo";

#if defined(CONFIG_FIREFLY_GW_CARGO_AUTO_OFF_MIN) && CONFIG_FIREFLY_GW_CARGO_AUTO_OFF_MIN > 0

#define CARGO_LIMIT_MS ((uint32_t)CONFIG_FIREFLY_GW_CARGO_AUTO_OFF_MIN * 60u * 1000u)
#define CARGO_INSTANCE ((uint8_t)CONFIG_FIREFLY_GW_CARGO_INSTANCE)

static light_timer_t     s_timer;
static volatile bool     s_known;
static volatile bool     s_on;
static volatile uint32_t s_on_ms;
static volatile uint32_t s_offs_sent;
static volatile uint32_t s_gave_up;

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static void cargo_task(void *arg)
{
    (void)arg;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        const uint32_t now = now_ms();
        bool on = false;
        /* No fresh status (never heard, or the G6 is quiet): hold the count
         * and send nothing. */
        if (!gw_can_get_dimmer(CARGO_INSTANCE, &on)) {
            s_known = false;
            continue;
        }
        s_known = true;
        s_on = on;
        const light_timer_action_t a = light_timer_step(&s_timer, on, now, CARGO_LIMIT_MS);
        s_on_ms = light_timer_on_ms(&s_timer, now);
        if (a == LIGHT_TIMER_SEND_OFF) {
            const bool queued = gw_can_send_dimmer(CARGO_INSTANCE, RVC_DIMMER_CMD_OFF,
                                                   RVC_LEVEL_MAX, RVC_FIELD_NA);
            s_offs_sent++;
            ESP_LOGW(TAG, "cargo lights (instance %u) on for %u min: OFF try %u%s",
                     (unsigned)CARGO_INSTANCE, (unsigned)CONFIG_FIREFLY_GW_CARGO_AUTO_OFF_MIN,
                     (unsigned)s_timer.tries, queued ? "" : " (not queued)");
        } else if (a == LIGHT_TIMER_GAVE_UP) {
            s_gave_up++;
            ESP_LOGE(TAG, "cargo lights (instance %u) still on after %u OFF tries; "
                          "trying again in %u min",
                     (unsigned)CARGO_INSTANCE, LIGHT_TIMER_TRIES,
                     (unsigned)CONFIG_FIREFLY_GW_CARGO_AUTO_OFF_MIN);
        }
    }
}

void gw_cargo_start(void)
{
    if (!gw_can_can_transmit()) {
        ESP_LOGW(TAG, "cargo auto-off disabled: CAN is listen-only");
        return;
    }
    xTaskCreate(cargo_task, "gw_cargo", 3072, NULL, 4, NULL);
    ESP_LOGI(TAG, "cargo auto-off on: instance %u, after %u min",
             (unsigned)CARGO_INSTANCE, (unsigned)CONFIG_FIREFLY_GW_CARGO_AUTO_OFF_MIN);
}

void gw_cargo_report(void)
{
    ESP_LOGI(TAG, "cargo %u: %s, on %" PRIu32 " min of %u | OFFs sent %" PRIu32 ", gave up %" PRIu32,
             (unsigned)CARGO_INSTANCE, !s_known ? "no status" : (s_on ? "ON" : "off"),
             s_on_ms / 60000u, (unsigned)CONFIG_FIREFLY_GW_CARGO_AUTO_OFF_MIN,
             s_offs_sent, s_gave_up);
}

#else

void gw_cargo_start(void)
{
    ESP_LOGI(TAG, "cargo auto-off off (FIREFLY_GW_CARGO_AUTO_OFF_MIN = 0)");
}

void gw_cargo_report(void)
{
}

#endif
