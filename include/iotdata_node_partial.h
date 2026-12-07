#ifndef IOTDATA_NODE_PARTIAL_H
#define IOTDATA_NODE_PARTIAL_H

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------
//
// iotdata_node_partial.h - the PARTIAL marker: "the TLV after this one carries only some of its
// records".
//
// THE APPLICATION DRIVES THE LOOP, and that is not merely a convenience. Ten frames emitted
// back-to-back at 2.4kbps, against a measured 180ms inter-frame floor and the module's own
// listen-before-transmit, is a self-collision storm. So a report returns "more remains" and the
// caller sends the next chunk on its own transmit cadence:
//
//     iotdata_node_partial_t p = { 0 };
//     do { ok = iotdata_node_report_paged(n, IOTDATA_NODE_TLV_VARIANT, 0, &p); } while (ok && p.more);
//                                                           ^ one per cycle, not one per loop pass
//
// `cursor` is the BUILDER's, `index`/`total`/`more` are the loop's and the wire's. Keeping them
// apart is what lets a builder resume by whatever it iterates -- VARIANT walks variant ids and
// skips the unassigned ones, so its resume point is not its record count.
//
// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

typedef struct {
    uint16_t id;     /* same value => same content; lets a receiver combine two ATTEMPTS at one report */
    uint8_t total;   /* records in the whole report */
    uint8_t index;   /* first record carried by this chunk */
    uint8_t chunk;   /* records the builder actually packed into it */
    uint32_t cursor; /* the builder's private resume point; 0 to start. NOT on the wire, so it is
                        as wide as the widest thing a builder resumes by -- a variant id, a table
                        row, a byte offset into a recorder. */
    /* AND HOW MUCH IS LEFT TO READ, for a builder whose source is being WRITTEN while it is read.
     * DIAGNOSTICS is the only one today and it is the reason this field exists (I.11): a dump
     * records an ND BUILD and an ND TRANSMIT per frame, so a walk bounded only by "the end of the
     * store" chases a write head that the walk itself is moving -- measured on hardware losing
     * ground two to one, and never terminating. So the builder snapshots what was there when the
     * walk began (iotdata_node_diagnostics_budget) and spends it down.
     *
     * IT LIVES BESIDE `cursor` BECAUSE THE TWO MOVE TOGETHER, INCLUDING BACKWARDS. When a record
     * is read and will not fit the frame, a builder puts it back -- and a budget kept anywhere
     * else would have been spent on a record that was never sent. One rewind, two fields, one
     * place. A builder that reads a source nothing is writing leaves this 0 and never looks. */
    uint32_t bound;
    bool more; /* the builder found records it could not fit */
    /* THE WIRE BYTES, AND THEY LIVE HERE FOR A REASON THAT COST A REAL BUG (2026-12-03).
     *
     * iotdata_encode_tlv() RETAINS THE CALLER'S POINTER -- `enc->tlv[idx].data = data` -- and reads
     * it at iotdata_encode_end(). The library is zero-copy by design and says so. So emit() used to
     * build the four bytes into a `uint8_t buf[4]` LOCAL TO ITSELF and hand over the pointer: by
     * the time the frame was assembled that local was dead, and the marker on the wire was whatever
     * was in that stack slot. Measured: id=0xFF7F, total=0, index=0 where 0x0777/9/3 was emitted.
     *
     * IT WAS UNREACHABLE ONLY BECAUSE NOTHING EVER PAGED. partial_needed() is false for a report
     * that fits one frame, and until the same day no report path on any node ever produced a second
     * chunk (see the slot in relay_node.h), so the one function every paged report uses to emit its
     * marker had never run for real. The first thing that paged would have put a corrupt marker on
     * the air and a receiver would have believed it -- a plausible wrong total is worse than none.
     *
     * The scratch belongs HERE because this struct already has exactly the right lifetime: it is
     * the report's own state, so it outlives the frame the report is encoded into. Same family as
     * the compound-literal trap in the esp32 notes: a callee that retains a pointer makes the
     * caller's storage part of the contract. Private; nothing but emit() touches it. */
    uint8_t _wire[4];
} iotdata_node_partial_t;

// -----------------------------------------------------------------------------------------------------------------------------------------
// WRITING
// -----------------------------------------------------------------------------------------------------------------------------------------

/* Whether this chunk needs a marker at all. NOT `total > 1`: a report of five records that all fit
   in one frame is complete and says so by carrying no marker. Only a chunk that is missing
   something -- before it, after it, or both -- is partial. */
static inline bool iotdata_node_partial_needed(const iotdata_node_partial_t *const p) {
    return p && (p->more || p->index > 0);
}

// -----------------------------------------------------------------------------------------------------------------------------------------

#define IOTDATA_NODE_PARTIAL_SIZE 4 /* id(16) | total(8) | index(8) */
/* The struct's `_wire` scratch must be exactly the wire form, and nothing may change one without
   the other -- a staging buffer one byte short would truncate the index and still encode. */
_Static_assert(IOTDATA_NODE_PARTIAL_SIZE == 4, "the PARTIAL wire form and the struct's staging buffer must agree");

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline int iotdata_node_partial_encode(uint8_t *const buf, const size_t size, const iotdata_node_partial_t *const p) {
    if (buf && size >= IOTDATA_NODE_PARTIAL_SIZE && p) {
        buf[0] = (uint8_t)(p->id >> 8);
        buf[1] = (uint8_t)(p->id & 0xFFu);
        buf[2] = p->total;
        buf[3] = p->index;
        return IOTDATA_NODE_PARTIAL_SIZE;
    }
    return -1;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline bool iotdata_node_partial_decode(const uint8_t *const val, const size_t vlen, iotdata_node_partial_t *const out) {
    if (val && vlen >= IOTDATA_NODE_PARTIAL_SIZE && out) {
        *out = (iotdata_node_partial_t){ 0 };
        out->id = (uint16_t)(((uint16_t)val[0] << 8) | (uint16_t)val[1]);
        out->total = val[2];
        out->index = val[3];
        return true;
    }
    return false;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

/* NOT const, AND THAT IS THE FIX. The bytes are staged in the partial's own `_wire` because the
   encoder keeps the pointer until encode_end(); see the field's note. A caller must therefore not
   disturb the partial between emit() and encode_end(), which every path already satisfies because
   partial_sent() is called after the frame is assembled -- and after it has actually gone. */
static inline bool iotdata_node_partial_emit(iotdata_encoder_t *const enc, iotdata_node_partial_t *const p) {
    return p && iotdata_node_partial_encode(p->_wire, sizeof(p->_wire), p) > 0 && iotdata_encode_tlv(enc, IOTDATA_TLV_TYPE_PARTIAL, p->_wire, (uint8_t)sizeof(p->_wire)) == IOTDATA_OK;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline bool iotdata_node_partial_is(const iotdata_decoder_tlv_t *const t) {
    return t && t->type == IOTDATA_TLV_TYPE_PARTIAL && t->format == IOTDATA_TLV_FMT_RAW && t->length >= IOTDATA_NODE_PARTIAL_SIZE;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline bool iotdata_node_partial_of(const iotdata_decoder_t *const dec, const uint8_t idx, iotdata_node_partial_t *const out) {
    if (dec && idx > 0 && idx < dec->tlv_count) {
        const iotdata_decoder_tlv_t *const prev = &dec->tlv[idx - 1];
        return iotdata_node_partial_is(prev) && iotdata_node_partial_decode(prev->raw, prev->length, out);
    }
    return false;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

/* ZERO IS THE ONLY VALID STARTING STATE, AND SAYING SO IS THE POINT OF THESE TWO.
 *
 * begin() below READS `cursor` and `index` to tell a fresh report from a resumed one, so a partial
 * that has never been written to is undefined behaviour rather than a fresh report -- the name
 * `begin` implies an initialiser and it is not one. Every node in the tree keeps its partial in
 * static storage (`st->paged` on the relay, the operating struct on a sensor), which the language
 * zeroes, so this has never fired in production; it cost the first run of the DIAGNOSTICS paging
 * test, which declared one as a local, and the next caller to do that would pay the same price.
 * doc/node.md finding 39.
 *
 * TWO SPELLINGS BECAUSE THERE ARE TWO PLACES A PARTIAL IS BORN: a declaration takes the macro, and
 * a struct member somebody already has a pointer to takes the function. */
#define IOTDATA_NODE_PARTIAL_INIT { 0 }

static inline void iotdata_node_partial_init(iotdata_node_partial_t *const p) {
    if (p)
        *p = (iotdata_node_partial_t)IOTDATA_NODE_PARTIAL_INIT;
}

/* REQUIRES AN INITIALISED PARTIAL -- see above. `cursor` and `index` both zero is what "this is a
   fresh report rather than the next chunk of one" means, so a caller that has not written them has
   not said anything: use IOTDATA_NODE_PARTIAL_INIT on a declaration, or static storage. */
static inline void iotdata_node_partial_begin(iotdata_node_partial_t *const p, const uint16_t fallback_id) {
    if (p) {
        if (p->cursor == 0 && p->index == 0)
            p->id = fallback_id;
        p->more = false;
    }
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline void iotdata_node_partial_sent(iotdata_node_partial_t *const p) {
    if (p) {
        if (p->more)
            p->index = (uint8_t)(p->index + p->chunk);
        else {
            p->index = 0;
            p->cursor = 0;
            p->bound = 0; /* the two halves of the resume point are cleared TOGETHER, here as everywhere */
        }
    }
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#endif /* IOTDATA_NODE_PARTIAL_H */
