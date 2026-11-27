/*
 * lookout_packets.h — Ahmad. The C version of the packet formats in design doc section 5.
 * Used by net (header checks) and link (building and reading packets).
 *
 * __attribute__((packed)) removes all padding, so the structs have exactly the byte layout
 * of the doc. The ESP32 is little-endian, like the packets, so fields can be used directly.
 */
#pragma once
#include <stdint.h>

#define LK_MAGIC_0              'L'
#define LK_MAGIC_1              'K'
#define LK_TYPE_CONTROLLER      1   /* controller -> game */
#define LK_TYPE_GAME            2   /* game -> controller */
#define LK_VERSION              1

#define LK_GAME_PORT            4210  /* Unity listens here */
#define LK_CONTROLLER_PORT      4211  /* ESP32 listens (and sends from) here */

#define LK_STATUS_RFID_OK       0x01  /* status bit 0 */
#define LK_STATUS_INPUTS_OK     0x02  /* status bit 1 */

#define LK_STATE_RUNNING        1     /* game_state: 0 menu, 1 running, 2 paused, 3 ended */

/* Common header, 8 bytes */
typedef struct __attribute__((packed)) {
    uint8_t  magic[2];      /* 'L', 'K' */
    uint8_t  type;          /* LK_TYPE_* */
    uint8_t  version;       /* LK_VERSION */
    uint32_t seq;           /* +1 per packet sent by that side */
} lk_header_t;

/* Type 1: controller -> game, 22 bytes, 50 Hz */
typedef struct __attribute__((packed)) {
    lk_header_t h;
    uint32_t t_ms;          /* ESP32 time in ms, echoed back for latency */
    uint16_t pan;           /* 0–1000 */
    uint16_t zoom;          /* 0–1000 */
    uint16_t radio;         /* 0–1000 */
    uint8_t  pause_count;   /* +1 per debounced press */
    uint8_t  card_count;    /* +1 per new card tap */
    uint8_t  card_type;     /* card of the latest tap */
    uint8_t  status;        /* LK_STATUS_* bits */
} lk_controller_pkt_t;

/* Type 2: game -> controller, 19 bytes, 20 Hz */
typedef struct __attribute__((packed)) {
    lk_header_t h;
    uint32_t echo_t_ms;     /* latest t_ms Unity received */
    int8_t   wind;          /* −100..100 */
    uint8_t  strength;      /* 0–5 */
    uint8_t  static_level;  /* 0–100 */
    uint8_t  cue_count;     /* +1 per new cue */
    uint8_t  cue_id;        /* 1 sent, 2 denied, 3 fire out, 4 failed */
    uint8_t  alarm;         /* 0 off, 1 on */
    uint8_t  game_state;    /* 0 menu, 1 running, 2 paused, 3 ended */
} lk_game_pkt_t;

/* If someone edits a struct by mistake, the build fails here instead of on the wire. */
_Static_assert(sizeof(lk_header_t) == 8, "header must be 8 bytes");
_Static_assert(sizeof(lk_controller_pkt_t) == 22, "type-1 packet must be 22 bytes");
_Static_assert(sizeof(lk_game_pkt_t) == 19, "type-2 packet must be 19 bytes");
