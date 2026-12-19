/*
 * Host test for main/ui/coach_lights.c: the count and the all-lights buttons
 * cover every inside light once, and no outside light.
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

static bool listed(const uint8_t *list, uint8_t n, uint8_t inst)
{
    for (uint8_t k = 0; k < n; k++) {
        if (list[k] == inst) {
            return true;
        }
    }
    return false;
}

/* main_cabinet's plan screen 0 is inside, screen 1 outside. */
static bool inside_on_plan(unsigned light)
{
    for (unsigned i = 0; i < sizeof(PANEL_PLAN_ITEMS) / sizeof(PANEL_PLAN_ITEMS[0]); i++) {
        if (PANEL_PLAN_ITEMS[i].light == light) {
            return PANEL_PLAN_ITEMS[i].screen == 0;
        }
    }
    assert(!"a light that is on no plan");
    return false;
}

static void test_matches_main_cabinet(void)
{
    uint8_t list[COACH_LIGHTS_MAX_INSTANCES];
    const uint8_t n = coach_lights_list(list);
    unsigned instances = 0, lights = 0, outside = 0;

    for (unsigned i = 0; i < sizeof(PANEL_PLAN_LIGHTS) / sizeof(PANEL_PLAN_LIGHTS[0]); i++) {
        const panel_btn_def_t *d = &PANEL_PLAN_LIGHTS[i];
        if (d->type != PANEL_BTN_DIMMER && d->type != PANEL_BTN_SWITCH) {
            continue;
        }
        const bool inside = inside_on_plan(i);
        lights += inside ? 1u : 0u;
        for (uint8_t j = 0; j < d->instance_count; j++) {
            assert(listed(list, n, d->instances[j]) == inside);
            instances += inside ? 1u : 0u;
            outside += inside ? 0u : 1u;
            /* Known either way, but an outside light never counts. */
            const uint8_t before = coach_lights_on();
            coach_lights_note(d->instances[j], true);
            assert(coach_lights_is_on(d->instances[j]));
            assert(inside || coach_lights_on() == before);
            coach_lights_note(d->instances[j], false);
        }
    }
    assert(instances == n && outside == 8);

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
