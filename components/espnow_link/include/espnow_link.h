/*
 * espnow_link — peer-to-peer ESP-NOW link between a CAN-connected "bridge"
 * panel and a remote panel with no CAN wiring at all.
 *
 * v1 is a single fixed peer (MAC + PMK/LMK from Kconfig, see
 * Kconfig.projbuild) on both ends — no runtime pairing, no mesh, no more
 * than one remote per bridge. A bridge panel calls espnow_link_init(true)
 * and uses espnow_link_send_status()/espnow_link_set_cmd_rx_cb(); a remote
 * panel calls espnow_link_init(false) and uses
 * espnow_link_send_cmd()/espnow_link_set_status_rx_cb().
 *
 * Mirrors the twai_tasks.c producer/consumer split: the ESP-NOW recv
 * callback (WiFi driver task context) only posts to a queue, never touches
 * application state directly — espnow_rx_task drains it and invokes the
 * registered callback.
 */
#pragma once

#include <stdbool.h>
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
 * Thermostat command, panel -> hvac_panel (the EasyTouch BLE bridge). Rides
 * the same 16-byte control frame as the dimmer command (own union member,
 * own frame type), so it does NOT change the wire size -- see the
 * _Static_assert on espnow_frame_t in espnow_link.c.
 *
 * `op` selects what `arg` means; hvac_panel translates this into an
 * easytouch_change_t and hands it to its local client. Deliberately NOT the
 * system-wide `power` key -- per-zone off is op=SET_MODE, arg=0.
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
 * Read-only measurements BROADCAST to every node on the channel, so any
 * panel can display them without being anybody's configured peer. This is a
 * separate traffic class from the command/status link above, in two ways
 * that matter:
 *
 *  - It is UNENCRYPTED, and unavoidably so: ESP-NOW cannot encrypt
 *    broadcast frames at all. That is acceptable here only because these
 *    frames are read-only telemetry. Command/status frames actuate real
 *    loads and stay encrypted unicast -- do not "simplify" by moving them
 *    onto the broadcast channel.
 *  - It is a SEPARATE FRAME STRUCT, deliberately. Adding telemetry to
 *    espnow_frame_t's union would change that struct's size, and the RX
 *    path validates length -- so a node flashed with the new firmware would
 *    silently drop command frames from a node still running the old one.
 *    Keeping the control frame byte-identical means panels can be updated
 *    one at a time.
 *
 * Values are scaled integers rather than floats: smaller frames, and no
 * dependence on float layout matching across two different chip families
 * (the basement proxy is a classic ESP32, the panels are ESP32-S3).
 */

typedef enum {
    ESPNOW_TELEM_SHORE_POWER = 1,   /* Hughes Power Watchdog, from the proxy */
    ESPNOW_TELEM_TANK        = 2,   /* RV-C TANK_STATUS, relayed by the bridge */
    ESPNOW_TELEM_BATTERY     = 3,   /* one JBD/Xiaoxiang pack, from the proxy */
    ESPNOW_TELEM_SOLAR       = 4,   /* Renogy MPPT controller, from the proxy */
    ESPNOW_TELEM_HVAC        = 5,   /* one EasyTouch zone, from hvac_panel */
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
 * ONE battery pack, not the combined bank. The proxy holds all three BLE
 * links, but it deliberately broadcasts them separately and lets the panel
 * run jbd_bms_combine(): that keeps the aggregation in one pure-C,
 * host-tested place instead of forking it per producer, and it keeps the
 * panel's per-pack detail popup fed with real per-pack numbers.
 *
 * Temperatures are reduced to this pack's own min/max rather than every NTC
 * probe -- that is all either the popup or the bank's high/low strip shows,
 * and it is what keeps this struct inside its 16-byte budget (see the
 * _Static_assert in espnow_link.c: growing the telemetry union would make
 * an updated panel silently drop tank broadcasts from a mid_coach still
 * running the older build).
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
 * The Renogy MPPT charge controller, read over BLE by the proxy.
 *
 * ⚠️ EXACTLY 16 BYTES, which is the whole design constraint. The battery
 * message is the widest existing member, so this one has to fit the same
 * envelope -- see the _Static_assert on espnow_telem_frame_t in
 * espnow_link.c. Widening the union would make every telemetry broadcast
 * from a producer still running older firmware fail this receiver's length
 * check, silently killing tank and battery display until every node was
 * reflashed. If a new field will not fit, something else has to go.
 *
 * TEMPERATURES ARE IN °F, already converted on the producer. The controller
 * reports whole °C; the tenths here are load-bearing rather than decorative,
 * since x9/5 turns 33 °C into 91.4 °F and rounding to whole degrees would
 * throw that away. Converting once at the source also means a panel never
 * has to know which unit arrived.
 *
 * charge_state distinguishes "0 W because it is dark" from "0 W because the
 * battery is already full", which a bare wattage cannot express.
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
 * ONE EasyTouch thermostat zone, broadcast by hvac_panel every poll so a
 * panel with no BLE link to the thermostat can display it. Same 16-byte
 * envelope as every other telemetry member -- fields are the decoded values
 * a ui_thermostat card renders, not the raw 16-int array. The fan is the
 * one for the *selected* mode (the receiver puts it back in the right slot).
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
 * A THIRD traffic class, separate from both the dimmer cmd/status frame and
 * telemetry: the gateway commands the DrainMaster valve node (valves/) and
 * gets its position back (#124). Signed frames only, both ways: this one
 * moves a real motor, so there is no unsigned form of it any more.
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

typedef enum {
    /* CAN panel: relays remote commands onto the bus, sends status back,
     * and may also broadcast tank telemetry. */
    ESPNOW_ROLE_BRIDGE = 0,
    /* Display panel with no CAN: sends commands, receives status, and
     * receives telemetry broadcasts. */
    ESPNOW_ROLE_REMOTE,
    /* Headless producer (the basement BLE proxy): broadcasts telemetry
     * only. Has no unicast peer at all, so CONFIG_FIREFLY_ESPNOW_PEER_MAC
     * is not consulted and may stay at its placeholder. */
    ESPNOW_ROLE_TELEMETRY,
    /* Headless DrainMaster valve controller (valves/): receives valve
     * commands, sends valve status, signed frames only. */
    ESPNOW_ROLE_VALVE_NODE,
} espnow_role_t;

/*
 * Brings up WiFi in STA-no-connect mode + ESP-NOW, adds every peer this node
 * needs, and starts espnow_rx_task.
 *
 * Peers are driven by Kconfig MACs, NOT by `role` (which now only chooses
 * the log line and whether a missing FIREFLY_ESPNOW_PEER_MAC is an error):
 *   - FIREFLY_ESPNOW_PEER_MAC       the dimmer/lights bridge   (send_cmd target)
 *   - FIREFLY_ESPNOW_HVAC_PEER_MAC  the thermostat bridge      (send_hvac_cmd target)
 *   - FIREFLY_ESPNOW_RX_PEER_MAC_1/_2  extra nodes to accept encrypted
 *                                  unicast FROM (a bridge that serves several panels)
 * Any left at the AA:BB:CC:DD:EE:FF placeholder are skipped. All real ones
 * are added as encrypted peers with the shared PMK/LMK.
 *
 * Must be called after nvs/board init; safe to call once per boot.
 */
esp_err_t espnow_link_init(espnow_role_t role);

/* -> FIREFLY_ESPNOW_PEER_MAC: send a dimmer command to be relayed onto CAN. */
bool espnow_link_send_cmd(const espnow_cmd_msg_t *msg);

/* Bridge -> remote panel: relay a real DC_DIMMER_STATUS_3 change. */
bool espnow_link_send_status(const espnow_status_msg_t *msg);

/* -> FIREFLY_ESPNOW_HVAC_PEER_MAC: send a thermostat change to hvac_panel. */
bool espnow_link_send_hvac_cmd(const espnow_hvac_cmd_msg_t *msg);

/* Broadcast one telemetry measurement to every node on the channel. */
bool espnow_link_send_telemetry(const espnow_telem_msg_t *msg);

/* True if any control/status frame was received within the last 5 s. */
bool espnow_link_healthy(void);

/* Bridge role: called from espnow_rx_task when a dimmer command arrives. */
void espnow_link_set_cmd_rx_cb(espnow_cmd_rx_cb_t cb, void *ctx);

/* Remote role: called from espnow_rx_task when a status update arrives. */
void espnow_link_set_status_rx_cb(espnow_status_rx_cb_t cb, void *ctx);

/* Any receiving role: called when a telemetry broadcast arrives. */
void espnow_link_set_telem_rx_cb(espnow_telem_rx_cb_t cb, void *ctx);

/* hvac_panel: called from espnow_rx_task when a thermostat command arrives. */
void espnow_link_set_hvac_cmd_rx_cb(espnow_hvac_cmd_rx_cb_t cb, void *ctx);

/* ------------------------------------------------------- valve control --- */

/* Gateway -> valve node. False in a build without signed frames. */
bool espnow_link_send_valve_cmd(const espnow_valve_cmd_msg_t *msg);

/* Valve node -> everyone; the gateway also repeats it for wireless panels. */
bool espnow_link_send_valve_status(const espnow_valve_status_msg_t *msg);

/* Restart request to the valve node, and its answer. */
bool espnow_link_send_valve_restart(const espnow_valve_restart_msg_t *msg);
bool espnow_link_send_valve_restart_answer(const espnow_valve_restart_msg_t *msg);

/* Called from espnow_rx_task: requests on the node, answers on the gateway. */
void espnow_link_set_valve_restart_rx_cb(espnow_valve_restart_rx_cb_t cb, void *ctx);
void espnow_link_set_valve_restart_answer_rx_cb(espnow_valve_restart_rx_cb_t cb, void *ctx);

/* Both are called from espnow_rx_task. */
void espnow_link_set_valve_cmd_rx_cb(espnow_valve_cmd_rx_cb_t cb, void *ctx);
void espnow_link_set_valve_status_rx_cb(espnow_valve_status_rx_cb_t cb, void *ctx);

/*
 * ------------------------------------------------------ signed frames ---
 *
 * Epic #98: every frame signed with ONE network key (components/espnow_auth),
 * broadcast, accepted from any sender whose tag verifies. Opt-in per project
 * via CONFIG_FIREFLY_ESPNOW_SIGNED; a project without that symbol (proxy/)
 * builds and behaves exactly as before.
 *
 * While the fleet changes over, two switches keep old and new nodes talking:
 *   CONFIG_FIREFLY_ESPNOW_SEND_LEGACY    every send_* also sends the old frame
 *   CONFIG_FIREFLY_ESPNOW_ACCEPT_LEGACY  old, unsigned frames are still acted on
 * Both go away once every node is signed (step E).
 *
 * ⚠️ CONFIG_FIREFLY_ESPNOW_NET_KEY never goes in git: the committed default is
 * a public TEST key. See docs/FLASHING.md -> Local machine setup.
 */
typedef struct {
    bool     signed_enabled;
    bool     test_key;          /* running on the public test key */
    uint32_t tx_signed;
    uint32_t tx_failed;
    uint32_t rx_signed_ok;
    uint32_t rx_hello;
    uint32_t rx_bad_tag;        /* wrong key, damaged, or forged */
    uint32_t rx_replay;         /* counter not newer than last accepted */
    uint32_t rx_unsynced;       /* actuating frame from an unsynced sender */
    uint32_t rx_legacy_ok;
    uint32_t rx_legacy_dropped; /* legacy frame with ACCEPT_LEGACY off */
    uint32_t counter;           /* this node's next send counter */
} espnow_link_auth_stats_t;

void espnow_link_get_auth_stats(espnow_link_auth_stats_t *out);

#ifdef __cplusplus
}
#endif
