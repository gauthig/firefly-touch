/* update_net -- see update_net.h. Pure C: no LVGL, no ESP. */
#include "update_net.h"

static bool fresh(const unet_t *u, uint32_t now_ms)
{
    return u->heard && now_ms - u->heard_ms < UNET_LOST_MS;
}

void unet_note_state(unet_t *u, bool on, bool busy, uint16_t minutes, uint32_t now_ms)
{
    u->heard = true;
    u->heard_ms = now_ms;
    u->on = on;
    u->busy = busy;
    u->minutes = on ? minutes : 0u;
    if (u->asking && on == u->want_on) {
        u->asking = false;
    }
}

void unet_request(unet_t *u, bool on, uint32_t now_ms)
{
    u->asking = true;
    u->want_on = on;
    u->ask_ms = now_ms;
    u->sent_once = false;
}

unet_send_t unet_poll(unet_t *u, uint32_t now_ms)
{
    if (!u->asking) {
        return UNET_SEND_NONE;
    }
    if (now_ms - u->ask_ms >= UNET_ASK_MS) {
        u->asking = false;   /* the card goes back to what the hub last said */
        return UNET_SEND_NONE;
    }
    if (u->sent_once && now_ms - u->sent_ms < UNET_RESEND_MS) {
        return UNET_SEND_NONE;
    }
    u->sent_once = true;
    u->sent_ms = now_ms;
    return u->want_on ? UNET_SEND_ON : UNET_SEND_OFF;
}

unet_view_t unet_view(const unet_t *u, uint32_t now_ms)
{
    if (u->asking && now_ms - u->ask_ms < UNET_ASK_MS) {
        return UNET_VIEW_ASKING;
    }
    if (!fresh(u, now_ms)) {
        return UNET_VIEW_NOT_HEARD;
    }
    return u->on ? UNET_VIEW_ON : UNET_VIEW_OFF;
}

uint16_t unet_minutes(const unet_t *u, uint32_t now_ms)
{
    return fresh(u, now_ms) && u->on ? u->minutes : 0u;
}
