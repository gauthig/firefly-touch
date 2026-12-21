/*
 * twai_tasks — RV-C bus I/O, core 0.
 *
 *   twai_rx_task  (prio 12): blocks on twai_receive(), stamps bus liveness,
 *                            optional sniffer logging, decodes
 *                            DC_DIMMER_STATUS_3 and posts to the status
 *                            queue for the state manager.
 *   twai_tx_task  (prio 11): drains the TX queue and transmits, so nothing
 *                            else ever blocks on the bus. Checks the
 *                            controller every second and recovers it.
 */
#include "twai_tasks.h"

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
#include "panel_config.h"
#include "rvc_protocol.h"
#include "state_manager.h"

#if PANEL_DGN_RX
#include "dgn_rx.h"
#include "firefly_dgn.h"
#endif

#if CONFIG_FIREFLY_BUS_SURVEY
#include "bus_survey_task.h"
#endif

static const char *TAG = "twai_tasks";

#define TWAI_TASK_CORE     0
#define RX_TASK_PRIO       12
#define TX_TASK_PRIO       11
#define RX_TASK_STACK      4096
#define TX_TASK_STACK      4096

#define TX_QUEUE_LEN       16
#define STATUS_QUEUE_LEN   32
#define TANK_QUEUE_LEN     8

static QueueHandle_t s_tx_queue;
static QueueHandle_t s_status_queue;
static QueueHandle_t s_tank_status_queue;

/* ------------------------------------------------------------------ RX -- */

static void twai_rx_task(void *arg)
{
    (void)arg;
    twai_message_t msg;

    for (;;) {
        if (twai_receive(&msg, portMAX_DELAY) != ESP_OK) {
            continue;
        }

#if CONFIG_FIREFLY_BUS_SURVEY
        bus_survey_on_frame(&msg);   /* diagnostic build only; never logs here */
#endif

        if (!msg.extd) {
            continue;   /* RV-C uses 29-bit IDs exclusively */
        }

        const rvc_id_t id = rvc_id_unpack(msg.identifier);
        if (id.source_addr == RVC_SA_G6) {
            state_manager_note_rx();
        }

#if CONFIG_FIREFLY_SNIFFER_MODE
        ESP_LOGI(TAG,
                 "RX id=0x%08" PRIX32 " dgn=0x%05" PRIX32 " sa=0x%02X dlc=%u "
                 "data=%02X %02X %02X %02X %02X %02X %02X %02X",
                 msg.identifier, id.dgn, id.source_addr, msg.data_length_code,
                 msg.data[0], msg.data[1], msg.data[2], msg.data[3],
                 msg.data[4], msg.data[5], msg.data[6], msg.data[7]);
#endif

        if (id.dgn == RVC_DGN_DC_DIMMER_STATUS_3) {
            rvc_dimmer_status_t st;
            if (rvc_decode_dc_dimmer_status_3(msg.data, msg.data_length_code, &st)) {
                const dimmer_status_msg_t out = {
                    .instance = st.instance,
                    .level = st.operating_level,
                    .on = st.load_on,
                };
                if (xQueueSend(s_status_queue, &out, 0) != pdTRUE) {
                    ESP_LOGW(TAG, "status queue full, dropped instance %u", st.instance);
                }
            }
        } else if (id.dgn == RVC_DGN_TANK_STATUS) {
            rvc_tank_status_t st;
            if (rvc_decode_tank_status(msg.data, msg.data_length_code, &st)) {
                const tank_status_msg_t out = {
                    .instance = st.instance,
                    .percent = st.percent,
                    .valid = st.valid,
                };
                if (xQueueSend(s_tank_status_queue, &out, 0) != pdTRUE) {
                    ESP_LOGW(TAG, "tank queue full, dropped instance %u", st.instance);
                }
            }
        }
#if PANEL_DGN_RX
        else if (fdgn_is_ours(id.dgn)) {
            /* The gateway's custom block (#98): decoded off this task. */
            dgn_rx_enqueue(id.dgn, msg.data, msg.data_length_code);
        }
#endif
        /* Other status DGNs (e.g. the PL1 panel-light DGN once identified)
         * get filtered and decoded here. */
    }
}

/* ------------------------------------------------------------------ TX -- */

/* Runs every second whether or not anything is being sent, so a panel that
 * only listens recovers too. The schedule is can_recovery.c's. */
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

static void twai_tx_task(void *arg)
{
    (void)arg;
    dimmer_cmd_msg_t cmd;

    for (;;) {
        const bool have = xQueueReceive(s_tx_queue, &cmd, pdMS_TO_TICKS(1000)) == pdTRUE;
        check_controller();
        if (!have) {
            continue;
        }

        if (cmd.raw_dgn != 0) {
            twai_message_t raw = {
                .identifier = rvc_id_pack(RVC_PRIORITY_DEFAULT, cmd.raw_dgn, PANEL_SOURCE_ADDR),
                .extd = 1,
                .data_length_code = 8,
            };
            memcpy(raw.data, cmd.raw, sizeof(raw.data));
            const esp_err_t rerr = twai_transmit(&raw, pdMS_TO_TICKS(100));
            if (rerr != ESP_OK) {
                ESP_LOGW(TAG, "TX failed (%s): DGN %05" PRIX32, esp_err_to_name(rerr), cmd.raw_dgn);
            }
            continue;
        }

        const rvc_dimmer_command_t rc = {
            .instance = cmd.instance,
            .group = cmd.group,
            .level = cmd.level,
            .command = cmd.command,
            .duration = cmd.duration,
        };

        twai_message_t msg = {
            .identifier = rvc_id_pack(RVC_PRIORITY_DEFAULT,
                                      RVC_DGN_DC_DIMMER_COMMAND_2,
                                      PANEL_SOURCE_ADDR),
            .extd = 1,
            .data_length_code = 8,
        };
        rvc_encode_dc_dimmer_command_2(&rc, msg.data);

        const esp_err_t err = twai_transmit(&msg, pdMS_TO_TICKS(100));
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "TX failed (%s): inst=%u cmd=%u",
                     esp_err_to_name(err), cmd.instance, cmd.command);
        } else {
            ESP_LOGD(TAG, "TX inst=%u cmd=%u level=%u",
                     cmd.instance, cmd.command, cmd.level);
        }
    }
}

/* ----------------------------------------------------------------- API -- */

bool twai_enqueue_raw(uint32_t dgn, const uint8_t data[8])
{
    if (s_tx_queue == NULL || dgn == 0 || data == NULL) {
        return false;
    }
    dimmer_cmd_msg_t msg = { .raw_dgn = dgn };
    memcpy(msg.raw, data, sizeof(msg.raw));
    if (xQueueSend(s_tx_queue, &msg, 0) != pdTRUE) {
        ESP_LOGW(TAG, "TX queue full, dropped DGN %05" PRIX32, dgn);
        return false;
    }
    return true;
}

bool twai_enqueue_dimmer_cmd(uint8_t instance, rvc_dimmer_cmd_t cmd,
                             uint8_t level, uint8_t duration)
{
    if (s_tx_queue == NULL) {
        return false;
    }
    const dimmer_cmd_msg_t msg = {
        .instance = instance,
        .command = cmd,
        .level = level,
        .duration = duration,
        .group = RVC_FIELD_NA,   /* instance-addressed: no group */
    };
    if (xQueueSend(s_tx_queue, &msg, 0) != pdTRUE) {
        ESP_LOGW(TAG, "TX queue full, dropped cmd %u for instance %u", cmd, instance);
        return false;
    }
    return true;
}

esp_err_t twai_tasks_start(void)
{
    s_tx_queue = xQueueCreate(TX_QUEUE_LEN, sizeof(dimmer_cmd_msg_t));
    s_status_queue = xQueueCreate(STATUS_QUEUE_LEN, sizeof(dimmer_status_msg_t));
    s_tank_status_queue = xQueueCreate(TANK_QUEUE_LEN, sizeof(tank_status_msg_t));
    if (s_tx_queue == NULL || s_status_queue == NULL || s_tank_status_queue == NULL) {
        return ESP_ERR_NO_MEM;
    }

    ESP_ERROR_CHECK(state_manager_start(s_status_queue));
    ESP_ERROR_CHECK(state_manager_start_tanks(s_tank_status_queue));

    BaseType_t ok;
    ok = xTaskCreatePinnedToCore(twai_rx_task, "twai_rx", RX_TASK_STACK, NULL,
                                 RX_TASK_PRIO, NULL, TWAI_TASK_CORE);
    if (ok != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    ok = xTaskCreatePinnedToCore(twai_tx_task, "twai_tx", TX_TASK_STACK, NULL,
                                 TX_TASK_PRIO, NULL, TWAI_TASK_CORE);
    if (ok != pdPASS) {
        return ESP_ERR_NO_MEM;
    }

    ESP_LOGI(TAG, "RX/TX tasks running on core %d, source addr 0x%02X",
             TWAI_TASK_CORE, PANEL_SOURCE_ADDR);

#if CONFIG_FIREFLY_BUS_SURVEY
    if (bus_survey_start() != ESP_OK) {
        ESP_LOGE(TAG, "bus survey failed to start; the panel keeps running without it");
    }
#endif
    return ESP_OK;
}
