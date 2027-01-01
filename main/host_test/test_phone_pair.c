/* Host tests for phone_pair (#154). */
#include <assert.h>
#include <stdio.h>

#include "phone_pair.h"

static void test_pairing(void)
{
    pp_t p;
    uint16_t req = 0;
    pp_init(&p, 0x12345678u);
    assert(pp_view(&p, 0) == PP_VIEW_NOT_HEARD);
    pp_note_state(&p, PP_HUB_IDLE, 0, 2, 6, 0, 0, 100);
    assert(pp_view(&p, 100) == PP_VIEW_ROW);

    pp_add(&p, 1000);
    assert(pp_view(&p, 1000) == PP_VIEW_ASKING);
    assert(pp_poll(&p, 1000, &req) == PP_ACT_OPEN && req != 0u);
    assert(pp_poll(&p, 1500, &req) == 0u);                 /* not before a second */
    assert(pp_poll(&p, 2000, &req) == PP_ACT_OPEN);        /* resent */
    /* A state that echoes an older request does not count. */
    pp_note_state(&p, PP_HUB_WAITING, 119, 2, 6, (uint16_t)(req - 1u), 0, 2100);
    assert(pp_view(&p, 2100) == PP_VIEW_ASKING);
    pp_note_state(&p, PP_HUB_WAITING, 118, 2, 6, req, 0, 2200);
    assert(pp_view(&p, 2200) == PP_VIEW_WAITING);
    assert(pp_poll(&p, 3500, &req) == 0u);                 /* answered: no more resends */
    pp_note_state(&p, PP_HUB_CODE, 100, 2, 6, req, 482915u, 20000);
    assert(pp_view(&p, 20000) == PP_VIEW_CODE && p.code == 482915u);
    pp_note_state(&p, PP_HUB_PAIRED, 0, 3, 6, req, 0, 30000);
    assert(pp_view(&p, 30000) == PP_VIEW_PAIRED && p.count == 3);
    /* The hub goes back to idle after 30 s: the result stays until DONE. */
    pp_note_state(&p, PP_HUB_IDLE, 0, 3, 6, req, 0, 60000);
    assert(pp_view(&p, 60000) == PP_VIEW_PAIRED);
    pp_done(&p);
    assert(pp_view(&p, 60000) == PP_VIEW_ROW);
}

static void test_results(void)
{
    pp_t p;
    uint16_t req = 0;
    pp_init(&p, 7);
    pp_note_state(&p, PP_HUB_IDLE, 0, 0, 6, 0, 0, 0);
    pp_add(&p, 0);
    pp_poll(&p, 0, &req);
    pp_note_state(&p, PP_HUB_FAILED, 0, 0, 6, req, 0, 100);
    assert(pp_view(&p, 100) == PP_VIEW_FAILED);
    /* TRY AGAIN: a new id, a fresh screen. */
    pp_add(&p, 200);
    assert(pp_view(&p, 200) == PP_VIEW_ASKING);
    pp_poll(&p, 200, &req);
    pp_note_state(&p, PP_HUB_TIMED_OUT, 0, 0, 6, req, 0, 300);
    assert(pp_view(&p, 300) == PP_VIEW_TIMED_OUT);
    pp_add(&p, 400);
    pp_poll(&p, 400, &req);
    pp_note_state(&p, PP_HUB_FULL, 0, 6, 6, req, 0, 500);
    assert(pp_view(&p, 500) == PP_VIEW_FULL);

    /* The hub never answers: give up after 10 s and say so. */
    pp_add(&p, 1000);
    assert(pp_poll(&p, 1000, &req) == PP_ACT_OPEN);
    pp_note_state(&p, PP_HUB_IDLE, 0, 6, 6, (uint16_t)(req - 1u), 0, 5000);
    assert(pp_poll(&p, 1000 + PP_ASK_MS, &req) == 0u);
    assert(pp_view(&p, 1000 + PP_ASK_MS) == PP_VIEW_FAILED);

    /* The hub went back to idle without a result for us (restarted): ended. */
    pp_add(&p, 20000);
    pp_poll(&p, 20000, &req);
    pp_note_state(&p, PP_HUB_WAITING, 100, 0, 6, req, 0, 20100);
    pp_note_state(&p, PP_HUB_IDLE, 0, 0, 6, req, 0, 21000);
    assert(pp_view(&p, 21000) == PP_VIEW_FAILED);
}

static void test_cancel_forget_lost(void)
{
    pp_t p;
    uint16_t req = 0;
    pp_init(&p, 99);
    pp_note_state(&p, PP_HUB_IDLE, 0, 4, 6, 0, 0, 0);
    pp_add(&p, 0);
    pp_poll(&p, 0, &req);
    pp_note_state(&p, PP_HUB_WAITING, 110, 4, 6, req, 0, 100);
    pp_cancel(&p, 200);
    assert(pp_view(&p, 200) == PP_VIEW_ROW);
    assert(pp_poll(&p, 200, &req) == PP_ACT_CANCEL);

    pp_forget(&p, 300);
    assert(pp_poll(&p, 300, &req) == PP_ACT_FORGET);
    pp_note_state(&p, PP_HUB_IDLE, 0, 0, 6, req, 0, 400);
    assert(pp_poll(&p, 1400, &req) == 0u && p.count == 0u);

    /* Silence for 65 s: not heard. */
    assert(pp_view(&p, 400 + PP_LOST_MS - 1u) == PP_VIEW_ROW);
    assert(pp_view(&p, 400 + PP_LOST_MS) == PP_VIEW_NOT_HEARD);

    /* Ids never repeat 0, even across the wrap. */
    pp_init(&p, 0xFFFFu);
    pp_add(&p, 0);
    assert(pp_poll(&p, 0, &req) == PP_ACT_OPEN && req != 0u);
}

int main(void)
{
    test_pairing();
    test_results();
    test_cancel_forget_lost();
    puts("phone_pair: ALL PASS");
    return 0;
}
