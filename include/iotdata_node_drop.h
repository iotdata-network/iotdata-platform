#ifndef IOTDATA_NODE_DROP_H
#define IOTDATA_NODE_DROP_H

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------
//
// iotdata_node_drop.h - THROW A CONTENT EXCHANGE AWAY ON PURPOSE, so that a test can cause the loss
// it wants to test the recovery from.
//
// WHY AN INSTRUMENT AND NOT A WAIT. The bench has a residual frame loss of around 8%, which is
// plenty to make a suite flaky and nowhere near enough to make one DELIBERATE: a test that wants to
// know what happens when the second of four CHUNKS frames is lost cannot get there by trying until
// it happens. Worse, a suite that waits for natural loss and then passes has proved nothing about
// recovery -- it has proved that no loss occurred. So the loss has to be caused, aimed, and
// COUNTED. (Matt, 2026-12-11: "lets make sure the different edge/failure modes are tested ...
// including lossiness", in the shape of `diag send`.)
//
// WHAT IT DROPS, STATED PLAINLY BECAUSE THE NAME OVERSTATES IT: a CONTENT TLV's value, not a frame.
// The hook is the seam where `iotdata_content_header_decode()` has already handed the application
// the sub-kind, the attempt tag and the content id, so a rule can be aimed in protocol terms with
// no byte offsets and no second copy of the decoder. A real lost frame takes everything in it; this
// takes the content conversation and leaves the rest of the frame alone.
//
// FOR THE TRANSFER SUITES THE DIFFERENCE IS NIL -- a CHUNKS answer is a content-only frame -- and
// for a piggybacked RANGES ask it is the MORE precise instrument, because it separates the loss of
// the ask from the loss of the cycle frame that carried it. Where the difference would matter is a
// test about the frame layer itself, and that test should not be using this.
//
// RAM ONLY, AND GONE ON RESTART. These are a rare transient mechanism (Matt, 2026-12-11) and
// nothing persists them. That is a safety property and not a simplification: a node left silently
// discarding content after a suite was killed by an outer timeout is exactly the P.16 poisoning
// that has cost whole runs, and the one state a reboot must not preserve.
//
// EVERY RULE COUNTS ITS OWN DROPS, which is the part a suite must assert. A rule that never matched
// is indistinguishable from a system that recovered perfectly -- the loss is the premise of the
// test, so an unverified premise makes the conclusion worthless. This is P.11 in the form it is
// most likely to take here, which is why `dropped` sits beside `seen` and both are reported.
//
// A FILE-STATIC TABLE, FOLLOWING iotdata_node_diagnostics.h AND NOT THE CONTEXT-POINTER CONTRACT.
// The rest of the node layer takes its state as a first argument; the diagnostics facilities take
// theirs as module statics, because the console reaches them from a different file in the same
// translation unit and threading a pointer through the console's dispatch would buy nothing. This
// is one of those, and it is one of those for the same reason: a host test gets its own copy.
//
// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

/* FOUR IS THE SIZE, and it is a judgement about what a test needs rather than about memory. One
   rule covers "lose this chunk"; two cover "lose it in both directions"; four leaves room to lose
   an ask and an answer and still be watching something else. A sweep that wants more than four at
   once is describing a lossy link rather than a failure mode, and a probability knob would be the
   honest way to ask for that. */
#ifndef IOTDATA_NODE_DROP_RULES_MAX
#define IOTDATA_NODE_DROP_RULES_MAX 4
#endif

/* WHICH WAY. A mask rather than an enum, because `txrx` is a real and common thing to want -- the
   same rule aimed at both halves of one exchange -- and the alternative is two rules that have to
   be kept in step by hand. */
#define IOTDATA_NODE_DROP_RX 0x1u
#define IOTDATA_NODE_DROP_TX 0x2u

/* WHICH MATCH TO TAKE, and the three are not interchangeable:
 *
 *   FIRST n   the first n matches. "lose the opening exchange" -- what a recovery test wants.
 *   NTH n     only the nth. "lose frame 2 of 4", which is the case that exposes LOSS AMPLIFICATION
 *             under sequential assembly: frames 3 and 4 then arrive perfectly and are discarded for
 *             not landing on the high-water mark, so a bigger burst is riskier and not just slower.
 *   EVERY n   every nth, for ever. A steady-state lossy link, for a test about whether a transfer
 *             finishes at all rather than about one recovery.
 */
#define IOTDATA_NODE_DROP_SEL_FIRST 0u
#define IOTDATA_NODE_DROP_SEL_NTH   1u
#define IOTDATA_NODE_DROP_SEL_EVERY 2u

/* NO KIND, NO ID AND NO CHUNK ALL MEAN "ANY", and each has a value that cannot be a real one: a
   content sub-kind is four bits so 0xFF is none of them, §4 makes id 0 unassignable, and a chunk
   index is unsigned on the wire so -1 is not one. Using an impossible value rather than a separate
   `has_*` flag keeps a rule one comparison per field -- and means a zeroed table is not a table of
   rules that match everything, which would be the dangerous way round. */
#define IOTDATA_NODE_DROP_KIND_ANY  0xFFu
#define IOTDATA_NODE_DROP_CHUNK_ANY (-1)

typedef struct {
    bool armed;
    uint8_t dir;      /* RX | TX */
    uint8_t kind;     /* a content sub-kind, or KIND_ANY */
    uint32_t id;      /* a content id, or 0 for any */
    int32_t chunk;    /* a chunk index this value must cover, or CHUNK_ANY */
    uint8_t sel;      /* FIRST | NTH | EVERY */
    uint16_t n;       /* the selector's count */
    uint32_t seen;    /* values that matched the rule's shape, dropped or not */
    uint32_t dropped; /* values this rule actually threw away */
} iotdata_node_drop_rule_t;

static iotdata_node_drop_rule_t _iotdata_node_drop_rules[IOTDATA_NODE_DROP_RULES_MAX];

static inline void iotdata_node_drop_clear(void) {
    for (unsigned i = 0; i < (unsigned)IOTDATA_NODE_DROP_RULES_MAX; i++)
        _iotdata_node_drop_rules[i] = (iotdata_node_drop_rule_t){ 0 };
}

/* IS ANYTHING ARMED AT ALL -- the early out that makes this free when it is off, which is the
   normal state on every node in the field. A caller puts this first so that the hook costs one
   load and a branch rather than a header decode per content value. */
static inline bool iotdata_node_drop_armed(void) {
    for (unsigned i = 0; i < (unsigned)IOTDATA_NODE_DROP_RULES_MAX; i++)
        if (_iotdata_node_drop_rules[i].armed)
            return true;
    return false;
}

/* Add a rule. Returns its index, or -1 if the table is full or the request is nonsense. */
static inline int iotdata_node_drop_add(const uint8_t dir, const uint8_t kind, const uint32_t id, const int32_t chunk, const uint8_t sel, const uint16_t n) {
    if ((dir & (IOTDATA_NODE_DROP_RX | IOTDATA_NODE_DROP_TX)) == 0u)
        return -1;
    if (sel > IOTDATA_NODE_DROP_SEL_EVERY)
        return -1;
    /* A COUNT OF ZERO IS REFUSED RATHER THAN READ AS "ALL", because every reading of it is a guess:
       `first 0` is nothing, `nth 0` is no frame, `every 0` is a division. A rule that cannot be
       obeyed must not be accepted, or a test would arm it and wait. */
    if (n == 0u)
        return -1;
    for (unsigned i = 0; i < (unsigned)IOTDATA_NODE_DROP_RULES_MAX; i++)
        if (!_iotdata_node_drop_rules[i].armed) {
            _iotdata_node_drop_rules[i] = (iotdata_node_drop_rule_t){ .armed = true, .dir = (uint8_t)(dir & (IOTDATA_NODE_DROP_RX | IOTDATA_NODE_DROP_TX)), .kind = kind, .id = id, .chunk = chunk, .sel = sel, .n = n };
            return (int)i;
        }
    return -1;
}

/* DOES THIS VALUE COVER THAT CHUNK -- asked of the runs a CHUNKS value carries, or the ranges a
   RANGES value asks for, because those are the two that name chunks at all.
 *
 * IT IS THE WHOLE POINT OF THE `chunk` FIELD: "test that a specific chunk did not get received and
 * that a certain kind of recovery followed" (Matt) needs the loss aimed at a chunk, not at a frame
 * -- a frame carries a RUN, and which run lands in which frame depends on the window the holder
 * had. Aiming at the chunk makes the test say what it means regardless.
 *
 * A MANIFEST NAMES NO CHUNKS, so a rule with a chunk constraint never matches one. That is correct
 * rather than a gap: such a rule is asking about the byte conversation. */
static inline bool _iotdata_node_drop_covers(const uint8_t kind, const uint8_t *const val, const size_t vlen, const int32_t chunk) {
    if (chunk == IOTDATA_NODE_DROP_CHUNK_ANY)
        return true;
    if (chunk < 0)
        return false;
    const uint32_t want = (uint32_t)chunk;
    if (kind == IOTDATA_CONTENT_CHUNKS) {
        size_t cursor = 0;
        uint16_t start = 0u;
        uint8_t count = 0u;
        while (iotdata_content_chunks_next(val, vlen, &cursor, &start, &count, NULL))
            if (want >= (uint32_t)start && want < (uint32_t)start + (uint32_t)count)
                return true;
        return false;
    }
    if (kind == IOTDATA_CONTENT_RANGES) {
        const size_t ranges = iotdata_content_ranges_count(vlen);
        for (size_t i = 0; i < ranges; i++) {
            iotdata_content_range_t r;
            if (iotdata_content_ranges_get(val, vlen, i, &r) && want >= (uint32_t)r.start && want < (uint32_t)r.start + (uint32_t)r.count)
                return true;
        }
        return false;
    }
    return false;
}

/* SHOULD THIS CONTENT VALUE BE THROWN AWAY? `dir` is RX or TX, one of them, from the hook that is
 * asking. True means the caller must behave exactly as if the value had never existed.
 *
 * `seen` IS BUMPED FOR EVERY MATCH AND `dropped` ONLY FOR THE ONES TAKEN, which is what makes `nth`
 * mean what it says: the selector counts MATCHES, not frames in general, so "the 2nd CHUNKS value
 * for this id" is a stable description of a moment however much other traffic is about.
 *
 * EVERY ARMED RULE IS CONSULTED EVEN AFTER ONE HAS MATCHED, so that `seen` is honest on all of them
 * -- a rule that was about to fire on the next frame should not be shown as never having seen this
 * one. The decision is the OR of them, and the loop does not stop early for that reason. */
static inline bool iotdata_node_drop_should(const uint8_t dir, const uint8_t *const val, const size_t vlen) {
    if (val == NULL || vlen == 0u || !iotdata_node_drop_armed())
        return false;
    uint8_t kind = 0u, tag = 0u;
    uint32_t id = 0u;
    if (!iotdata_content_header_decode(val, vlen, &kind, &tag, &id))
        return false;
    bool drop = false;
    for (unsigned i = 0; i < (unsigned)IOTDATA_NODE_DROP_RULES_MAX; i++) {
        iotdata_node_drop_rule_t *const r = &_iotdata_node_drop_rules[i];
        if (!r->armed || (r->dir & dir) == 0u)
            continue;
        if (r->kind != (uint8_t)IOTDATA_NODE_DROP_KIND_ANY && r->kind != kind)
            continue;
        if (r->id != 0u && r->id != id)
            continue;
        if (!_iotdata_node_drop_covers(kind, val, vlen, r->chunk))
            continue;
        r->seen++;
        bool take = false;
        switch (r->sel) {
        case IOTDATA_NODE_DROP_SEL_NTH:
            take = (r->seen == (uint32_t)r->n);
            break;
        case IOTDATA_NODE_DROP_SEL_EVERY:
            take = ((r->seen % (uint32_t)r->n) == 0u);
            break;
        case IOTDATA_NODE_DROP_SEL_FIRST:
        default:
            take = (r->dropped < (uint32_t)r->n);
            break;
        }
        if (take) {
            r->dropped++;
            drop = true;
        }
    }
    return drop;
}

/* ONE RULE AS A LINE, for the console. The counts are the reason this exists: a reader needs to see
   that a rule has FIRED and not merely that it is there. */
static inline const char *iotdata_node_drop_str(char *const out, const size_t size, const unsigned i) {
    if (out == NULL || size == 0u)
        return "";
    out[0] = '\0';
    if (i >= (unsigned)IOTDATA_NODE_DROP_RULES_MAX || !_iotdata_node_drop_rules[i].armed)
        return out;
    const iotdata_node_drop_rule_t *const r = &_iotdata_node_drop_rules[i];
    const char *const kind = (r->kind == (uint8_t)IOTDATA_NODE_DROP_KIND_ANY) ? "any"
                             : (r->kind == IOTDATA_CONTENT_MANIFEST)         ? "manifest"
                             : (r->kind == IOTDATA_CONTENT_RANGES)           ? "ranges"
                             : (r->kind == IOTDATA_CONTENT_CHUNKS)           ? "chunks"
                             : (r->kind == IOTDATA_CONTENT_INVENTORY)        ? "inventory"
                                                                            : "?";
    const char *const sel = (r->sel == IOTDATA_NODE_DROP_SEL_NTH) ? "nth" : (r->sel == IOTDATA_NODE_DROP_SEL_EVERY) ? "every" : "first";
    /* PLAIN `snprintf` AND NOT THE PLATFORM'S `snprintf_inline`, which is the one dependency this
       header deliberately does not take: console_diagnostics.h can rely on an app having pulled
       that helper in first because an app is what includes it, but this module is also included by
       a host suite that has no platform utilities at all. Standard C costs nothing here. */
    char idbuf[16], chbuf[20];
    if (r->id != 0u)
        (void)snprintf(idbuf, sizeof(idbuf), " %06" PRIX32, r->id);
    else
        idbuf[0] = '\0';
    if (r->chunk != IOTDATA_NODE_DROP_CHUNK_ANY)
        (void)snprintf(chbuf, sizeof(chbuf), " chunk %" PRId32, r->chunk);
    else
        chbuf[0] = '\0';
    (void)snprintf(out, size, "[%u] %s%s%s%s %s %s %u -- seen %" PRIu32 ", dropped %" PRIu32, i, ((r->dir & IOTDATA_NODE_DROP_RX) != 0u) ? "rx" : "",
                   ((r->dir & IOTDATA_NODE_DROP_TX) != 0u) ? "tx" : "", idbuf, chbuf, kind, sel, (unsigned)r->n, r->seen, r->dropped);
    return out;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#endif /* IOTDATA_NODE_DROP_H */
