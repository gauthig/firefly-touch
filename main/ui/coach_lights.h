/*
 * coach_lights -- the coach's lights, for the "N on" count and the all-lights
 * buttons on every panel (#122, #132). Pure C, host-tested in
 * main/host_test/test_coach_lights.c.
 *
 * "All lights" means INSIDE lights: awnings, porch, under-slide, cargo, hitch
 * / patio and motion lights are never counted and never switched by it. State
 * comes only from status frames, as everywhere else. The list matches
 * PANEL_PLAN_LIGHTS in panels/main_cabinet.h (the test checks).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define COACH_LIGHTS_MAX_INSTANCES 32u

/* A status frame. Instances that are not coach lights are ignored. */
void coach_lights_note(uint8_t instance, bool on);

/* False until some light has reported: "none on" would then be a guess. */
bool coach_lights_heard(void);

/* Inside lights on now; a light with two instances counts once, if either is on. */
uint8_t coach_lights_on(void);

bool coach_lights_is_on(uint8_t instance);

/* Every inside instance. Returns how many were written. */
uint8_t coach_lights_list(uint8_t out[COACH_LIGHTS_MAX_INSTANCES]);
