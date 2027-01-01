/*
 * fw_update -- the rules for updating firmware without a cable (#140). Pure C,
 * no ESP dependencies, host-tested; the services hub, the laptop tool's format
 * and every receiving device share it.
 *
 *   manifest  64 bytes describing one image: which device, which version, its
 *             size and SHA-256, a counter, signed with the network key. A device
 *             installs nothing whose manifest does not verify.
 *   check     whether this device should take a manifest at all.
 *   rx / tx   moving the image in FW_CHUNK_LEN pieces over a radio that loses
 *             frames: the sender keeps FW_TX_WINDOW chunks in flight, the
 *             receiver takes them strictly in order (flash is written that way)
 *             and acknowledges the next offset it wants. Lost or duplicated
 *             frames cost a resend, never a wrong byte.
 *   window    when the hub's update network is on.
 *
 * Times are uint32_t milliseconds compared by subtraction, so they survive the
 * 49.7-day wrap (#131).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "espnow_auth_hmac.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------ manifest -- */

#define FW_MANIFEST_LEN     64u
#define FW_MANIFEST_TAG_LEN 16u
#define FW_FLAG_ALLOW_DOWNGRADE 0x01u

/* Which device an image is for. Never renumber: they are on the wire. */
typedef enum {
    FW_ROLE_NONE           = 0,
    FW_ROLE_GATEWAY        = 1,
    FW_ROLE_VALVES         = 2,
    FW_ROLE_MID_COACH      = 3,
    FW_ROLE_BEDROOM_REMOTE = 4,
    FW_ROLE_MAIN_CABINET   = 5,
    FW_ROLE_HUB            = 6,
} fw_role_t;

typedef struct {
    uint8_t  role;
    uint8_t  ver_major;
    uint8_t  ver_minor;
    uint8_t  flags;
    uint32_t size;          /* image bytes */
    uint32_t counter;       /* must rise from one install to the next (Unix seconds) */
    uint8_t  sha256[ESPNOW_SHA256_LEN];
} fw_manifest_t;

/* Writes the 64-byte signed manifest. */
void fw_manifest_seal(const uint8_t key[32], const fw_manifest_t *m,
                      uint8_t out[FW_MANIFEST_LEN]);

/* True only for exactly FW_MANIFEST_LEN bytes with the right marker and a tag
 * that verifies under key. *m is filled only on success. */
bool fw_manifest_open(const uint8_t key[32], const uint8_t *buf, uint32_t len,
                      fw_manifest_t *m);

/* --------------------------------------------------------------- check -- */

typedef struct {
    uint8_t  role;
    uint8_t  ver_major;
    uint8_t  ver_minor;
    uint32_t slot_size;     /* bytes in the spare app partition */
    uint32_t last_counter;  /* from the last install, kept in NVS */
} fw_device_t;

typedef enum {
    FW_CHECK_OK = 0,
    FW_CHECK_WRONG_ROLE,
    FW_CHECK_BAD_SIZE,      /* zero, or larger than the spare slot */
    FW_CHECK_DOWNGRADE,     /* not newer, and the downgrade flag is not set */
    FW_CHECK_REPLAY,        /* counter not above the last install's */
} fw_check_t;

fw_check_t fw_update_check(const fw_manifest_t *m, const fw_device_t *me);

/* ------------------------------------------------------------ transfer -- */

#define FW_CHUNK_LEN      192u     /* fits one signed ESP-NOW frame with its offset */
#define FW_TX_WINDOW      4u       /* chunks in flight */
#define FW_TX_RESEND_MS   60u      /* no progress for this long: go back and resend */
/* Back-off (#140, 2026-12-28): each go-back in a row without progress doubles
 * the wait, up to FW_TX_RESEND_MAX_MS; progress halves it again, down to
 * FW_TX_RESEND_MS. Resending every 60 ms to a receiver whose answers were
 * stuck only kept the channel busy (bedroom_remote: ~65 pieces a second, ~90%
 * of them repeats). */
#define FW_TX_RESEND_MAX_MS 480u
#define FW_TX_GIVE_UP_MS  8000u    /* no progress for this long: give up. Under FW_RX_IDLE_MS, so
                                      * the sender gives up first. Was ~3 s, which failed through
                                      * the coach's walls (#140, 2026-12-27). */
#define FW_RX_IDLE_MS     10000u   /* receiver abandons a transfer silent this long */

/* Length of the chunk at offset (the last one may be short), 0 past the end. */
uint32_t fw_chunk_len(uint32_t size, uint32_t offset);

typedef struct {
    bool     active;
    uint32_t size;
    uint32_t next;                  /* next offset wanted = bytes written */
    uint32_t last_ms;
    uint8_t  want[ESPNOW_SHA256_LEN];
    espnow_sha256_t sha;
} fw_rx_t;

typedef enum {
    FW_RX_WRITE = 0,   /* in order: write it at offset, then acknowledge */
    FW_RX_DUPLICATE,   /* already have it: acknowledge again, write nothing */
    FW_RX_AHEAD,       /* a gap before it: acknowledge (asks for the gap), write nothing */
    FW_RX_BAD,         /* not part of this transfer: ignore */
} fw_rx_result_t;

typedef enum {
    FW_RX_INCOMPLETE = 0,
    FW_RX_IMAGE_OK,
    FW_RX_IMAGE_BAD,   /* every byte arrived but the SHA-256 does not match */
} fw_rx_finish_t;

void fw_rx_begin(fw_rx_t *rx, const fw_manifest_t *m, uint32_t now_ms);
fw_rx_result_t fw_rx_chunk(fw_rx_t *rx, uint32_t offset, const uint8_t *data,
                           uint32_t len, uint32_t now_ms);
/* The offset to acknowledge. */
uint32_t fw_rx_ack(const fw_rx_t *rx);
/* Ends the transfer once complete; then the caller may switch slots on IMAGE_OK. */
fw_rx_finish_t fw_rx_finish(fw_rx_t *rx);
bool fw_rx_timed_out(const fw_rx_t *rx, uint32_t now_ms);
void fw_rx_abort(fw_rx_t *rx);

typedef enum {
    FW_TX_SENDING = 0,
    FW_TX_DONE,
    FW_TX_FAILED,
    FW_TX_IDLE,
} fw_tx_state_t;

typedef struct {
    fw_tx_state_t state;
    uint32_t size;
    uint32_t acked;       /* receiver has everything below this */
    uint32_t sent;        /* next offset to send */
    uint32_t last_ms;     /* last progress or go-back */
    uint32_t progress_ms; /* last progress */
    uint32_t wait_ms;     /* current resend wait, FW_TX_RESEND_MS..FW_TX_RESEND_MAX_MS */
    uint32_t resends;     /* go-backs since the last progress */
    uint32_t pieces;      /* chunks sent in all, resends included: link quality */
    uint32_t high;        /* end of the furthest chunk handed out: == size once every
                           * piece has gone out at least once */
} fw_tx_t;

void fw_tx_begin(fw_tx_t *tx, uint32_t size, uint32_t now_ms);
/* Call often (every few ms). True with the next chunk to send now. */
bool fw_tx_poll(fw_tx_t *tx, uint32_t now_ms, uint32_t *offset, uint32_t *len);
/* The chunk fw_tx_poll() just returned at offset could not be sent (the radio's
 * queue was full): hand it out again on the next poll, instead of leaving a gap
 * that only a go-back fills (#140 review ARCH-5). */
void fw_tx_unsend(fw_tx_t *tx, uint32_t offset);
/* An acknowledgement from the receiver. */
void fw_tx_ack(fw_tx_t *tx, uint32_t next, uint32_t now_ms);

/* ---------------------------------------------------------- encryption -- */
/*
 * Image pieces are encrypted on the air (#140 review ARCH-1, 2026-12-28). An
 * image holds the network key and other local secrets in its read-only data,
 * and signed frames are readable by anyone on the channel, so sending images
 * in the clear published the key. The cipher is a keystream from the HMAC
 * already used (and checked against the published vectors) for signing:
 *
 *   ckey  = HMAC-SHA256(net_key, "firefly-fw-chunk-key" || "K")
 *   block = HMAC-SHA256(ckey, "firefly-fw-chunk" || role || xfer LE || offset LE)
 *
 * one 32-byte block per 32 bytes of image at absolute offset `offset`, XORed
 * with the data. role + xfer (the manifest counter) make every transfer's
 * keystream different. Encrypting and decrypting are the same call. The SHA-256
 * in the manifest is over the plain image.
 */
#define FW_CRYPT_KEY_LEN 32u
void fw_crypt_key(const uint8_t net_key[32], uint8_t out[FW_CRYPT_KEY_LEN]);
/* offset must be a multiple of 32 (every chunk offset is). */
void fw_chunk_crypt(const uint8_t ckey[FW_CRYPT_KEY_LEN], uint8_t role, uint32_t xfer,
                    uint32_t offset, uint8_t *data, uint32_t len);

/* ---------------------------------------------------------------- wire -- */
/*
 * Payloads of the update frames, carried as signed ESP-NOW broadcasts
 * (espnow_link frame types FW_OFFER .. FW_REPORT). Every frame names the role
 * it is for, so a device ignores the others' transfers, and the transfer id
 * (the manifest counter), so a late piece of an old transfer is never taken
 * for the new one. Integers little-endian.
 *
 *   OFFER   hub -> device   the 64-byte manifest
 *   CHUNK   hub -> device   role, xfer u32, offset u32, data
 *   REPLY   device -> hub   role, xfer u32, code, next u32
 *   REPORT  device -> hub   role, ver_major, ver_minor, state (after a restart)
 *   NET_CMD   panel -> hub  role, action: turn the update network on or off (#140 step 5)
 *   NET_STATE hub -> all    on, busy, minutes left u16: every 5 s while on, 30 s while off
 *   PAIR_CMD   panel -> hub  role, action, request id u16 (#154): open the pairing window,
 *                            cancel it, or forget every phone and laptop
 *   PAIR_STATE hub -> all    state, seconds left, paired count, max, request id u16 (the
 *                            last one handled), nonce u32, code u32 encrypted (below)
 */
#define FW_CHUNK_HDR_LEN   9u
#define FW_CHUNK_MAX_LEN   (FW_CHUNK_HDR_LEN + FW_CHUNK_LEN)
#define FW_REPLY_LEN       10u
#define FW_REPORT_LEN      4u
#define FW_NET_CMD_LEN     2u
#define FW_NET_STATE_LEN   4u
#define FW_PAIR_CMD_LEN    4u
#define FW_PAIR_STATE_LEN  14u

typedef enum {
    FW_REPLY_RECEIVING  = 0,   /* send from offset `next` */
    /* 1..4 = refused, the fw_check_t reason */
    FW_REPLY_BUSY       = 5,   /* cannot take an update now (e.g. a valve is moving) */
    FW_REPLY_IMAGE_OK   = 6,   /* verified and installed: restarting into it */
    FW_REPLY_IMAGE_BAD  = 7,   /* every byte arrived, the hash does not match */
    FW_REPLY_FLASH_ERR  = 8,   /* writing the spare slot failed */
} fw_reply_code_t;

typedef enum {
    FW_REPORT_CONFIRMED  = 0,  /* running the new image, and it passed its checks */
    FW_REPORT_ROLLED_BACK = 1, /* the new image failed its checks: back on the old */
} fw_report_state_t;

typedef struct {
    uint8_t  role;
    uint32_t xfer;
    uint32_t offset;
    const uint8_t *data;       /* points into the frame */
    uint32_t len;
} fw_chunk_t;

typedef struct {
    uint8_t  role;
    uint32_t xfer;
    uint8_t  code;
    uint32_t next;
} fw_reply_t;

typedef struct {
    uint8_t role;
    uint8_t ver_major;
    uint8_t ver_minor;
    uint8_t state;
} fw_report_t;

typedef enum {
    FW_NET_ON  = 1,
    FW_NET_OFF = 2,
} fw_net_action_t;

typedef struct {
    uint8_t role;              /* who asks, for the hub's log */
    uint8_t action;            /* fw_net_action_t */
} fw_net_cmd_t;

typedef struct {
    bool     on;
    bool     busy;             /* an upload is running */
    uint16_t minutes_left;     /* 0 when off */
} fw_net_state_t;

typedef enum {
    FW_PAIR_OPEN   = 1,        /* let one phone or laptop pair in the next 2 minutes */
    FW_PAIR_CANCEL = 2,
    FW_PAIR_FORGET = 3,        /* erase every bond (main_cabinet's FORGET ALL) */
} fw_pair_action_t;

typedef struct {
    uint8_t  role;             /* who asks, for the hub's log */
    uint8_t  action;           /* fw_pair_action_t */
    uint16_t req;              /* a request is resent until PAIR_STATE echoes its id */
} fw_pair_cmd_t;

typedef enum {
    FW_PAIR_IDLE      = 0,
    FW_PAIR_WAITING   = 1,     /* window open, no device has asked yet */
    FW_PAIR_CODE      = 2,     /* a device asked: show the code */
    FW_PAIR_PAIRED    = 3,
    FW_PAIR_FAILED    = 4,     /* wrong code, or the device gave up */
    FW_PAIR_TIMED_OUT = 5,
    FW_PAIR_FULL      = 6,     /* every bond slot is taken: FORGET ALL first */
} fw_pair_state_code_t;
#define FW_PAIR_STATE_LAST FW_PAIR_FULL

typedef struct {
    uint8_t  state;            /* fw_pair_state_code_t */
    uint8_t  secs_left;        /* of the window, 0 outside it */
    uint8_t  count;            /* bonded devices */
    uint8_t  max;              /* bond slots */
    uint16_t req;              /* last PAIR_CMD id handled */
    uint32_t nonce;            /* new for each pairing; keys the code's encryption */
    uint32_t code_enc;         /* the 6-digit code, encrypted; 0 unless state is CODE */
} fw_pair_state_t;

/*
 * The pairing code crosses the ESP-NOW radio, which is signed but not
 * encrypted, so it is XORed with a keystream in the same way as image pieces:
 *   ks = HMAC-SHA256(ckey, "firefly-pair-code" || nonce LE), first 4 bytes LE.
 * The same call encrypts and decrypts. ckey is fw_crypt_key()'s.
 */
uint32_t fw_pair_code_crypt(const uint8_t ckey[FW_CRYPT_KEY_LEN], uint32_t nonce, uint32_t code);

/* Encoders return the payload length written (out must hold the maximum). */
uint32_t fw_wire_chunk(uint8_t role, uint32_t xfer, uint32_t offset, const uint8_t *data,
                       uint32_t len, uint8_t out[FW_CHUNK_MAX_LEN]);
uint32_t fw_wire_reply(const fw_reply_t *r, uint8_t out[FW_REPLY_LEN]);
uint32_t fw_wire_report(const fw_report_t *r, uint8_t out[FW_REPORT_LEN]);
uint32_t fw_wire_net_cmd(const fw_net_cmd_t *c, uint8_t out[FW_NET_CMD_LEN]);
uint32_t fw_wire_net_state(const fw_net_state_t *s, uint8_t out[FW_NET_STATE_LEN]);
uint32_t fw_wire_pair_cmd(const fw_pair_cmd_t *c, uint8_t out[FW_PAIR_CMD_LEN]);
uint32_t fw_wire_pair_state(const fw_pair_state_t *s, uint8_t out[FW_PAIR_STATE_LEN]);
/* Decoders: false unless the length is exactly right for the content. */
bool fw_wire_read_chunk(const uint8_t *p, uint32_t len, fw_chunk_t *c);
bool fw_wire_read_reply(const uint8_t *p, uint32_t len, fw_reply_t *r);
bool fw_wire_read_report(const uint8_t *p, uint32_t len, fw_report_t *r);
bool fw_wire_read_net_cmd(const uint8_t *p, uint32_t len, fw_net_cmd_t *c);
bool fw_wire_read_net_state(const uint8_t *p, uint32_t len, fw_net_state_t *s);
bool fw_wire_read_pair_cmd(const uint8_t *p, uint32_t len, fw_pair_cmd_t *c);
bool fw_wire_read_pair_state(const uint8_t *p, uint32_t len, fw_pair_state_t *s);

/* -------------------------------------------------------------- window -- */

#define FW_WINDOW_MAX_MS  (60u * 60u * 1000u)   /* on for at most an hour (a button or USB)... */
#define FW_WINDOW_IDLE_MS (15u * 60u * 1000u)   /* ...or 15 min after the last upload */

typedef struct {
    bool     on;
    bool     busy;          /* an upload is running: never cut it off */
    bool     uploaded;
    uint32_t on_ms;
    uint32_t last_upload_ms;
    uint32_t max_ms;        /* this opening's limit; 0 = FW_WINDOW_MAX_MS */
} fw_window_t;

/* Turn on for max_ms (0 = FW_WINDOW_MAX_MS), restarting the clock if already
 * on: the hub's power-up window, or a USB command. */
void fw_window_open(fw_window_t *w, uint32_t now_ms, uint32_t max_ms);
/* Turn off now, unless an upload is running (then it closes when it ends). */
void fw_window_close(fw_window_t *w);

/* The panel's hold or the hub's button: on if off, off if on. */
void fw_window_toggle(fw_window_t *w, uint32_t now_ms);
/* An upload started (busy = true) or ended (busy = false). */
void fw_window_upload(fw_window_t *w, bool busy, uint32_t now_ms);
/* Also turns the window off once a limit has passed. */
bool fw_window_is_open(fw_window_t *w, uint32_t now_ms);
/* Whole minutes left, rounded up, for the panel header; 0 when off. */
uint32_t fw_window_minutes_left(fw_window_t *w, uint32_t now_ms);

#ifdef __cplusplus
}
#endif
