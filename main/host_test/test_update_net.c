/* Host test for main/ui/update_net.c (#140 step 5). */
#include <assert.h>
#include <stdio.h>

#include "update_net.h"

static void test_never_heard(void)
{
    unet_t u = { 0 };
    assert(unet_view(&u, 1000) == UNET_VIEW_NOT_HEARD);
    assert(unet_poll(&u, 1000) == UNET_SEND_NONE);
    assert(unet_minutes(&u, 1000) == 0);
}

static void test_state_shown_and_goes_stale(void)
{
    unet_t u = { 0 };
    unet_note_state(&u, false, false, 0, 1000);
    assert(unet_view(&u, 1000) == UNET_VIEW_OFF);
    unet_note_state(&u, true, false, 58, 2000);
    assert(unet_view(&u, 2000) == UNET_VIEW_ON && unet_minutes(&u, 2000) == 58);
    assert(unet_view(&u, 2000 + UNET_LOST_MS - 1) == UNET_VIEW_ON);
    assert(unet_view(&u, 2000 + UNET_LOST_MS) == UNET_VIEW_NOT_HEARD);
    assert(unet_minutes(&u, 2000 + UNET_LOST_MS) == 0);
    /* Off carries no minutes, whatever the frame said. */
    unet_note_state(&u, false, false, 7, 100000);
    assert(unet_minutes(&u, 100000) == 0);
}

static void test_request_repeats_until_confirmed(void)
{
    unet_t u = { 0 };
    unet_note_state(&u, false, false, 0, 0);
    unet_request(&u, true, 1000);
    assert(unet_view(&u, 1000) == UNET_VIEW_ASKING);
    assert(unet_poll(&u, 1000) == UNET_SEND_ON);          /* at once */
    assert(unet_poll(&u, 1500) == UNET_SEND_NONE);
    assert(unet_poll(&u, 2000) == UNET_SEND_ON);          /* again after 1 s */
    /* A stale OFF does not end the request; ON does. */
    unet_note_state(&u, false, false, 0, 2100);
    assert(unet_view(&u, 2100) == UNET_VIEW_ASKING);
    unet_note_state(&u, true, false, 60, 2200);
    assert(unet_view(&u, 2200) == UNET_VIEW_ON);
    assert(unet_poll(&u, 3500) == UNET_SEND_NONE);
}

static void test_request_gives_up(void)
{
    unet_t u = { 0 };
    unet_note_state(&u, false, false, 0, 0);
    unet_request(&u, true, 1000);
    unsigned sends = 0;
    for (uint32_t t = 1000; t < 1000 + UNET_ASK_MS + 3000; t += 100) {
        if (unet_poll(&u, t) != UNET_SEND_NONE) {
            sends++;
        }
    }
    assert(sends == UNET_ASK_MS / UNET_RESEND_MS);
    assert(unet_view(&u, 1000 + UNET_ASK_MS) == UNET_VIEW_OFF);   /* back to what the hub said */
}

static void test_turn_off(void)
{
    unet_t u = { 0 };
    unet_note_state(&u, true, false, 40, 0);
    unet_request(&u, false, 100);
    assert(unet_poll(&u, 100) == UNET_SEND_OFF);
    unet_note_state(&u, false, false, 0, 300);
    assert(unet_view(&u, 300) == UNET_VIEW_OFF);
    /* A new request restarts the clock and sends at once. */
    unet_request(&u, true, 400);
    assert(unet_poll(&u, 400) == UNET_SEND_ON);
}

static void test_clock_wrap(void)
{
    unet_t u = { 0 };
    const uint32_t t0 = 0xFFFFFF00u;
    unet_note_state(&u, true, false, 30, t0);
    assert(unet_view(&u, t0 + 0x200u) == UNET_VIEW_ON);   /* wrapped past zero */
    unet_request(&u, false, t0);
    assert(unet_poll(&u, t0) == UNET_SEND_OFF);
    assert(unet_poll(&u, t0 + 0x100u + UNET_RESEND_MS) == UNET_SEND_OFF);
}

int main(void)
{
    test_never_heard();
    test_state_shown_and_goes_stale();
    test_request_repeats_until_confirmed();
    test_request_gives_up();
    test_turn_off();
    test_clock_wrap();
    puts("update_net: ALL PASS");
    return 0;
}
