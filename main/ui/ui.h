#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "easytouch_protocol.h"

/* Builds every screen. Takes the LVGL lock
 * itself; call after board_display_init(). */
void ui_init(void);

/*
 * Push a status change into the UI. Called by the state manager (core 0);
 * takes the LVGL lock internally. Safe before ui_init (no-op).
 */
void ui_on_status(uint8_t instance, uint8_t level, bool on);

/*
 * Push a tank-level update into the UI. Called by the tank state manager
 * (core 0); takes the LVGL lock internally. Safe before ui_init (no-op).
 * Separate from ui_on_status() -- tank instances are a different namespace,
 * never routed through the dimmer update path.
 */
void ui_on_tank_status(uint8_t instance, uint8_t percent, bool valid);

/*
 * The readings below come from the gateway: as DGNs on a wired panel
 * (dgn_rx.c), as radio frames on a wireless one (main.c). Plain structs in
 * engineering units, so this header knows neither format. There is no
 * "invalid" call for them: the UI ages each one out when it stops coming.
 *
 * Shore power (a Hughes Power Watchdog): index 0 = L1, 1 = L2; line_count is 1
 * on a 30 A service.
 */
typedef struct {
    uint8_t line_count;
    uint8_t error_code;    /* 0 = OK; see hughes_wd_error_str() */
    float   frequency_hz;
    float   volts[2];
    float   amps[2];
    float   watts[2];
} ui_shore_power_t;

/* Takes the LVGL lock internally, as do all the calls below. */
void ui_on_shore_power(const ui_shore_power_t *sp);

/*
 * One battery pack. The packs are wired in parallel and show as ONE bank, but
 * arrive separately: the UI runs jbd_bms_combine() over whichever are fresh, so
 * a pack dropping off shrinks the bank instead of dragging its averages down.
 * Temperatures are this pack's own min/max across its probes.
 */
typedef struct {
    uint8_t slot;              /* 0-based battery index */
    bool    online;            /* false = producer says this pack is not answering */
    uint8_t soc_percent;
    float   voltage_v;
    float   current_a;         /* signed: positive = charging */
    float   residual_ah;
    float   full_capacity_ah;
    bool    temp_valid;
    float   temp_min_c;
    float   temp_max_c;
} ui_battery_pack_t;

void ui_on_battery_status(const ui_battery_pack_t *pack);

/* The Renogy MPPT solar controller. Temperatures are already in °F. */
typedef struct {
    bool    online;            /* false = producer says the controller is not answering */
    uint8_t charge_state;      /* renogy_charge_state_t: 2 = mppt, 5 = float */
    uint8_t battery_soc;       /* the controller's own estimate; not displayed */
    float   battery_volts;
    float   pv_volts;
    float   pv_amps;
    float   pv_watts;
    bool    temp_valid;
    float   controller_temp_f;
    float   battery_temp_f;
} ui_solar_status_t;

void ui_on_solar_status(const ui_solar_status_t *solar);

/* A DrainMaster valve position. */
typedef struct {
    uint8_t valve;      /* 0 = grey, 1 = black */
    uint8_t position;   /* mirrors espnow_valve_position_t: 0 unknown, 1 closed, 2 open */
} ui_valve_status_t;

void ui_on_valve_status(const ui_valve_status_t *vs);

/* The gateway no longer hears the valve node: shown as offline at once. */
void ui_on_valve_lost(uint8_t valve);

/*
 * The EasyTouch thermostat, every zone in one struct. `valid` false drops the
 * reading at once; `st` may then be NULL.
 */
void ui_on_hvac_status(const easytouch_status_t *st, bool valid);

/* The services hub's update network, as the hub reports it (#140 step 5). Any
 * task; does nothing on a panel without PANEL_HAS_UPDATE_NET. */
void ui_on_update_net_state(bool on, bool busy, uint16_t minutes);

/* The hub's pairing window (#154), as the hub reports it, code decrypted. */
void ui_on_pair_state(uint8_t state, uint8_t secs, uint8_t count, uint8_t max, uint16_t req,
                      uint32_t code);

/* Set before ui_init(): differs between boots, so pairing request ids do too. */
void ui_set_seed(uint32_t seed);
