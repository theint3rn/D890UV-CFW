/* Host test builds: the SCT3288 hardware vocoder is not available (voice.c falls back to the sine test codec). */
#include "voc_sct.h"
bool sct_voc_available(void) { return false; }
const char *sct_voc_prodid(void) { return ""; }
bool sct_voc_encode(int rate, const int16_t pcm[160], uint8_t *bits, int *nbits) { (void)rate; (void)pcm; (void)bits; (void)nbits; return false; }
bool sct_voc_decode(int rate, const uint8_t *bits, int nbits, int16_t pcm[160]) { (void)rate; (void)bits; (void)nbits; (void)pcm; return false; }
bool sct_async_busy(void) { return false; }
bool sct_async_encode(int rate, const int16_t pcm[160], sct_async_cb cb) { (void)rate; (void)pcm; (void)cb; return false; }
bool sct_async_decode(int rate, const uint8_t *bits, int nbits, sct_async_cb cb) { (void)rate; (void)bits; (void)nbits; (void)cb; return false; }
/* SCT3288 session API (hal/voc_sct.c) and app hooks the newer glue / voice.c call: no chip on the host */
#include "voc_sct.h"
volatile uint8_t g_sct_force, g_sct_tap;
void sct_set_sinks(sct_chan_cb chan, sct_pcm_cb pcm) { (void)chan; (void)pcm; }
void sct_poll(void) { }
bool sct_chip_ok(void) { return false; }
bool sct_can(sct_sess_t s) { (void)s; return false; }
void sct_session(sct_sess_t s) { (void)s; }
sct_sess_t sct_session_now(void) { return SCT_OFF; }
bool sct_want_chan(void) { return false; }
bool sct_put_chan(const uint8_t d[36]) { (void)d; return false; }
bool sct_want_pcm(void) { return false; }
bool sct_put_pcm(const int16_t pcm[160]) { (void)pcm; return false; }
bool sct_raw49(void) { return false; }
void sct_note_format(int fec_errs, const uint8_t f[9]) { (void)fec_errs; (void)f; }
bool sct_ext_available(void) { return false; }
uint8_t stockdlg_alias_format(void) { return 0; }
bool dmr_tx_emergency(void) { return false; }
void dmr_rx_emergency(uint32_t src, uint32_t dst) { (void)src; (void)dst; }
/* GPS (app/gps.c, USART2 NMEA) is not linked on the host: no receiver, so M17 GNSS META (proto_m17.c) sends none */
#include "gps.h"
bool gps_present(void) { return false; }
const gps_fix_t *gps_fix(void) { static gps_fix_t f; return &f; }
