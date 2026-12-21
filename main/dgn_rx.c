/*
 * dgn_rx -- see dgn_rx.h.
 *
 * A task rather than calling the UI from twai_rx_task: the ui_on_*()
 * functions take the LVGL lock, which can be held for a whole render, and
 * the CAN receive task must never wait on that.
 */
#include "dgn_rx.h"

#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include "esp_log.h"

#include "dgn_convert.h"
#include "panel_config.h"
#include "ui.h"

static const char *TAG = "dgn_rx";

#define DGN_RX_QUEUE_LEN 24
#define DGN_RX_PRIO      8
#define DGN_RX_CORE      0
#define DGN_RX_STACK     3072

typedef struct {
    uint32_t dgn;
    uint8_t  dlc;
    uint8_t  data[8];
} dgn_item_t;

static QueueHandle_t s_queue;
static uint32_t      s_dropped;
static dgn_conv_t    s_conv;   /* touched only by dgn_rx_task */

void dgn_rx_enqueue(uint32_t dgn, const uint8_t *data, uint8_t dlc)
{
    if (s_queue == NULL) {
        return;
    }
    dgn_item_t it = { .dgn = dgn, .dlc = dlc > 8 ? 8 : dlc };
    memcpy(it.data, data, it.dlc);
    if (xQueueSend(s_queue, &it, 0) != pdTRUE) {
        s_dropped++;
    }
}

static void dgn_rx_task(void *arg)
{
    (void)arg;
    dgn_item_t it;
    static dgn_conv_out_t out;   /* carries a whole easytouch_status_t: off the stack */
    uint32_t reported = 0;
    for (;;) {
        if (xQueueReceive(s_queue, &it, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        switch (dgn_conv_feed(&s_conv, it.dgn, it.data, it.dlc, &out)) {
        case DGN_CONV_BATTERY: ui_on_battery_status(&out.battery); break;
        case DGN_CONV_SHORE:   ui_on_shore_power(&out.shore);      break;
        case DGN_CONV_SOLAR:   ui_on_solar_status(&out.solar);     break;
#if PANEL_HAS_THERMOSTAT
        case DGN_CONV_HVAC:    ui_on_hvac_status(&out.hvac, out.hvac_valid); break;
#endif
#if PANEL_HAS_VALVE_CONTROL
        case DGN_CONV_VALVE:   ui_on_valve_status(&out.valve);     break;
        case DGN_CONV_VALVE_LOST: ui_on_valve_lost(out.valve.valve); break;
#endif
        default: break;
        }
        if (s_dropped != reported) {
            reported = s_dropped;
            ESP_LOGW(TAG, "queue full -- %lu gateway frame(s) dropped so far",
                     (unsigned long)reported);
        }
    }
}

esp_err_t dgn_rx_start(void)
{
    dgn_conv_init(&s_conv);
    s_queue = xQueueCreate(DGN_RX_QUEUE_LEN, sizeof(dgn_item_t));
    if (s_queue == NULL) {
        return ESP_ERR_NO_MEM;
    }
    if (xTaskCreatePinnedToCore(dgn_rx_task, "dgn_rx", DGN_RX_STACK, NULL, DGN_RX_PRIO, NULL,
                                DGN_RX_CORE) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "reading battery / shore / solar%s from the gateway's DGNs on CAN",
             PANEL_HAS_THERMOSTAT ? " / thermostat" : "");
    return ESP_OK;
}
