/*
 * coach_lights -- every light in the coach, for the 4.3" panels' "N on" count
 * and all-lights master (#122). Pure C, host-tested in
 * main/host_test/test_coach_lights.c.
 *
 * A panel shows only some of the lights, but the count and the master are for
 * all of them. State comes only from status frames, as everywhere else. The
 * groups match PANEL_PLAN_LIGHTS in panels/main_cabinet.h (the test checks).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define COACH_LIGHTS_MAX_INSTANCES 32u

/* A status frame. Instances that are not coach lights are ignored. */
void coach_lights_note(uint8_t instance, bool on);

/* False until some light has reported: "none on" would then be a guess. */
bool coach_lights_heard(void);

/* Lights on now; a light with two instances counts once, if either is on. */
uint8_t coach_lights_on(void);

bool coach_lights_is_on(uint8_t instance);

/* Every instance, inside first. Returns how many were written. */
uint8_t coach_lights_list(uint8_t out[COACH_LIGHTS_MAX_INSTANCES]);
