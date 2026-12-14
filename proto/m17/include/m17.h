/*
 * m17.h - M17 protocol layer (air interface, data link, stream + packet application layer).
 *
 * Written from the M17 Protocol Specification rev 2.1.1 (github.com/M17-Project/M17_spec, commit 9ae2874,
 * 19 Nov 2026). Portable C11, no malloc, all state in caller-owned structs, no hardware access.
 *
 * Symbols are dibits, one per byte, value 0..3, MSB of the dibit sent first. Mapping (spec table 2.1, the same as
 * the cfw modem standard): 01 -> +3, 00 -> +1, 10 -> -1, 11 -> -3. One frame = 8 sync symbols + 184 payload
 * symbols = 192 symbols = 40 ms at 4800 sym/s.
 *
 * Voice payload is opaque here: 128 bits per stream frame (Codec 2 3200: two 64-bit frames; 1600: 64 bits speech
 * + 64 bits data). The codec lives in cfw/voc/codec2.
 */
#ifndef M17_H
#define M17_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define M17_SPEC_VERSION      "2.1.1"
#define M17_FRAME_SYMS        192u
#define M17_SYNC_SYMS         8u
#define M17_PAYLOAD_BITS      368u
#define M17_PREAMBLE_SYMS     192u
#define M17_EOT_SYMS          192u

/* Sync bursts (16 bits = 8 symbols), spec table "Frame specific sync bursts" */
#define M17_SYNC_LSF          0x55F7u
#define M17_SYNC_BERT         0xDF55u
#define M17_SYNC_STREAM       0xFF5Du
#define M17_SYNC_PACKET       0x75FFu
#define M17_EOT_WORD          0x555Du   /* repeated for 192 symbols */

/* ---- LSF ---------------------------------------------------------------------------------------- */

#define M17_LSF_BYTES         30u       /* DST 6, SRC 6, TYPE 2, META 14, CRC 2 */
#define M17_META_BYTES        14u

/* TYPE field (16 bit, big endian): bit 0 packet(0)/stream(1), bits 1-2 data type, 3-4 encryption type,
 * 5-6 encryption subtype (= META type when unencrypted), 7-10 CAN, 11 signed stream, 12-15 reserved. */
#define M17_TYPE_STREAM       0x0001u
#define M17_DT_DATA           1u
#define M17_DT_VOICE          2u        /* Codec 2 3200 */
#define M17_DT_VOICE_DATA     3u        /* Codec 2 1600 + 64 bit data */
#define M17_ET_NONE           0u
#define M17_ET_SCRAMBLER      1u
#define M17_ET_AES            2u
#define M17_META_TEXT         0u
#define M17_META_GNSS         1u
#define M17_META_EXT_CALL     2u

static inline uint16_t m17_type_make(bool stream, unsigned dt, unsigned et, unsigned es, unsigned can)
{
    return (uint16_t)((stream ? 1u : 0u) | ((dt & 3u) << 1) | ((et & 3u) << 3) | ((es & 3u) << 5) |
                      ((can & 15u) << 7));
}
static inline bool     m17_type_stream(uint16_t t) { return t & 1u; }
static inline unsigned m17_type_dt(uint16_t t) { return (t >> 1) & 3u; }
static inline unsigned m17_type_et(uint16_t t) { return (t >> 3) & 3u; }
static inline unsigned m17_type_es(uint16_t t) { return (t >> 5) & 3u; }
static inline unsigned m17_type_can(uint16_t t) { return (t >> 7) & 15u; }
static inline bool     m17_type_signed(uint16_t t) { return (t >> 11) & 1u; }

typedef struct {
    uint8_t  dst[6];
    uint8_t  src[6];
    uint16_t type;
    uint8_t  meta[M17_META_BYTES];
} m17_lsf_t;

/* CRC: poly 0x5935, init 0xFFFF, MSB first, no reflection, no final XOR. */
uint16_t m17_crc(const uint8_t *data, size_t len);
void m17_lsf_pack(const m17_lsf_t *l, uint8_t out[M17_LSF_BYTES]);           /* computes the CRC */
bool m17_lsf_unpack(const uint8_t in[M17_LSF_BYTES], m17_lsf_t *l);          /* true = CRC ok */

/* ---- addresses ----------------------------------------------------------------------------------- */

/* Base-40 address encoding (spec appendix "Address Encoding"). Up to 9 characters, A-Z a-z 0-9 - / . and space.
 * "@ALL" (or "#ALL") gives the BROADCAST address FF FF FF FF FF FF. */
void m17_addr_encode(const char *call, uint8_t out[6]);
/* Decode to a NUL terminated string (out >= 10 bytes). BROADCAST -> "@ALL", 0 -> "", undecodable -> "#XXXXXXXXXXXX"
 * needs 14 bytes; cap = size of out. */
void m17_addr_decode(const uint8_t in[6], char *out, size_t cap);
bool m17_addr_is_broadcast(const uint8_t a[6]);

/* ---- FEC building blocks (exposed for tests) ----------------------------------------------------- */

extern const uint8_t M17_RAND[46];   /* randomizer sequence */
uint16_t m17_qpp(uint16_t i);        /* interleaver pi(i) = (45 i + 92 i^2) mod 368 (self-inverse) */
uint32_t m17_golay24_encode(uint16_t data12);
int      m17_golay24_decode(uint32_t word24, int *nerr);   /* data or -1 (> 3 errors) */
/* Rate 1/2 K=5 code G1 = 1+D^3+D^4, G2 = 1+D+D^2+D^4: n input bits (caller adds the 4 flush zeros) -> 2n */
void m17_conv_encode(const uint8_t *in, size_t n, uint8_t *out);
/* Puncture 2n coded bits with pattern p (len plen, 1 = keep); returns bits kept. */
size_t m17_puncture(const uint8_t *in, size_t n, const uint8_t *p, size_t plen, uint8_t *out);
/* Soft Viterbi over punctured input: soft values 0..255 (0 = sure 0, 255 = sure 1, 128 = erasure). n_steps input
 * bits (flush included), returns corrected-bit metric estimate or -1. Max 244 steps. */
int m17_viterbi_punct(const uint8_t *soft, size_t nsoft, const uint8_t *p, size_t plen, size_t n_steps,
                      uint8_t *out);
/* expected code bits (G1 << 1 | G2) per encoder register value 0..31 (used by the Viterbi) */
extern const uint8_t m17_vit_out[32];
extern const uint8_t M17_P1[61];
extern const uint8_t M17_P2[12];
extern const uint8_t M17_P3[8];

/* ---- frame level encode / decode (368 payload bits <-> contents) ---------------------------------- */

/* LSF: 30 bytes -> 368 type-4 bits (not randomized) */
void m17_lsf_encode(const uint8_t lsf[M17_LSF_BYTES], uint8_t bits[M17_PAYLOAD_BITS]);
int  m17_lsf_decode(const uint8_t soft[M17_PAYLOAD_BITS], uint8_t lsf[M17_LSF_BYTES]);  /* soft bits; ret metric */

/* Stream frame: LICH (6 bytes: 40-bit LSF chunk + counter) + FN + 16 payload bytes */
void m17_stream_encode(const uint8_t lich[6], uint16_t fn, const uint8_t payload[16], uint8_t bits[M17_PAYLOAD_BITS]);
/* returns false if the LICH failed (Golay); lich_ok tells which; payload always decoded */
bool m17_stream_decode(const uint8_t soft[M17_PAYLOAD_BITS], uint8_t lich[6], uint16_t *fn, uint8_t payload[16],
                       int *metric);
void m17_lich_make(const uint8_t lsf[M17_LSF_BYTES], unsigned cnt, uint8_t lich[6]);

/* Packet frame: 25 data bytes + metadata byte (bit 7 EOF, bits 6..2 counter / byte count) */
void m17_packet_encode(const uint8_t chunk[25], uint8_t meta, uint8_t bits[M17_PAYLOAD_BITS]);
int  m17_packet_decode(const uint8_t soft[M17_PAYLOAD_BITS], uint8_t chunk[25], uint8_t *meta);

/* Payload bits <-> dibits with randomizer, plus sync/preamble/EoT helpers */
void m17_bits_to_syms(const uint8_t bits[M17_PAYLOAD_BITS], uint8_t syms[184]);   /* randomizes */
void m17_syms_to_soft(const uint8_t syms[184], const int8_t *conf, uint8_t soft[M17_PAYLOAD_BITS]); /* derandomizes */
void m17_sync_syms(uint16_t word, uint8_t syms[8]);

/* ---- META helpers ---------------------------------------------------------------------------------- */

/* Text Data: up to 52 bytes in up to 4 blocks of 13 bytes. Builds block `blk` (0..3) for `text`; returns false if
 * the text has no such block. Control byte: high nibble = bitmap of blocks in the message, low = this block. */
bool m17_meta_text_block(const char *text, unsigned blk, uint8_t meta[M17_META_BYTES]);
unsigned m17_meta_text_blocks(const char *text);
typedef struct {
    char    text[53];
    uint8_t have;     /* bitmap of received blocks */
    uint8_t want;     /* bitmap announced */
} m17_text_rx_t;
/* Feed a META (type text); returns true when the message is complete (text valid). */
bool m17_meta_text_feed(m17_text_rx_t *t, const uint8_t meta[M17_META_BYTES]);

typedef struct {
    uint8_t  source, station;   /* data source 0..15, station type 0..15 */
    uint8_t  valid;             /* bit 3 lat/lon, 2 altitude, 1 velocity (speed+bearing), 0 radius */
    uint8_t  radius_log2;
    uint16_t bearing;           /* degrees 0..359 */
    int32_t  lat, lon;          /* raw 24-bit two's complement fractions of 90 / 180 degrees */
    uint16_t alt;               /* raw: 0.5 m steps, offset -500 m */
    uint16_t speed;             /* raw: 0.5 km/h steps */
} m17_gnss_t;
void m17_meta_gnss_pack(const m17_gnss_t *g, uint8_t meta[M17_META_BYTES]);
void m17_meta_gnss_unpack(const uint8_t meta[M17_META_BYTES], m17_gnss_t *g);

/* ---- receiver ------------------------------------------------------------------------------------- */

typedef enum {
    M17_EV_LSF = 1,       /* LSF received (from the LSF frame, or rebuilt from 6 LICH chunks) */
    M17_EV_STREAM_START,  /* stream frame seen (also late entry without LSF yet) */
    M17_EV_TEXT,          /* META text message complete */
    M17_EV_GNSS,          /* META GNSS data (new or changed) */
    M17_EV_PACKET,        /* packet complete: data, len (CRC stripped), crc_ok */
    M17_EV_END,           /* EoT, or the stream frame with FN bit 15 */
    M17_EV_LOST,          /* sync lost */
} m17_event_type_t;

typedef struct {
    m17_event_type_t type;
    m17_lsf_t lsf;          /* LSF, STREAM_START (if known), PACKET */
    bool lsf_ok;            /* CRC ok */
    bool from_lich;         /* LSF rebuilt from LICH (late entry) */
    const uint8_t *data;    /* PACKET: payload; TEXT: text */
    size_t len;
    bool crc_ok;            /* PACKET CRC */
    m17_gnss_t gnss;
} m17_event_t;

typedef struct {
    /* 128 stream payload bits of one frame (opaque), fn = frame number without the end bit */
    void (*stream)(void *user, const uint8_t payload[16], uint16_t fn, int metric);
    void (*event)(void *user, const m17_event_t *ev);
} m17_rx_cb_t;

typedef enum { M17_RX_SEARCH = 0, M17_RX_FRAME, M17_RX_SYNC } m17_rx_state_t;

#define M17_PACKET_MAX 825u   /* 823 data + 2 CRC */

typedef struct {
    const m17_rx_cb_t *cb;
    void *user;
    m17_rx_state_t state;
    uint32_t sr;            /* last 16 symbols, 2 bits each, newest low */
    uint16_t n;
    uint16_t sync;          /* sync word of the frame being collected */
    uint8_t  syms[184];
    int8_t   conf[184];
    uint8_t  miss;
    uint8_t  max_miss;      /* frames without sync before LOST (default 3) */
    uint8_t  max_search_err;/* preamble+LSF search: total bit errors allowed over 32 = this + 5 (sync itself <= 1) */
    /* stream */
    bool     in_stream;
    bool     have_lsf;
    m17_lsf_t lsf;
    uint8_t  lich_lsf[M17_LSF_BYTES];
    uint8_t  lich_have;     /* bitmap of the 6 chunks */
    uint16_t last_fn;
    m17_text_rx_t text;
    char     last_text[53];
    uint8_t  last_meta[M17_META_BYTES];
    /* packet */
    uint8_t  pkt[M17_PACKET_MAX + 25];
    uint16_t pkt_len;
    uint8_t  pkt_next;      /* expected frame counter */
    bool     pkt_bad;
} m17_rx_t;

void m17_rx_init(m17_rx_t *rx, const m17_rx_cb_t *cb, void *user);
void m17_rx_reset(m17_rx_t *rx);
/* conf: optional per-symbol confidence 0..127 (NULL = hard decisions) */
void m17_rx_push(m17_rx_t *rx, const uint8_t *syms, const int8_t *conf, size_t n);

/* ---- transmitter ----------------------------------------------------------------------------------- */

typedef struct {
    uint8_t  lsf[M17_LSF_BYTES];
    uint16_t fn;
    uint8_t  lich_cnt;
    /* META rotation for text (stream mode): new META only at superframe boundaries */
    char     text[53];
    uint8_t  text_blocks, text_blk;
    /* other META (GNSS): new value waiting for the next superframe boundary */
    uint8_t  meta_next[M17_META_BYTES];
    bool     meta_pending;
} m17_tx_t;

/* Preamble (+3/-3 x 96) + LSF frame: 384 symbols. */
size_t m17_tx_start(m17_tx_t *tx, const m17_lsf_t *lsf, uint8_t *syms);
/* Text to rotate through META (stream, unencrypted LSF with META type text), NULL = none; at most 52 bytes are
 * read (NUL ended or 52 long) */
void m17_tx_set_text(m17_tx_t *tx, const char *text);
/* New META bytes (e.g. GNSS) for a running stream: used from the next superframe on, so the LICH chunks of one
 * superframe always come from one LSF. Not for META text (that rotates by itself, see m17_tx_set_text). */
void m17_tx_set_meta(m17_tx_t *tx, const uint8_t meta[M17_META_BYTES]);
/* One stream frame (192 symbols); last = set FN bit 15 */
size_t m17_tx_stream(m17_tx_t *tx, const uint8_t payload[16], bool last, uint8_t syms[M17_FRAME_SYMS]);
/* EoT marker, 192 symbols */
size_t m17_tx_eot(uint8_t syms[M17_EOT_SYMS]);
/* Packet mode: data (type specifier included by the caller, e.g. 0x05 + text + NUL), len <= 823.
 * Frame k (0..n-1) of the packet after m17_tx_start(); returns 0 when k is past the end. */
unsigned m17_tx_packet_frames(size_t len);
size_t m17_tx_packet(const uint8_t *data, size_t len, unsigned k, uint8_t syms[M17_FRAME_SYMS]);

#ifdef __cplusplus
}
#endif
#endif
