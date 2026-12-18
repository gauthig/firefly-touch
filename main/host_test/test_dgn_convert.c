/*
 * Host test for main/dgn_convert.c: frames built with the same firefly_dgn
 * encoders the gateway uses must come out as the UI structs the ESP-NOW path
 * used to build.
 *
 *   gcc -Wall -Wextra -Werror -I.. -I../ui -I../../components/firefly_dgn/include \
 *       -I../../components/easytouch/include ../dgn_convert.c \
 *       ../../components/firefly_dgn/firefly_dgn.c test_dgn_convert.c -lm -o test_dgn_convert
 */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "dgn_convert.h"
#include "firefly_dgn.h"

#define NEAR(a, b, tol) (fabsf((a) - (b)) <= (tol))

static dgn_conv_kind_t feed(dgn_conv_t *c, uint32_t dgn, const uint8_t f[FDGN_LEN],
                            dgn_conv_out_t *o)
{
    return dgn_conv_feed(c, dgn, f, FDGN_LEN, o);
}

static void test_battery(void)
{
    dgn_conv_t c;
    dgn_conv_out_t o;
    uint8_t f[FDGN_LEN];
    dgn_conv_init(&c);

    /* Pack 2 before any detail: live values, no capacity, temps not yet valid. */
    const fdgn_batt_pack_t p = { .pack = 2, .online = true, .temps_valid = true,
                                 .soc_pct = 87, .volts = 13.45f, .amps = -8.4f };
    fdgn_encode_batt_pack(&p, f);
    assert(feed(&c, FDGN_BATT_PACK2, f, &o) == DGN_CONV_BATTERY);
    assert(o.battery.slot == 1 && o.battery.online && o.battery.soc_percent == 87);
    assert(NEAR(o.battery.voltage_v, 13.45f, 0.006f) && NEAR(o.battery.current_a, -8.4f, 0.051f));
    assert(o.battery.full_capacity_ah == 0.0f && !o.battery.temp_valid);

    /* Detail arrives silently, then rides the next pack frame. */
    const fdgn_pack_detail_t d = { .pack = 2, .residual_ah = 280.5f, .full_ah = 300.0f,
                                   .temp_min_c = 18.5f, .temp_max_c = 21.0f };
    fdgn_encode_pack_detail(&d, f);
    assert(feed(&c, FDGN_PACK_DETAIL, f, &o) == DGN_CONV_NONE);
    fdgn_encode_batt_pack(&p, f);
    assert(feed(&c, FDGN_BATT_PACK2, f, &o) == DGN_CONV_BATTERY);
    assert(NEAR(o.battery.residual_ah, 280.5f, 0.051f) && NEAR(o.battery.full_capacity_ah, 300.0f, 0.051f));
    assert(o.battery.temp_valid && NEAR(o.battery.temp_min_c, 18.5f, 0.26f) && NEAR(o.battery.temp_max_c, 21.0f, 0.26f));

    /* Offline pack: n/a values come through as an offline, zeroed pack. */
    const fdgn_batt_pack_t off = { .pack = 3, .online = false, .soc_pct = FDGN_U8_NA,
                                   .volts = NAN, .amps = NAN };
    fdgn_encode_batt_pack(&off, f);
    assert(feed(&c, FDGN_BATT_PACK3, f, &o) == DGN_CONV_BATTERY);
    assert(o.battery.slot == 2 && !o.battery.online && o.battery.soc_percent == 0);
    assert(o.battery.voltage_v == 0.0f && o.battery.current_a == 0.0f && !o.battery.temp_valid);

    /* A pack number that disagrees with the DGN it arrived on is refused. */
    fdgn_encode_batt_pack(&p, f);   /* pack 2 */
    assert(feed(&c, FDGN_BATT_PACK1, f, &o) == DGN_CONV_NONE);
    /* Short frame refused. */
    assert(dgn_conv_feed(&c, FDGN_BATT_PACK2, f, 4, &o) == DGN_CONV_NONE);
    printf("PASS battery\n");
}

static void test_shore(void)
{
    dgn_conv_t c;
    dgn_conv_out_t o;
    uint8_t f[FDGN_LEN];
    dgn_conv_init(&c);

    const fdgn_shore_line_t l1 = { .line = 0, .volts = 124.0f, .amps = 2.3f, .watts = 270.0f, .hz = 60.0f };
    fdgn_encode_shore_line(&l1, f);
    assert(feed(&c, FDGN_SHORE_LINE, f, &o) == DGN_CONV_SHORE);
    assert(o.shore.line_count == 1 && NEAR(o.shore.volts[0], 124.0f, 0.051f));
    assert(NEAR(o.shore.frequency_hz, 60.0f, 0.051f) && o.shore.volts[1] == 0.0f);

    const fdgn_shore_line_t l2 = { .line = 1, .volts = 123.8f, .amps = 1.5f, .watts = 180.0f, .hz = 60.0f };
    fdgn_encode_shore_line(&l2, f);
    assert(feed(&c, FDGN_SHORE_LINE, f, &o) == DGN_CONV_SHORE);
    assert(o.shore.line_count == 2 && NEAR(o.shore.amps[1], 1.5f, 0.051f) && NEAR(o.shore.amps[0], 2.3f, 0.051f));

    /* Pedestal says 50 A with an error; it rides the next line frame. */
    const fdgn_shore_pedestal_t ped = { .line_count = 2, .error_code = 3 };
    fdgn_encode_shore_pedestal(&ped, f);
    assert(feed(&c, FDGN_SHORE_PEDESTAL, f, &o) == DGN_CONV_NONE);
    fdgn_encode_shore_line(&l1, f);
    assert(feed(&c, FDGN_SHORE_LINE, f, &o) == DGN_CONV_SHORE);
    assert(o.shore.line_count == 2 && o.shore.error_code == 3);

    /* Moving to a 30 A pedestal drops the stale L2. */
    const fdgn_shore_pedestal_t p30 = { .line_count = 1, .error_code = 0 };
    fdgn_encode_shore_pedestal(&p30, f);
    (void)feed(&c, FDGN_SHORE_PEDESTAL, f, &o);
    fdgn_encode_shore_line(&l1, f);
    assert(feed(&c, FDGN_SHORE_LINE, f, &o) == DGN_CONV_SHORE);
    assert(o.shore.line_count == 1 && o.shore.volts[1] == 0.0f && o.shore.error_code == 0);
    printf("PASS shore\n");
}

static void test_solar(void)
{
    dgn_conv_t c;
    dgn_conv_out_t o;
    uint8_t f[FDGN_LEN];
    dgn_conv_init(&c);

    const fdgn_solar_b_t b = { .controller = 1, .pv_amps = 3.2f, .pv_watts = 46.0f,
                               .controller_temp_f = 77.0f, .battery_temp_f = 68.0f };
    fdgn_encode_solar_b(&b, f);
    assert(feed(&c, FDGN_SOLAR_B, f, &o) == DGN_CONV_NONE);   /* B before A: nothing */

    const fdgn_solar_a_t a = { .controller = 1, .online = true, .charge_state = 2,
                               .battery_soc_pct = 99, .battery_volts = 13.7f, .pv_volts = 14.4f };
    fdgn_encode_solar_a(&a, f);
    assert(feed(&c, FDGN_SOLAR_A, f, &o) == DGN_CONV_SOLAR);
    assert(o.solar.online && o.solar.charge_state == 2 && !o.solar.temp_valid);
    assert(NEAR(o.solar.battery_volts, 13.7f, 0.006f) && NEAR(o.solar.pv_volts, 14.4f, 0.006f));

    fdgn_encode_solar_b(&b, f);
    assert(feed(&c, FDGN_SOLAR_B, f, &o) == DGN_CONV_SOLAR);
    assert(o.solar.temp_valid && NEAR(o.solar.pv_watts, 46.0f, 0.51f) && NEAR(o.solar.pv_amps, 3.2f, 0.006f));
    assert(NEAR(o.solar.controller_temp_f, 77.0f, 0.51f) && NEAR(o.solar.battery_temp_f, 68.0f, 0.51f));

    /* Controller drops: offline, and its old B numbers are not shown as live. */
    const fdgn_solar_a_t off = { .controller = 1, .online = false, .charge_state = FDGN_U8_NA,
                                 .battery_soc_pct = FDGN_U8_NA, .battery_volts = NAN, .pv_volts = NAN };
    fdgn_encode_solar_a(&off, f);
    assert(feed(&c, FDGN_SOLAR_A, f, &o) == DGN_CONV_SOLAR);
    assert(!o.solar.online && !o.solar.temp_valid && o.solar.pv_watts == 0.0f && o.solar.battery_volts == 0.0f);
    printf("PASS solar\n");
}

static void test_ignored(void)
{
    dgn_conv_t c;
    dgn_conv_out_t o;
    uint8_t f[FDGN_LEN] = { 0 };
    dgn_conv_init(&c);
    assert(feed(&c, 0x1FEDA, f, &o) == DGN_CONV_NONE);           /* not ours */
    assert(feed(&c, FDGN_GW_HEARTBEAT, f, &o) == DGN_CONV_NONE);
    assert(feed(&c, FDGN_HVAC_STATUS, f, &o) == DGN_CONV_NONE);
    assert(dgn_conv_feed(NULL, FDGN_SOLAR_A, f, 8, &o) == DGN_CONV_NONE);
    printf("PASS ignored\n");
}

int main(void)
{
    test_battery();
    test_shore();
    test_solar();
    test_ignored();
    printf("ALL PASS\n");
    return 0;
}
