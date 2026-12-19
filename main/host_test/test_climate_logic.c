/*
 * Host test for main/ui/climate_logic.c.
 *
 *   gcc -Wall -Wextra -Werror -I../ui -I../../components/easytouch/include \
 *       ../ui/climate_logic.c test_climate_logic.c -o test_climate_logic
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "climate_logic.h"

static int                s_n;
static easytouch_change_t s_last;

static void sent(const easytouch_change_t *c)
{
    s_n++;
    s_last = *c;
}

static easytouch_status_t s_st;

static climate_t fresh(void)
{
    static const uint8_t modes[3] = { EASYTOUCH_MODE_COOL, EASYTOUCH_MODE_HEAT,
                                      EASYTOUCH_MODE_AUTO };
    climate_t c;
    memset(&c, 0, sizeof(c));
    memset(&s_st, 0, sizeof(s_st));
    c.send = sent;
    s_n = 0;
    for (int i = 0; i < 3; i++) {
        s_st.zones[i].present = true;
        s_st.zones[i].mode = modes[i];
        s_st.zones[i].cool_sp = 74;
        s_st.zones[i].heat_sp = 68;
    }
    climate_status(&c, &s_st, true, 0);
    return c;
}

static void test_taps_are_batched_then_confirmed(void)
{
    climate_t c = fresh();
    uint8_t sp;
    climate_bump(&c, 0, 1, 1000);
    climate_bump(&c, 0, 1, 1300);
    climate_tick(&c, 1900);
    assert(s_n == 0);                       /* 600 ms after the last tap */
    assert(climate_setpoint(&c.zone[0], &sp) && sp == 76 && climate_pending(&c.zone[0]));
    climate_tick(&c, 1950);
    assert(s_n == 1 && s_last.zone == 0 && s_last.set_cool_sp && s_last.cool_sp == 76);
    assert(!s_last.set_heat_sp && !s_last.set_mode && !s_last.set_power);
    climate_status(&c, &s_st, true, 3000);  /* still the old value */
    assert(climate_pending(&c.zone[0]));
    s_st.zones[0].cool_sp = 76;
    climate_status(&c, &s_st, true, 4000);
    assert(!climate_pending(&c.zone[0]));
    climate_tick(&c, 20000);
    assert(s_n == 1);
}

static void test_up_then_down_inside_the_debounce_still_sends(void)
{
    /* Back at the reported value before anything was sent: keep it pending
     * until it goes out, whatever status arrives meanwhile. */
    climate_t c = fresh();
    climate_bump(&c, 1, 1, 100);
    climate_bump(&c, 1, -1, 200);
    climate_status(&c, &s_st, true, 300);
    assert(climate_pending(&c.zone[1]));
    climate_tick(&c, 900);
    assert(s_n == 1 && s_last.set_heat_sp && s_last.heat_sp == 68);
}

static void test_unconfirmed_is_resent_then_dropped(void)
{
    climate_t c = fresh();
    climate_pick_mode(&c, 1, EASYTOUCH_MODE_OFF, 1000);
    assert(s_n == 1 && s_last.set_mode && s_last.mode == EASYTOUCH_MODE_OFF);
    assert(climate_mode(&c.zone[1]) == EASYTOUCH_MODE_OFF);
    climate_tick(&c, 5999);
    assert(s_n == 1);
    climate_tick(&c, 6000);
    assert(s_n == 2);
    climate_status(&c, &s_st, true, 26001);
    assert(climate_mode(&c.zone[1]) == EASYTOUCH_MODE_HEAT && !climate_pending(&c.zone[1]));
    climate_tick(&c, 40000);
    assert(s_n == 2);
}

static void test_lost_thermostat_ignores_taps(void)
{
    climate_t c = fresh();
    climate_status(&c, &s_st, false, 100);
    assert(!climate_any_valid(&c) && !climate_all_in(&c, EASYTOUCH_MODE_COOL));
    climate_pick_mode_all(&c, EASYTOUCH_MODE_COOL, 200);
    climate_bump(&c, 0, 1, 200);
    climate_tick(&c, 5000);
    assert(s_n == 0);
}

static void test_all_and_missing_zone(void)
{
    climate_t c = fresh();
    s_st.zones[2].present = false;
    climate_status(&c, &s_st, true, 50);
    climate_pick_mode_all(&c, EASYTOUCH_MODE_COOL, 100);
    assert(s_n == 2);                       /* only the zones that exist */
    assert(climate_all_in(&c, EASYTOUCH_MODE_COOL));
    climate_pick_mode(&c, 7, EASYTOUCH_MODE_COOL, 100);
    assert(s_n == 2);
}

static void test_no_set_point_and_limits(void)
{
    climate_t c = fresh();
    uint8_t sp;
    assert(!climate_setpoint(&c.zone[2], &sp));   /* AUTO, set elsewhere */
    climate_bump(&c, 2, 1, 100);
    assert(!climate_pending(&c.zone[2]));
    for (int i = 0; i < 60; i++) {
        climate_bump(&c, 0, 1, 100);
        climate_bump(&c, 1, -1, 100);
    }
    assert(climate_setpoint(&c.zone[0], &sp) && sp == CLIMATE_SP_MAX_F);
    assert(climate_setpoint(&c.zone[1], &sp) && sp == CLIMATE_SP_MIN_F);
    /* Changing mode drops the unsent set point of the old one. */
    climate_pick_mode(&c, 0, EASYTOUCH_MODE_HEAT, 200);
    assert(climate_setpoint(&c.zone[0], &sp) && sp == 68);
    s_n = 0;
    climate_tick(&c, 900);
    assert(s_n == 1 && s_last.zone == 1);
}

int main(void)
{
    test_taps_are_batched_then_confirmed();
    test_up_then_down_inside_the_debounce_still_sends();
    test_unconfirmed_is_resent_then_dropped();
    test_lost_thermostat_ignores_taps();
    test_all_and_missing_zone();
    test_no_set_point_and_limits();
    printf("climate_logic: ALL PASS\n");
    return 0;
}
