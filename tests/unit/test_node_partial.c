// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------
//
// test_node_partial.c - host tests for iotdata_node_partial.h: "the TLV after this one carries only
// some of its records".
//
// WHY THIS SUITE DID NOT EXIST UNTIL 2026-12-03, which is the most useful thing to know about it.
// `partial` was deliberately excluded from the antecedent unit sweep, and the condition for
// including it was stated: wait for a node TLV whose report actually needs two frames, so the
// partial is EXPLICITLY TRIGGERED rather than simulated. Testing a resume cursor against a fixture
// that never resumes is the vacuous-pass shape this tree keeps finding. VARIANT's re-key made its
// default answer 27 pairs over three frames, so the condition is met and this is the moment.
//
// AND THE MECHANISM HAD NEVER RUN. Every report path on the relay and the gateway passed a
// THROWAWAY partial -- `&(iotdata_node_partial_t){ 0 }` -- so the cursor advanced and died with the
// compound literal, chunk 0 went out carrying a marker that promised more, and the rest never came.
// So this file is not regression cover for working code; it is the first statement of what the
// contract IS. Several of its assertions describe behaviour that had no caller at all.
//
// THE DISTINCTION THE WHOLE HEADER TURNS ON: `cursor` is the BUILDER's private resume point and is
// NOT on the wire; `id`, `total` and `index` are the wire's. A builder resumes by whatever it
// iterates -- a variant id, a table row, a byte offset -- so its cursor is not its record count,
// and conflating the two is how a chunk comes to claim progress it did not make.
//
// SIX GROUPS:
//
//   1  needed      when a chunk owes a marker at all, which is NOT "total > 1"
//   2  wire        encode/decode round trip, byte order, and a short value
//   3  lifecycle   begin / sent, and the state machine across a multi-chunk report
//   4  refused     a frame that did not go must consume nothing
//   5  framing     is() and of(): the marker describes the TLV that FOLLOWS it
//   6  null        every pointer, on every function that takes one
//
// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "iotdata_variant.h"
#include "iotdata.h"
#include "iotdata_node.h"
#include "iotdata_node_partial.h"

static int fails = 0;
#define CHECK(c, m) \
    do { \
        if (!(c)) { \
            printf("  FAIL: %s (line %d)\n", m, __LINE__); \
            fails++; \
        } \
    } while (0)

// ------------------------------------------------------------------------------------------------------------------------
// 1  NEEDED: which chunks owe a marker
//
// NOT `total > 1`. A report of five records that all fit one frame is COMPLETE, and says so by
// carrying no marker at all -- a reader that saw one would have to ask "some of what?". Only a
// chunk missing something, before it or after it, is partial.
// ------------------------------------------------------------------------------------------------------------------------

static void test_needed(void) {
    printf("\n1  needed: only a chunk that is actually missing something\n");

    iotdata_node_partial_t p = { 0 };
    p.total = 5;
    p.chunk = 5;
    p.index = 0;
    p.more = false;
    CHECK(!iotdata_node_partial_needed(&p), "five records that all fit carry NO marker: completeness is the absence of one");

    p.total = 1;
    p.chunk = 1;
    CHECK(!iotdata_node_partial_needed(&p), "and one record certainly does not");

    p.total = 27;
    p.chunk = 8;
    p.index = 0;
    p.more = true;
    CHECK(iotdata_node_partial_needed(&p), "the FIRST chunk of several needs one, because something follows it");

    p.index = 8;
    p.more = true;
    CHECK(iotdata_node_partial_needed(&p), "a middle chunk needs one, because something is on both sides");

    p.index = 17;
    p.chunk = 10;
    p.more = false;
    CHECK(iotdata_node_partial_needed(&p), "and the LAST chunk still needs one -- it is complete going forward and missing everything behind it");

    p.index = 0;
    p.more = false;
    p.total = 0;
    p.chunk = 0;
    CHECK(!iotdata_node_partial_needed(&p), "an EMPTY report is complete: 'I have none' is an answer, not a fragment");
}

// ------------------------------------------------------------------------------------------------------------------------
// 2  WIRE: four bytes, and what a receiver reads out of them
// ------------------------------------------------------------------------------------------------------------------------

static void test_wire(void) {
    printf("\n2  wire: id(16) | total(8) | index(8), big-endian\n");

    uint8_t buf[16];
    iotdata_node_partial_t p = { 0 };
    p.id = 0xBEEF;
    p.total = 27;
    p.index = 8;
    p.chunk = 9;   /* NOT on the wire */
    p.cursor = 22; /* NOR this */
    p.more = true; /* NOR this */

    CHECK(iotdata_node_partial_encode(buf, sizeof(buf), &p) == IOTDATA_NODE_PARTIAL_SIZE, "it encodes to exactly four bytes");
    CHECK(IOTDATA_NODE_PARTIAL_SIZE == 4, "which is what the size constant says");
    CHECK(buf[0] == 0xBE && buf[1] == 0xEF, "the id is big-endian, like every other multi-byte field in this protocol");
    CHECK(buf[2] == 27, "then the total");
    CHECK(buf[3] == 8, "then this chunk's first record");

    iotdata_node_partial_t q;
    memset(&q, 0xAA, sizeof(q));
    CHECK(iotdata_node_partial_decode(buf, IOTDATA_NODE_PARTIAL_SIZE, &q), "and decodes");
    CHECK(q.id == 0xBEEF, "the id survives");
    CHECK(q.total == 27, "the total survives");
    CHECK(q.index == 8, "the index survives");
    /* THE BUILDER'S OWN FIELDS ARE NOT ON THE WIRE, so a decode must CLEAR them rather than leave
       a receiver reading its own stack. decode() zeroes the struct first for exactly this. */
    CHECK(q.chunk == 0, "and `chunk` comes back zero: it is the builder's, not the wire's");
    CHECK(q.cursor == 0u, "as does `cursor`, which is private to whatever iterated");
    CHECK(!q.more, "and `more`, which a receiver infers from index+total and is never told");

    /* A VALUE LONGER THAN THE FIELD IS FINE -- a later version may append -- but a SHORT one is not
       a marker at all, and must not be read as one with the missing bytes invented. */
    CHECK(iotdata_node_partial_decode(buf, IOTDATA_NODE_PARTIAL_SIZE + 4u, &q), "a longer value decodes: room is left to append");
    CHECK(!iotdata_node_partial_decode(buf, IOTDATA_NODE_PARTIAL_SIZE - 1u, &q), "a short one is refused rather than part-read");
    CHECK(!iotdata_node_partial_decode(buf, 0, &q), "and an empty one");
    CHECK(iotdata_node_partial_encode(buf, IOTDATA_NODE_PARTIAL_SIZE - 1u, &p) == -1, "and it will not encode into less room than it needs");

    /* THE WIRE FIELDS ARE BYTES, so a report of more than 255 records cannot be described and the
       builders must not produce one. Said here because it is the constraint a future paged subject
       with many rows would break, and nothing else states it. */
    CHECK(sizeof(p.total) == 1 && sizeof(p.index) == 1, "total and index are single bytes: 255 records is the ceiling a paged subject may have");
}

// ------------------------------------------------------------------------------------------------------------------------
// 3  LIFECYCLE: begin and sent, across a whole report
//
// THE LOOP THIS DESCRIBES is the one the header prescribes and which no application had: send a
// chunk, and only once it has actually GONE does the index advance.
// ------------------------------------------------------------------------------------------------------------------------

static void test_lifecycle(void) {
    printf("\n3  lifecycle: begin, sent, and the index that only moves on success\n");

    /* THE INITIALISER IS PART OF THE API, which is finding 39: begin() READS `cursor` and `index`
       to tell a fresh report from a resumed one, so a partial declared and not initialised is
       undefined behaviour rather than a fresh report -- and the name `begin` invites exactly that
       mistake. The macro is what a declaration should use, and the function is for a member
       somebody already holds a pointer to; asserted here so the spelling cannot quietly change. */
    iotdata_node_partial_t p = IOTDATA_NODE_PARTIAL_INIT;
    CHECK(p.cursor == 0 && p.index == 0 && p.total == 0 && p.chunk == 0 && !p.more, "IOTDATA_NODE_PARTIAL_INIT is the state begin() reads as a fresh report");
    {
        iotdata_node_partial_t used = { .cursor = 1234u, .index = 7u, .more = true, .id = 0xBEEF };
        iotdata_node_partial_init(&used);
        CHECK(used.cursor == 0 && used.index == 0 && !used.more, "and init() puts a partial that has been round the loop back to it");
        iotdata_node_partial_init(NULL); /* a no-op, like every other NULL on this API */
    }

    /* BEGIN STAMPS THE ID ONLY AT THE START OF A REPORT, which is what lets a receiver combine two
       ATTEMPTS at one report: the id is "same value => same content". If begin re-stamped on every
       chunk, each chunk would look like a different report and nothing could be combined. */
    iotdata_node_partial_begin(&p, 0x1111);
    CHECK(p.id == 0x1111, "the first begin stamps the id from the caller's sequence");
    CHECK(!p.more, "and clears `more`, which the builder is about to decide again");

    /* AND THAT CLEARING IS WHY begin() GOES BEFORE THE BUILD AND NEVER AFTER. It is the one
       ordering mistake this API invites, and it does not announce itself: called after the
       encoder, it erases the builder's "there is more" and `sent()` then takes the final-chunk
       branch -- resetting the cursor and ending a 27-record report after 8, with every number it
       reports internally consistent. Cost four failing assertions pointing at the builder while
       writing test_node_variant.c's paging loop. Asserted as a sequence, because the property is
       about ORDER and a single call cannot express it. */
    p.more = true;
    p.chunk = 8;
    iotdata_node_partial_begin(&p, 0x1111);
    CHECK(!p.more, "a begin AFTER a build would erase the builder's verdict ...");
    iotdata_node_partial_sent(&p);
    CHECK(p.index == 0 && p.cursor == 0u, "... and `sent` would then end the report as though it were complete");
    p = (iotdata_node_partial_t){ 0 };
    iotdata_node_partial_begin(&p, 0x1111);

    p.total = 27;
    p.chunk = 8;
    p.more = true;
    p.cursor = 10;
    iotdata_node_partial_sent(&p);
    CHECK(p.index == 8, "a sent chunk advances the index by what it carried");
    CHECK(p.cursor == 10u, "and leaves the builder's cursor alone: that is the builder's to move");

    iotdata_node_partial_begin(&p, 0x2222);
    CHECK(p.id == 0x1111, "and the NEXT chunk keeps the first id -- mid-report, so this is the same report");

    p.chunk = 9;
    p.more = true;
    iotdata_node_partial_sent(&p);
    CHECK(p.index == 17, "the index accumulates: 8 then 9");

    /* THE LAST CHUNK RESETS, so a later request starts the report again rather than resuming a
       report the receiver already has whole. */
    iotdata_node_partial_begin(&p, 0x3333);
    CHECK(p.id == 0x1111, "still the same report while it is still going");
    p.chunk = 10;
    p.more = false;
    p.cursor = 0;
    iotdata_node_partial_sent(&p);
    CHECK(p.index == 0, "the final chunk resets the index");
    CHECK(p.cursor == 0u, "and the cursor");

    /* AND NOW A NEW REPORT MAY BE STAMPED, which is only true because the previous one reset both.
       A begin that found index != 0 would treat a fresh report as a continuation. */
    iotdata_node_partial_begin(&p, 0x4444);
    CHECK(p.id == 0x4444, "so the next report gets its own id");
}

// ------------------------------------------------------------------------------------------------------------------------
// 4  REFUSED: a frame that did not go must consume nothing
//
// On a paced radio a transmit is refused routinely -- it is not an error, it is back-pressure. The
// rule is that the report stays exactly as owed as it was, because `sent()` is only called when the
// frame actually went.
// ------------------------------------------------------------------------------------------------------------------------

static void test_refused(void) {
    printf("\n4  refused: back-pressure costs no records\n");

    iotdata_node_partial_t p = { 0 };
    iotdata_node_partial_begin(&p, 0x55AA);
    p.total = 27;
    p.chunk = 8;
    p.more = true;
    p.cursor = 10;

    /* the frame was refused, so sent() is NOT called */
    const uint8_t index_before = p.index;
    const uint32_t cursor_before = p.cursor;
    CHECK(p.index == index_before && p.cursor == cursor_before, "nothing moved, because nothing was called");

    /* and the retry rebuilds the SAME chunk: begin() clears `more` but touches neither the cursor
       nor the index, so the builder resumes from where it was and the receiver sees one chunk */
    iotdata_node_partial_begin(&p, 0x9999);
    CHECK(p.id == 0x55AA, "the retry is the same report, not a new one");
    CHECK(p.index == index_before, "and the same chunk: a refusal is not progress");
    CHECK(p.cursor == cursor_before, "the builder resumes from exactly where it stopped");
    CHECK(!p.more, "while `more` is cleared, because the builder decides it afresh each time");
}

// ------------------------------------------------------------------------------------------------------------------------
// 5  FRAMING: the marker describes the TLV that FOLLOWS it
//
// Which is the one thing a receiver could get wrong and not notice: read against the wrong
// neighbour, a marker attributes someone else's incompleteness to a complete report.
// ------------------------------------------------------------------------------------------------------------------------

static void test_framing(void) {
    printf("\n5  framing: a marker belongs to the TLV after it\n");

    uint8_t pbuf[IOTDATA_NODE_PARTIAL_SIZE];
    iotdata_node_partial_t p = { 0 };
    p.id = 0x0777;
    p.total = 9;
    p.index = 3;
    CHECK(iotdata_node_partial_encode(pbuf, sizeof(pbuf), &p) > 0, "a marker encodes");

    /* BUILD A REAL FRAME: [PARTIAL][VARIANT], which is the order a paged report emits */
    uint8_t frame[256];
    iotdata_encoder_t enc;
    size_t len = 0;
    const uint8_t kv[] = { 0x00, 0x02, 0x00, 0x08 };
    CHECK(iotdata_encode_begin(&enc, frame, sizeof(frame), 0, 0x001, 1) == IOTDATA_OK, "a frame begins");
    CHECK(iotdata_node_partial_emit(&enc, &p), "the marker rides in it");
    CHECK(iotdata_encode_tlv(&enc, IOTDATA_NODE_TLV_VARIANT, kv, (uint8_t)sizeof(kv)) == IOTDATA_OK, "then the TLV it describes");
    CHECK(iotdata_encode_end(&enc, &len) == IOTDATA_OK, "and it closes");

    iotdata_decoder_t d;
    CHECK(iotdata_decode(frame, len, &d) == IOTDATA_OK, "and decodes");
    CHECK(d.tlv_count == 2, "two TLVs: the marker and its subject");
    CHECK(iotdata_node_partial_is(&d.tlv[0]), "the first IS a marker");
    CHECK(!iotdata_node_partial_is(&d.tlv[1]), "and the second is not");

    iotdata_node_partial_t got;
    CHECK(iotdata_node_partial_of(&d, 1, &got), "the TLV at index 1 has a marker before it");
    /* THE ASSERTION THAT FOUND A SHIPPED BUG. emit() used to stage the four bytes in a local array
       and hand the pointer to an encoder that RETAINS it until encode_end() -- so what reached the
       wire was dead stack: id=0xFF7F, total=0, index=0 where 0x0777/9/3 was emitted. Reading the
       marker back OUT OF AN ASSEMBLED FRAME is what catches it; encoding and decoding the struct
       directly (group 2) cannot, because the lifetime never ends there. */
    CHECK(got.id == 0x0777 && got.total == 9 && got.index == 3, "and it is the one that was emitted -- read back out of the assembled frame, which is the only place a dead staging buffer shows up");
    /* INDEX 0 HAS NOTHING BEFORE IT, so asking is a legitimate question with a NO answer -- not an
       off-by-one that reads tlv[-1]. */
    CHECK(!iotdata_node_partial_of(&d, 0, &got), "while the TLV at index 0 has nothing before it, and is told so rather than reading past the array");
    CHECK(!iotdata_node_partial_of(&d, d.tlv_count, &got), "and an index past the end is refused");
    CHECK(!iotdata_node_partial_of(&d, 99, &got), "however far past");

    /* A FRAME WITH NO MARKER: the subject is complete, and must not be read as partial because
       something unrelated happens to precede it. */
    uint8_t plain[256];
    size_t plen = 0;
    CHECK(iotdata_encode_begin(&enc, plain, sizeof(plain), 0, 0x001, 2) == IOTDATA_OK, "a second frame begins");
    CHECK(iotdata_encode_tlv(&enc, IOTDATA_NODE_TLV_VERSION, kv, (uint8_t)sizeof(kv)) == IOTDATA_OK, "with one TLV");
    CHECK(iotdata_encode_tlv(&enc, IOTDATA_NODE_TLV_VARIANT, kv, (uint8_t)sizeof(kv)) == IOTDATA_OK, "and another after it");
    CHECK(iotdata_encode_end(&enc, &plen) == IOTDATA_OK, "and closes");
    CHECK(iotdata_decode(plain, plen, &d) == IOTDATA_OK, "and decodes");
    CHECK(!iotdata_node_partial_of(&d, 1, &got), "a preceding TLV that is not a marker does not become one");
}

// ------------------------------------------------------------------------------------------------------------------------
// 6  NULL: every pointer, on every function that takes one
// ------------------------------------------------------------------------------------------------------------------------

static void test_null(void) {
    printf("\n6  null: every pointer, and what the answer should be\n");

    uint8_t buf[IOTDATA_NODE_PARTIAL_SIZE];
    iotdata_node_partial_t p = { 0 };
    iotdata_node_partial_t out;

    CHECK(!iotdata_node_partial_needed(NULL), "needed(NULL) is false: no marker is owed by nothing");
    CHECK(iotdata_node_partial_encode(NULL, sizeof(buf), &p) == -1, "encode(buf=NULL) refuses");
    CHECK(iotdata_node_partial_encode(buf, sizeof(buf), NULL) == -1, "encode(p=NULL) refuses");
    CHECK(!iotdata_node_partial_decode(NULL, IOTDATA_NODE_PARTIAL_SIZE, &out), "decode(val=NULL) refuses");
    CHECK(!iotdata_node_partial_decode(buf, IOTDATA_NODE_PARTIAL_SIZE, NULL), "decode(out=NULL) refuses");
    CHECK(!iotdata_node_partial_is(NULL), "is(NULL) is false");
    CHECK(!iotdata_node_partial_of(NULL, 1, &out), "of(dec=NULL) is false");

    iotdata_decoder_t d;
    uint8_t frame[128];
    size_t len = 0;
    iotdata_encoder_t enc;
    const uint8_t kv[] = { 0x00, 0x00 };
    (void)iotdata_encode_begin(&enc, frame, sizeof(frame), 0, 0x001, 1);
    (void)iotdata_node_partial_emit(&enc, &p);
    (void)iotdata_encode_tlv(&enc, IOTDATA_NODE_TLV_VARIANT, kv, (uint8_t)sizeof(kv));
    (void)iotdata_encode_end(&enc, &len);
    (void)iotdata_decode(frame, len, &d);
    CHECK(!iotdata_node_partial_of(&d, 1, NULL), "of(out=NULL) refuses rather than writing through it");

    /* THE TWO STATE CALLS TAKE NO ACTION ON NULL, which matters because they are called from a
       transmit path that may legitimately have no partial at all -- that is how a caller says
       "one frame, no bookkeeping". */
    iotdata_node_partial_begin(NULL, 0x1234);
    iotdata_node_partial_sent(NULL);
    CHECK(true, "begin(NULL) and sent(NULL) are no-ops: an unpaged caller is a real caller");

    CHECK(!iotdata_node_partial_emit(NULL, &p), "emit(enc=NULL) refuses");
}

int main(void) {
    printf("iotdata_node_partial: the marker that says 'only some of it'\n");
    test_needed();
    test_wire();
    test_lifecycle();
    test_refused();
    test_framing();
    test_null();
    printf(fails ? "\nFAILED (%d)\n" : "\nall ok\n", fails);
    return fails ? 1 : 0;
}
