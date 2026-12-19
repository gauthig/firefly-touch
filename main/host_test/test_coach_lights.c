/*
 * Host test for main/ui/coach_lights.c: the count and the master cover every
 * light in the coach, once each.
 *
 *   gcc -Wall -Wextra -Werror -Istubs -I../ui -I../../panels \
 *       -I../../components/ui_common/include ../ui/coach_lights.c \
 *       test_coach_lights.c -o test_coach_lights
 */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>

#include "coach_lights.h"

/* main_cabinet's floor plan is the other list of every light. Its header
 * wants lvgl.h, which stubs/ shadows with an empty file. */
#pragma GCC diagnostic ignored "-Wunused-const-variable"
#include "main_cabinet.h"

static void test_matches_main_cabinet(void)
{
    uint8_t list[COACH_LIGHTS_MAX_INSTANCES];
    const uint8_t n = coach_lights_list(list);
    unsigned instances = 0, lights = 0;

    for (unsigned i = 0; i < sizeof(PANEL_PLAN_LIGHTS) / sizeof(PANEL_PLAN_LIGHTS[0]); i++) {
        const panel_btn_def_t *d = &PANEL_PLAN_LIGHTS[i];
        if (d->type != PANEL_BTN_DIMMER && d->type != PANEL_BTN_SWITCH) {
            continue;
        }
        lights++;
        for (uint8_t j = 0; j < d->instance_count; j++) {
            bool found = false;
            for (uint8_t k = 0; k < n; k++) {
                found = found || list[k] == d->instances[j];
            }
            assert(found);
            instances++;
        }
    }
    assert(instances == n);

    /* All on counts main_cabinet's lights, not instances. */
    for (uint8_t k = 0; k < n; k++) {
        coach_lights_note(list[k], true);
    }
    assert(coach_lights_on() == lights);
    for (uint8_t k = 0; k < n; k++) {
        coach_lights_note(list[k], false);
    }
    assert(coach_lights_on() == 0);
}

int main(void)
{
    assert(!coach_lights_heard());
    coach_lights_note(0, true);      /* padding must not match */
    coach_lights_note(200, true);    /* a fan, a lock: not a light */
    assert(!coach_lights_heard() && coach_lights_on() == 0);

    coach_lights_note(13, true);
    assert(coach_lights_heard() && coach_lights_on() == 1);
    coach_lights_note(14, true);     /* same light */
    assert(coach_lights_on() == 1);
    coach_lights_note(13, false);    /* still lit by 14 */
    assert(coach_lights_on() == 1 && !coach_lights_is_on(13) && coach_lights_is_on(14));
    coach_lights_note(14, false);
    assert(coach_lights_on() == 0 && coach_lights_heard());

    test_matches_main_cabinet();
    printf("coach_lights: ALL PASS\n");
    return 0;
}
