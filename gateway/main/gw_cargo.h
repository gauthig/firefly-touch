/*
 * gw_cargo -- turns the cargo-bay lights off after they have been on too long
 * (#109). The rules are components/light_timer; this file feeds them the
 * light's status from gw_can and sends the OFF.
 */
#pragma once

/* Needs gw_can running. Does nothing if CONFIG_FIREFLY_GW_CARGO_AUTO_OFF_MIN
 * is 0 or CAN publishing (transmitting) is off. */
void gw_cargo_start(void);

/* One line for the 30 s report. */
void gw_cargo_report(void);
