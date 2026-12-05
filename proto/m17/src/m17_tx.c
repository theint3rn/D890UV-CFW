/*
 * m17_tx.c - M17 transmitter: preamble + LSF, stream frames with LICH and META text rotation (META changes only at
 * superframe boundaries), packet frames, EoT.
 */
#include <string.h>

#include "m17.h"

static size_t frame(uint16_t sync, const uint8_t bits[M17_PAYLOAD_BITS], uint8_t *syms)
{
    m17_sync_syms(sync, syms);
    m17_bits_to_syms(bits, syms + 8);
    return M17_FRAME_SYMS;
}

static bool text_meta(const m17_tx_t *tx)
{
    uint16_t t = (uint16_t)((tx->lsf[12] << 8) | tx->lsf[13]);
    return tx->text_blocks && m17_type_et(t) == M17_ET_NONE && m17_type_es(t) == M17_META_TEXT;
}

static void put_meta(m17_tx_t *tx, const uint8_t meta[M17_META_BYTES])
{
    memcpy(tx->lsf + 14, meta, M17_META_BYTES);
    uint16_t c = m17_crc(tx->lsf, 28);
    tx->lsf[28] = (uint8_t)(c >> 8);
    tx->lsf[29] = (uint8_t)c;
}

static void put_text_block(m17_tx_t *tx)
{
    uint8_t meta[M17_META_BYTES];
    m17_meta_text_block(tx->text, tx->text_blk, meta);
    put_meta(tx, meta);
}

void m17_tx_set_meta(m17_tx_t *tx, const uint8_t meta[M17_META_BYTES])
{
    memcpy(tx->meta_next, meta, M17_META_BYTES);
    tx->meta_pending = true;
}

void m17_tx_set_text(m17_tx_t *tx, const char *text)
{
    size_t n = 0;
    while (text && n < 52 && text[n]) /* the text may fill 52 bytes without a NUL */
        n++;
    memcpy(tx->text, text ? text : "", n);
    tx->text[n] = '\0';
    tx->text_blocks = (uint8_t)m17_meta_text_blocks(tx->text);
    tx->text_blk = 0;
}

size_t m17_tx_start(m17_tx_t *tx, const m17_lsf_t *lsf, uint8_t *syms)
{
    uint8_t bits[M17_PAYLOAD_BITS];
    m17_lsf_pack(lsf, tx->lsf);
    tx->fn = 0;
    tx->lich_cnt = 0;
    tx->text_blk = 0;
    tx->meta_pending = false;
    if (text_meta(tx))
        put_text_block(tx);
    /* preamble: +3 -3 ... (the LSF sync starts with +3, so the preamble ends with -3) */
    for (unsigned i = 0; i < M17_PREAMBLE_SYMS; i++)
        syms[i] = (uint8_t)((i & 1u) ? 3u : 1u);
    m17_lsf_encode(tx->lsf, bits);
    return M17_PREAMBLE_SYMS + frame(M17_SYNC_LSF, bits, syms + M17_PREAMBLE_SYMS);
}

size_t m17_tx_stream(m17_tx_t *tx, const uint8_t payload[16], bool last, uint8_t syms[M17_FRAME_SYMS])
{
    uint8_t lich[6], bits[M17_PAYLOAD_BITS];
    m17_lich_make(tx->lsf, tx->lich_cnt, lich);
    m17_stream_encode(lich, (uint16_t)(tx->fn | (last ? 0x8000u : 0u)), payload, bits);
    tx->fn = (uint16_t)((tx->fn + 1u) & 0x7FFFu);
    if (++tx->lich_cnt >= 6) {
        tx->lich_cnt = 0;
        if (text_meta(tx)) { /* next superframe carries the next text block */
            tx->text_blk = (uint8_t)((tx->text_blk + 1u) % tx->text_blocks);
            put_text_block(tx);
        } else if (tx->meta_pending) {
            put_meta(tx, tx->meta_next);
            tx->meta_pending = false;
        }
    }
    return frame(M17_SYNC_STREAM, bits, syms);
}

size_t m17_tx_eot(uint8_t syms[M17_EOT_SYMS])
{
    for (unsigned i = 0; i < M17_EOT_SYMS; i += 8)
        m17_sync_syms(M17_EOT_WORD, syms + i);
    return M17_EOT_SYMS;
}

unsigned m17_tx_packet_frames(size_t len)
{
    if (len > M17_PACKET_MAX - 2u)
        len = M17_PACKET_MAX - 2u;
    return (unsigned)((len + 2u + 24u) / 25u);
}

size_t m17_tx_packet(const uint8_t *data, size_t len, unsigned k, uint8_t syms[M17_FRAME_SYMS])
{
    if (len > M17_PACKET_MAX - 2u)
        len = M17_PACKET_MAX - 2u;
    unsigned nf = m17_tx_packet_frames(len);
    if (k >= nf)
        return 0;
    uint16_t crc = m17_crc(data, len);
    size_t total = len + 2u, off = 25u * k;
    uint8_t chunk[25], bits[M17_PAYLOAD_BITS], meta;
    memset(chunk, 0, sizeof chunk);
    size_t nb = total - off < 25u ? total - off : 25u;
    for (size_t i = 0; i < nb; i++) {
        size_t j = off + i;
        chunk[i] = j < len ? data[j] : (j == len ? (uint8_t)(crc >> 8) : (uint8_t)crc);
    }
    if (k + 1u == nf)
        meta = (uint8_t)(0x80u | (nb << 2));
    else
        meta = (uint8_t)(k << 2);
    m17_packet_encode(chunk, meta, bits);
    return frame(M17_SYNC_PACKET, bits, syms);
}
