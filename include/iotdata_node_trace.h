#ifndef IOTDATA_NODE_TRACE_H
#define IOTDATA_NODE_TRACE_H

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------
//
// ONE LINE PER FRAME, DECODED -- the thing you read when you need to know what actually happened,
// in order, on both ends.
//
// WHY IT EXISTS. A bench log tells you a frame of 206 bytes went out and a hex dump of it. To
// follow one transfer you then have to decode a dozen of those by hand, on two machines, and align
// them by timestamp. That is an afternoon, and the mistakes it produces are confident ones. What is
// wanted is what a packet capture gives: a line per frame, in sequence, saying WHAT it was -- so a
// RANGES going one way and the CHUNKS coming back can be read off against each other.
//
// NOT BYTES. Bytes are already available (`d_bytes_hex_log`, the recorder) and they are not the
// problem: nobody reading a stalled transfer wants hex, they want "asked for chunks 6-29" next to
// "answered 6 of them, 12 to 17". So this decodes, and deliberately prints no payload at all.
//
// THE DECODE IS THE LIBRARY'S OWN, every bit of it -- iotdata_node_tlv_name(), the content header
// decoder, the chunk and range walkers. A trace with a private parser is a trace that tells you
// what its author believed the wire format was, which is worse than no trace: it disagrees with the
// node at exactly the moments the format is what is in question.
//
// IT HANGS OFF THE TWO HOOKS THE RECORDER ALREADY USES --
// iotdata_node_diagnostics_frame_rx/tx. Where an application calls those, a trace mounted on them
// cannot miss a path: nobody has to find and annotate their own send and receive sites, which is
// where a hand-rolled trace grows its holes.
//
// BUT AN APPLICATION HAS TO CALL THEM, AND THAT IS NOT AUTOMATIC. This comment read "those are
// called on every frame on every class" until 2026-12-14, and it was false: the GATEWAY -- the one
// node that hears everything -- called neither, so it had no FRX/FTX records and no trace at all.
// `diag-trace on` was accepted there, reported itself ON, and printed nothing for ever. An
// instrument wired to a door nobody opened, described by a comment that said the door was open.
// Fixed by calling the rx hook in iotdata_gateway_exec.h; the gateway's TX hook is still missing,
// because its single transmit seam (lora_packet_write) is defined above the platform umbrella.
//
// SO THE CHECK, BEFORE TRUSTING A TRACE ON A NEW CLASS: grep that application for
// iotdata_node_diagnostics_frame_rx. No call, no trace, and no warning of any kind.
//
// An application does have to say WHERE a line goes, once -- iotdata_node_trace_emitter().
//
// OFF BY DEFAULT AND RAM ONLY, like iotdata_node_drop.h and iotdata_node_offline.h, and for the
// same two reasons: it is verbose enough to matter on a 2400bps console, and a diagnostic left on
// by accident must not survive a reset into somebody else's run (friction P.16).
//
// A NOTE ON WHAT "FROM" MEANS. On a RECEIVED frame the station is whoever sent it. On a
// TRANSMITTED one it is US -- so a tx line's station is this node, and the line says nothing about
// who it is aimed at, because a frame on this radio is a broadcast and the TARGET lives inside the
// payload where the protocol put it. Stated because the alternative is a reader inferring a
// destination from a column that never held one.
//
// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#ifndef IOTDATA_NODE_TRACE_LINE_MAX
#define IOTDATA_NODE_TRACE_LINE_MAX 200
#endif

/* ON FROM BOOT, FOR A BENCH THAT CANNOT BE TOLD OTHERWISE. A relay has a console and a gateway has
 * its ctrl channel; a SENSOR has neither, and its only remote door is the control vocabulary, which
 * this does not yet use. So a diagnostic session on a sensor needs the switch thrown at build time.
 *
 * IT DEFAULTS TO OFF AND MUST BE SET PER BUILD, never committed on: a node that traced every frame
 * from boot would spend console bandwidth and flash on it for ever. The bench sets it the way it
 * sets NO_SLEEP_DEEP -- in the gitignored Makefile.<host>.defs, where a knob that must not ship
 * belongs. */
#ifndef IOTDATA_NODE_TRACE_DEFAULT
#define IOTDATA_NODE_TRACE_DEFAULT 0
#endif

static bool _iotdata_node_trace_on = (IOTDATA_NODE_TRACE_DEFAULT != 0);
static uint32_t _iotdata_node_trace_lines = 0u;

/* WHERE A LINE GOES, as a pointer the application sets once. NULL until it does, and a NULL emitter
 * means the trace is inert however loudly it is switched on -- which is the correct failure, since a
 * module that chose its own logger could only work on the class whose logger it chose.
 *
 * ONE LINE OF WIRING PER APPLICATION, and I said "no wiring" in an earlier draft of the note above,
 * which was wrong: the frame HOOKS need none, the emitter does. */
static void (*_iotdata_node_trace_emit)(const char *) = NULL;

static inline void iotdata_node_trace_emitter(void (*const emit)(const char *)) {
    _iotdata_node_trace_emit = emit;
}

static inline void iotdata_node_trace_set(const bool on) {
    _iotdata_node_trace_on = on;
}
static inline bool iotdata_node_trace_enabled(void) {
    return _iotdata_node_trace_on;
}
static inline uint32_t iotdata_node_trace_lines(void) {
    return _iotdata_node_trace_lines;
}

/* THE CONTENT TLV, WHICH IS THE WHOLE REASON FOR THE MODULE. Everything else gets its name and its
 * length; content gets taken apart, because content is where the sequencing questions are.
 *
 * Appends to `out` at `at`, returns the new offset. Bounded at every step: a formatter that walks
 * off the end of a diagnostic buffer turns a debugging session into a crash report. */
static inline size_t _iotdata_node_trace_content(char *const out, const size_t size, size_t at, const uint8_t *const val, const size_t vlen) {
    uint8_t kind = 0u, tag = 0u;
    uint32_t id = 0u;
    if (!iotdata_content_header_decode(val, vlen, &kind, &tag, &id)) {
        at += (size_t)snprintf(out + at, (at < size) ? size - at : 0u, " content(UNDECODABLE %u bytes)", (unsigned)vlen);
        return at;
    }
    const char *name = "?";
    switch (kind) {
    case IOTDATA_CONTENT_MANIFEST:
        name = "MANIFEST";
        break;
    case IOTDATA_CONTENT_RANGES:
        name = "RANGES";
        break;
    case IOTDATA_CONTENT_CHUNKS:
        name = "CHUNKS";
        break;
    case IOTDATA_CONTENT_INVENTORY:
        name = "INVENTORY";
        break;
    default:
        break;
    }
    at += (size_t)snprintf(out + at, (at < size) ? size - at : 0u, " %s/%06" PRIx32 " t%u", name, id, (unsigned)tag);

    if (kind == (uint8_t)IOTDATA_CONTENT_CHUNKS) {
        /* THE RUNS, AS CHUNK NUMBERS AND NOT AS BYTES, because the high-water rule that decides
           whether a frame is kept or skipped is stated in chunks -- so a reader comparing a frame
           against the receiver's progress should not have to divide by 32 in their head.
           AN EMPTY CHUNKS VALUE IS NAMED, because it is a NAK (I.56) and not a malformed frame, and
           a line that showed it as "0 runs" would read as a fault rather than an answer. */
        size_t runs = 0u, chunks = 0u;
        iotdata_content_chunks_tally(val, vlen, &runs, &chunks);
        if (runs == 0u) {
            at += (size_t)snprintf(out + at, (at < size) ? size - at : 0u, " NAK (none of it)");
            return at;
        }
        at += (size_t)snprintf(out + at, (at < size) ? size - at : 0u, " %u run(s)", (unsigned)runs);
        size_t cursor = 0u;
        uint16_t start = 0u;
        uint8_t count = 0u;
        unsigned shown = 0u;
        while (iotdata_content_chunks_next(val, vlen, &cursor, &start, &count, NULL) && shown < 4u) {
            at += (size_t)snprintf(out + at, (at < size) ? size - at : 0u, " [%u-%u]", (unsigned)start, (unsigned)(start + count - 1u));
            shown++;
        }
        if (runs > shown)
            at += (size_t)snprintf(out + at, (at < size) ? size - at : 0u, " +%u more", (unsigned)(runs - shown));
        at += (size_t)snprintf(out + at, (at < size) ? size - at : 0u, " = %u chunk(s)", (unsigned)chunks);
    } else if (kind == (uint8_t)IOTDATA_CONTENT_RANGES) {
        /* WHAT WAS ASKED FOR, and the frame ceiling with it: `maxframes` is what decides how much of
           the ask the holder may answer in one burst, so a reader comparing an ask against the
           answer that came back needs it on the same line. */
        at += (size_t)snprintf(out + at, (at < size) ? size - at : 0u, " max%u", (unsigned)iotdata_content_ranges_maxframes(val, vlen));
        const size_t nr = iotdata_content_ranges_count(vlen);
        for (size_t i = 0u; i < nr && i < 4u; i++) {
            iotdata_content_range_t r = { 0 };
            if (iotdata_content_ranges_get(val, vlen, i, &r))
                at += (size_t)snprintf(out + at, (at < size) ? size - at : 0u, " want[%u-%u]", (unsigned)r.start, (unsigned)(r.start + r.count - 1u));
        }
    }
    return at;
}

/* ONE FRAME, ONE LINE. `rssi_dbm` is meaningful on rx only; pass 0 for tx.
 *
 * THE EMIT IS A CALLBACK rather than a direct ESP_LOGI, for the reason every other module in this
 * tree takes one: the gateway is not an esp32, the host suites are neither, and a module that
 * printed for itself would be a module that could only be tested where it runs. */
static inline void iotdata_node_trace_frame(void (*const emit)(const char *), const bool tx, const uint16_t station, const uint16_t sequence, const int16_t rssi_dbm, const uint8_t *const buf, const size_t len) {
    if (!_iotdata_node_trace_on || emit == NULL || buf == NULL || len < (size_t)IOTDATA_MIN_PACKET_SIZE)
        return;
    char out[IOTDATA_NODE_TRACE_LINE_MAX];
    size_t at = 0u;

    /* WHO THE STATION FIELD REFERS TO DEPENDS ON THE SEQUENCE, and a trace that hid that would be
     * actively misleading. The protocol spends no header bits on a destination -- the header is
     * exactly 32 bits and fully allocated -- so `sequence == 0xFFFF` INVERTS the station field's
     * meaning from "who sent this" to "who this is for" (iotdata.h, "Reserved header values").
     *
     * SO A RAW `RX 153` AT STATION 153 READS AS "heard from 153" WHEN IT MEANS "addressed to us",
     * which is the opposite of useful when the question is who answered. The words `from` and `for`
     * cost four characters and remove the ambiguity entirely. The sequence is printed only when it
     * is a real sequence: on a down frame it is the all-ones marker and says nothing. */
    const bool down = (sequence == (uint16_t)IOTDATA_SEQUENCE_DOWN);
    const bool everyone = (station == (uint16_t)IOTDATA_STATION_BROADCAST);
    char who[20];
    if (down && everyone)
        (void)snprintf(who, sizeof(who), "%s ALL", tx ? "to" : "for");
    else if (down)
        (void)snprintf(who, sizeof(who), "%s %03X", tx ? "to" : "for", (unsigned)station);
    else
        (void)snprintf(who, sizeof(who), "%s %03X/%u", tx ? "as" : "from", (unsigned)station, (unsigned)sequence);

    if (tx)
        at = (size_t)snprintf(out, sizeof(out), "trace: TX %s %ub", who, (unsigned)len);
    else
        at = (size_t)snprintf(out, sizeof(out), "trace: RX %s %ub %ddBm", who, (unsigned)len, (int)rssi_dbm);

    /* WALK THE TLVs WITH THE LIBRARY'S DECODER. A frame this node cannot decode is itself a finding
       -- it is what a torn or corrupted frame looks like from here -- so it is reported rather than
       skipped, which is the difference between a trace and a filter.
       STATIC AND NOT ON THE STACK: iotdata_decoder_t carries a TLV table and this is called from a
       frame hook on a task whose stack is sized for the application, not for a diagnostic. The
       trade is that the trace is not reentrant, which it does not need to be -- the hooks it mounts
       on are called from one task. */
    /* A MESH FRAME IS NOT A TLV FRAME, AND SAYING SO IS MOST OF THIS TOOL'S VALUE. Beacons, ACKs
     * and forwards carry variant 0x0F and no TLV body at all, so `iotdata_decode` refuses them --
     * correctly. Reporting that refusal as UNDECODABLE is a LIE BY LABEL: on an idle bench every
     * frame in sight is a beacon, so the trace reads as though the air were full of corruption.
     *
     * I LOST TWENTY MINUTES TO EXACTLY THAT on the day this was written -- nine beacons read as
     * nine broken frames, and I went looking for a radio fault that was never there. An instrument
     * whose normal reading is "everything is broken" is worse than no instrument, because it
     * manufactures the very finding you are hunting. Name the family first, then decode. */
#ifdef IOTDATA_MESH_H
    uint8_t mesh_variant = 0u;
    uint16_t mesh_station = 0u, mesh_sequence = 0u;
    if (iotdata_mesh_peek_header(buf, (int)len, &mesh_variant, &mesh_station, &mesh_sequence) && mesh_variant == (uint8_t)IOTDATA_MESH_VARIANT) {
        static const char *const ctrl[] = { "BEACON", "FORWARD", "ACK", "ROUTE_ERROR", "NEIGHBOUR_RPT", "DIAG" };
        const uint8_t ct = iotdata_mesh_peek_ctrl_type(buf, (int)len);
        at += (size_t)snprintf(out + at, (at < sizeof(out)) ? sizeof(out) - at : 0u, " mesh %s", (ct < (sizeof(ctrl) / sizeof(ctrl[0]))) ? ctrl[ct] : "?");
        emit(out);
        _iotdata_node_trace_lines++;
        return;
    }
#endif /* IOTDATA_MESH_H -- and test_node_trace.c asserts a beacon IS named, so a translation unit \
          that forgets iotdata_mesh.h fails a test rather than quietly mislabelling live traffic */

    static iotdata_decoder_t dec;
    if (iotdata_decode(buf, len, &dec) != IOTDATA_OK) {
        at += (size_t)snprintf(out + at, (at < sizeof(out)) ? sizeof(out) - at : 0u, " UNDECODABLE (not a TLV frame and not mesh)");
        emit(out);
        _iotdata_node_trace_lines++;
        return;
    }
    for (uint8_t i = 0; i < dec.tlv_count; i++) {
        const iotdata_decoder_tlv_t *const t = &dec.tlv[i];
        if (at + 24u >= sizeof(out)) { /* keep room for the truncation marker itself */
            at += (size_t)snprintf(out + at, sizeof(out) - at, " ...");
            break;
        }
        if (t->format == IOTDATA_TLV_FMT_RAW && t->type == (uint8_t)IOTDATA_NODE_TLV_CONTENT)
            at = _iotdata_node_trace_content(out, sizeof(out), at, t->raw, t->length);
        else {
            const char *const nm = iotdata_node_tlv_name(t->type);
            at += (size_t)snprintf(out + at, (at < sizeof(out)) ? sizeof(out) - at : 0u, " %s(%u)", (nm != NULL) ? nm : "?", (unsigned)t->length);
        }
    }
    if (dec.tlv_count == 0u)
        at += (size_t)snprintf(out + at, (at < sizeof(out)) ? sizeof(out) - at : 0u, " no TLVs");
    emit(out);
    _iotdata_node_trace_lines++;
}

#define IOTDATA_NODE_TRACE_HELP "[on|off]  -- one decoded line per frame, sent and received"

#endif
