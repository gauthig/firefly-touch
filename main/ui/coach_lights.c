/*
 * coach_lights -- see coach_lights.h.
 */
#include "coach_lights.h"

/* One row per light; 0 pads. Owner-confirmed 2026-12-18. Inside first: the
 * count and "all lights" stop at N_INSIDE (#132). */
#define N_INSIDE 17u
static const uint8_t k_lights[][2] = {
    { 24 },       /* entry */
    { 25 },       /* center spots */
    { 26, 27 },   /* ceiling diamonds (27 also lights the counter accent) */
    { 30 },       /* side ceiling, theater seats */
    { 31 },       /* side ceiling, sofa */
    { 32 },       /* theater seating */
    { 33 },       /* dinette */
    { 34 },       /* sink / counter */
    { 35 },       /* midship */
    { 22 },       /* stool room */
    { 17 },       /* bedroom ceiling */
    { 18 },       /* bed reading */
    { 19 },       /* bedroom accent */
    { 20 },       /* vanity */
    { 21 },       /* step */
    { 13, 14 },   /* rear bath ceiling */
    { 16 },       /* bath accent */
    { 38 },       /* awning, driver side */
    { 39 },       /* awning, passenger side */
    { 42 },       /* porch */
    { 37 },       /* under slide */
    { 43 },       /* cargo bays */
    { 44, 45 },   /* hitch / patio */
    { 46 },       /* motion */
};
#define N_LIGHTS (sizeof(k_lights) / sizeof(k_lights[0]))

static bool s_on[N_LIGHTS][2];
static bool s_heard;

void coach_lights_note(uint8_t instance, bool on)
{
    for (unsigned i = 0; i < N_LIGHTS; i++) {
        for (unsigned j = 0; j < 2u; j++) {
            if (instance != 0u && k_lights[i][j] == instance) {
                s_on[i][j] = on;
                s_heard = true;
            }
        }
    }
}

bool coach_lights_heard(void)
{
    return s_heard;
}

uint8_t coach_lights_on(void)
{
    uint8_t n = 0;
    for (unsigned i = 0; i < N_INSIDE; i++) {
        n += s_on[i][0] || s_on[i][1] ? 1u : 0u;
    }
    return n;
}

bool coach_lights_is_on(uint8_t instance)
{
    for (unsigned i = 0; i < N_LIGHTS; i++) {
        for (unsigned j = 0; j < 2u; j++) {
            if (instance != 0u && k_lights[i][j] == instance) {
                return s_on[i][j];
            }
        }
    }
    return false;
}

uint8_t coach_lights_list(uint8_t out[COACH_LIGHTS_MAX_INSTANCES])
{
    uint8_t n = 0;
    for (unsigned i = 0; i < N_INSIDE; i++) {
        for (unsigned j = 0; j < 2u && n < COACH_LIGHTS_MAX_INSTANCES; j++) {
            if (k_lights[i][j] != 0u) {
                out[n++] = k_lights[i][j];
            }
        }
    }
    return n;
}
