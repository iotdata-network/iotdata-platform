#ifndef IOTDATA_NODE_DIAGNOSTICS_FRAME_H
#define IOTDATA_NODE_DIAGNOSTICS_FRAME_H

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------
//
// iotdata_node_diagnostics_frame.h - EVERY FRAME, off the air and onto it. Two records:
//
//     FRX   one frame received: who it says it is from, how strongly it arrived, what became of
//           it, and its bytes
//     FTX   one frame transmitted: what we sent, and whether the radio took it
//
// AN ADDITION beside iotdata_node_diagnostics.h, in the model that file describes. Include it
// after the core.
//
// WHY THE RAW BYTES ARE THE POINT. Every other diagnostic here is a node's account of itself; this
// one is the evidence. A frame that decoded to nothing, a length that disagrees with its TLVs, a
// station id that cannot exist -- none of that can be reconstructed from a counter, and all of it
// is what the last three days of findings turned out to be. The RSSI beside it is what tells a
// malformed frame (a real transmitter, a broken encoder) from a corrupted one (a weak link).
//
// AND WHY THEY ARE BOUNDED. A record is ONE LINE, at most BLACKBOX_LINE_MAX (160) bytes INCLUDING
// its tag and its clock, and blackbox_insert DROPS a line that does not fit -- counted in
// `dropped`, which nothing reads at the moment it matters. So the hex is budgeted against what is
// actually left (IOTDATA_NODE_BB_PAYLOAD_MAX in the core), the encoder truncates rather than
// overflowing, and `len` is always the WHOLE frame's length so a reader can see that it did:
// `len=100` beside 48 bytes of hex says "this frame was 100 bytes and here are the first 48".
// A node that wants the lot raises BLACKBOX_LINE_MAX and IOTDATA_NODE_DIAGNOSTICS_FRAME_RAW_MAX
// together; the static assert below refuses the combination that would silently drop records.
//
// THESE TWO TAGS ARE THE ONES TO FILTER. A sensor sends one frame a cycle and hears a handful; a
// relay hears everything in earshot and forwards much of it, so FRX at a busy site is most of the
// log. `diag filter FRX` (blackbox_filter_*) is how a node records everything else and these only
// when asked -- which is why the filter exists, and the first real user of it.
//
// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

/* How many bytes of a frame to keep. 48 fits inside one line with room for the fields beside it,
   and 48 bytes of an iotdata frame is the header plus the first two or three TLVs -- enough to see
   WHAT a frame was, which is the question a log answers. The whole frame is a packet capture, and
   that is a different instrument. */
#ifndef IOTDATA_NODE_DIAGNOSTICS_FRAME_RAW_MAX
#define IOTDATA_NODE_DIAGNOSTICS_FRAME_RAW_MAX 48u
#endif

/* The fixed fields ahead of the hex, as text: "0xFFF,65535,-32767,255,255," at their widest, and
   narrower again for TX. Measured rather than estimated, because the assert below is only worth
   having if it is right -- 27 of the 28, the station having gained a `0x` and lost a digit when it
   became hex (I.13), which nets out at +1. */
#define _IOTDATA_NODE_BB_FRAME_FIELDS_MAX 28u

_Static_assert(IOTDATA_NODE_DIAGNOSTICS_FRAME_RAW_MAX * 2u + _IOTDATA_NODE_BB_FRAME_FIELDS_MAX <= IOTDATA_NODE_BB_PAYLOAD_MAX, "IOTDATA_NODE_DIAGNOSTICS_FRAME_RAW_MAX bytes of hex plus the fields beside them do not fit one record line: "
                                                                                                                               "raise BLACKBOX_LINE_MAX as well, or lower the raw bound -- blackbox_insert DROPS an over-long line");

/* What became of a frame we heard. The ORDER is the pipeline's, so a reader can see how far a
   frame got: anything less than DECODED never reached the node layer at all. */
typedef enum {
    IOTDATA_NODE_BB_FR_HEARD = 0, /* bytes arrived, nothing has looked at them yet              */
    IOTDATA_NODE_BB_FR_MALFORMED, /* the decoder refused it                                     */
    IOTDATA_NODE_BB_FR_FILTERED,  /* the station filter refused it: policy, not corruption      */
    IOTDATA_NODE_BB_FR_FOREIGN,   /* decoded, and addressed to somebody else                   */
    IOTDATA_NODE_BB_FR_DUPLICATE, /* decoded, ours, and already seen (the down table's verdict) */
    IOTDATA_NODE_BB_FR_DECODED,   /* decoded, ours, acted on                                   */
} iotdata_node_bb_fr_result_t;

/* And of one we sent. A refusal is NOT a failure: a node that declines to transmit (no window, a
   duplicate, a radio held for someone else) has made a decision, and a log that calls that an
   error sends the next person looking for a fault. */
typedef enum {
    IOTDATA_NODE_BB_FT_SENT = 0, /* the radio took it                                           */
    IOTDATA_NODE_BB_FT_REFUSED,  /* we chose not to -- `reason` says who decided                */
    IOTDATA_NODE_BB_FT_FAILED,   /* the radio would not take it                                 */
} iotdata_node_bb_ft_result_t;

#define IOTDATA_NODE_BB_FR_NO_RSSI INT16_MIN /* nothing measured one: not the same as a weak one */

// @blackbox tag=FRX
typedef struct {
    uint16_t station;  /* as the FRAME says, not necessarily one that exists. HEX: I.13     */
    uint16_t sequence; /* likewise                                                          */
    int16_t rssi_dbm;  /* signed, and IOTDATA_NODE_BB_FR_NO_RSSI when the radio gave none    */
    uint8_t len;       /* the WHOLE frame, even when the hex below is truncated             */
    uint8_t result;    /* iotdata_node_bb_fr_result_t                                       */
    uint8_t rawlen;    /* how much of raw[] is real                                         */
    uint8_t raw[IOTDATA_NODE_DIAGNOSTICS_FRAME_RAW_MAX];
} iotdata_node_bb_frame_rx_t;

// @blackbox tag=FTX
typedef struct {
    uint16_t station; /* us: the station the frame was built as. HEX in the record: I.13   */
    uint16_t sequence;
    uint8_t len;
    uint8_t result; /* iotdata_node_bb_ft_result_t                                          */
    uint8_t reason; /* a refusal's or a failure's own code, 0 when there is nothing to say   */
    uint8_t rawlen;
    uint8_t raw[IOTDATA_NODE_DIAGNOSTICS_FRAME_RAW_MAX];
} iotdata_node_bb_frame_tx_t;

extern const blackbox_struct_config_t iotdata_node_blackbox_config_frame_rx;
extern const blackbox_struct_config_t iotdata_node_blackbox_config_frame_tx;

/* Record against any handle. `buf`/`len` are the frame as it was on the air; the copy is bounded
   here rather than at the call site, so no caller has to know the line limit. */
static inline int iotdata_node_blackbox_frame_rx(blackbox_handle_t *h, const uint16_t station, const uint16_t sequence, const int16_t rssi_dbm, const uint8_t *const buf, const size_t len, const iotdata_node_bb_fr_result_t result) {
    iotdata_node_bb_frame_rx_t r = { .station = station, .sequence = sequence, .rssi_dbm = rssi_dbm, .len = (uint8_t)((len > 255u) ? 255u : len), .result = (uint8_t)result, .rawlen = 0, .raw = { 0 } };
    if (buf) {
        r.rawlen = (uint8_t)((len > IOTDATA_NODE_DIAGNOSTICS_FRAME_RAW_MAX) ? IOTDATA_NODE_DIAGNOSTICS_FRAME_RAW_MAX : len);
        memcpy(r.raw, buf, r.rawlen);
    }
    return blackbox_insert(h, &iotdata_node_blackbox_config_frame_rx, &r);
}

static inline int iotdata_node_blackbox_frame_tx(blackbox_handle_t *h, const uint16_t station, const uint16_t sequence, const uint8_t *const buf, const size_t len, const iotdata_node_bb_ft_result_t result, const uint8_t reason) {
    iotdata_node_bb_frame_tx_t r = { .station = station, .sequence = sequence, .len = (uint8_t)((len > 255u) ? 255u : len), .result = (uint8_t)result, .reason = reason, .rawlen = 0, .raw = { 0 } };
    if (buf) {
        r.rawlen = (uint8_t)((len > IOTDATA_NODE_DIAGNOSTICS_FRAME_RAW_MAX) ? IOTDATA_NODE_DIAGNOSTICS_FRAME_RAW_MAX : len);
        memcpy(r.raw, buf, r.rawlen);
    }
    return blackbox_insert(h, &iotdata_node_blackbox_config_frame_tx, &r);
}

#if IOTDATA_NODE_DIAGNOSTICS

/* AND THE DECODED TRACE RIDES THE SAME TWO HOOKS (iotdata_node_trace.h), which is the whole reason
 * it needs no wiring of its own: these are already called on every frame in both directions on
 * every class, for the recorder's sake. A trace mounted anywhere else would be a trace with a path
 * missing, and the missing path would be whichever one was added last.
 *
 * GUARDED ON THE MODULE'S OWN MACRO, so an application that does not include it is unaffected --
 * the include-order-is-the-dependency-graph rule, the same way `diag drop` is admitted.
 *
 * AND IT RUNS EVEN WHEN THE RECORDER IS NOT READY, deliberately: `_iotdata_node_diagnostics_ready`
 * is about the blackbox having a store to write to, which has nothing to do with whether somebody
 * at a console asked to watch frames go by. Tying the two together would make the trace silently
 * dead on exactly the node whose store failed to mount -- which is a node somebody is debugging. */
static inline void iotdata_node_diagnostics_frame_rx(const uint16_t station, const uint16_t sequence, const int16_t rssi_dbm, const uint8_t *const buf, const size_t len, const iotdata_node_bb_fr_result_t result) {
    if (_iotdata_node_diagnostics_ready)
        (void)iotdata_node_blackbox_frame_rx(&_iotdata_node_diagnostics_handle, station, sequence, rssi_dbm, buf, len, result);
#ifdef IOTDATA_NODE_TRACE_H
#define IOTDATA_NODE_TRACE_HOOKED 1 /* proof, for the umbrella's static assert, that the trace was
                                       visible HERE and not merely included somewhere later */
    iotdata_node_trace_frame(_iotdata_node_trace_emit, false, station, sequence, rssi_dbm, buf, len);
#endif
}

static inline void iotdata_node_diagnostics_frame_tx(const uint16_t station, const uint16_t sequence, const uint8_t *const buf, const size_t len, const iotdata_node_bb_ft_result_t result, const uint8_t reason) {
    if (_iotdata_node_diagnostics_ready)
        (void)iotdata_node_blackbox_frame_tx(&_iotdata_node_diagnostics_handle, station, sequence, buf, len, result, reason);
#ifdef IOTDATA_NODE_TRACE_H
    iotdata_node_trace_frame(_iotdata_node_trace_emit, true, station, sequence, 0, buf, len);
#endif
}

#else /* !IOTDATA_NODE_DIAGNOSTICS -- compiled out, and every call site still type-checks */

static inline void iotdata_node_diagnostics_frame_rx(__attribute__((unused)) const uint16_t station, __attribute__((unused)) const uint16_t sequence, __attribute__((unused)) const int16_t rssi_dbm,
                                                     __attribute__((unused)) const uint8_t *const buf, __attribute__((unused)) const size_t len, __attribute__((unused)) const iotdata_node_bb_fr_result_t result) {
}
static inline void iotdata_node_diagnostics_frame_tx(__attribute__((unused)) const uint16_t station, __attribute__((unused)) const uint16_t sequence, __attribute__((unused)) const uint8_t *const buf,
                                                     __attribute__((unused)) const size_t len, __attribute__((unused)) const iotdata_node_bb_ft_result_t result, __attribute__((unused)) const uint8_t reason) {
}

#endif /* IOTDATA_NODE_DIAGNOSTICS */

// -----------------------------------------------------------------------------------------------------------------------------------------
// IMPLEMENTATION
// -----------------------------------------------------------------------------------------------------------------------------------------

#ifdef IOTDATA_NODE_BLACKBOX_IMPLEMENTATION

/* Lower case, no separators: the compact form, and the one a decoder can read back by pairs. */
static inline size_t iotdata_node_bb__hex(const uint8_t *const in, const size_t len, char *const out, const size_t outsize) {
    static const char d[] = "0123456789abcdef";
    size_t n = 0;
    for (size_t i = 0; i < len && (n + 3u) <= outsize; i++) {
        out[n++] = d[(in[i] >> 4) & 0xFu];
        out[n++] = d[in[i] & 0xFu];
    }
    if (n < outsize)
        out[n] = '\0';
    return n / 2u; /* bytes actually written, which is what the caller has to report */
}

static inline uint8_t iotdata_node_bb__unhex1(const char c) {
    if (c >= '0' && c <= '9')
        return (uint8_t)(c - '0');
    if (c >= 'a' && c <= 'f')
        return (uint8_t)(10 + c - 'a');
    if (c >= 'A' && c <= 'F')
        return (uint8_t)(10 + c - 'A');
    return 0xFFu;
}

/* Reads pairs until something that is not a pair of hex digits. A truncated last nibble ends the
   walk rather than inventing a byte from it. */
static inline uint8_t iotdata_node_bb__unhex(const char *const in, uint8_t *const out, const size_t outsize) {
    size_t n = 0;
    if (in)
        while (n < outsize) {
            const uint8_t hi = iotdata_node_bb__unhex1(in[2u * n]), lo = iotdata_node_bb__unhex1(in[2u * n + 1u]);
            if (hi == 0xFFu || lo == 0xFFu)
                break;
            out[n++] = (uint8_t)((hi << 4) | lo);
        }
    return (uint8_t)n;
}

static int iotdata_node_bb__enc_frame_rx(__attribute__((unused)) const blackbox_struct_config_t *sc, const void *data, char *out, size_t n) {
    const iotdata_node_bb_frame_rx_t *r = (const iotdata_node_bb_frame_rx_t *)data;
    char rssi[8], hex[IOTDATA_NODE_DIAGNOSTICS_FRAME_RAW_MAX * 2u + 1u];
    _IOTDATA_NODE_BB_NUM(rssi, r->rssi_dbm, IOTDATA_NODE_BB_FR_NO_RSSI);
    (void)iotdata_node_bb__hex(r->raw, r->rawlen, hex, sizeof(hex));
    return snprintf(out, n, _IOTDATA_NODE_BB_STATION_FMT ",%u,%s,%u,%u,%s", (unsigned)r->station, (unsigned)r->sequence, rssi, (unsigned)r->len, (unsigned)r->result, hex);
}
static int iotdata_node_bb__dec_frame_rx(__attribute__((unused)) const blackbox_struct_config_t *sc, const char *in, __attribute__((unused)) size_t n, void *data) {
    iotdata_node_bb_frame_rx_t *r = (iotdata_node_bb_frame_rx_t *)data;
    if (iotdata_node_bb__field_absent(iotdata_node_bb__field(in, 4)))
        return -1; /* station, sequence, len and result are never absent; the rssi and the hex may be */
    r->station = (uint16_t)iotdata_node_bb__field_station(in, 0, 0);
    r->sequence = (uint16_t)iotdata_node_bb__field_num(in, 1, 0);
    r->rssi_dbm = (int16_t)iotdata_node_bb__field_num(in, 2, IOTDATA_NODE_BB_FR_NO_RSSI);
    r->len = (uint8_t)iotdata_node_bb__field_num(in, 3, 0);
    r->result = (uint8_t)iotdata_node_bb__field_num(in, 4, IOTDATA_NODE_BB_FR_HEARD);
    r->rawlen = iotdata_node_bb__unhex(iotdata_node_bb__field(in, 5), r->raw, sizeof(r->raw));
    return 0;
}
const blackbox_struct_config_t iotdata_node_blackbox_config_frame_rx = { "FRX", iotdata_node_bb__enc_frame_rx, iotdata_node_bb__dec_frame_rx, false /* ordinary traffic, and the highest-volume type there is */ };

static int iotdata_node_bb__enc_frame_tx(__attribute__((unused)) const blackbox_struct_config_t *sc, const void *data, char *out, size_t n) {
    const iotdata_node_bb_frame_tx_t *r = (const iotdata_node_bb_frame_tx_t *)data;
    char hex[IOTDATA_NODE_DIAGNOSTICS_FRAME_RAW_MAX * 2u + 1u];
    (void)iotdata_node_bb__hex(r->raw, r->rawlen, hex, sizeof(hex));
    return snprintf(out, n, _IOTDATA_NODE_BB_STATION_FMT ",%u,%u,%u,%u,%s", (unsigned)r->station, (unsigned)r->sequence, (unsigned)r->len, (unsigned)r->result, (unsigned)r->reason, hex);
}
static int iotdata_node_bb__dec_frame_tx(__attribute__((unused)) const blackbox_struct_config_t *sc, const char *in, __attribute__((unused)) size_t n, void *data) {
    iotdata_node_bb_frame_tx_t *r = (iotdata_node_bb_frame_tx_t *)data;
    if (iotdata_node_bb__field_absent(iotdata_node_bb__field(in, 3)))
        return -1;
    r->station = (uint16_t)iotdata_node_bb__field_station(in, 0, 0);
    r->sequence = (uint16_t)iotdata_node_bb__field_num(in, 1, 0);
    r->len = (uint8_t)iotdata_node_bb__field_num(in, 2, 0);
    r->result = (uint8_t)iotdata_node_bb__field_num(in, 3, IOTDATA_NODE_BB_FT_SENT);
    r->reason = (uint8_t)iotdata_node_bb__field_num(in, 4, 0);
    r->rawlen = iotdata_node_bb__unhex(iotdata_node_bb__field(in, 5), r->raw, sizeof(r->raw));
    return 0;
}
const blackbox_struct_config_t iotdata_node_blackbox_config_frame_tx = { "FTX", iotdata_node_bb__enc_frame_tx, iotdata_node_bb__dec_frame_tx, false /* ordinary traffic */ };

#endif /* IOTDATA_NODE_BLACKBOX_IMPLEMENTATION */

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#endif /* IOTDATA_NODE_DIAGNOSTICS_FRAME_H */
