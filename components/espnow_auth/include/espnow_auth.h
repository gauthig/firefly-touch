/*
 * espnow_auth — signed ESP-NOW frames on one shared network key (epic #98).
 *
 * Pure C, no ESP dependencies: host-tested in host_test/, compiled straight
 * into the simulator, and identical on every chip.
 *
 * Why signing rather than ESP-NOW's own encryption: ESP-NOW encrypts per
 * peer, so every receiver must be told every sender's MAC in advance. With
 * one network key and a tag on every frame, a receiver accepts anything that
 * verifies, from any address -- a new light or valve panel needs only the
 * key, never a gateway reconfiguration -- and a neighbouring rig running this
 * same public code is isolated by its different key.
 *
 * Frames are authenticated, NOT encrypted: anyone in range can read "light
 * 25 on", but nobody without the key can send a command or fake a reading.
 *
 * Wire format (all signed frames are broadcast):
 *
 *   [0]      ESPNOW_AUTH_MARKER (0xA1) -- marker + format version
 *   [1]      inner type (ESPNOW_FRAME_* in espnow_link.c, or HELLO)
 *   [2..5]   sender counter, u32 little-endian, never goes backwards
 *   [6..n)   payload, that type's struct
 *   [n..n+8) tag = HMAC-SHA256(key, sender_mac || bytes[0..n)) truncated
 *
 * The sender MAC is covered by the tag but not sent (the radio supplies it),
 * so a frame cannot be re-attributed to another node.
 *
 * ⚠️ THE KEY NEVER GOES IN GIT. The committed Kconfig default is a public
 * test value; a real key lives only in each device's gitignored sdkconfig
 * and in DEVICES.local.md. See docs/FLASHING.md -> Local machine setup.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ESPNOW_AUTH_MARKER       0xA1u
#define ESPNOW_AUTH_KEY_LEN      32u
#define ESPNOW_AUTH_HDR_LEN      6u
#define ESPNOW_AUTH_TAG_LEN      8u
/* Big enough for a firmware-update piece (#140: 9-byte header + 192 bytes).
 * The frame stays under ESP-NOW's 250-byte limit. A node sizes its own
 * buffers (espnow_link) and drops anything longer than it expects. */
#define ESPNOW_AUTH_MAX_PAYLOAD  208u
#define ESPNOW_AUTH_OVERHEAD     (ESPNOW_AUTH_HDR_LEN + ESPNOW_AUTH_TAG_LEN)
#define ESPNOW_AUTH_MAX_FRAME    (ESPNOW_AUTH_OVERHEAD + ESPNOW_AUTH_MAX_PAYLOAD)

/* Inner type for the keep-alive every node sends every 10 s. Its only job is
 * to carry the sender's current counter, so a receiver that just rebooted can
 * judge commands against it (see the replay rules below). Payload empty. */
#define ESPNOW_AUTH_TYPE_HELLO   7u

/* Prefix that marks the public, committed test key. A node configured with
 * it works, but logs a warning: it isolates nothing. */
#define ESPNOW_AUTH_TEST_KEY_PREFIX "TEST-ONLY"

/*
 * Turns the Kconfig string into the 32-byte key. Exactly 64 hex characters
 * are taken as the raw key (the format docs/FLASHING.md tells you to
 * generate); any other non-empty string is hashed with SHA-256, which is how
 * the readable test default works. Returns false for NULL / empty.
 * *is_test (optional) is set when the string is the public test key.
 */
bool espnow_auth_parse_key(const char *str, uint8_t key[ESPNOW_AUTH_KEY_LEN], bool *is_test);

/*
 * Builds a signed frame into out[0..out_cap). Returns the frame length, or 0
 * if payload_len > ESPNOW_AUTH_MAX_PAYLOAD or out_cap is too small.
 */
size_t espnow_auth_seal(const uint8_t key[ESPNOW_AUTH_KEY_LEN], const uint8_t src_mac[6],
                        uint32_t counter, uint8_t type, const uint8_t *payload,
                        size_t payload_len, uint8_t *out, size_t out_cap);

typedef struct {
    uint8_t        type;
    uint32_t       counter;
    const uint8_t *payload;     /* points into the frame passed to open() */
    size_t         payload_len;
} espnow_auth_msg_t;

/*
 * Verifies a received frame against the key and the MAC the radio reported.
 * True and fills *out only if the marker, length and tag are all right; the
 * tag comparison is constant-time. Says nothing about freshness -- run the
 * replay check on the result before acting on it.
 */
bool espnow_auth_open(const uint8_t key[ESPNOW_AUTH_KEY_LEN], const uint8_t src_mac[6],
                      const uint8_t *frame, size_t len, espnow_auth_msg_t *out);

/* ------------------------------------------------------------ replay --- */
/*
 * Rules, per sender MAC, learned as senders appear (nothing to configure):
 *
 *  - Any frame must carry a counter strictly greater than the last one
 *    accepted from that sender. Copies and older recordings are dropped.
 *  - A read-only frame (HELLO, status, telemetry) is accepted on first
 *    sight and SYNCS the sender: its counter becomes the reference.
 *  - An ACTUATING frame (dimmer / thermostat / valve command) is accepted
 *    only from a sender synced within ESPNOW_AUTH_SYNC_WINDOW_MS. Every node
 *    HELLOs every 10 s, so a live sender always is. This is what stops an
 *    old recorded command from being replayed into a receiver that has just
 *    rebooted and forgotten the counters: until the sender's live HELLO
 *    arrives, nothing actuates; after it, the recording's counter is too old.
 *  - An actuating frame never syncs on its own, so a string of rejected
 *    recordings cannot bootstrap itself into acceptance.
 *
 * Known limit, accepted: an attacker who replays an old HELLO into a
 * receiver in the first seconds after it reboots, before the real sender's
 * next HELLO, and then a command recorded after that HELLO, could actuate
 * once. That needs a recording, a reboot and timing all together; the
 * valve node's own interlocks still bound what a valve command can do.
 */
#define ESPNOW_AUTH_MAX_PEERS      32u
#define ESPNOW_AUTH_SYNC_WINDOW_MS 30000u

typedef enum {
    ESPNOW_AUTH_ACCEPT   = 0,
    ESPNOW_AUTH_REPLAY   = 1,   /* counter not newer than the last accepted */
    ESPNOW_AUTH_UNSYNCED = 2,   /* actuating frame from an unknown/stale sender */
} espnow_auth_verdict_t;

typedef struct {
    bool     used;
    uint8_t  mac[6];
    uint32_t last_counter;
    uint32_t synced_ms;         /* last read-only frame accepted */
    uint32_t seen_ms;           /* last frame accepted of any kind; for eviction */
} espnow_auth_peer_t;

typedef struct {
    espnow_auth_peer_t peers[ESPNOW_AUTH_MAX_PEERS];
} espnow_auth_replay_t;

void espnow_auth_replay_init(espnow_auth_replay_t *r);

/* Judges one verified frame and, if accepted, records it. now_ms is any
 * monotonic millisecond clock (wraps safely). */
espnow_auth_verdict_t espnow_auth_replay_check(espnow_auth_replay_t *r, const uint8_t mac[6],
                                               uint32_t counter, bool actuating,
                                               uint32_t now_ms);

#ifdef __cplusplus
}
#endif
