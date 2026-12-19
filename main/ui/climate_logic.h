/*
 * climate_logic -- what a thermostat tap does, as pure C (host-tested in
 * main/host_test/test_climate_logic.c). No LVGL, no ESP headers.
 *
 * The thermostat gives no acknowledgement, so a change is shown as pending
 * until a status carries it. It is re-sent every CLIMATE_RESEND_MS meanwhile
 * (#115) and forgotten after CLIMATE_PENDING_MS, when the display goes back to
 * what the thermostat reports. Every command is an absolute "set X to Y", so
 * repeating one is harmless.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "easytouch_protocol.h"

#define CLIMATE_ZONES       3u
#define CLIMATE_SP_MIN_F    45
#define CLIMATE_SP_MAX_F    95
#define CLIMATE_DEBOUNCE_MS 650u     /* one command per burst of -/+ taps */
#define CLIMATE_RESEND_MS   5000u    /* longer than the gateway's BLE session */
#define CLIMATE_PENDING_MS  25000u

typedef void (*climate_send_fn)(const easytouch_change_t *c);

typedef struct {
    easytouch_zone_t last;
    bool     valid;                  /* `last` is live and the zone exists */

    bool     mode_pending;
    uint8_t  mode;
    uint32_t mode_ms, mode_sent_ms;

    bool     sp_pending, sp_sent;
    uint8_t  sp;
    uint32_t sp_ms, sp_sent_ms;
} climate_zone_t;

typedef struct {
    climate_zone_t  zone[CLIMATE_ZONES];
    climate_send_fn send;
} climate_t;

/* A fresh reading; valid false = the thermostat is not being heard. */
void climate_status(climate_t *c, const easytouch_status_t *st, bool valid, uint32_t now);

/* Taps. Ignored for a zone with no live reading. */
void climate_pick_mode(climate_t *c, uint8_t zone, uint8_t mode, uint32_t now);
void climate_pick_mode_all(climate_t *c, uint8_t mode, uint32_t now);
void climate_bump(climate_t *c, uint8_t zone, int delta, uint32_t now);

/* Sends a settled set point and repeats unconfirmed changes. Call ~4x/s. */
void climate_tick(climate_t *c, uint32_t now);

/* The mode to show: the pending one if there is one. */
uint8_t climate_mode(const climate_zone_t *z);
/* The set point to show, false if the shown mode has none. */
bool climate_setpoint(const climate_zone_t *z, uint8_t *f);
bool climate_pending(const climate_zone_t *z);
bool climate_all_in(const climate_t *c, uint8_t mode);
bool climate_any_valid(const climate_t *c);
