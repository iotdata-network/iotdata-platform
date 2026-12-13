#ifndef IOTDATA_NODE_CONTENT_TRANSFER_H
#define IOTDATA_NODE_CONTENT_TRANSFER_H

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------
//
// iotdata_node_content_transfer.h - moving the BYTES: the RANGES/CHUNKS conversation (NOTES_CONTENT
// §4, §5, §10). The manifest half says an object exists; this half fetches it.
//
// WHY IT IS NOT IN iotdata_node_content.h, for the same reason content_control.h is not: the store
// module is deliberately free of the protocol, so that the one piece of this that runs on a host
// against a RAM backend does not depend on the library. This one CANNOT be free of the protocol --
// RANGES and CHUNKS are the library's codec -- so it sits a layer out, where it can see both.
//
// TWO HALVES, AND THEY ARE NOT SYMMETRICAL, which is the whole shape of §10:
//
//   THE RESPONDER IS STATELESS. `_answer()` is a pure function of a request and a store. It keeps
//   nothing, remembers nobody, and needs no knowledge of who is fetching what -- which is what
//   lets ANY holder answer ANY request it happens to hear (§10, "answered promiscuously"). A node
//   that does not hold the object answers nothing and needs no code to decide that: the store says
//   it has not got it, and the function returns 0. That is why the "dumb relay" rung of the ladder
//   needs no relay changes at all.
//
//   THE REQUESTER DRIVES, and keeps the little state there is: which object, which attempt, and
//   when it last asked. At most ONE outstanding request (§10), which is enforced for free because
//   a transfer holds the store's single insert slot for its whole life.
//
// WHERE "WHAT HAVE I GOT" LIVES, AND WHY IT IS NOT HERE. The high-water mark is the store's
// `rx.offset` and is read back through `_insert_progress()` rather than mirrored in this struct.
// Two copies of one number is a drift waiting to happen, and the store's copy is the one the bytes
// actually went past. So this module has no idea how much it has: it asks.
//
// WHAT THIS DOES NOT DO YET, STATED SO IT IS NOT MISTAKEN FOR DONE. There is no hole list: the
// requester asks from its high-water mark forward and accepts only bytes that land exactly on it,
// so a lost frame costs the rest of that window rather than being filled in later. That is §10's
// own recommended starting point ("a high-water mark plus a short list of holes", of which this is
// the degenerate case with no holes), it is what the store's strictly sequential insert supports
// without change, and at the object sizes the first rungs use it is cheaper than the state a
// bitmap would need. The list arrives when object sizes make it pay.
//
// -----------------------------------------------------------------------------------------------------------------------------------------

/* ONE RUN'S WORTH OF BYTES, on the stack of the responder while it moves them from its store into
   a frame. 256 is eight chunks, which is MORE than a 240-byte frame can carry in one run (seven,
   §4) -- deliberately, so that on a real radio this buffer is never the thing that truncates an
   answer: the frame is the binding constraint, and a reader looking at a short answer need only
   think about airtime.
   IT IS NONETHELESS A HARD BOUND, and the responder caps its working room by it rather than
   trusting `outsize` to be one frame's worth. That is not belt-and-braces: with the cap written as
   a separate clamp instead, a caller passing a roomier buffer overflowed this one, which ASan
   reported as a stack-buffer-overflow. Expressing the bound as "room, but never more than this
   buffer" makes the read's length safe through every path rather than through the paths tested.
   _CHUNKS is that same bound counted in chunks. The module does not clamp on it -- it works from
   sizeof(buf) directly, which cannot drift -- so it is here for a caller or a test that needs to
   name the limit. */
#ifndef IOTDATA_NODE_CONTENT_TRANSFER_RUN_BYTES
#define IOTDATA_NODE_CONTENT_TRANSFER_RUN_BYTES 256u
#endif
#define IOTDATA_NODE_CONTENT_TRANSFER_RUN_CHUNKS (IOTDATA_NODE_CONTENT_TRANSFER_RUN_BYTES / IOTDATA_CONTENT_CHUNK_BYTES)

_Static_assert((unsigned)IOTDATA_NODE_CONTENT_TRANSFER_RUN_BYTES % (unsigned)IOTDATA_CONTENT_CHUNK_BYTES == 0u, "the responder's run buffer is not a whole number of chunks");

// -----------------------------------------------------------------------------------------------------------------------------------------
// THE RESPONDER, which is a function and not a state machine
// -----------------------------------------------------------------------------------------------------------------------------------------

/* Build the CHUNKS value that answers this RANGES value, or 0 if there is nothing to say.
 *
 * `req`/`reqlen` is the RANGES TLV's value as it was heard. `out`/`outsize` is where the CHUNKS
 * value is built, and ITS SIZE IS THE ANSWER'S CEILING -- a caller hands it what the frame it is
 * filling has room for, so the ranges are served until the frame is full and the rest are simply
 * not served. Returns the length built.
 *
 * RETURNING 0 IS A FULL ANSWER AND NOT AN ERROR. We do not hold that object; we hold none of the
 * chunks asked for; the request was not a RANGES at all. In every case the correct behaviour is to
 * say nothing, because somebody else may be about to -- and a node that answered "I haven't got
 * it" would spend airtime to add nothing, several times over for one request (§10).
 *
 * WHAT IT SKIPS RATHER THAN REFUSES. A range starting past the end of the object, and the part of
 * a range that runs past it, are clipped; a range that will not fit the remaining room ends the
 * answer. §5 requires exactly this -- "a responder fills in the order given and SKIPS what it
 * cannot serve" -- because the alternative is a cache that holds half an object staying silent and
 * forfeiting the point of caching. The requester never has to guess what happened, because the
 * answer ECHOES the runs actually served.
 *
 * `maxframes` IS NOT CONSULTED HERE. It bounds how many frames a responder sends in reply, and
 * this builds ONE value; the caller that loops is the one that owes it. Said explicitly because a
 * reader expecting it to appear is not wrong to look.
 *
 * `skip` IS THE RESUME POINT, AND IT IS WHAT KEEPS A MULTI-FRAME ANSWER STATELESS. To build the
 * second frame of an answer, a responder has to know where the first one stopped -- and §10 says it
 * may not remember, because a holder keeps no per-requester state and any holder may answer any
 * request it hears. So the caller passes back the number of chunks it has already served, and this
 * replays the walk and discards that many. The walk is deterministic in (ranges, what we hold), so
 * replaying is exact rather than approximate; the cost is re-walking a handful of descriptors,
 * which is nothing against reading the bytes.
 *
 * THE SKIP IS INTO WHAT WAS *SERVED*, NOT INTO WHAT WAS ASKED FOR, and the difference is the whole
 * subtlety: a range reaching past what we hold is clipped (§5), so the served sequence is shorter
 * than the requested one. Skipping by the request's own counts would resume in the wrong place for
 * any partial holder -- exactly the case a cache exists for. */
static inline size_t iotdata_node_content_transfer_answer_from(iotdata_node_content_t *const c, const uint8_t *const req, const size_t reqlen, uint8_t *const out, const size_t outsize, uint32_t *const served, const uint32_t skip) {
    uint8_t kind = 0u, tag = 0u;
    uint32_t id = 0u, total = 0u, held = 0u;
    if (served != NULL)
        *served = 0u;
    if (c == NULL || req == NULL || out == NULL)
        return 0u;
    if (!iotdata_content_header_decode(req, reqlen, &kind, &tag, &id) || kind != (uint8_t)IOTDATA_CONTENT_RANGES)
        return 0u;
    /* WHAT WE ACTUALLY HOLD, and `held` is the one that matters: a partially-cached object can
       still answer for the part it has, which is the whole of why a cache is useful.
       HOLDING NONE OF IT NEEDS NO GUARD HERE -- `chunks_held` is then 0, every range is skipped by
       the clip below, and nothing is sent. An early return for it was tried and removed: it was
       unreachable in effect, which is worse than absent because it reads as load-bearing. */
    if (!iotdata_node_content_stat(c, id, &total, &held))
        return 0u;
    const uint32_t chunks_held = held / (uint32_t)IOTDATA_CONTENT_CHUNK_BYTES + ((held % (uint32_t)IOTDATA_CONTENT_CHUNK_BYTES) ? 1u : 0u);

    /* ONE RUN'S WORTH, reused each time round the loop. Declared here rather than inside it
       because the room cap below is expressed in terms of its size -- which is the point: the
       buffer bounds the arithmetic, not the other way about. */
    uint8_t buf[IOTDATA_NODE_CONTENT_TRANSFER_RUN_BYTES];
    size_t at = iotdata_content_chunks_begin(out, outsize, tag, id);
    if (at == 0u)
        return 0u;
    const size_t ranges = iotdata_content_ranges_count(reqlen);
    uint32_t sent = 0u;
    uint32_t skip_left = skip;
    for (size_t i = 0; i < ranges; i++) {
        iotdata_content_range_t r;
        if (!iotdata_content_ranges_get(req, reqlen, i, &r))
            break; /* a malformed descriptor ends the walk: there is nothing to resynchronise on */
        /* WHAT WE HOLD OF THIS RANGE, and the ORDER of these three lines is load-bearing. Every
           narrowing below is a SUBTRACTION on unsigned values, so each one needs its guard to have
           run first -- a mutation that removed the skip made `chunks_held - r.start` underflow to
           about four billion, which then became a `span` of the same order handed to a read into a
           256-byte stack buffer. Only the backend clamping the read stopped that being a stack
           smash. So: skip first, subtract second, and bound the read by the BUFFER at the end
           rather than trusting any of this arithmetic. */
        if ((uint32_t)r.start >= chunks_held)
            continue;                                           /* asking past what we hold -- skipped, not refused (§5) */
        const uint32_t avail = chunks_held - (uint32_t)r.start; /* safe: start < chunks_held */
        /* WHAT THIS RANGE IS WORTH, settled before the resume point is applied to it, because the
           skip counts chunks we actually SERVED and a clipped range served fewer than it asked. */
        uint32_t eff = r.count;
        if (eff > avail)
            eff = avail;
        if (skip_left >= eff) {
            skip_left -= eff;
            continue; /* an earlier frame of this same answer already served this range entirely */
        }
        /* NO GUARD ON `from`, AND THAT IS A PROOF RATHER THAN AN OVERSIGHT. The two lines above
           establish skip_left < eff <= avail == chunks_held - r.start, so
           from == r.start + skip_left < chunks_held for every path that reaches here, and the
           addition is in uint32_t so the u16 start cannot wrap on the way. A guard was written
           here first, claiming to catch that wrap; mutation showed removing it changed no outcome,
           because it could not fire. Restating a proof as a runtime check is worse than leaving it
           out -- the next reader takes it for a case that happens. */
        const uint32_t from = (uint32_t)r.start + skip_left;
        skip_left = 0u;
        /* THE ROOM IS BOUNDED BY THE BUFFER AS WELL AS BY THE FRAME, and taking the smaller of the
           two HERE is what makes the read below safe by construction rather than by a clamp that
           has to be remembered. `outsize` is documented as one frame's worth, but nothing enforces
           that -- and a caller who passed a roomier buffer would, with a separate clamp, be one
           edit away from a `span` larger than `buf`. Capping the room means `want` can never name
           more chunks than `buf` holds, so the length handed to `_read()` is bounded by the
           buffer's own size through every path, including the ones no test takes. */
        size_t roomy = outsize - at;
        if (roomy > sizeof(buf) + (size_t)IOTDATA_CONTENT_RANGE_SIZE)
            roomy = sizeof(buf) + (size_t)IOTDATA_CONTENT_RANGE_SIZE;
        const uint8_t room = iotdata_content_chunks_capacity(roomy);
        if (room == 0u)
            break;                                                  /* the frame is full: the rest of the ranges go unserved, and the echo says so */
        uint32_t want = eff - (uint32_t)(from - (uint32_t)r.start); /* what is left of it from here */
        if (want > (uint32_t)room)
            want = room; /* and to what the frame -- or the buffer -- holds */
        const uint32_t off = from * (uint32_t)IOTDATA_CONTENT_CHUNK_BYTES;
        if (off >= held)
            continue; /* NOT redundant with the skip above, which is what makes losing either one
                         survivable: with the skip removed `avail` underflows, but `off` is then
                         past `held` and this catches it. Proved by mutation -- removing the skip
                         changes no outcome, and that is the design rather than a gap. */
        uint32_t span = want * (uint32_t)IOTDATA_CONTENT_CHUNK_BYTES;
        if (span > held - off)
            span = held - off; /* the SHORT FINAL CHUNK: the run stays count x 32 on the wire and
                                  `_run_put` pads it, because the walk has to stay self-delimiting
                                  for a reader who has never seen this object's manifest (§4) */
        const int got = iotdata_node_content_read(c, id, off, buf, (size_t)span);
        if (got != (int)span)
            break; /* the store would not give us the bytes it said it had: say less, say nothing
                      wrong. Not an error to the requester -- it re-asks for what did not arrive */
        const size_t n = iotdata_content_chunks_run_put(out, outsize, at, (uint16_t)from, (uint8_t)want, buf, (size_t)span);
        if (n == 0u)
            break;
        at += n;
        sent += want;
    }
    if (sent == 0u)
        return 0u; /* a header with no runs is a legal value, but it is not worth a transmission */
    if (served != NULL)
        *served = sent;
    return at;
}

/* THE FIRST FRAME OF AN ANSWER, which is the whole answer for anything that fits in one. Kept as
   its own name because most callers want exactly this and `, 0u` at every call site would be noise
   that reads as if it meant something. */
static inline size_t iotdata_node_content_transfer_answer(iotdata_node_content_t *const c, const uint8_t *const req, const size_t reqlen, uint8_t *const out, const size_t outsize, uint32_t *const served) {
    return iotdata_node_content_transfer_answer_from(c, req, reqlen, out, outsize, served, 0u);
}

/* THE ANSWER THAT SAYS NOTHING, which is a NAK -- I.56. Four bytes: a CHUNKS header carrying the
 * ask's own tag and id, and no runs at all.
 *
 * IT IS NOT A NEW THING ON THE WIRE. `IOTDATA_CONTENT_CHUNKS_SIZE` is defined as *the smallest
 * legal CHUNKS value: the header alone*, `iotdata_content_chunks_valid()` accepts it, and
 * `_take()` below already decodes one, finds no runs and writes nothing. Every receiver in the
 * fleet handles it correctly today. What was missing was a holder willing to send it: the responder
 * above returns 0 for an ask it cannot answer, with the note that such a value *"is not worth a
 * transmission"*, and silence is exactly what a requester cannot tell from loss.
 *
 * WHAT IT COSTS A REQUESTER NOT TO HAVE IT: a destroyed or evicted object is indistinguishable from
 * a dead radio, so nothing ends the transfer but `stall_s` -- five minutes holding the node's one
 * insert slot for something nobody has.
 *
 * AND IT IS NOT A VERDICT, IT IS ONE TURN OF A CONVERSATION. A holder's "no" can be transient: a
 * store that failed to open, a file being replaced underneath it (I.35 is precisely that), a cache
 * that has evicted and could re-acquire. So a NAK ends the WAIT and not the transfer; the requester
 * counts them and gives up only on a budget. See `_take()` and `NAKS_MAX`.
 *
 * WHO MAY SEND ONE: only a node that is the END OF THE CHAIN for that ask. A relay that forwards an
 * ask onward has not declined it, it has DEFERRED -- and a NAK from it would spend a requester's
 * budget on a node that never had the authority to answer. The gateway is always the end of the
 * chain. A caching relay will be the end only for asks it does not forward.
 *
 * Returns the length written, or 0 if the ask did not parse or there is no room. */
static inline size_t iotdata_node_content_transfer_nak(const uint8_t *const req, const size_t reqlen, uint8_t *const out, const size_t outsize) {
    uint8_t kind = 0u, tag = 0u;
    uint32_t id = 0u;
    if (!iotdata_content_header_decode(req, reqlen, &kind, &tag, &id) || kind != (uint8_t)IOTDATA_CONTENT_RANGES)
        return 0u;
    /* THE ASK'S OWN TAG, and that is what bounds who can act on this. A requester ignores a CHUNKS
       value whose tag is not the attempt it is on (`stat_stale`), so a NAK is actionable only by the
       station whose current ask it answers. */
    return iotdata_content_chunks_begin(out, outsize, tag, id);
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// THE REQUESTER, which drives and paces itself
// -----------------------------------------------------------------------------------------------------------------------------------------

/* THE THREE NUMBERS THAT HAVE TO AGREE, AND THEY LIVE TOGETHER FOR THAT REASON.
 *
 * WHAT WENT WRONG WHEN THEY DID NOT (measured on the bench, 2026-12-11). The re-ask period was a
 * constant in the relay application; the quiet tolerance was a constant in the store; neither
 * header could see the other, and nothing compared them. They were 25s and 30s. So the sequence on
 * a lost frame was: ask at t=0, re-ask at t=25, store abandons the insert at t=30 -- and the answer
 * to the re-ask arrived at about t=35, to a transfer that no longer existed. THE RETRY PATH, which
 * both headers reason about at length, could not fire in time ONCE. One lost frame killed a
 * transfer outright, and `cont fetch` reported asked=2 skipped=0 stale=0 broken=0 the whole way
 * down: four healthy counters and no object.
 *
 * SO THE RELATIONSHIP IS ASSERTED AT COMPILE TIME rather than discovered on a bench. Lower the
 * tolerance or raise the re-ask period and the build stops, which is the only place a reader is
 * reliably looking.
 *
 * ROUNDTRIP IS THE HOLDER'S, NOT THE AIR'S, and that is why it is as large as it is: the frames fly
 * in under a second at 2.4 kbps, but a holder drains its down queue on its OWN tick with 6-9s of
 * jitter, and on a bench carrying four nodes' traffic an answer has been seen to take the better
 * part of twenty. Sizing this from airtime is the mistake that produced the 5s window above.
 *
 * TWO RE-ASKS AND NOT ONE, because the residual frame loss on this bench is around 8% and the
 * exchange has two frames in it: a transfer that gave up after a single retry would fail about one
 * time in sixty on an object small enough to need one exchange, which is far too often for a suite
 * that fetches several objects in a row.
 *
 * AND THIS IS THE SEAM THE TRANSFER POLICY WILL FEED. The agreed policy artifact carries a
 * `stall_hours` of its own -- "fail if no progress for three days" -- which is the OUTER bound on a
 * whole transfer and a different quantity from this one, which is the bound on the store's patience
 * with a single insert. When the policy lands, it supplies this value per transfer instead of the
 * constant below; the parameter on `insert_begin` exists so that nothing else has to change. */
#ifndef IOTDATA_NODE_CONTENT_TRANSFER_REASK_S
#define IOTDATA_NODE_CONTENT_TRANSFER_REASK_S 25u
#endif
#ifndef IOTDATA_NODE_CONTENT_TRANSFER_ROUNDTRIP_S
#define IOTDATA_NODE_CONTENT_TRANSFER_ROUNDTRIP_S 20u
#endif
#ifndef IOTDATA_NODE_CONTENT_TRANSFER_STALL_S
#define IOTDATA_NODE_CONTENT_TRANSFER_STALL_S 90u
#endif
/* AND A FOURTH NUMBER, WHICH IS NOT A PATIENCE AT ALL: how long after the last byte landed a
 * requester waits before asking for the NEXT run. The three above all answer "how long do we put up
 * with silence"; this one answers "has the answer we were sent finished arriving".
 *
 * WHY IT HAD TO EXIST (measured on the bench, 2026-12-12, the 5 K rung). `_due()` paced on
 * `quiet_ms`, which is the later of the last ask and the last byte -- so EVERY exchange, successful
 * or not, cost a whole re-ask period. A sensor's re-ask period is quantised up to a whole receive
 * cycle (two of them, 120s: an answer that misses our window cannot arrive until the next one), and
 * a 24-chunk burst is 768 bytes, so a 5120-byte object advanced 768 bytes every 120s and took
 *
 *     I (304766) content: fetching 00101e, 5120 byte(s), 160 chunk(s)
 *     I (1457426) content: 00101e 4224 of 5120 bytes          <- 19 minutes, and not finished
 *
 * -- nineteen minutes to get four fifths of the way, with the medium idle for half of it. The
 * object was then abandoned, because the holder's offer had been replaced by then.
 *
 * THE DISTINCTION THAT MAKES THIS SAFE. A re-ask after silence is a SECOND request for bytes
 * nobody sent: it costs airtime on a shared medium and may be answering a question the holder
 * already answered (see `stat_stale`). A continuation after progress is the SAME request count --
 * seven asks for 160 chunks either way -- moved earlier in time. So this spends no extra airtime
 * per object; it only stops leaving the medium idle while a transfer the operator asked for sits
 * half-written. And it is self-limiting in the one direction that matters: the fast path requires
 * that the LAST ask actually bought bytes, so a holder that has gone quiet still costs a full
 * re-ask period before anybody asks again.
 *
 * THE VALUE IS SIZED ON THE INTER-FRAME GAP AND NOTHING ELSE, because the only thing it must not do
 * is fire in the MIDDLE of a burst -- asking bumps the tag (§5), which invalidates every frame of
 * that burst still in flight. Measured, same bench, consecutive frames of one answer:
 *
 *     I (2240846) content: 00101e 384 of 5120 bytes
 *     I (2241966) content: 00101e 576 of 5120 bytes      <- 1.12s apart, and consistently so
 *
 * 8s is seven frame times. IF `stat_stale` EVER READS HIGH, THIS IS THE NUMBER TO RAISE: it means
 * bursts are arriving more slowly spaced than this, which is a holder-side drain and not a loss. */
#ifndef IOTDATA_NODE_CONTENT_TRANSFER_SETTLE_S
#define IOTDATA_NODE_CONTENT_TRANSFER_SETTLE_S 8u
#endif
_Static_assert((unsigned)IOTDATA_NODE_CONTENT_TRANSFER_STALL_S >= 2u * (unsigned)IOTDATA_NODE_CONTENT_TRANSFER_REASK_S + (unsigned)IOTDATA_NODE_CONTENT_TRANSFER_ROUNDTRIP_S,
               "a transfer's quiet tolerance must admit two re-asks AND the round trip each one needs, or the re-ask can never save it");
_Static_assert((unsigned)IOTDATA_NODE_CONTENT_TRANSFER_SETTLE_S >= 2u && (unsigned)IOTDATA_NODE_CONTENT_TRANSFER_SETTLE_S < (unsigned)IOTDATA_NODE_CONTENT_TRANSFER_REASK_S,
               "the settle delay must be long enough to outlast a burst's inter-frame gap and shorter than the re-ask period it is a refinement of");

/* HOW MANY TIMES A HOLDER MAY SAY IT HAS NOTHING BEFORE WE BELIEVE IT -- I.56.
 *
 * A NAK (an empty CHUNKS answer, see `_nak()` above) is one turn of a conversation and not a
 * verdict, because a holder's "no" can be transient: a store that failed to open, a file being
 * replaced underneath it, a cache that has evicted and could re-acquire by the time we ask again.
 * Matt's framing, 2026-12-13: *"contemplate a gateway that gets asked for something that it has a
 * temporary loading failure or something. it would nak, and the node will retry again in some
 * period for a couple of times, before entirely giving up."*
 *
 * THREE, because that is a couple of chances at a transient fault without turning a dead object
 * into a long argument. Spaced at one ROUND TRIP -- `roundtrip_s`, the policy figure that already
 * means "long enough for an answer to come back" -- so giving up takes about a minute against the
 * five that `stall_s` alone costs today. A round trip rather than `SETTLE_S` because a NAK is the
 * opposite of progress, and rather than `reask_s` because that is back to waiting.
 *
 * A BUILD CONSTANT AND NOT A CONFIG ROW, FOR NOW. I.45's three figures became rows the day a test
 * needed to move them; a fourth added on spec is what this project's notes argue against. The seam
 * is here when something wants it.
 *
 * COUNTED CONSECUTIVELY, AND PROGRESS CLEARS IT: two NAKs and then a burst is a holder that
 * recovered, not a holder on its last chance. Same reasoning as `moved_since_ask`. */
#ifndef IOTDATA_NODE_CONTENT_TRANSFER_NAKS_MAX
#define IOTDATA_NODE_CONTENT_TRANSFER_NAKS_MAX 3u
#endif
_Static_assert((unsigned)IOTDATA_NODE_CONTENT_TRANSFER_NAKS_MAX >= 1u, "a budget of zero would make the first NAK final, which is the one thing it must not be");

// -----------------------------------------------------------------------------------------------------------------------------------------
// THE TRANSFER POLICY -- the first slice of it, and what it is a slice OF
//
// The three numbers above were build constants, which is the shape the OFFERS caps were in until
// I.39 and it fails the same way: the node that needs them changed is the one in the field that
// cannot be reflashed, and the right values depend on the SITE -- a bench carrying four nodes'
// traffic answers in twenty seconds where a quiet link answers in two.
//
// WHAT THIS SLICE DOES NOT CARRY, NAMED SO IT IS NOT MISTAKEN FOR DONE. The policy agreed on
// 2026-12-10 is five fields in 60 bits, and the other two are the ones with real mechanism behind
// them:
//
//     rate_chunks_per_hour : 16   a TOKEN BUCKET, refilled on the scheduler's clock -- the budget a
//     burst_hours          :  4   solar sensor is protected by, and the headline purpose of the
//                                 whole policy ("I am prepared to receive 10 KB an hour")
//     deadline_hours       : 12   the outer bounds on a WHOLE transfer, as against the three
//     stall_hours          : 12   second-scale numbers here, which bound one exchange
//
// AND THE REASON THEY ARE NOT HERE IS A CLOCK, not appetite. Hour-scale bounds have to run on
// `sched_clock_ms` -- RTC-held and fed the deep-sleep span by iotdata_node_schedule_elapsed() --
// because `hw_time_ms()` reads esp_timer and RESTARTS AT ZERO on every wake. On the node these
// bounds exist to protect, a sleepy one, a deadline measured on the tick count would be wrong by
// the whole of the sleep. Building them on the clock this module is currently handed would be
// building something subtly wrong, so they wait for the slice that brings the right clock in.
//
// SO THIS SLICE IS THE SECOND-SCALE HALF, and it buys three things: the numbers become rows, the
// I.37 invariant is enforced against OPERATOR input and not only against the build, and the
// re-ask DECISION moves off the application and into here -- see `_due()`.
// -----------------------------------------------------------------------------------------------------------------------------------------

/* HOW LONG ONE EXCHANGE IS ALLOWED TO TAKE, in three numbers that are only meaningful together.
 *
 * 0 MEANS "THE BUILD'S VALUE" FOR EVERY ONE OF THEM, and that is the opposite convention from
 * IOTDATA_NODE_CONTENT_OFFERS_MAX, where 0 is a real and restrictive answer ("hold no offers").
 * The difference is whether 0 is a thing an operator could want: a re-ask period of zero re-asks on
 * every tick, a round trip of zero claims an answer is instant, and a quiet tolerance of zero
 * abandons a transfer before it starts. None of the three has a useful zero, so the value is free
 * to mean "I am not stating this one" -- which is also what an application that never mentions the
 * policy gets, so a build with no config behaves exactly as the constants say. */
typedef struct {
    uint16_t reask_s;     /* ask again after this much quiet; 0 = the build's */
    uint16_t roundtrip_s; /* what one exchange needs, holder's drain tick included; 0 = the build's */
    uint16_t stall_s;     /* the STORE's patience with this insert; 0 = the build's */
} iotdata_node_content_transfer_policy_t;

#define _IOTDATA_NODE_CONTENT_TRANSFER_OR(v, dflt) (((v) != 0u) ? (uint32_t)(v) : (uint32_t)(dflt))

typedef struct {
    bool active;
    uint32_t id;
    /* THE POLICY, AND IT OUTLIVES A TRANSFER -- which is why it is in here despite being a property
       of the NODE rather than of this job. `begin()` needs `stall_s` before there is a transfer to
       hang it on, and this module keeps no statics (nothing in the node layer does), so the only
       state that spans transfers is this struct. `begin()` therefore carries it across the wipe,
       exactly as the offers table carries `advertised_ms` across a re-description. When the policy
       becomes settable PER TRANSFER -- including on a running one, which the 2026-12-10 design
       calls for -- this is already the right place for it to live. */
    iotdata_node_content_transfer_policy_t policy;
    uint32_t size; /* AS THE MANIFEST STATED IT, and the only reason this is kept: it is what the
                      receiver clamps a padded final run against (§4) */
    uint8_t tag;   /* the attempt we are on, four bits, wrapping */
    uint32_t began_ms, asked_ms;
    uint32_t moved_ms;    /* WHEN A BYTE LAST LANDED, which is what re-asking should be paced against
                             rather than when we last asked. A multi-frame answer drains over several
                             of the holder's ticks, so a requester pacing on `asked_ms` re-asks in the
                             MIDDLE of the burst it is being sent -- and re-asking bumps the tag, which
                             invalidates every frame still in flight. Pacing on progress instead means
                             a burst that is arriving is left alone and a burst that stopped is not. */
    bool moved_since_ask; /* DID THE LAST ASK ACTUALLY BUY BYTES -- the one bit that separates a
                             continuation from a re-ask. Set when a run is written (our own answer
                             or an overheard one: both move the mark, and both mean the holder is
                             talking), cleared when an ask goes out. `_due()` reads it, and the
                             reason it is a flag rather than a comparison of counters is that
                             `stat_served` and `stat_snarfed` are a reader's instrument and must
                             stay monotonic -- a snapshot of them in here would be a second copy
                             of the same fact, which §9 forbids for exactly the reason `quiet_ms`
                             is a function: two copies drift and the first missed tick lies. */
    /* Counters, so that a transfer that is not progressing can be diagnosed from the outside
       rather than inferred from two stores disagreeing. */
    /* HOW MANY TIMES RUNNING THE HOLDER HAS SAID IT HAS NOTHING -- I.56. Consecutive, cleared by any
       progress, and compared against NAKS_MAX to decide that the object is genuinely not there. Kept
       as a count rather than a timestamp because the PACING comes from `quiet_ms` (one round trip,
       in `_due()`) and a second clock in here would be the drift §9 forbids. */
    uint8_t naks;
    uint32_t stat_asked;   /* RANGES values built */
    uint32_t stat_naks;    /* NAKs taken in total, which is NOT `naks`: this one is monotonic, for a
                              reader asking whether a transfer argued with its holder on the way. */
    uint32_t stat_snarfed; /* CHUNKS values accepted that were ANSWERS TO SOMEBODY ELSE -- see the
                              snarf entry point. Separate from stat_served because the two say
                              different things about the air: served bytes cost us an ask, snarfed
                              bytes cost us nothing, and a suite proving opportunism has to be able
                              to tell "it worked" from "it happened to be our own answer". */
    uint32_t stat_served;  /* CHUNKS values accepted */
    uint32_t stat_chunks;  /* chunks written */
    uint32_t stat_skipped; /* runs dropped because they did not land on the high-water mark:
                              duplicates, and the answers of a second holder (§10) */
    uint32_t stat_stale;   /* answers to an attempt we have already moved on from */
    uint32_t stat_broken;  /* values that did not parse whole, rejected before a byte was written */
    uint32_t stat_widened; /* a configured quiet tolerance raised to keep the retry path reachable */
} iotdata_node_content_transfer_t;

/* SET THE POLICY, CLAMPED SO THE REST OF THIS FILE CAN TREAT IT AS TRUE.
 *
 * THE INVARIANT IS I.37's, AND CONFIG CAN NOW BREAK WHAT THE _Static_assert PROTECTED. The build
 * relationship -- a quiet tolerance that admits two re-asks AND the round trip each one needs -- is
 * asserted above, where a reader is reliably looking. An operator typing three rows is not bound by
 * that assertion at all, and the failure it prevents is exactly the one that cost the bench a day:
 * at a re-ask of 25s against a store that gave up at 30s, the retry fired five seconds before the
 * insert was abandoned and could never be answered in time -- `asked=2 skipped=0 stale=0 broken=0`,
 * four healthy counters and no object. A row that can reproduce that is a row that must be clamped.
 *
 * AND IT IS `stall_s` THAT GIVES WAY, never the other two. Both would restore the inequality, so
 * the choice is which instruction to honour: an operator who sets a long re-ask period is asking to
 * spend LESS AIRTIME, and shortening it to fit would spend more than they asked for -- silently,
 * and on a shared medium. Raising the quiet tolerance only costs PATIENCE, which is the cheaper of
 * the two to take without being asked, and it keeps the retry path alive, which is the whole point
 * of the inequality. Counted, so an operator can see that a figure they set was widened.
 *
 * THE CLAMP IS COMPUTED FROM THE EFFECTIVE VALUES, not the stated ones, or a policy that states
 * only `stall_s` would be checked against zeroes and left alone. */
static inline void iotdata_node_content_transfer_policy_set(iotdata_node_content_transfer_t *const t, const iotdata_node_content_transfer_policy_t *const p) {
    if (t == NULL || p == NULL)
        return;
    t->policy = *p;
    const uint32_t reask = _IOTDATA_NODE_CONTENT_TRANSFER_OR(t->policy.reask_s, IOTDATA_NODE_CONTENT_TRANSFER_REASK_S);
    const uint32_t round = _IOTDATA_NODE_CONTENT_TRANSFER_OR(t->policy.roundtrip_s, IOTDATA_NODE_CONTENT_TRANSFER_ROUNDTRIP_S);
    const uint32_t stall = _IOTDATA_NODE_CONTENT_TRANSFER_OR(t->policy.stall_s, IOTDATA_NODE_CONTENT_TRANSFER_STALL_S);
    uint32_t floor_s = 2u * reask + round;
    if (floor_s > 0xFFFFu)
        floor_s = 0xFFFFu; /* the field is a u16, and a policy cannot ask for more patience than it can hold */
    if (stall < floor_s) {
        t->policy.stall_s = (uint16_t)floor_s;
        t->stat_widened++;
    }
}

/* THE THREE AS THE REST OF THE FILE ASKS FOR THEM: questions and not fields, for I.39's reason --
   the policy may change under us, and a mirrored copy would be a second thing to keep in step. */
static inline uint32_t iotdata_node_content_transfer_reask_s(const iotdata_node_content_transfer_t *const t) {
    return (t == NULL) ? (uint32_t)IOTDATA_NODE_CONTENT_TRANSFER_REASK_S : _IOTDATA_NODE_CONTENT_TRANSFER_OR(t->policy.reask_s, IOTDATA_NODE_CONTENT_TRANSFER_REASK_S);
}
/* ALL THREE ARE ASKED OF THE MODULE AND NOT READ BACK OUT OF CONFIG, including this one, which had
   no accessor until the console needed to print it. Reading the row instead would report the STATED
   figure: 0 means "the build's" per field, and the seam may have widened the tolerance -- so a
   reader would be shown a policy the node is not running. */
static inline uint32_t iotdata_node_content_transfer_roundtrip_s(const iotdata_node_content_transfer_t *const t) {
    return (t == NULL) ? (uint32_t)IOTDATA_NODE_CONTENT_TRANSFER_ROUNDTRIP_S : _IOTDATA_NODE_CONTENT_TRANSFER_OR(t->policy.roundtrip_s, IOTDATA_NODE_CONTENT_TRANSFER_ROUNDTRIP_S);
}
static inline uint32_t iotdata_node_content_transfer_stall_s(const iotdata_node_content_transfer_t *const t) {
    return (t == NULL) ? (uint32_t)IOTDATA_NODE_CONTENT_TRANSFER_STALL_S : _IOTDATA_NODE_CONTENT_TRANSFER_OR(t->policy.stall_s, IOTDATA_NODE_CONTENT_TRANSFER_STALL_S);
}

/* Start fetching `id`, with the size and hash THE MANIFEST STATED -- which is where they must come
   from: a transfer verifies against what it was promised, not against what it was sent. The store
   owns the declaration and the single insert slot, so this is mostly a delegation, and the ONE
   ACTIVE JOB RULE comes along with it for free. */
static inline iotdata_node_content_status_t iotdata_node_content_transfer_begin(iotdata_node_content_transfer_t *const t, iotdata_node_content_t *const c, const uint32_t id, const uint32_t size, const uint64_t hash, const uint32_t now_ms) {
    if (t == NULL)
        return IOTDATA_NODE_CONTENT_ERR_STATE;
    /* THE STORE IS THE AUTHORITY ON WHETHER ONE IS ALREADY RUNNING, and this does not keep its own
       opinion -- the same principle that makes the high-water mark a question rather than a field.
       `insert_begin` refuses while an insert is live, so §10's one-outstanding-request rule is
       enforced in exactly one place. A guard on `t->active` was tried here and removed: it was
       redundant while an insert was live, and WRONG once one had timed out, because it would have
       refused a fresh transfer until somebody remembered to call `_tick` first.
       The order below matters: nothing is overwritten unless a new insert actually started. */
    /* THE QUIET TOLERANCE IS OURS TO DECLARE, and passing it is not optional: the store's default
       is the cable's, which is shorter than one of our own re-ask periods. See the three constants
       above and the measurement that put them there. */
    const iotdata_node_content_status_t rc = iotdata_node_content_insert_begin(c, id, size, hash, iotdata_node_content_transfer_stall_s(t), now_ms);
    if (rc != IOTDATA_NODE_CONTENT_OK)
        return rc;
    /* `moved_ms` AND `asked_ms` BOTH START AT `now_ms`, and that is not cosmetic: tick 0 is not an
       instant (the 24.855-day trap), so a zero here would make `quiet_ms` read as the whole age of
       the clock on the first look and fire a re-ask before the first ask had even gone out. */
    /* THE POLICY SURVIVES THE WIPE, because it is the node's and not this job's -- see the struct.
       Carried through the initialiser rather than restored after it, so there is no window in which
       the struct holds a zero policy that a concurrent reader could see as "the build's". */
    const iotdata_node_content_transfer_policy_t pol = t->policy;
    const uint32_t widened = t->stat_widened;
    *t = (const iotdata_node_content_transfer_t){ .active = true, .id = id, .size = size, .began_ms = now_ms, .asked_ms = now_ms, .moved_ms = now_ms, .policy = pol, .stat_widened = widened };
    return IOTDATA_NODE_CONTENT_OK;
}

/* Build the next RANGES value: everything from the high-water mark to the end of the object, in
 * one range, capped at the 255 chunks a descriptor can name. Returns the length, or 0.
 *
 * THE TAG IS BUMPED HERE, AT BUILD TIME, and that is deliberate even though it is the shape of
 * I.34 -- a value spent on a frame that may never fly. It is not the same case: `told` was a
 * SCARCE allowance, eight of them for an offer's whole life, so spending one on a refused frame
 * retired the offer. An attempt tag is a four-bit sequence whose only job is to make this frame
 * differ from the last one (§5), it wraps, and nothing is rationed by it. A refused ask therefore
 * burns a tag value and costs nothing. It must be committed here regardless, for the reason
 * advertise() must: the bytes carry it, and nothing below this knows whether a radio will take
 * them.
 *
 * `maxframes` IS THE CALLER'S, because only the caller knows what window it has open -- the same
 * airtime arithmetic the down path already does (§10). 0 is passed through and reads as 1 at the
 * far end, so a caller with nothing to say asks conservatively rather than burstily. */
static inline size_t iotdata_node_content_transfer_ask(iotdata_node_content_transfer_t *const t, const iotdata_node_content_t *const c, uint8_t *const out, const size_t outsize, const uint8_t maxframes, const uint32_t now_ms) {
    if (t == NULL || !t->active || out == NULL)
        return 0u;
    uint32_t have = 0u, want = 0u;
    iotdata_node_content_insert_progress(c, NULL, &have, &want);
    if (have >= t->size)
        return 0u; /* nothing outstanding: there is no such thing as a request for no chunks worth
                      putting on the air, even though the codec can encode one */
    const uint32_t first = have / (uint32_t)IOTDATA_CONTENT_CHUNK_BYTES;
    uint32_t count = iotdata_content_chunks_for(t->size) - first;
    if (count > (uint32_t)IOTDATA_CONTENT_RUN_CHUNKS_MAX)
        count = (uint32_t)IOTDATA_CONTENT_RUN_CHUNKS_MAX;
    t->tag = (uint8_t)((t->tag + 1u) & (uint8_t)IOTDATA_CONTENT_TAG_MAX);
    const iotdata_content_range_t r = { .start = (uint16_t)first, .count = (uint8_t)count };
    const size_t n = iotdata_content_ranges_encode(out, outsize, t->tag, t->id, maxframes, &r, 1u);
    if (n == 0u)
        return 0u;
    t->asked_ms = now_ms;
    t->moved_since_ask = false; /* this ask has bought nothing YET -- see `_due()` */
    t->stat_asked++;
    return n;
}

/* Take a CHUNKS value. Returns OK when something was written, and otherwise why not -- which a
 * caller may ignore, because every refusal here is survivable: the requester simply asks again.
 *
 * VALIDATED WHOLE BEFORE A BYTE IS WRITTEN, which is what `_chunks_valid()` is separate for: a
 * truncated frame written one good run at a time would leave the store holding bytes that the
 * final checksum would reject much later, having spent the airtime to fetch the rest.
 *
 * A RUN THAT DOES NOT LAND EXACTLY ON THE HIGH-WATER MARK IS SKIPPED, not failed. Two things
 * produce one: a duplicate, and a second holder answering the same request promiscuously (§10) --
 * both of which are the system working as designed. Skipping them here is what keeps the store's
 * strictly sequential insert a real assertion rather than something to be weakened: the store is
 * fed only ever the exact next bytes.
 *
 * THE MARK IS RE-READ PER RUN, because writing one moves it -- two runs in one value, the second
 * continuing the first, is the ordinary case for a multi-frame answer. */
/* OPPORTUNISM, AND WHY IT IS ONE FUNCTION WITH A FLAG RATHER THAN TWO. Everything a snarf has to
 * do, an ordinary answer has to do identically: the same header decode, the same high-water check,
 * the same receiver's clamp, the same insert. ONE field differs -- whether a run answering somebody
 * ELSE's attempt may be taken -- so a second copy of this function would be a second place for the
 * assembly rules to drift, and the assembly rules are the ones a checksum failure cannot localise.
 *
 * THE TAG IS THE ONLY THING A SNARF RELAXES, and the module already said this would be the fix:
 * "accept a stale tag whose bytes still land on the mark: the offset check and the final checksum
 * are what actually keep us honest, not the tag" (the stat_stale comment below, written before
 * anything overheard was ever taken). The id must still be OURS -- the one we are fetching -- so a
 * snarf is not a promiscuous read of the air: it is taking the answer to a question somebody else
 * asked about the very object we are already assembling, which is the case §10's decoupling of
 * asking from collecting makes common rather than exotic.
 *
 * WHAT IT CANNOT DO IS CHEAT THE SEQUENCE. A snarfed run lands on the high-water mark or it is
 * skipped, exactly as our own would be, so two requesters at different offsets help each other only
 * where their progress happens to meet. That is a real limit and not a bug to be fixed here: see
 * content-assembly-is-sequential, and the 5 K rung is where its value gets measured rather than
 * assumed. */
static inline iotdata_node_content_status_t _iotdata_node_content_transfer_chunks(iotdata_node_content_transfer_t *const t, iotdata_node_content_t *const c, const uint8_t *const val, const size_t vlen,
                                                                                 const bool overheard, const uint32_t now_ms) {
    uint8_t kind = 0u, tag = 0u;
    uint32_t id = 0u;
    if (t == NULL || !t->active || c == NULL)
        return IOTDATA_NODE_CONTENT_ERR_STATE;
    if (!iotdata_content_header_decode(val, vlen, &kind, &tag, &id) || kind != (uint8_t)IOTDATA_CONTENT_CHUNKS)
        return IOTDATA_NODE_CONTENT_ERR_STATE;
    if (id != t->id)
        return IOTDATA_NODE_CONTENT_ERR_ID; /* somebody else's transfer, overheard */
    if (tag != t->tag && !overheard) {
        /* AN ANSWER TO AN ATTEMPT WE HAVE MOVED ON FROM. Counted rather than merely dropped,
           because §10 decouples asking from collecting -- a station may ask on one cycle and
           listen on the next -- so a requester that re-asks too eagerly throws away answers that
           are still in flight, and this counter is how that shows up. If it ever reads high, the
           cheap fix is to accept a stale tag whose bytes still land on the mark: the offset check
           and the final checksum are what actually keep us honest, not the tag. */
        t->stat_stale++;
        return IOTDATA_NODE_CONTENT_ERR_STATE;
    }
    if (!iotdata_content_chunks_valid(val, vlen)) {
        t->stat_broken++;
        return IOTDATA_NODE_CONTENT_ERR_SIZE;
    }
    /* A VALID ANSWER TO OUR OWN ASK, CARRYING NOTHING: the holder has told us it has none of what we
     * asked for -- I.56's NAK. It got past the tag check above, so it answers the attempt we are on
     * and nobody else's, which is what makes it safe to act on.
     *
     * AN OVERHEARD EMPTY ANSWER IS NOT OUR NAK and is dropped here: it is somebody else being told
     * no, about an object we may yet be served. The snarf door exists to take BYTES off another
     * station's answer, and there are none in this one.
     *
     * COUNTED AND NOT ACTED ON. This function writes bytes; it does not end transfers. `_due()`
     * shortens the wait to one round trip and `_refused()` reports the budget being spent, which
     * keeps the decision with the caller that owns the store. */
    size_t nak_runs = 0u;
    iotdata_content_chunks_tally(val, vlen, &nak_runs, NULL);
    if (nak_runs == 0u) {
        if (overheard)
            return IOTDATA_NODE_CONTENT_ERR_STATE; /* somebody else's no, and tags are four bits:
                                                      a coincidence is not evidence about us */
        if (t->naks < 0xFFu)
            t->naks++;
        t->stat_naks++;
        t->moved_since_ask = false; /* it answered, and it moved nothing: not a continuation */
        return IOTDATA_NODE_CONTENT_ERR_ABSENT;
    }

    size_t cursor = 0u;
    uint16_t start = 0u;
    uint8_t count = 0u;
    const uint8_t *data = NULL;
    uint32_t took = 0u;
    iotdata_node_content_status_t rc = IOTDATA_NODE_CONTENT_OK;
    while (iotdata_content_chunks_next(val, vlen, &cursor, &start, &count, &data)) {
        uint32_t have = 0u;
        iotdata_node_content_insert_progress(c, NULL, &have, NULL);
        const uint32_t off = (uint32_t)start * (uint32_t)IOTDATA_CONTENT_CHUNK_BYTES;
        if (off != have || off >= t->size) {
            t->stat_skipped++;
            continue;
        }
        /* THE RECEIVER'S CLAMP (§4): the run is count x 32 on the wire and its tail may be the
           sender's zero padding, so what gets written is bounded by the size the MANIFEST stated. */
        uint32_t span = (uint32_t)count * (uint32_t)IOTDATA_CONTENT_CHUNK_BYTES;
        if (off + span > t->size)
            span = t->size - off;
        rc = iotdata_node_content_insert_write(c, off, data, (size_t)span, now_ms);
        if (rc != IOTDATA_NODE_CONTENT_OK)
            return rc; /* A REFUSAL STICKS in the store, so there is no point feeding it the rest */
        t->stat_chunks += count;
        took += span;
        t->moved_ms = now_ms;      /* progress, so the quiet clock restarts -- see `moved_ms` */
        t->moved_since_ask = true; /* and the holder is talking, so the next ask is a continuation */
        t->naks = 0u;              /* AND IT HAS STOPPED SAYING NO (I.56): two refusals followed by a
                                      burst is a holder that recovered, which is the whole case the
                                      budget exists to survive. Consecutive, so bytes clear it. */
    }
    if (took == 0u)
        return IOTDATA_NODE_CONTENT_ERR_OFFSET;
    /* AND THE TWO ARE COUNTED APART, not summed: `served` is what our own asking bought, which is
       what the re-ask arithmetic is judged on, and `snarfed` is what the air gave us for free. A
       single counter would make an opportunistic transfer look like an efficient one. */
    if (overheard)
        t->stat_snarfed++;
    else
        t->stat_served++;
    return IOTDATA_NODE_CONTENT_OK;
}

/* AN ANSWER TO OUR OWN ASK. */
static inline iotdata_node_content_status_t iotdata_node_content_transfer_on_chunks(iotdata_node_content_transfer_t *const t, iotdata_node_content_t *const c, const uint8_t *const val, const size_t vlen,
                                                                                   const uint32_t now_ms) {
    return _iotdata_node_content_transfer_chunks(t, c, val, vlen, false, now_ms);
}

/* AN ANSWER TO SOMEBODY ELSE'S, ABOUT AN OBJECT WE WANT. Called from the path a dispatcher takes
   when a frame is NOT addressed to this node -- where the only thing that happened before was a
   counter going up. Returns OK only when bytes were actually written, so a caller may use it as
   the question "was that worth overhearing".
 *
 * IT IS SAFE TO CALL ON EVERY FOREIGN FRAME, which is what makes it usable from a hot path: with no
 * transfer running it refuses on the first test, and for any other id it refuses on the third. */
static inline iotdata_node_content_status_t iotdata_node_content_transfer_snarf(iotdata_node_content_transfer_t *const t, iotdata_node_content_t *const c, const uint8_t *const val, const size_t vlen,
                                                                               const uint32_t now_ms) {
    return _iotdata_node_content_transfer_chunks(t, c, val, vlen, true, now_ms);
}

/* HOW LONG SINCE ANYTHING HAPPENED, in ms: the age of the later of the last ask and the last byte
   accepted. This is the number to pace a re-ask on. Zero when nothing is running, which reads
   correctly at a call site that asks "has it gone quiet for long enough" -- an idle transfer has
   not gone quiet, it has gone away.

   WHY A FUNCTION AND NOT A FIELD. It is a question about two instants and the clock, and §9's rule
   is that a derived quantity is asked for and never mirrored -- the same reason the high-water mark
   is read from the store rather than kept here. A `quiet_ms` field would have to be stepped by
   somebody on a tick, and the first missed tick would make it lie. */
static inline uint32_t iotdata_node_content_transfer_quiet_ms(const iotdata_node_content_transfer_t *const t, const uint32_t now_ms) {
    if (t == NULL || !t->active)
        return 0u;
    /* THE LATER OF THE TWO, compared as a DIFFERENCE and never as `a > b`: these are tick counts
       that wrap at 24.855 days, and a plain comparison picks the wrong one across the wrap. */
    const uint32_t since_ask = now_ms - t->asked_ms;
    const uint32_t since_move = now_ms - t->moved_ms;
    return (since_move < since_ask) ? since_move : since_ask;
}

/* IS IT TIME TO ASK AGAIN? -- and moving this one predicate off the application is most of what
 * makes the policy "built into the node platform" rather than advice each app reimplements.
 *
 * IT WAS THE RELAY'S, and the relay was the only node that could fetch at all, so nothing noticed:
 * `relay_content_transfer_tick` compared `quiet_ms()` against RELAY_CONTENT_REASK_S, a local alias
 * for the module constant. An alias is honest about one build and silent about the policy -- the
 * second application to fetch would have had to know that the comparison existed, that it belonged
 * to it, and which of three numbers it should use; and a policy row changed at runtime would have
 * reached the module and not the app that was doing the deciding.
 *
 * SO THE DECISION COMES HERE AND THE APPLICATION KEEPS THE ACT. This answers whether to ask; the
 * caller still builds the frame and spends the airtime, because only it knows what window is open
 * (the same division `_ask`'s `maxframes` already makes). That is the smallest seam that puts the
 * policy in one place.
 *
 * A TRANSFER THAT IS NOT RUNNING IS NEVER DUE, so a caller may ask without checking first.
 *
 * AND IT ANSWERS TWO QUESTIONS, NOT ONE, which is the 2026-12-12 change and the reason the 5 K rung
 * is a ten-minute test rather than a forty-minute one (see SETTLE_S above for the measurement):
 *
 *   SILENCE  -- nothing has happened for a whole re-ask period. Ask again, because the last ask or
 *               the last answer may have been lost, and this is what `reask_s` is the patience for.
 *   PROGRESS -- the last ask was answered, and the answer has now stopped arriving. Ask again,
 *               because the object is incomplete and the holder has just demonstrated it is
 *               listening. This is a CONTINUATION, not a retry: the same total number of asks for
 *               the object, placed as soon as the previous answer is complete.
 *
 * THE PROGRESS ARM CANNOT RUN AWAY, and it is worth being explicit about why, because "ask more
 * often" is exactly the kind of change that sounds like it spends somebody else's airtime. It
 * requires `moved_since_ask`, which `_ask()` clears: one ask, one continuation, and only after that
 * ask has been answered. Lose the answer and the flag stays clear, so the cost of silence is
 * unchanged at a full re-ask period. The object's total ask count is set by its chunk count and the
 * burst size, and neither of those moves.
 *
 * WHAT STILL DECIDES WHETHER THE ASK FLIES is the caller, unchanged: a sleepy node's app refuses an
 * ask with less window left than a round trip needs, so on that class this arm mostly means "at the
 * start of the next window" rather than "in eight seconds". That is the halving. */
static inline bool iotdata_node_content_transfer_due(const iotdata_node_content_transfer_t *const t, const uint32_t now_ms) {
    if (t == NULL || !t->active)
        return false;
    const uint32_t quiet_ms = iotdata_node_content_transfer_quiet_ms(t, now_ms);
    if (quiet_ms >= iotdata_node_content_transfer_reask_s(t) * 1000u)
        return true;
    /* A NAK -- the holder has answered and had nothing (I.56). It demonstrably heard us, so the
       full re-ask period is the wrong patience: waiting it out is what made a transient fault cost
       five minutes. ONE ROUND TRIP, measured by `quiet_ms` from the ask the NAK answered rather
       than from the NAK itself, because a second timestamp in here would be the drift this file
       refuses everywhere else -- and a NAK arrives a frame time after the ask, so the two differ by
       less than the jitter either way. Capped by the budget: past it the transfer is over and
       `_refused()` says so, rather than asking a holder that has now said no three times. */
    if (t->naks > 0u && t->naks < (uint8_t)IOTDATA_NODE_CONTENT_TRANSFER_NAKS_MAX && quiet_ms >= iotdata_node_content_transfer_roundtrip_s(t) * 1000u)
        return true;
    return t->moved_since_ask && quiet_ms >= (uint32_t)IOTDATA_NODE_CONTENT_TRANSFER_SETTLE_S * 1000u;
}

/* A TRANSFER THAT CAME BACK FROM A SLEEP -- I.54(b). The state here is plain data with no pointers,
 * so a caller can keep it across a deep sleep in RTC memory and hand it straight back; what it
 * CANNOT keep is the meaning of its timestamps, because the tick clock restarts at zero on every
 * wake. This restamps them and nothing else.
 *
 * RESTAMPED TO NOW RATHER THAN CARRIED FORWARD, for the same reason the store's resume does it:
 * `reask_s` and `stall_s` ask *how long since something happened*, and the honest answer across a
 * sleep is "since I was last awake". A sleeping node was not listening, so the holder's silence
 * during it is not evidence about the holder. Carried forward, the stamps are from before a clock
 * reset -- `now_ms - asked_ms` underflows to about four billion -- and every patience in the module
 * expires on the first wake, which is the fault this change exists to remove wearing a different
 * hat.
 *
 * THE TAG IS NOT TOUCHED, deliberately. It identifies the attempt a holder is answering, and an
 * answer still in the air when the node slept is answering the tag we went to sleep on. Bumping it
 * here would throw away exactly the burst most likely to be arriving.
 *
 * The counters are not touched either: they are a reader's instrument and must stay monotonic
 * across the life of the object, which is more than the life of one wake.
 *
 * Returns true if there was a transfer to restamp. */
static inline bool iotdata_node_content_transfer_resume(iotdata_node_content_transfer_t *const t, const uint32_t now_ms) {
    if (t == NULL || !t->active)
        return false;
    t->began_ms = now_ms;
    t->asked_ms = now_ms;
    t->moved_ms = now_ms;
    t->moved_since_ask = false; /* whatever the last ask bought, it is not a continuation now */
    return true;
}

/* HAS THE HOLDER SAID NO ENOUGH TIMES TO BE BELIEVED -- I.56, and it is a question rather than an
 * action for the same reason `_due()` is: the caller owns the store, so the caller aborts the
 * insert. The status to abort with is `ERR_ABSENT`, which is what the holder actually told us, and
 * that matters beyond wording: today a destroyed object, an evicted cache entry and a dead radio all
 * end a transfer as `timed out`, and only the last one is a radio problem. A transfer ending as
 * *no such content id* is a transfer whose holder answered.
 *
 * A TRANSFER THAT IS NOT RUNNING IS NEVER REFUSED, so a caller may ask without checking first. */
static inline bool iotdata_node_content_transfer_refused(const iotdata_node_content_transfer_t *const t) {
    return t != NULL && t->active && t->naks >= (uint8_t)IOTDATA_NODE_CONTENT_TRANSFER_NAKS_MAX;
}

/* Has the store finished with the insert this transfer owns? Clears our half when it has, so that
   `_begin()` can be called again. WHAT HAPPENED is not reported here: the store's tick already
   returns ARRIVED or INSERT_FAILED to the caller, and saying it twice would be two answers to keep
   in step. Returns true while the transfer is still running. */
static inline bool iotdata_node_content_transfer_tick(iotdata_node_content_transfer_t *const t, const iotdata_node_content_t *const c) {
    if (t == NULL || !t->active)
        return false;
    if (!iotdata_node_content_insert_active(c)) {
        t->active = false;
        return false;
    }
    return true;
}

/* Abandon it. The store's insert is aborted too -- its tick destroys the scratch and reports -- so
   this leaves nothing behind on either side. */
static inline void iotdata_node_content_transfer_abort(iotdata_node_content_transfer_t *const t, iotdata_node_content_t *const c, const iotdata_node_content_status_t why) {
    if (t == NULL || !t->active)
        return;
    iotdata_node_content_insert_abort(c, why);
    t->active = false;
}

static inline bool iotdata_node_content_transfer_active(const iotdata_node_content_transfer_t *const t) {
    return t != NULL && t->active;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// THE DUPLICATED DEFAULTS, MADE TO AGREE -- same arrangement as the bottom of
// iotdata_node_content_manifest.h and for the same reason: iotdata_node_config_content.h is a
// row-definition header with no includes, and applications expand its rows before this module is in
// scope, so it carries LITERAL copies. This is a place that can see both. Guarded, because a
// translation unit without the config header has nothing to check.
// -----------------------------------------------------------------------------------------------------------------------------------------

#ifdef IOTDATA_NODE_CONFIG_CONTENT_H
_Static_assert((unsigned)IOTDATA_NODE_CONFIG_CONTENT_TRANSFER_REASK_S == (unsigned)IOTDATA_NODE_CONTENT_TRANSFER_REASK_S, "the config default and the build default for the re-ask period are one number in two places");
_Static_assert((unsigned)IOTDATA_NODE_CONFIG_CONTENT_TRANSFER_ROUNDTRIP_S == (unsigned)IOTDATA_NODE_CONTENT_TRANSFER_ROUNDTRIP_S, "the config default and the build default for the round trip are one number in two places");
_Static_assert((unsigned)IOTDATA_NODE_CONFIG_CONTENT_TRANSFER_STALL_S == (unsigned)IOTDATA_NODE_CONTENT_TRANSFER_STALL_S, "the config default and the build default for the quiet tolerance are one number in two places");
/* AND THE CONFIG DEFAULTS MUST SATISFY I.37's INEQUALITY TOO. The seam clamps whatever an operator
   types, so a bad DEFAULT would be silently corrected on every node rather than refused -- the one
   case where the clamp hides a mistake instead of containing one. Checked here so shipping it is a
   build failure rather than a fleet-wide quiet correction. */
_Static_assert((unsigned)IOTDATA_NODE_CONFIG_CONTENT_TRANSFER_STALL_S >= 2u * (unsigned)IOTDATA_NODE_CONFIG_CONTENT_TRANSFER_REASK_S + (unsigned)IOTDATA_NODE_CONFIG_CONTENT_TRANSFER_ROUNDTRIP_S,
               "the shipped config defaults cannot admit two re-asks and a round trip, so every node would silently widen its own quiet tolerance at startup");
#endif

#endif
