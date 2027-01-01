/*
 * espnow_link — the radio between the gateway and the nodes without CAN
 * wiring: the wireless panels and the dump-valve node.
 *
 * Every frame is a broadcast signed with ONE network key
 * (components/espnow_auth). Any sender whose tag verifies is accepted, so a
 * new node needs only the key: no pairing, no peer list. Frames are signed,
 * not encrypted; ESP-NOW cannot encrypt a broadcast.
 *
 * ⚠️ CONFIG_FIREFLY_ESPNOW_NET_KEY never goes in git: the committed default is
 * a public TEST key. See docs/FLASHING.md -> Local machine setup.
 *
 * The receive callback (WiFi driver task) only posts to a queue;
 * espnow_rx_task checks the frame and calls the registered callback.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#include "rvc_protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Mirrors dimmer_cmd_msg_t (main/app_msgs.h) — kept separate so this
 * component has no dependency on main/. */
typedef struct {
    uint8_t          instance;
    rvc_dimmer_cmd_t command;
    uint8_t          level;      /* 0..200, or RVC_FIELD_NA */
    uint8_t          duration;   /* seconds, or RVC_FIELD_NA */
} espnow_cmd_msg_t;

/* Mirrors dimmer_status_msg_t. */
typedef struct {
    uint8_t instance;
    uint8_t level;
    bool    on;
} espnow_status_msg_t;

/*
 * Thermostat command, wireless panel -> gateway. `op` selects what `arg`
 * means. Deliberately NOT the system-wide `power` key -- per-zone off is
 * op=SET_MODE, arg=0.
 */
typedef enum {
    ESPNOW_HVAC_OP_SET_MODE    = 0,   /* arg = easytouch_mode_t */
    ESPNOW_HVAC_OP_SET_COOL_SP = 1,   /* arg = degrees F */
    ESPNOW_HVAC_OP_SET_HEAT_SP = 2,   /* arg = degrees F */
} espnow_hvac_op_t;

typedef struct {
    uint8_t zone;    /* 0..3 */
    uint8_t op;      /* espnow_hvac_op_t */
    uint8_t arg;
    uint8_t reserved;
} espnow_hvac_cmd_msg_t;

/* ------------------------------------------------------- telemetry ------ *
 *
 * Read-only measurements from the gateway, for any panel that wants them.
 * Scaled integers rather than floats, to keep the frames small.
 */

typedef enum {
    ESPNOW_TELEM_SHORE_POWER = 1,   /* Hughes Power Watchdog */
    ESPNOW_TELEM_TANK        = 2,   /* RV-C TANK_STATUS */
    ESPNOW_TELEM_BATTERY     = 3,   /* one JBD/Xiaoxiang pack */
    ESPNOW_TELEM_SOLAR       = 4,   /* Renogy MPPT controller */
    ESPNOW_TELEM_HVAC        = 5,   /* one EasyTouch zone */
} espnow_telem_kind_t;

typedef struct {
    uint8_t  line_count;        /* 1 = 30 A service, 2 = 50 A */
    uint8_t  error_code;        /* 0 = OK, 1..9 = E1..E9, 11/12 = F1/F2 */
    uint16_t frequency_chz;     /* Hz * 100 */
    uint16_t volts_dv[2];       /* V * 10, index 0 = L1 */
    uint16_t amps_da[2];        /* A * 10 */
    uint16_t watts[2];          /* W */
} espnow_shore_power_t;

typedef struct {
    uint8_t instance;           /* RV-C TANK_STATUS instance */
    uint8_t percent;
    uint8_t valid;              /* 0 = no reading; show "--", not 0 % */
} espnow_tank_msg_t;

/*
 * ONE battery pack, not the combined bank: the panel runs jbd_bms_combine()
 * itself, so the rules exist once and the per-pack list has real numbers.
 * Temperatures are this pack's own min/max, which is all a panel shows.
 */
typedef struct {
    uint8_t slot;               /* 0-based battery index on the producer */
    uint8_t flags;              /* bit0 = online, bit1 = temperatures valid */
    uint8_t soc_percent;
    uint8_t reserved;
    uint16_t volts_cv;          /* V * 100 */
    int16_t  current_da;        /* A * 10, signed: positive = charging */
    uint16_t residual_dah;      /* Ah * 10 */
    uint16_t full_dah;          /* Ah * 10 */
    int16_t  temp_min_dc;       /* degrees C * 10 */
    int16_t  temp_max_dc;
} espnow_battery_msg_t;

#define ESPNOW_BATTERY_FLAG_ONLINE     0x01u
#define ESPNOW_BATTERY_FLAG_TEMP_VALID 0x02u

/*
 * The Renogy MPPT charge controller. 16 bytes, the size of the largest
 * telemetry member; the _Static_assert in espnow_link.c holds it there.
 *
 * TEMPERATURES ARE IN °F, converted by the sender. The controller reports
 * whole °C, so the tenths matter: 33 °C is 91.4 °F.
 *
 * charge_state distinguishes "0 W because it is dark" from "0 W because the
 * battery is already full".
 */
typedef struct {
    uint8_t  flags;             /* bit0 = online */
    uint8_t  charge_state;      /* renogy_charge_state_t: 2 = mppt, 5 = float */
    uint8_t  battery_soc;       /* % */
    uint8_t  reserved;          /* explicit, so the u16s below stay aligned */
    uint16_t battery_volts_cv;  /* V * 100 */
    uint16_t pv_volts_cv;       /* V * 100 */
    uint16_t pv_current_ca;     /* A * 100 */
    uint16_t pv_watts;          /* W */
    int16_t  controller_temp_df; /* degrees F * 10, signed */
    int16_t  battery_temp_df;    /* degrees F * 10, signed */
} espnow_solar_msg_t;

#define ESPNOW_SOLAR_FLAG_ONLINE 0x01u

/*
 * ONE EasyTouch thermostat zone, decoded. The fan is the one for the
 * *selected* mode (the receiver puts it back in the right slot).
 */
typedef struct {
    uint8_t zone;          /* 0..3 */
    uint8_t flags;         /* bit0 = present */
    uint8_t mode;          /* raw EasyTouch mode enum (idx 10) */
    uint8_t current_mode;  /* raw (idx 15): 0 idle / 2 cooling / 4 heating */
    uint8_t fan;           /* fan enum for the selected mode */
    int8_t  inside_f;      /* faceplate inside temperature (idx 12) */
    uint8_t cool_sp;
    uint8_t heat_sp;
    uint8_t auto_heat_sp;
    uint8_t auto_cool_sp;
    uint8_t reserved[6];
} espnow_hvac_msg_t;

#define ESPNOW_HVAC_FLAG_PRESENT 0x01u

typedef struct {
    uint8_t kind;               /* espnow_telem_kind_t */
    union {
        espnow_shore_power_t shore;
        espnow_tank_msg_t    tank;
        espnow_battery_msg_t battery;
        espnow_solar_msg_t   solar;
        espnow_hvac_msg_t    hvac;
    };
} espnow_telem_msg_t;

/*
 * ------------------------------------------------------- valve control ---
 *
 * The gateway commands the DrainMaster valve node (valves/) and gets its
 * position back (#124).
 *
 * Frames get lost, so the gateway repeats a command until a status carrying
 * its id comes back; the node acts on an id once (components/valve_relay).
 *
 * Doc's own UX language groups "unknown" and "fault" into one visual state
 * ("three visual states, not two"), so the wire only needs three position
 * values, not four -- see docs/DRAINMASTER-VALVES.md #8.
 */
typedef enum {
    ESPNOW_VALVE_ACTION_CLOSE = 0,
    ESPNOW_VALVE_ACTION_OPEN  = 1,
} espnow_valve_action_t;

typedef struct {
    uint8_t valve;   /* 0 = grey, 1 = black */
    uint8_t action;  /* espnow_valve_action_t */
    uint16_t id;     /* the same on every repeat of one command */
} espnow_valve_cmd_msg_t;

typedef enum {
    ESPNOW_VALVE_POS_UNKNOWN = 0,   /* also covers "fault" -- see above */
    ESPNOW_VALVE_POS_CLOSED  = 1,
    ESPNOW_VALVE_POS_OPEN    = 2,   /* timed, never sensor-confirmed */
} espnow_valve_position_t;

typedef struct {
    uint8_t valve;
    uint8_t position;  /* espnow_valve_position_t */
    uint16_t cmd_id;   /* last command received for this valve, 0 = none */
} espnow_valve_status_msg_t;

/* Gateway asks the valve node to restart, and the node's answer (#137). */
typedef struct {
    uint8_t code;          /* valve_restart_code_t (components/valve_relay) */
    uint8_t reserved[3];
} espnow_valve_restart_msg_t;

typedef void (*espnow_valve_restart_rx_cb_t)(const espnow_valve_restart_msg_t *msg, void *ctx);
typedef void (*espnow_cmd_rx_cb_t)(const espnow_cmd_msg_t *msg, void *ctx);
typedef void (*espnow_status_rx_cb_t)(const espnow_status_msg_t *msg, void *ctx);
typedef void (*espnow_telem_rx_cb_t)(const espnow_telem_msg_t *msg, void *ctx);
typedef void (*espnow_valve_cmd_rx_cb_t)(const espnow_valve_cmd_msg_t *msg, void *ctx);
typedef void (*espnow_valve_status_rx_cb_t)(const espnow_valve_status_msg_t *msg, void *ctx);
typedef void (*espnow_hvac_cmd_rx_cb_t)(const espnow_hvac_cmd_msg_t *msg, void *ctx);

/*
 * Brings up WiFi (no access point), ESP-NOW, the network key and
 * espnow_rx_task. Call once, after NVS and the board. An error means the link
 * is off: without a key this node neither sends nor listens.
 */
esp_err_t espnow_link_init(void);

/* Wireless panel -> gateway: a dimmer command for the CAN bus. */
bool espnow_link_send_cmd(const espnow_cmd_msg_t *msg);

/* Gateway -> wireless panels: a real DC_DIMMER_STATUS_3 change. */
bool espnow_link_send_status(const espnow_status_msg_t *msg);

/* Wireless panel -> gateway: a thermostat change. */
bool espnow_link_send_hvac_cmd(const espnow_hvac_cmd_msg_t *msg);

/* Broadcast one telemetry measurement to every node on the channel. */
bool espnow_link_send_telemetry(const espnow_telem_msg_t *msg);

/* Gateway <-> valve node (#124, #137). */
bool espnow_link_send_valve_cmd(const espnow_valve_cmd_msg_t *msg);
bool espnow_link_send_valve_status(const espnow_valve_status_msg_t *msg);
bool espnow_link_send_valve_restart(const espnow_valve_restart_msg_t *msg);
bool espnow_link_send_valve_restart_answer(const espnow_valve_restart_msg_t *msg);

/*
 * Receive hooks, one per frame type. Called from espnow_rx_task with a
 * checked, signed frame; NULL turns that type off. Set them after
 * espnow_link_init().
 */
void espnow_link_set_cmd_rx_cb(espnow_cmd_rx_cb_t cb, void *ctx);
void espnow_link_set_status_rx_cb(espnow_status_rx_cb_t cb, void *ctx);
void espnow_link_set_telem_rx_cb(espnow_telem_rx_cb_t cb, void *ctx);
void espnow_link_set_hvac_cmd_rx_cb(espnow_hvac_cmd_rx_cb_t cb, void *ctx);
void espnow_link_set_valve_cmd_rx_cb(espnow_valve_cmd_rx_cb_t cb, void *ctx);
void espnow_link_set_valve_status_rx_cb(espnow_valve_status_rx_cb_t cb, void *ctx);
void espnow_link_set_valve_restart_rx_cb(espnow_valve_restart_rx_cb_t cb, void *ctx);
void espnow_link_set_valve_restart_answer_rx_cb(espnow_valve_restart_rx_cb_t cb, void *ctx);

typedef struct {
    bool     up;                /* key loaded, radio running */
    bool     test_key;          /* running on the public test key */
    uint32_t tx_signed;
    uint32_t tx_failed;
    uint32_t rx_signed_ok;
    uint32_t rx_hello;
    uint32_t rx_bad_tag;        /* wrong key, damaged, or forged */
    uint32_t rx_replay;         /* counter not newer than last accepted */
    uint32_t rx_unsynced;       /* actuating frame from an unsynced sender */
    uint32_t rx_fw_dropped;     /* update frames dropped because their queue was full */
    uint32_t counter;           /* this node's next send counter */
    int32_t  tx_last_err;       /* esp_err_t of the latest failed send, 0 if none */
    uint32_t radio_restarts;    /* ESP-NOW restarts after a run of failed sends (#145) */
} espnow_link_auth_stats_t;

void espnow_link_get_auth_stats(espnow_link_auth_stats_t *out);

/*
 * Send-failure recovery (#145). When every send has failed for 30 s, the link
 * restarts ESP-NOW itself. If sends are still failing 60 s after the first
 * failure, the callback set here is called once (from the link's receive
 * task) with the length of the run in ms. With no callback the link does
 * nothing more: a node that must not restart on its own (the valve node, mid
 * drive) simply leaves it unset. The gateway restarts.
 */
typedef void (*espnow_link_stuck_cb_t)(uint32_t failing_ms);
void espnow_link_set_stuck_cb(espnow_link_stuck_cb_t cb);
/* How long sends have been failing without a success, 0 when they work. */
uint32_t espnow_link_tx_failing_ms(void);

/*
 * Firmware-update frames through the services hub (#140). Variable length,
 * formats in components/fw_update. Received only on a node built with
 * CONFIG_FIREFLY_ESPNOW_FW_FRAMES; every other node drops them unread.
 * send_fw takes these four types only and fails on a node without the option.
 * The callback runs in espnow_rx_task with the payload as received.
 */
#define ESPNOW_FW_FRAME_OFFER  10u
#define ESPNOW_FW_FRAME_REPLY  11u
#define ESPNOW_FW_FRAME_CHUNK  12u
#define ESPNOW_FW_FRAME_REPORT 13u
/* The hub's update network (#140 step 5): a panel asks, the hub says. */
#define ESPNOW_FW_FRAME_NET_CMD   14u
#define ESPNOW_FW_FRAME_NET_STATE 15u
/* Pairing a phone with the hub (#154): main_cabinet asks, the hub says (the
 * 6-digit code travels encrypted, components/fw_update). */
#define ESPNOW_FW_FRAME_PAIR_CMD   16u
#define ESPNOW_FW_FRAME_PAIR_STATE 17u

typedef void (*espnow_fw_rx_cb_t)(uint8_t type, const uint8_t *payload, size_t len, void *ctx);
bool espnow_link_send_fw(uint8_t type, const void *payload, size_t len);
void espnow_link_set_fw_rx_cb(espnow_fw_rx_cb_t cb, void *ctx);
/* NET_CMD / NET_STATE / PAIR_CMD / PAIR_STATE go here instead of to the update callback, so the hub's
 * sender and a device's receiver keep theirs. Sent with espnow_link_send_fw(). */
void espnow_link_set_net_rx_cb(espnow_fw_rx_cb_t cb, void *ctx);

#ifdef __cplusplus
}
#endif
