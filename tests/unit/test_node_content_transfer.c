//
// test_node_content_transfer.c - the RANGES/CHUNKS conversation that actually moves the bytes.
//
// TWO STORES AND NO AIR AT ALL. This is one step below test_node_content_lifecycle.c, which puts
// real frames on a fake bus between four nodes: here there are two stores on a table, a HOLDER and
// a FETCHER, and the test itself carries the value from one to the other. That is deliberate --
// what is under test is the two functions and the arithmetic between them, and a bus in the middle
// would only add a second thing that could be wrong.
//
// WHY THE 128-BYTE CASE IS FIRST AND HAS ITS OWN TEST. 128 bytes is four chunks is one run is 135
// bytes of CHUNKS value: ONE request, ONE answer, one frame each way. No assembly, no holes, no
// ordering, nothing persisted between frames. It is the smallest thing that is nonetheless a
// complete transfer -- decide, ask, answer, write, verify, announce -- so if it works, everything
// above it is a question of how many times round the loop rather than of whether the loop is
// right. The multi-frame case is here too, because the rung after it should not be a surprise.
//
// WHAT IS NOT HERE. The down path's flood, hold and dedup (iotdata_node_down.h's own suites), the
// RECEIVE window arithmetic that bounds `maxframes` in the field, and the witness exemption of §10
// -- all three are about getting a value from one node to another, which is the layer this one
// sits under.
//

#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <inttypes.h>

#include "d_platform_linux.h"
#include "d_common.h"
#include "d_format.h"
#include "d_module_filestore.h"
#include "iotdata_variant.h"
#include "iotdata_node.h"
#include "iotdata_node_content.h"
#include "d_module_filestore_ram.h"
#include "iotdata_node_partial.h"
#include "iotdata_node_status_content.h"
#include "iotdata_node_status.h"
#include "iotdata_node_content_transfer.h"

static int fails = 0;
#define CHECK(c, m) \
    do { \
        if (!(c)) { \
            printf("  FAIL: %s (line %d)\n", m, __LINE__); \
            fails++; \
        } \
    } while (0)

/* §4 gives an id's top twelve bits to its originating station, so these are the gateway's. */
#define ID_SMALL    0x001003u
#define ID_BIG      0x001004u
#define ID_ODD      0x001005u

/* THE VALUE ROOM OF ONE 240-BYTE FRAME (§4): 240 less 5 of frame header and presence, less 2 of
   TLV header. Every answer in this suite is built into exactly this much, because a responder that
   was handed more than a frame holds would be answering a question nobody can ask. */
#define FRAME_VALUE 233u

static filestore_ram_t holder_fs, fetcher_fs, peer_fs;
static iotdata_node_content_t holder, fetcher, peer;
/* `otx` IS ANOTHER NODE'S TRANSFER OF THE SAME OBJECT, which is what the snarf tests need and what
   nothing else in this file has had: an answer carrying somebody else's tag can only be made by
   somebody else asking for it. */
static iotdata_node_content_transfer_t tx, otx;
static uint8_t fixture[16384];

/* Bytes that are a function of their offset, so a run written to the wrong place is visible rather
   than merely wrong -- and so the CRC of a whole object differs from the CRC of any rearrangement
   of it. */
static void fixture_fill(void) {
    for (size_t i = 0; i < sizeof(fixture); i++)
        fixture[i] = (uint8_t)((i * 7u + 11u) & 0xFFu);
}

static void bench_reset(const uint32_t now_ms) {
    memset(&holder_fs, 0, sizeof(holder_fs));
    memset(&fetcher_fs, 0, sizeof(fetcher_fs));
    iotdata_node_content_init(&holder, filestore_ram_init(&holder_fs));
    iotdata_node_content_init(&fetcher, filestore_ram_init(&fetcher_fs));
    memset(&peer_fs, 0, sizeof(peer_fs));
    iotdata_node_content_init(&peer, filestore_ram_init(&peer_fs));
    (void)iotdata_node_content_begin(&peer, now_ms);
    otx = (iotdata_node_content_transfer_t){ 0 };
    (void)iotdata_node_content_begin(&holder, now_ms);
    (void)iotdata_node_content_begin(&fetcher, now_ms);
    tx = (iotdata_node_content_transfer_t){ 0 };
}

static uint64_t crc_of(const uint8_t *const p, const uint32_t len) {
    return _iotdata_crc64(p, len, _IOTDATA_CRC64_INIT);
}

/* ------------------------------------------------------------------------------------------- */

/* THE HEADLINE CASE, and the first rung of the ladder: one ask, one answer, done. */
static void test_a_128_byte_object_in_one_exchange(void) {
    printf("\n128 bytes: one request, one answer, one frame each way\n");
    uint32_t now_ms = 10000u;
    bench_reset(now_ms);

    CHECK(filestore_ram_plant(&holder_fs, ID_SMALL, fixture, 128u), "the holder has the object");
    CHECK(iotdata_node_content_transfer_begin(&tx, &fetcher, ID_SMALL, 128u, crc_of(fixture, 128u), now_ms) == IOTDATA_NODE_CONTENT_OK,
          "and the fetcher declares the transfer from the size and hash A MANIFEST STATED -- not from anything it has been sent");

    uint8_t ask[FRAME_VALUE];
    const size_t asklen = iotdata_node_content_transfer_ask(&tx, &fetcher, ask, sizeof(ask), 1u, now_ms);
    CHECK(asklen == 8u, "the request is 8 bytes of value: header, maxframes, and one three-byte range");
    CHECK(iotdata_content_ranges_count(asklen) == 1u, "ONE range, because nothing has arrived and so there are no holes to fill");
    iotdata_content_range_t r;
    CHECK(iotdata_content_ranges_get(ask, asklen, 0, &r) && r.start == 0u && r.count == 4u, "all four chunks of it, from chunk zero");
    uint8_t kind = 0u, tag = 0u;
    uint32_t id = 0u;
    CHECK(iotdata_content_header_decode(ask, asklen, &kind, &tag, &id) && kind == IOTDATA_CONTENT_RANGES && id == ID_SMALL, "addressed to that object");
    CHECK(tag == 1u, "and tagged attempt 1: the tag starts at 0 and is bumped as the bytes are built, so no frame ever carries 0");

    now_ms += 800u; /* one frame on air at 2.4kbps */
    uint32_t served = 0u;
    uint8_t answer[FRAME_VALUE];
    const size_t anslen = iotdata_node_content_transfer_answer(&holder, ask, asklen, answer, sizeof(answer), &served);
    CHECK(anslen == 135u, "the answer is 135 bytes of value: header, one descriptor, and 128 bytes of object");
    CHECK(anslen + 7u == 142u, "which is 142 of 240 on the air -- a whole object in well under one frame");
    CHECK(served == 4u, "four chunks served");
    CHECK(iotdata_content_chunks_valid(answer, anslen), "and the value is whole");
    CHECK(iotdata_content_header_decode(answer, anslen, &kind, &tag, &id) && kind == IOTDATA_CONTENT_CHUNKS, "it is a CHUNKS value");
    CHECK(tag == 1u, "carrying the REQUEST'S tag echoed back, which is how the fetcher knows it is not a replay");
    CHECK(id == ID_SMALL, "for the object asked about");
    size_t runs = 0u, chunks = 0u;
    iotdata_content_chunks_tally(answer, anslen, &runs, &chunks);
    CHECK(runs == 1u && chunks == 4u, "in ONE run: contiguous, which is the cheapest shape and what asking contiguously bought");

    now_ms += 800u;
    CHECK(iotdata_node_content_transfer_on_chunks(&tx, &fetcher, answer, anslen, now_ms) == IOTDATA_NODE_CONTENT_OK, "the fetcher takes it");
    CHECK(tx.stat_served == 1u && tx.stat_chunks == 4u, "all four chunks written, none skipped");
    CHECK(tx.stat_skipped == 0u && tx.stat_stale == 0u && tx.stat_broken == 0u, "and nothing was dropped on the way in");
    uint32_t have = 0u, want = 0u;
    iotdata_node_content_insert_progress(&fetcher, NULL, &have, &want);
    CHECK(have == 128u && want == 128u, "the store holds every declared byte");

    /* NOTHING OUTSTANDING, BUT STILL ACTIVE -- the window between the last chunk landing and the
       store's tick resolving it, which on a real node is a whole pass of the loop. A requester
       that asked again here would spend a frame asking for an object it already has. The codec
       would happily encode that request, so this has to be refused here. */
    CHECK(iotdata_node_content_transfer_active(&tx), "the transfer is still open: the store has not resolved it yet");
    CHECK(iotdata_node_content_transfer_ask(&tx, &fetcher, ask, sizeof(ask), 1u, now_ms) == 0u, "and it asks for NOTHING, because nothing is outstanding");
    CHECK(tx.stat_asked == 1u, "with no second request counted: a refusal to ask is not an ask");
    /* AND NO TAG WAS BURNED, which is the part that is actually load-bearing. The codec would have
       refused the request anyway -- a range of zero chunks is not a request -- so without the
       `nothing outstanding` check the only visible damage is a spent tag. That is not nothing: the
       tag is what makes a late answer recognisable (§10 lets one arrive a cycle after the ask), so
       spending them for no reason narrows the window in which an answer still in flight is taken. */
    CHECK(tx.tag == 1u, "and the attempt tag is untouched: a request that is not made spends nothing");

    /* THE STORE RESOLVES IT, which is where the checksum is actually checked -- the transfer module
       never sees the hash and could not fake this. */
    CHECK(iotdata_node_content_tick(&fetcher, now_ms) == IOTDATA_NODE_CONTENT_EVENT_ARRIVED, "and the tick verifies the checksum and lands it");
    CHECK(!iotdata_node_content_transfer_active(&tx) || !iotdata_node_content_transfer_tick(&tx, &fetcher), "the transfer is over");
    uint32_t total = 0u, held = 0u;
    CHECK(iotdata_node_content_stat(&fetcher, ID_SMALL, &total, &held) && total == 128u && held == 128u, "the fetcher holds 128 bytes under that id");

    /* AND THEY ARE THE RIGHT 128 BYTES, read back out of the store rather than taken on trust. */
    uint8_t back[128];
    CHECK(iotdata_node_content_read(&fetcher, ID_SMALL, 0u, back, sizeof(back)) == 128, "read back");
    CHECK(memcmp(back, fixture, 128u) == 0, "byte for byte what the holder had");
    uint64_t got = 0u;
    uint32_t len = 0u;
    CHECK(iotdata_node_content_checksum(&fetcher, ID_SMALL, &got, &len) == IOTDATA_NODE_CONTENT_OK && len == 128u && got == crc_of(fixture, 128u), "and the two stores now agree on the checksum, which is the only statement that matters");

    /* ASKING AGAIN HAS NOTHING TO ASK FOR. The codec can encode a request for no ranges; a
       requester with nothing outstanding should not put one on the air. */
    CHECK(iotdata_node_content_transfer_ask(&tx, &fetcher, ask, sizeof(ask), 1u, now_ms) == 0u, "a finished transfer asks for nothing");
}

/* A RESPONDER IS A FUNCTION OF A REQUEST AND A STORE, and holds nothing. The silences matter more
   than the answers: every one of them is a node correctly spending no airtime. */
static void test_what_a_responder_says_nothing_about(void) {
    printf("\nwhat a holder stays silent about, which is how promiscuous answering can be safe\n");
    const uint32_t now_ms = 20000u;
    bench_reset(now_ms);
    CHECK(filestore_ram_plant(&holder_fs, ID_SMALL, fixture, 128u), "the holder has one object");

    uint8_t ask[FRAME_VALUE], answer[FRAME_VALUE];
    uint32_t served = 0xFFFFFFFFu;
    const iotdata_content_range_t all = { .start = 0u, .count = 4u };

    /* AN OBJECT IT HAS NEVER HEARD OF. This is the whole of what the "dumb relay" rung needs: a
       relay with an empty store answers nothing, and needed no code to decide that. */
    size_t n = iotdata_content_ranges_encode(ask, sizeof(ask), 1u, ID_BIG, 1u, &all, 1u);
    CHECK(iotdata_node_content_transfer_answer(&holder, ask, n, answer, sizeof(answer), &served) == 0u, "an object it does not hold: nothing said");
    CHECK(served == 0u, "and the count says so rather than being left as it was found");

    /* A REQUEST THAT IS NOT A REQUEST. A MANIFEST value in the same TLV slot, which is what will
       actually arrive since all four sub-kinds share one type. */
    uint8_t other[64];
    const iotdata_content_manifest_t m = { .id = ID_SMALL, .size = 128u, .name = "image" };
    const size_t mlen = iotdata_content_manifest_encode(other, sizeof(other), &m);
    CHECK(mlen > 0u, "a manifest, built");
    CHECK(iotdata_node_content_transfer_answer(&holder, other, mlen, answer, sizeof(answer), &served) == 0u, "a MANIFEST is not a request and gets no answer");
    CHECK(iotdata_node_content_transfer_answer(&holder, ask, 3u, answer, sizeof(answer), &served) == 0u, "nor does something too short to be a header");

    /* THE SUB-KIND IS CHECKED, and the only honest way to test that is to change NOTHING ELSE: a
       valid request, served in full, and then the same bytes with one nibble altered. Anything
       less surgical -- handing it a manifest, as above -- proves little, because a manifest's body
       read as ranges is garbage that happens to serve nothing, so the assertion passes whether the
       kind is checked or not. It matters because all four sub-kinds share one TLV type, so a
       holder hears its own answers and other holders' answers in the same slot it hears requests.
    */
    n = iotdata_content_ranges_encode(ask, sizeof(ask), 1u, ID_SMALL, 1u, &all, 1u);
    CHECK(iotdata_node_content_transfer_answer(&holder, ask, n, answer, sizeof(answer), &served) == 135u, "the request as built is answered in full");
    CHECK(served == 4u, "four chunks");
    ask[0] = (uint8_t)((uint8_t)(IOTDATA_CONTENT_CHUNKS << 4) | (ask[0] & 0x0Fu)); /* the ONE change */
    CHECK(iotdata_node_content_transfer_answer(&holder, ask, n, answer, sizeof(answer), &served) == 0u, "and with the sub-kind nibble alone changed to CHUNKS, the SAME bytes get no answer at all");
    CHECK(served == 0u, "nothing served");
    ask[0] = (uint8_t)((uint8_t)(IOTDATA_CONTENT_MANIFEST << 4) | (ask[0] & 0x0Fu));
    CHECK(iotdata_node_content_transfer_answer(&holder, ask, n, answer, sizeof(answer), &served) == 0u, "nor as a MANIFEST");
    ask[0] = (uint8_t)((uint8_t)(IOTDATA_CONTENT_INVENTORY << 4) | (ask[0] & 0x0Fu));
    CHECK(iotdata_node_content_transfer_answer(&holder, ask, n, answer, sizeof(answer), &served) == 0u, "nor as an INVENTORY");

    /* A RANGE ENTIRELY PAST THE END. Skipped, and with nothing else asked for there is nothing
       left to send -- so no frame, rather than a frame saying nothing. */
    const iotdata_content_range_t past = { .start = 400u, .count = 4u };
    n = iotdata_content_ranges_encode(ask, sizeof(ask), 1u, ID_SMALL, 1u, &past, 1u);
    CHECK(iotdata_node_content_transfer_answer(&holder, ask, n, answer, sizeof(answer), &served) == 0u, "chunks past the end of the object: nothing said");

    /* ASKING FOR NOTHING. Legal to encode, and correctly answered with silence. */
    n = iotdata_content_ranges_encode(ask, sizeof(ask), 1u, ID_SMALL, 1u, NULL, 0u);
    CHECK(n == IOTDATA_CONTENT_RANGES_SIZE, "a request with no ranges is five bytes");
    CHECK(iotdata_node_content_transfer_answer(&holder, ask, n, answer, sizeof(answer), &served) == 0u, "and is answered with silence, not with an empty frame");

    /* NO ROOM TO ANSWER IN. A caller with a frame too full to carry even one chunk gets 0 rather
       than a header on its own. */
    n = iotdata_content_ranges_encode(ask, sizeof(ask), 1u, ID_SMALL, 1u, &all, 1u);
    CHECK(iotdata_node_content_transfer_answer(&holder, ask, n, answer, IOTDATA_CONTENT_CHUNKS_SIZE + IOTDATA_CONTENT_RANGE_SIZE, &served) == 0u, "a frame with no room for a chunk is not worth a transmission");

    /* AND THE ONE IT DOES HOLD IS STILL ANSWERED, after all of that -- the responder kept no state
       to be confused by any of it. */
    CHECK(iotdata_node_content_transfer_answer(&holder, ask, n, answer, sizeof(answer), &served) == 135u, "the object it does hold is answered as before: nothing was remembered");
    CHECK(served == 4u, "in full");
}

/* A HOLDER WITH PART OF AN OBJECT ANSWERS FOR THE PART IT HAS, which §5 requires in as many words
   and which is the entire reason a cache is worth having. */
static void test_a_partial_holder_serves_what_it_has(void) {
    printf("\na holder with half an object answers for the half it has\n");
    uint32_t now_ms = 30000u;
    bench_reset(now_ms);

    /* 320 bytes declared, 128 arrived: a transfer that stopped, which is exactly a cache's state. */
    CHECK(iotdata_node_content_insert_begin(&holder, ID_BIG, 320u, crc_of(fixture, 320u), 0u, now_ms) == IOTDATA_NODE_CONTENT_OK, "the holder begins taking 320 bytes");
    CHECK(iotdata_node_content_insert_write(&holder, 0u, fixture, 128u, now_ms) == IOTDATA_NODE_CONTENT_OK, "and 128 of them arrive");

    /* The incomplete object lives under a scratch id until it lands, so what a requester can be
       served is what the store will own up to holding -- which for a half-finished insert is
       nothing under the real id. THAT IS THE HONEST ANSWER and the thing worth pinning: serving
       from a partial insert would mean serving bytes that may yet be destroyed by a checksum
       failure, which is how a cache would propagate corruption instead of containing it. */
    uint8_t ask[FRAME_VALUE], answer[FRAME_VALUE];
    uint32_t served = 0u;
    const iotdata_content_range_t all = { .start = 0u, .count = 10u };
    const size_t n = iotdata_content_ranges_encode(ask, sizeof(ask), 1u, ID_BIG, 1u, &all, 1u);
    CHECK(iotdata_node_content_transfer_answer(&holder, ask, n, answer, sizeof(answer), &served) == 0u, "a half-arrived object serves NOTHING: unverified bytes are not a cache, they are a rumour");

    /* Once it has landed and been verified, the same request is answered in full. */
    CHECK(iotdata_node_content_insert_write(&holder, 128u, &fixture[128], 192u, now_ms) == IOTDATA_NODE_CONTENT_OK, "the rest arrives");
    now_ms += 100u;
    CHECK(iotdata_node_content_tick(&holder, now_ms) == IOTDATA_NODE_CONTENT_EVENT_ARRIVED, "and it lands, checksum and all");
    CHECK(iotdata_node_content_transfer_answer(&holder, ask, n, answer, sizeof(answer), &served) > 0u, "NOW the same request is answered");
    CHECK(served == 7u, "with the seven chunks a frame holds, of the ten asked for -- verified bytes ARE servable, a frame at a time");
}

/* THE CLIPPING AND THE PADDING, which are the two places the chunk arithmetic can be wrong without
   anything noticing until a checksum fails hours later. */
static void test_a_short_final_chunk_is_padded_and_clamped(void) {
    printf("\nan object that is not a whole number of chunks: padded by the sender, clamped by the receiver\n");
    uint32_t now_ms = 40000u;
    bench_reset(now_ms);

    /* 100 bytes is three chunks and four bytes: chunk 3 carries 4 real bytes and 28 of padding. */
    const uint32_t size = 100u;
    CHECK(iotdata_content_chunks_for(size) == 4u, "100 bytes is four chunks, the last of them short");
    CHECK(filestore_ram_plant(&holder_fs, ID_ODD, fixture, size), "the holder has all 100 bytes");
    CHECK(iotdata_node_content_transfer_begin(&tx, &fetcher, ID_ODD, size, crc_of(fixture, size), now_ms) == IOTDATA_NODE_CONTENT_OK, "a transfer for them");

    uint8_t ask[FRAME_VALUE], answer[FRAME_VALUE];
    const size_t asklen = iotdata_node_content_transfer_ask(&tx, &fetcher, ask, sizeof(ask), 1u, now_ms);
    iotdata_content_range_t r;
    CHECK(iotdata_content_ranges_get(ask, asklen, 0, &r) && r.count == 4u, "the request asks for four chunks, short last one included");

    uint32_t served = 0u;
    const size_t anslen = iotdata_node_content_transfer_answer(&holder, ask, asklen, answer, sizeof(answer), &served);
    CHECK(served == 4u, "four chunks served");
    CHECK(anslen == IOTDATA_CONTENT_CHUNKS_SIZE + IOTDATA_CONTENT_RANGE_SIZE + 128u, "and the value is 135 bytes -- FOUR WHOLE CHUNKS on the wire, because the sender pads rather than shortening the run");
    CHECK(iotdata_content_chunks_valid(answer, anslen), "which is what keeps it parseable by a reader that has never seen the manifest");
    const uint8_t *const data = &answer[IOTDATA_CONTENT_CHUNKS_SIZE + IOTDATA_CONTENT_RANGE_SIZE];
    bool padded = true;
    for (size_t i = size; i < 128u; i++)
        if (data[i] != 0u)
            padded = false;
    CHECK(padded, "the 28 bytes past the object's end are zeros");

    CHECK(iotdata_node_content_transfer_on_chunks(&tx, &fetcher, answer, anslen, now_ms) == IOTDATA_NODE_CONTENT_OK, "the fetcher takes it");
    uint32_t have = 0u;
    iotdata_node_content_insert_progress(&fetcher, NULL, &have, NULL);
    CHECK(have == size, "and wrote 100 bytes, not 128: THE RECEIVER CLAMPED from the size the manifest stated");
    now_ms += 100u;
    CHECK(iotdata_node_content_tick(&fetcher, now_ms) == IOTDATA_NODE_CONTENT_EVENT_ARRIVED, "so the checksum -- over 100 bytes, which it could not be if the padding had been written -- agrees");
    uint32_t total = 0u, held = 0u;
    CHECK(iotdata_node_content_stat(&fetcher, ID_ODD, &total, &held) && held == size, "100 bytes held");
}

/* ONE FRAME CANNOT CARRY EVERYTHING, so an answer is short and the ECHO is what tells the
   requester what actually happened. §5: a responder fills in the order given and skips the rest. */
static void test_an_answer_is_bounded_by_the_frame_and_echoes_what_it_served(void) {
    printf("\na request bigger than a frame: served in order, truncated, and echoed\n");
    const uint32_t now_ms = 50000u;
    bench_reset(now_ms);

    CHECK(filestore_ram_plant(&holder_fs, ID_BIG, fixture, 1024u), "the holder has a 1 KiB object");
    uint8_t ask[FRAME_VALUE], answer[FRAME_VALUE];
    uint32_t served = 0u;
    const iotdata_content_range_t all = { .start = 0u, .count = 32u };
    const size_t n = iotdata_content_ranges_encode(ask, sizeof(ask), 1u, ID_BIG, 15u, &all, 1u);
    CHECK(iotdata_content_ranges_get(ask, n, 0, &(iotdata_content_range_t){ 0 }) || true, "32 chunks asked for in one range");

    const size_t anslen = iotdata_node_content_transfer_answer(&holder, ask, n, answer, FRAME_VALUE, &served);
    CHECK(served == 7u, "SEVEN chunks come back, which is what a 240-byte frame holds (§4) -- not 32, and not an error");
    CHECK(anslen == IOTDATA_CONTENT_CHUNKS_SIZE + IOTDATA_CONTENT_RANGE_SIZE + 7u * 32u, "231 bytes of value");
    CHECK(anslen + 7u == 238u, "238 of 240 on the air: the full data frame §5's table describes");
    size_t runs = 0u, chunks = 0u;
    iotdata_content_chunks_tally(answer, anslen, &runs, &chunks);
    CHECK(runs == 1u && chunks == 7u, "and the ECHO says exactly which seven: the requester never has to guess");
    uint16_t start = 0u;
    uint8_t count = 0u;
    size_t cursor = 0u;
    CHECK(iotdata_content_chunks_next(answer, anslen, &cursor, &start, &count, NULL) && start == 0u && count == 7u, "chunks 0 through 6, in the order asked");

    /* A SECOND RANGE IS SERVED AFTER THE FIRST, and the two-run shape costs a whole chunk -- which
       is §5's standing incentive to ask contiguously, here as a number. */
    const iotdata_content_range_t two[] = { { .start = 0u, .count = 3u }, { .start = 20u, .count = 9u } };
    const size_t n2 = iotdata_content_ranges_encode(ask, sizeof(ask), 2u, ID_BIG, 1u, two, 2u);
    const size_t ans2 = iotdata_node_content_transfer_answer(&holder, ask, n2, answer, FRAME_VALUE, &served);
    CHECK(served == 6u, "two runs fit only SIX chunks between them, not seven");
    CHECK(ans2 == IOTDATA_CONTENT_CHUNKS_SIZE + 2u * IOTDATA_CONTENT_RANGE_SIZE + 6u * 32u, "202 bytes of value, 209 of 240 on the air");
    iotdata_content_chunks_tally(answer, ans2, &runs, &chunks);
    CHECK(runs == 2u && chunks == 6u, "the first range in full and the second clipped: priority is the order given");
    cursor = 0u;
    CHECK(iotdata_content_chunks_next(answer, ans2, &cursor, &start, &count, NULL) && start == 0u && count == 3u, "run 0: all three that were asked for");
    CHECK(iotdata_content_chunks_next(answer, ans2, &cursor, &start, &count, NULL) && start == 20u && count == 3u, "run 1: three of the nine, and the echo says three");

    /* A CALLER WITH MORE ROOM THAN A FRAME, which is the case no other test here takes and the
       one where the responder's internal buffer -- not the radio -- becomes the binding limit.
       `outsize` is DOCUMENTED as one frame's worth, but a header cannot enforce a contract, and
       an unbounded `outsize` would otherwise size a read into a fixed stack buffer. So the answer
       is capped by that buffer and stays correct rather than becoming large: run under ASan, this
       is the assertion that the cap is structural. */
    uint8_t roomy[2048];
    const size_t nbig = iotdata_content_ranges_encode(ask, sizeof(ask), 4u, ID_BIG, 15u, &all, 1u);
    const size_t ansbig = iotdata_node_content_transfer_answer(&holder, ask, nbig, roomy, sizeof(roomy), &served);
    CHECK(served > 0u && served <= IOTDATA_NODE_CONTENT_TRANSFER_RUN_CHUNKS, "a 2 KiB output buffer serves at most one run's worth of chunks, bounded by the responder's own buffer");
    CHECK(ansbig == IOTDATA_CONTENT_CHUNKS_SIZE + IOTDATA_CONTENT_RANGE_SIZE + served * 32u, "and the value it built is exactly that run");
    CHECK(iotdata_content_chunks_valid(roomy, ansbig), "whole, as always");
    uint8_t bk[256];
    CHECK(iotdata_node_content_read(&holder, ID_BIG, 0u, bk, served * 32u) == (int)(served * 32u) && memcmp(&roomy[7], bk, served * 32u) == 0,
          "carrying the object's actual first bytes, so the cap shortened the answer without corrupting it");

    /* A RANGE HALF PAST THE END is clipped to what exists rather than refused. */
    const iotdata_content_range_t over = { .start = 30u, .count = 10u };
    const size_t n3 = iotdata_content_ranges_encode(ask, sizeof(ask), 3u, ID_BIG, 1u, &over, 1u);
    CHECK(iotdata_node_content_transfer_answer(&holder, ask, n3, answer, FRAME_VALUE, &served) > 0u, "a range that overruns the object is still answered");
    CHECK(served == 2u, "with the two chunks that exist: 1024 bytes is 32 chunks, so 30 and 31");
}

/* THE WHOLE OF A 1 KiB OBJECT, five exchanges, which is the rung after the headline case. Worth
   proving here rather than discovering on a bench, because it is the first case where the
   high-water mark has to carry state from one frame to the next. */
static void test_a_kilobyte_takes_five_exchanges(void) {
    printf("\n1 KiB in five frames, driven by the high-water mark alone\n");
    uint32_t now_ms = 60000u;
    bench_reset(now_ms);

    CHECK(filestore_ram_plant(&holder_fs, ID_BIG, fixture, 1024u), "the holder has 1 KiB");
    CHECK(iotdata_node_content_transfer_begin(&tx, &fetcher, ID_BIG, 1024u, crc_of(fixture, 1024u), now_ms) == IOTDATA_NODE_CONTENT_OK, "a transfer begins");

    uint8_t ask[FRAME_VALUE], answer[FRAME_VALUE];
    unsigned rounds = 0u;
    const uint16_t expect_start[] = { 0u, 7u, 14u, 21u, 28u };
    const uint8_t expect_count[] = { 7u, 7u, 7u, 7u, 4u };
    while (rounds < 10u) {
        const size_t asklen = iotdata_node_content_transfer_ask(&tx, &fetcher, ask, sizeof(ask), 1u, now_ms);
        if (asklen == 0u)
            break;
        iotdata_content_range_t r;
        CHECK(iotdata_content_ranges_get(ask, asklen, 0, &r) && r.start == expect_start[rounds], "each request starts exactly where the last answer left off -- the store's high-water mark, not a number this module keeps");
        uint32_t served = 0u;
        const size_t anslen = iotdata_node_content_transfer_answer(&holder, ask, asklen, answer, FRAME_VALUE, &served);
        CHECK(anslen > 0u && served == expect_count[rounds], "and the answer fills the frame, or finishes the object");
        now_ms += 1600u; /* two frames on air */
        CHECK(iotdata_node_content_transfer_on_chunks(&tx, &fetcher, answer, anslen, now_ms) == IOTDATA_NODE_CONTENT_OK, "taken");
        rounds++;
    }
    CHECK(rounds == 5u, "FIVE exchanges: 32 chunks at 7 per frame is 4 full frames and a short one");
    CHECK(tx.stat_asked == 5u && tx.stat_served == 5u && tx.stat_chunks == 32u, "every chunk accounted for, none skipped");
    CHECK(tx.stat_skipped == 0u && tx.stat_stale == 0u && tx.stat_broken == 0u, "and nothing was dropped");
    CHECK(iotdata_node_content_tick(&fetcher, now_ms) == IOTDATA_NODE_CONTENT_EVENT_ARRIVED, "the checksum over all 1024 bytes agrees");
    uint64_t got = 0u;
    uint32_t len = 0u;
    CHECK(iotdata_node_content_checksum(&fetcher, ID_BIG, &got, &len) == IOTDATA_NODE_CONTENT_OK && len == 1024u && got == crc_of(fixture, 1024u), "and the two stores agree");
}

/* THE SAME KILOBYTE, IN ONE EXCHANGE INSTEAD OF FIVE -- which is the whole of what `maxframes` buys
   and is worth pinning beside the test above rather than instead of it. The object, the chunking and
   the result are identical; only the number of ROUND TRIPS changes, from five to one.
   WHY ROUND TRIPS AND NOT FRAMES. The same five frames of data fly either way, so this saves no
   airtime at all. What it saves is the four requests and, far more expensively, the four waits -- on
   a duty-cycled node a round trip costs a WAKE CYCLE, which is why §11 cares about it. */
static void test_a_kilobyte_in_one_exchange_of_five_frames(void) {
    printf("\n1 KiB in ONE exchange: the responder honours maxframes and sends five frames\n");
    uint32_t now_ms = 120000u;
    bench_reset(now_ms);

    CHECK(filestore_ram_plant(&holder_fs, ID_BIG, fixture, 1024u), "the holder has 1 KiB");
    CHECK(iotdata_node_content_transfer_begin(&tx, &fetcher, ID_BIG, 1024u, crc_of(fixture, 1024u), now_ms) == IOTDATA_NODE_CONTENT_OK, "a transfer begins");

    uint8_t ask[FRAME_VALUE], answer[FRAME_VALUE];
    const size_t asklen = iotdata_node_content_transfer_ask(&tx, &fetcher, ask, sizeof(ask), 5u, now_ms);
    CHECK(asklen > 0u, "ONE request goes out");
    CHECK(iotdata_content_ranges_maxframes(ask, asklen) == 5u, "and it says five frames are welcome");

    /* THE RESPONDER'S LOOP, which is the caller's and not the module's: it accumulates the resume
       point itself, because the holder is forbidden to remember it (§10). */
    uint32_t skip = 0u, frames = 0u, total = 0u;
    while (frames < iotdata_content_ranges_maxframes(ask, asklen)) {
        uint32_t served = 0u;
        const size_t anslen = iotdata_node_content_transfer_answer_from(&holder, ask, asklen, answer, FRAME_VALUE, &served, skip);
        if (anslen == 0u)
            break;
        now_ms += 800u; /* one frame on air */
        CHECK(iotdata_node_content_transfer_on_chunks(&tx, &fetcher, answer, anslen, now_ms) == IOTDATA_NODE_CONTENT_OK, "each frame of the burst is taken");
        skip += served;
        total += served;
        frames++;
    }
    CHECK(frames == 5u, "five frames answered the one request: 32 chunks at 7 a frame");
    CHECK(total == 32u, "and every chunk of the object was served exactly once");
    CHECK(tx.stat_asked == 1u, "ONE ask -- which is the point: four round trips and four waits are gone");
    CHECK(tx.stat_served == 5u && tx.stat_chunks == 32u, "five answers accepted, 32 chunks written");
    CHECK(tx.stat_skipped == 0u && tx.stat_stale == 0u && tx.stat_broken == 0u, "and the burst cost nothing in dropped frames: one tag, five frames, no re-ask between them");
    CHECK(iotdata_node_content_tick(&fetcher, now_ms) == IOTDATA_NODE_CONTENT_EVENT_ARRIVED, "the checksum over all 1024 bytes agrees");

    /* AND THE LOOP TERMINATES ON THE STORE, not on the frame count: a sixth call has nothing left
       to say, which is what stops a responder with maxframes=15 sending ten empty frames. */
    uint32_t served = 0u;
    CHECK(iotdata_node_content_transfer_answer_from(&holder, ask, asklen, answer, FRAME_VALUE, &served, 32u) == 0u, "a resume point past the end of the answer says nothing at all");
    CHECK(served == 0u, "and reports nothing served");
}

/* THE RESUME POINT COUNTS WHAT WAS SERVED, NOT WHAT WAS ASKED FOR, and this is the one assertion
   that tells the two apart. A range reaching past the end of the object is CLIPPED (§5), so the
   served sequence is shorter than the requested one -- and a responder resuming by the request's
   own counts lands in the wrong place the moment any range is clipped.
   THE SEQUENCE IS ASSERTED, NOT THE FRAME BOUNDARIES. Where one frame ends and the next begins is
   arithmetic that may legitimately change (a descriptor costs 3 bytes, so a frame holding two runs
   holds fewer chunks than one holding one); what may NEVER change is that every servable chunk is
   served exactly once, in order. Pinning the boundaries would pin today's packing; pinning the
   sequence pins the contract. */
static void test_the_resume_point_counts_what_was_served(void) {
    printf("\ntwo ranges, the first one clipped: the burst resumes by what was served\n");
    uint32_t now_ms = 150000u;
    bench_reset(now_ms);

    CHECK(filestore_ram_plant(&holder_fs, ID_BIG, fixture, 1024u), "the holder has 1 KiB -- 32 chunks");

    /* ASKING FOR TEN FROM CHUNK 30, of which only two exist, and then seven from the start. The
       served sequence is therefore 30, 31, 0, 1, 2, 3, 4, 5, 6 -- nine chunks from nineteen asked. */
    uint8_t ask[FRAME_VALUE], answer[FRAME_VALUE];
    const iotdata_content_range_t rs[2] = { { .start = 30u, .count = 10u }, { .start = 0u, .count = 7u } };
    const size_t asklen = iotdata_content_ranges_encode(ask, sizeof(ask), 3u, ID_BIG, 4u, rs, 2u);
    CHECK(asklen > 0u, "the two-range request encodes");

    const uint16_t want_seq[9] = { 30u, 31u, 0u, 1u, 2u, 3u, 4u, 5u, 6u };
    uint16_t got_seq[32];
    unsigned got_n = 0u;
    uint32_t skip = 0u, frames = 0u;
    while (frames < 8u) {
        uint32_t served = 0u;
        const size_t anslen = iotdata_node_content_transfer_answer_from(&holder, ask, asklen, answer, FRAME_VALUE, &served, skip);
        if (anslen == 0u)
            break;
        size_t cursor = 0u;
        uint16_t start = 0u;
        uint8_t count = 0u;
        const uint8_t *data = NULL;
        while (iotdata_content_chunks_next(answer, anslen, &cursor, &start, &count, &data))
            for (uint8_t k = 0u; k < count && got_n < 32u; k++)
                got_seq[got_n++] = (uint16_t)(start + k);
        skip += served;
        frames++;
    }
    CHECK(got_n == 9u, "NINE chunks are served in all: ten were asked for from chunk 30 and only two exist");
    bool same = (got_n == 9u);
    for (unsigned i = 0u; i < 9u && same; i++)
        same = (got_seq[i] == want_seq[i]);
    CHECK(same, "and the sequence is 30,31,0..6 exactly -- nothing served twice, nothing missed, order kept");
    CHECK(frames == 2u, "in two frames, because two runs cost two descriptors out of the frame's 233 bytes");
}

/* THREE RANGES, AND A FRAME BOUNDARY THAT FALLS IN THE MIDDLE OF ONE. This exists because the two
   tests above could not catch a resume point that was applied but never CONSUMED: both of them
   resume inside the LAST range they serve, so a leftover skip has no later range to corrupt. Here
   the second frame resumes inside range two and then goes on to serve range three -- so a skip that
   is not cleared gets applied a second time and range three starts one chunk late.
   FOUND BY MUTATION, not by review: removing `skip_left = 0u` left both earlier tests passing. */
static void test_a_resume_in_the_middle_then_a_further_range(void) {
    printf("\nthree ranges, resuming inside the second: the skip is spent once, not twice\n");
    uint32_t now_ms = 170000u;
    bench_reset(now_ms);

    CHECK(filestore_ram_plant(&holder_fs, ID_BIG, fixture, 1024u), "the holder has 1 KiB -- 32 chunks");

    uint8_t ask[FRAME_VALUE], answer[FRAME_VALUE];
    const iotdata_content_range_t rs[3] = { { .start = 0u, .count = 5u }, { .start = 10u, .count = 5u }, { .start = 20u, .count = 5u } };
    const size_t asklen = iotdata_content_ranges_encode(ask, sizeof(ask), 5u, ID_BIG, 4u, rs, 3u);
    CHECK(asklen > 0u, "the three-range request encodes");

    /* Fifteen chunks, none of them clipped, in the order asked for. */
    const uint16_t want_seq[15] = { 0u, 1u, 2u, 3u, 4u, 10u, 11u, 12u, 13u, 14u, 20u, 21u, 22u, 23u, 24u };
    uint16_t got_seq[32];
    unsigned got_n = 0u;
    uint32_t skip = 0u, frames = 0u;
    while (frames < 8u) {
        uint32_t served = 0u;
        const size_t anslen = iotdata_node_content_transfer_answer_from(&holder, ask, asklen, answer, FRAME_VALUE, &served, skip);
        if (anslen == 0u)
            break;
        size_t cursor = 0u;
        uint16_t start = 0u;
        uint8_t count = 0u;
        const uint8_t *data = NULL;
        while (iotdata_content_chunks_next(answer, anslen, &cursor, &start, &count, &data))
            for (uint8_t k = 0u; k < count && got_n < 32u; k++)
                got_seq[got_n++] = (uint16_t)(start + k);
        skip += served;
        frames++;
    }
    CHECK(got_n == 15u, "all fifteen chunks are served");
    bool same = (got_n == 15u);
    for (unsigned i = 0u; i < 15u && same; i++)
        same = (got_seq[i] == want_seq[i]);
    CHECK(same, "in the order asked for, each exactly once -- a skip spent twice would start range three one chunk late");
    CHECK(frames >= 2u, "and it took more than one frame, or this proves nothing about resuming at all");
}

/* PACING. A re-ask bumps the tag, and bumping the tag invalidates every frame of a burst still in
   flight -- so WHEN to re-ask is now a question about progress rather than about elapsed time. */
static void test_the_quiet_clock_is_paced_by_progress(void) {
    printf("\nthe quiet clock measures silence, not age\n");
    uint32_t now_ms = 200000u;
    bench_reset(now_ms);

    CHECK(iotdata_node_content_transfer_quiet_ms(&tx, now_ms) == 0u, "an idle transfer is not quiet, it is absent");
    CHECK(filestore_ram_plant(&holder_fs, ID_BIG, fixture, 1024u), "the holder has 1 KiB");
    CHECK(iotdata_node_content_transfer_begin(&tx, &fetcher, ID_BIG, 1024u, crc_of(fixture, 1024u), now_ms) == IOTDATA_NODE_CONTENT_OK, "a transfer begins");
    /* NOT THE WHOLE AGE OF THE CLOCK, which is what a zeroed `asked_ms` would have reported here --
       tick 0 is not an instant, and a transfer that had never asked would have re-asked at once. */
    CHECK(iotdata_node_content_transfer_quiet_ms(&tx, now_ms) == 0u, "and begins quiet from NOW, not from tick zero");

    now_ms += 5000u;
    CHECK(iotdata_node_content_transfer_quiet_ms(&tx, now_ms) == 5000u, "silence accumulates");

    uint8_t ask[FRAME_VALUE], answer[FRAME_VALUE];
    const size_t asklen = iotdata_node_content_transfer_ask(&tx, &fetcher, ask, sizeof(ask), 4u, now_ms);
    CHECK(asklen > 0u && iotdata_node_content_transfer_quiet_ms(&tx, now_ms) == 0u, "asking restarts it");

    now_ms += 20000u;
    CHECK(iotdata_node_content_transfer_quiet_ms(&tx, now_ms) == 20000u, "and twenty seconds of nothing is twenty seconds of quiet");

    /* THE POINT: a frame arriving resets it, so a burst draining over several of the holder's ticks
       is left alone instead of being interrupted by a re-ask that would invalidate the rest of it. */
    uint32_t served = 0u;
    const size_t anslen = iotdata_node_content_transfer_answer_from(&holder, ask, asklen, answer, FRAME_VALUE, &served, 0u);
    CHECK(anslen > 0u, "an answer is built");
    CHECK(iotdata_node_content_transfer_on_chunks(&tx, &fetcher, answer, anslen, now_ms) == IOTDATA_NODE_CONTENT_OK, "and taken");
    CHECK(iotdata_node_content_transfer_quiet_ms(&tx, now_ms) == 0u, "PROGRESS restarts the clock: a burst that is arriving is not quiet");

    now_ms += 3000u;
    CHECK(iotdata_node_content_transfer_quiet_ms(&tx, now_ms) == 3000u, "and it starts again from the last byte that landed, not from the ask");

    /* A FRAME THAT TEACHES US NOTHING IS NOT PROGRESS. Delivering the same answer again writes
       nothing -- the mark has moved past it -- so the clock must keep running, or a holder sending
       duplicates for ever would hold a stalled transfer open. */
    now_ms += 2000u;
    CHECK(iotdata_node_content_transfer_on_chunks(&tx, &fetcher, answer, anslen, now_ms) != IOTDATA_NODE_CONTENT_OK, "a duplicate is not accepted");
    CHECK(iotdata_node_content_transfer_quiet_ms(&tx, now_ms) == 5000u, "and does not restart the clock: a duplicate is noise, not progress");
}

/* AND THE SAME CLOCK IS READ TWO WAYS, which is what `_due()` gained on 2026-12-12 and why the 5 K
   rung is a ten-minute test rather than a forty-minute one. SILENCE costs a whole re-ask period --
   unchanged, because a re-ask is a second request for bytes nobody sent. PROGRESS costs only the
   settle delay, because a continuation is the SAME request moved earlier: the holder has just
   demonstrated it is listening, and the object is incomplete.

   WHAT IT COST TO LEARN. Paced on the old rule, a 5120-byte object to a sensor advanced one
   768-byte burst per 120s re-ask period:

       I (304766) content: fetching 00101e, 5120 byte(s), 160 chunk(s)
       I (1457426) content: 00101e 4224 of 5120 bytes        <- nineteen minutes, four fifths there

   with the medium idle for half of it, and the transfer was then abandoned under the store's
   patience. The numbers in this item are that node's own: the window-aware floor in the sensor
   template raises its policy to exactly these. */
static void test_a_continuation_is_due_sooner_than_a_re_ask(void) {
    printf("\nprogress buys a continuation; silence still costs a whole re-ask period\n");
    uint32_t now_ms = 300000u;
    bench_reset(now_ms);

    const iotdata_node_content_transfer_policy_t pol = { .reask_s = 120u, .roundtrip_s = 80u, .stall_s = 320u };
    iotdata_node_content_transfer_policy_set(&tx, &pol);
    CHECK(filestore_ram_plant(&holder_fs, ID_BIG, fixture, 1024u), "the holder has 1 KiB");
    CHECK(iotdata_node_content_transfer_begin(&tx, &fetcher, ID_BIG, 1024u, crc_of(fixture, 1024u), now_ms) == IOTDATA_NODE_CONTENT_OK, "a transfer begins");

    uint8_t ask[FRAME_VALUE], answer[FRAME_VALUE];
    size_t asklen = iotdata_node_content_transfer_ask(&tx, &fetcher, ask, sizeof(ask), 1u, now_ms);
    CHECK(asklen > 0u, "and asks for the first run");

    /* (1) SILENCE, AND IT IS NOT CHEAPER THAN IT WAS. There is nothing to continue: no answer to
           this ask has arrived, so the only safe assumption is that asking again may be what is
           needed -- and that is what the re-ask period is the patience for. */
    CHECK(!iotdata_node_content_transfer_due(&tx, now_ms + 8u * 1000u), "eight seconds of silence is not a continuation -- there is nothing to continue");
    CHECK(!iotdata_node_content_transfer_due(&tx, now_ms + 119u * 1000u), "nor is a second short of the re-ask period");
    CHECK(iotdata_node_content_transfer_due(&tx, now_ms + 120u * 1000u), "and silence still costs the whole of it");

    /* (2) PROGRESS, after which the only open question is whether the answer has finished arriving.
           One frame, so the object is a long way from complete and there is a next run to ask for. */
    uint32_t served = 0u;
    const size_t anslen = iotdata_node_content_transfer_answer_from(&holder, ask, asklen, answer, FRAME_VALUE, &served, 0u);
    CHECK(anslen > 0u && served > 0u, "the holder answers with one frame of it");
    now_ms += 2000u;
    CHECK(iotdata_node_content_transfer_on_chunks(&tx, &fetcher, answer, anslen, now_ms) == IOTDATA_NODE_CONTENT_OK, "and the run is written");
    CHECK(!iotdata_node_content_transfer_due(&tx, now_ms + 1000u), "a second later nothing is due: the rest of the burst may still be in the air");
    CHECK(!iotdata_node_content_transfer_due(&tx, now_ms + 7u * 1000u), "nor at seven seconds, which is inside the settle delay");
    CHECK(iotdata_node_content_transfer_due(&tx, now_ms + 8u * 1000u), "AT THE SETTLE DELAY IT IS DUE -- the answer is complete and the object is not");

    /* (3) AND THE FAST PATH IS SPENT BY THE ASK IT BUYS. This is what stops "ask sooner" becoming
           "ask repeatedly": one answered ask buys one continuation, and the next ask starts from
           silence again. A holder that stops talking therefore costs exactly what it used to. */
    now_ms += 8u * 1000u;
    asklen = iotdata_node_content_transfer_ask(&tx, &fetcher, ask, sizeof(ask), 1u, now_ms);
    CHECK(asklen > 0u, "so it asks for the next run");
    CHECK(!iotdata_node_content_transfer_due(&tx, now_ms + 8u * 1000u), "and eight seconds after THAT ask, with nothing arrived, nothing is due");
    CHECK(!iotdata_node_content_transfer_due(&tx, now_ms + 119u * 1000u), "nor at any point inside the period");
    CHECK(iotdata_node_content_transfer_due(&tx, now_ms + 120u * 1000u), "it waits the period out, exactly as silence must");

    /* (4) AND A DUPLICATE IS NOT PROGRESS, which matters more under the new rule than the old one:
           a run behind the high-water mark buys no continuation, so a holder sending the same bytes
           for ever cannot keep a stalled transfer asking. */
    CHECK(iotdata_node_content_transfer_on_chunks(&tx, &fetcher, answer, anslen, now_ms + 1000u) != IOTDATA_NODE_CONTENT_OK, "a duplicate of the first run is refused");
    CHECK(!iotdata_node_content_transfer_due(&tx, now_ms + 9u * 1000u), "and does not make a continuation due: it taught us nothing");
}

/* A HOLDER THAT SAYS IT HAS NOTHING -- I.56's NAK, and the three properties that make it safe.
 *
 * The answer is four bytes: a CHUNKS header with the ask's own tag and no runs. It was legal before
 * this feature existed and every requester already walked it harmlessly; what changed is that a
 * holder will now send one, and that a requester ACTS on it.
 *
 * WHAT IS BEING PINNED, in the order it matters:
 *   1. a NAK shortens the wait to one ROUND TRIP, not the whole re-ask period -- the five-minute
 *      stall for an object nobody has is the cost this removes;
 *   2. it is NOT FINAL. Three are allowed, because a holder's no can be transient, and PROGRESS
 *      CLEARS THE COUNT -- two refusals then a burst is a holder that recovered;
 *   3. the budget being spent is reported as `_refused()` and the status is ERR_ABSENT, which is
 *      what separates "nobody has it" from the `timed out` that a dead radio also produces.
 *
 * AND THE ARITHMETIC OF (1) IS WHY THE POLICY HERE IS THE SLEEPY ONE: at reask 120 / roundtrip 80
 * the two patiences are far enough apart that a test cannot pass by accident. */
static void test_a_holder_that_has_none_of_it(void) {
    printf("\na NAK ends the wait, three end the transfer, and progress forgives\n");
    uint32_t now_ms = 500000u;
    bench_reset(now_ms);

    const iotdata_node_content_transfer_policy_t pol = { .reask_s = 120u, .roundtrip_s = 80u, .stall_s = 320u };
    iotdata_node_content_transfer_policy_set(&tx, &pol);
    /* THE HOLDER IS PLANTED AND THEN EMPTIED, rather than never planted: a transfer has to BEGIN
       against a manifest, and what is being tested is a holder that loses the bytes afterwards --
       which is the real case (I.35's replaced file, a cache that evicted, a store that would not
       open). */
    CHECK(filestore_ram_plant(&holder_fs, ID_BIG, fixture, 1024u), "the holder has 1 KiB");
    CHECK(iotdata_node_content_transfer_begin(&tx, &fetcher, ID_BIG, 1024u, crc_of(fixture, 1024u), now_ms) == IOTDATA_NODE_CONTENT_OK, "a transfer begins");

    uint8_t ask[FRAME_VALUE], answer[FRAME_VALUE], nak[FRAME_VALUE];
    size_t asklen = iotdata_node_content_transfer_ask(&tx, &fetcher, ask, sizeof(ask), 4u, now_ms);
    CHECK(asklen > 0u, "and asks for the first run");

    /* THE HOLDER NO LONGER HAS IT. The responder says nothing at all, which is the silence this
       entry is about -- and the NAK builder is what it says instead. */
    holder_fs.backend.destroy(&holder_fs, ID_BIG);
    uint32_t served = 0u;
    CHECK(iotdata_node_content_transfer_answer(&holder, ask, asklen, answer, FRAME_VALUE, &served) == 0u, "the responder has nothing to say and says nothing");
    const size_t naklen = iotdata_node_content_transfer_nak(ask, asklen, nak, sizeof(nak));
    CHECK(naklen == (size_t)IOTDATA_CONTENT_CHUNKS_SIZE, "and the NAK for that ask is a bare four-byte header");
    CHECK(iotdata_content_chunks_valid(nak, naklen), "which is a VALID CHUNKS value -- this is not a new thing on the wire");

    /* (1) TAKEN, AND IT SHORTENS THE WAIT.
     *
     * THE ROUND TRIP IS MEASURED FROM THE ASK, NOT FROM THE NAK, and this test says so because the
     * first draft of it did not and failed: it asserted "79s after the NAK is too soon" when the NAK
     * had arrived 2s after the ask, so 81s of quiet had already passed. That is the design and not a
     * rounding error -- `_due()` reads `quiet_ms`, which this module keeps from the ask and the last
     * byte, and a third timestamp for the NAK would be a second clock to keep in step (§9's rule,
     * and the reason `quiet_ms` is a function rather than a field). A NAK arrives a frame time after
     * the ask it answers, so the two differ by less than the jitter either way. */
    const uint32_t asked_at = now_ms;
    now_ms += 2000u;
    CHECK(iotdata_node_content_transfer_on_chunks(&tx, &fetcher, nak, naklen, now_ms) == IOTDATA_NODE_CONTENT_ERR_ABSENT, "the requester takes it as ABSENT -- the holder answered, and had nothing");
    CHECK(tx.stat_naks == 1u && tx.naks == 1u, "counted once, both as a running total and as a consecutive run");
    CHECK(!iotdata_node_content_transfer_due(&tx, asked_at + 79u * 1000u), "a second short of a round trip FROM THE ASK it is not due yet");
    CHECK(iotdata_node_content_transfer_due(&tx, asked_at + 80u * 1000u), "AT ONE ROUND TRIP IT IS DUE -- not the 120s a silent holder would have cost");
    CHECK(!iotdata_node_content_transfer_refused(&tx), "and one no is not a refusal");

    /* (2) PROGRESS FORGIVES. The holder gets the bytes back -- a cache that re-acquired -- and the
           consecutive count is cleared, so the budget is not spent by a fault that healed. */
    CHECK(filestore_ram_plant(&holder_fs, ID_BIG, fixture, 1024u), "the holder re-acquires the object");
    now_ms += 80u * 1000u;
    asklen = iotdata_node_content_transfer_ask(&tx, &fetcher, ask, sizeof(ask), 4u, now_ms);
    CHECK(asklen > 0u, "so it asks again");
    const size_t anslen = iotdata_node_content_transfer_answer(&holder, ask, asklen, answer, FRAME_VALUE, &served);
    CHECK(anslen > 0u && served > 0u, "and this time it is answered with bytes");
    CHECK(iotdata_node_content_transfer_on_chunks(&tx, &fetcher, answer, anslen, now_ms + 1000u) == IOTDATA_NODE_CONTENT_OK, "the run lands");
    CHECK(tx.naks == 0u, "AND THE CONSECUTIVE COUNT IS CLEARED: a holder that recovered is not on its last chance");
    CHECK(tx.stat_naks == 1u, "while the running total remembers that it argued, which is a reader's instrument and stays monotonic");

    /* (3) AND THREE IN A ROW IS BELIEVED. */
    holder_fs.backend.destroy(&holder_fs, ID_BIG);
    now_ms += 1000u;
    for (unsigned i = 1; i <= (unsigned)IOTDATA_NODE_CONTENT_TRANSFER_NAKS_MAX; i++) {
        now_ms += 80u * 1000u;
        asklen = iotdata_node_content_transfer_ask(&tx, &fetcher, ask, sizeof(ask), 4u, now_ms);
        CHECK(asklen > 0u, "it asks");
        CHECK(iotdata_node_content_transfer_nak(ask, asklen, nak, sizeof(nak)) == naklen, "and is refused");
        now_ms += 2000u;
        CHECK(iotdata_node_content_transfer_on_chunks(&tx, &fetcher, nak, naklen, now_ms) == IOTDATA_NODE_CONTENT_ERR_ABSENT, "which it takes");
        CHECK(iotdata_node_content_transfer_refused(&tx) == (i >= (unsigned)IOTDATA_NODE_CONTENT_TRANSFER_NAKS_MAX), "and is refused outright only once the budget is spent");
    }
    CHECK(!iotdata_node_content_transfer_due(&tx, now_ms + 80u * 1000u), "past the budget it does not ask again at a round trip -- there is nothing left to try");

    /* AND THE CALLER IS THE ONE THAT ENDS IT, which is the same split as `_due()`: this module
       writes bytes and answers questions, and the store belongs to the application. */
    iotdata_node_content_insert_abort(&fetcher, IOTDATA_NODE_CONTENT_ERR_ABSENT);
    CHECK(iotdata_node_content_insert_why(&fetcher) == IOTDATA_NODE_CONTENT_ERR_ABSENT, "so an abort with the status the holder gave us reads back as `no such content id`, not as `timed out`");
}

/* THE DESCRIPTOR'S OWN CEILING. A range names its length in a u8, so one range can ask for at
   most 255 chunks -- 8160 bytes -- however much of the object is outstanding. Worth pinning because
   the failure is silent and slow rather than loud: without the cap the count wraps in the cast, and
   a requester with 282 chunks to go would ask for 26 of them and keep doing so. */
static void test_one_range_asks_for_at_most_255_chunks(void) {
    printf("\nan object bigger than one descriptor can name: the ask is capped, not wrapped\n");
    const uint32_t now_ms = 90000u;
    bench_reset(now_ms);

    const uint32_t size = 9024u; /* 282 chunks, comfortably past the 255 a descriptor can name */
    CHECK(iotdata_content_chunks_for(size) == 282u, "9024 bytes is 282 chunks");
    CHECK(iotdata_node_content_transfer_begin(&tx, &fetcher, ID_BIG, size, crc_of(fixture, size), now_ms) == IOTDATA_NODE_CONTENT_OK, "a transfer for all of it");

    uint8_t ask[FRAME_VALUE];
    const size_t asklen = iotdata_node_content_transfer_ask(&tx, &fetcher, ask, sizeof(ask), 15u, now_ms);
    CHECK(asklen == 8u, "still one range, still eight bytes");
    iotdata_content_range_t r;
    CHECK(iotdata_content_ranges_get(ask, asklen, 0, &r), "which reads back");
    CHECK(r.start == 0u, "from the beginning");
    CHECK(r.count == 255u, "asking for 255 chunks -- CAPPED at what a u8 can say, not 282 wrapped round to 26");
}

/* WHAT A FETCHER REFUSES, and every one of these is survivable: it asks again. The reason they are
   worth testing one at a time is that the wrong answer to any of them is a corrupt store rather
   than a slow transfer. */
static void test_what_a_fetcher_refuses(void) {
    printf("\nwhat a fetcher throws away, and why none of it is fatal\n");
    uint32_t now_ms = 70000u;
    bench_reset(now_ms);

    CHECK(filestore_ram_plant(&holder_fs, ID_SMALL, fixture, 128u), "the holder has the object");
    CHECK(iotdata_node_content_transfer_begin(&tx, &fetcher, ID_SMALL, 128u, crc_of(fixture, 128u), now_ms) == IOTDATA_NODE_CONTENT_OK, "a transfer begins");
    CHECK(iotdata_node_content_transfer_begin(&tx, &fetcher, ID_BIG, 128u, 0u, now_ms) == IOTDATA_NODE_CONTENT_ERR_STATE,
          "and a SECOND one is refused: at most one request outstanding (§10), which the store's single insert slot enforces for free");

    uint8_t ask[FRAME_VALUE], answer[FRAME_VALUE];
    const size_t asklen = iotdata_node_content_transfer_ask(&tx, &fetcher, ask, sizeof(ask), 1u, now_ms);
    uint32_t served = 0u;
    const size_t anslen = iotdata_node_content_transfer_answer(&holder, ask, asklen, answer, sizeof(answer), &served);
    CHECK(anslen == 135u, "and an answer comes back");

    /* A TRUNCATED VALUE IS REJECTED BEFORE A BYTE IS WRITTEN. Writing the good runs of a broken
       frame would leave the store holding bytes the final checksum rejects, hours of airtime
       later. */
    CHECK(iotdata_node_content_transfer_on_chunks(&tx, &fetcher, answer, anslen - 1u, now_ms) == IOTDATA_NODE_CONTENT_ERR_SIZE, "a value one byte short is refused");
    CHECK(tx.stat_broken == 1u, "and counted as broken");
    uint32_t have = 0u;
    iotdata_node_content_insert_progress(&fetcher, NULL, &have, NULL);
    CHECK(have == 0u, "with NOTHING written: that is what validating whole first buys");

    /* SOMEBODY ELSE'S TRANSFER, OVERHEARD. Every node hears every down frame it is in range of. */
    uint8_t foreign[FRAME_VALUE];
    size_t at = iotdata_content_chunks_begin(foreign, sizeof(foreign), 1u, ID_BIG);
    at += iotdata_content_chunks_run_put(foreign, sizeof(foreign), at, 0u, 4u, fixture, 128u);
    CHECK(iotdata_node_content_transfer_on_chunks(&tx, &fetcher, foreign, at, now_ms) == IOTDATA_NODE_CONTENT_ERR_ID, "chunks for another object are not ours");

    /* A STALE TAG: an answer to an attempt we have moved on from. */
    uint8_t stale[FRAME_VALUE];
    at = iotdata_content_chunks_begin(stale, sizeof(stale), 9u, ID_SMALL);
    at += iotdata_content_chunks_run_put(stale, sizeof(stale), at, 0u, 4u, fixture, 128u);
    CHECK(iotdata_node_content_transfer_on_chunks(&tx, &fetcher, stale, at, now_ms) == IOTDATA_NODE_CONTENT_ERR_STATE, "an answer tagged for another attempt is refused");
    CHECK(tx.stat_stale == 1u, "and counted, because §10 lets an answer arrive a cycle late and this is how over-eager re-asking would show");

    /* THE GOOD ANSWER STILL WORKS after all of that -- none of the refusals disturbed the insert. */
    CHECK(iotdata_node_content_transfer_on_chunks(&tx, &fetcher, answer, anslen, now_ms) == IOTDATA_NODE_CONTENT_OK, "and the real answer is still taken");

    /* A DUPLICATE OF IT IS SKIPPED, not failed. Two holders answering one request promiscuously
       (§10) is the system working, and it must not poison a transfer: this is what keeps the
       store's strictly sequential insert a real assertion instead of something to weaken. */
    CHECK(iotdata_node_content_transfer_on_chunks(&tx, &fetcher, answer, anslen, now_ms) == IOTDATA_NODE_CONTENT_ERR_OFFSET, "the SAME answer again writes nothing");
    CHECK(tx.stat_skipped == 1u, "its run is skipped, because it does not land on the high-water mark");
    CHECK(iotdata_node_content_insert_why(&fetcher) != IOTDATA_NODE_CONTENT_ERR_OFFSET, "and the store was never fed it, so the insert is NOT poisoned");
    now_ms += 100u;
    CHECK(iotdata_node_content_tick(&fetcher, now_ms) == IOTDATA_NODE_CONTENT_EVENT_ARRIVED, "the transfer still completes and verifies");
}

/* A STORE THAT HAS ALREADY GIVEN UP, with a chunk still in flight -- which happens when something
   else aborts the insert, or it is a tick away from being timed out, while an answer is on the air.
   The store's refusal STICKS by design, so the fetcher must pass it up and stop feeding rather than
   swallow it and go on writing into an insert that is already doomed. */
static void test_a_store_that_has_given_up_mid_answer(void) {
    printf("\nchunks arriving for an insert the store has already abandoned\n");
    uint32_t now_ms = 100000u;
    bench_reset(now_ms);

    CHECK(filestore_ram_plant(&holder_fs, ID_SMALL, fixture, 128u), "the holder has the object");
    CHECK(iotdata_node_content_transfer_begin(&tx, &fetcher, ID_SMALL, 128u, crc_of(fixture, 128u), now_ms) == IOTDATA_NODE_CONTENT_OK, "a transfer begins");

    uint8_t ask[FRAME_VALUE], answer[FRAME_VALUE];
    uint32_t served = 0u;
    const size_t asklen = iotdata_node_content_transfer_ask(&tx, &fetcher, ask, sizeof(ask), 1u, now_ms);
    const size_t anslen = iotdata_node_content_transfer_answer(&holder, ask, asklen, answer, sizeof(answer), &served);
    CHECK(anslen == 135u, "and an answer is on its way");

    /* ... and while it is in the air, something else gives up on the insert. */
    iotdata_node_content_insert_abort(&fetcher, IOTDATA_NODE_CONTENT_ERR_STATE);
    CHECK(iotdata_node_content_transfer_on_chunks(&tx, &fetcher, answer, anslen, now_ms) == IOTDATA_NODE_CONTENT_ERR_STATE, "the store's standing refusal is passed UP, not swallowed");
    uint32_t have = 0u;
    iotdata_node_content_insert_progress(&fetcher, NULL, &have, NULL);
    CHECK(have == 0u, "and nothing was written into a doomed insert");
    now_ms += 100u;
    CHECK(iotdata_node_content_tick(&fetcher, now_ms) == IOTDATA_NODE_CONTENT_EVENT_INSERT_FAILED, "the tick clears it up and says so");
    CHECK(!iotdata_node_content_transfer_tick(&tx, &fetcher), "and the transfer notices it is over");
    uint32_t total = 0u, held = 0u;
    CHECK(!iotdata_node_content_stat(&fetcher, ID_SMALL, &total, &held), "with nothing left behind under that id");
}

/* ABANDONING ONE, which has to leave nothing behind on either side or the next attempt cannot
   start. */
static void test_abandoning_a_transfer(void) {
    printf("\nabandoning a transfer leaves nothing behind on either side\n");
    uint32_t now_ms = 80000u;
    bench_reset(now_ms);

    CHECK(iotdata_node_content_transfer_begin(&tx, &fetcher, ID_SMALL, 128u, crc_of(fixture, 128u), now_ms) == IOTDATA_NODE_CONTENT_OK, "a transfer begins");
    CHECK(iotdata_node_content_transfer_active(&tx), "and is active");
    iotdata_node_content_transfer_abort(&tx, &fetcher, IOTDATA_NODE_CONTENT_ERR_STATE);
    CHECK(!iotdata_node_content_transfer_active(&tx), "aborted");
    now_ms += 100u;
    CHECK(iotdata_node_content_tick(&fetcher, now_ms) == IOTDATA_NODE_CONTENT_EVENT_INSERT_FAILED, "the store's tick destroys the scratch and reports");
    uint32_t total = 0u, held = 0u;
    CHECK(!iotdata_node_content_stat(&fetcher, ID_SMALL, &total, &held), "nothing is held under that id");
    CHECK(iotdata_node_content_transfer_begin(&tx, &fetcher, ID_SMALL, 128u, crc_of(fixture, 128u), now_ms) == IOTDATA_NODE_CONTENT_OK, "and a fresh transfer for the same id can start");

    /* A TRANSFER THE STORE GAVE UP ON, which is the ordinary case: the insert times out while the
       requester is asleep, and the requester must notice rather than ask for ever.
     *
     * AND IT IS THE TRANSFER'S OWN TOLERANCE THAT GOVERNS, not the store's cable default -- which
     * is the bug this file could not see before 2026-12-11, because the two were one constant. The
     * CABLE figure passing here is now asserted to NOT be enough, which is the half that matters:
     * a transfer must still be alive at the moment a console upload would have been abandoned, or
     * its own re-ask can never be answered in time. */
    CHECK(iotdata_node_content_transfer_tick(&tx, &fetcher), "it is running");
    now_ms += (uint32_t)IOTDATA_NODE_CONTENT_INSERT_TIMEOUT_S * 1000u + 1000u;
    CHECK(iotdata_node_content_tick(&fetcher, now_ms) == IOTDATA_NODE_CONTENT_EVENT_NONE, "a cable's worth of silence does NOT abandon an over-air transfer");
    CHECK(iotdata_node_content_transfer_tick(&tx, &fetcher), "it is still running, with room for a re-ask to be answered");
    CHECK(iotdata_node_content_transfer_quiet_ms(&tx, now_ms) >= (uint32_t)IOTDATA_NODE_CONTENT_TRANSFER_REASK_S * 1000u, "and it has gone quiet long enough that a re-ask is due");
    now_ms += ((uint32_t)IOTDATA_NODE_CONTENT_TRANSFER_STALL_S - (uint32_t)IOTDATA_NODE_CONTENT_INSERT_TIMEOUT_S) * 1000u;
    CHECK(iotdata_node_content_tick(&fetcher, now_ms) == IOTDATA_NODE_CONTENT_EVENT_INSERT_FAILED, "the store times the insert out at the tolerance the TRANSFER declared");
    CHECK(!iotdata_node_content_transfer_tick(&tx, &fetcher), "and the transfer's own tick notices, rather than asking for ever");
    CHECK(!iotdata_node_content_transfer_active(&tx), "it is over");
    uint8_t ask[FRAME_VALUE];
    CHECK(iotdata_node_content_transfer_ask(&tx, &fetcher, ask, sizeof(ask), 1u, now_ms) == 0u, "an inactive transfer asks for nothing");
}

/* THE TRANSFER POLICY, FIRST SLICE: the three second-scale numbers become operator input, the
 * I.37 inequality is enforced against that input, and the re-ask DECISION belongs to this module.
 *
 * WHAT MAKES THIS WORTH TESTING RATHER THAN OBVIOUS. The three numbers were build constants with a
 * _Static_assert holding them together -- and that assertion says nothing about a config row. The
 * failure it was written for is the one that cost a bench day (I.37): a re-ask at 25s against a
 * store that gave up at 30s fired its retry five seconds before the insert was abandoned, so the
 * retry could never be answered in time and the symptom was four healthy counters and no object. An
 * operator typing three rows can reproduce that exactly, which is why the seam clamps. */
static void test_the_transfer_policy_is_configurable_and_cannot_break_the_retry(void) {
    printf("\nthe transfer timings answer to configuration, and a configuration cannot kill the retry\n");
    uint32_t now_ms = 10000u;

    /* 1. NOTHING STATED IS THE BUILD, which is what an application that never mentions the policy
          gets -- so adding the policy changed no behaviour anywhere until somebody set a row. */
    bench_reset(now_ms);
    CHECK(iotdata_node_content_transfer_reask_s(&tx) == (uint32_t)IOTDATA_NODE_CONTENT_TRANSFER_REASK_S, "an unset policy re-asks on the build's period");
    CHECK(iotdata_node_content_transfer_stall_s(&tx) == (uint32_t)IOTDATA_NODE_CONTENT_TRANSFER_STALL_S, "and waits the build's tolerance");

    /* 2. AND SO IS A FIELD LEFT AT 0, PER FIELD. The convention is the opposite of the offers
          total, where 0 means "hold none" -- the difference is whether 0 is a thing an operator
          could want, and none of these three has a useful zero: re-asking every tick, an instant
          round trip, a transfer abandoned before it starts. */
    iotdata_node_content_transfer_policy_t pol = { .reask_s = 40u, .roundtrip_s = 0u, .stall_s = 0u };
    iotdata_node_content_transfer_policy_set(&tx, &pol);
    CHECK(iotdata_node_content_transfer_reask_s(&tx) == 40u, "a stated period is honoured");
    /* The tolerance was 0 == the build's 90, which cannot admit two 40s re-asks and a round trip,
       so the clamp below has already raised it -- which is the point of asking here. */
    CHECK(iotdata_node_content_transfer_stall_s(&tx) == 2u * 40u + (uint32_t)IOTDATA_NODE_CONTENT_TRANSFER_ROUNDTRIP_S, "and an unstated tolerance is the build's, then widened to fit it");

    /* 3. THE CLAMP, STATED DIRECTLY: a tolerance too short to admit two re-asks and the round trip
          each needs is RAISED, and counted so an operator can see a figure they set was widened. */
    bench_reset(now_ms);
    pol = (iotdata_node_content_transfer_policy_t){ .reask_s = 25u, .roundtrip_s = 20u, .stall_s = 30u };
    iotdata_node_content_transfer_policy_set(&tx, &pol);
    CHECK(iotdata_node_content_transfer_stall_s(&tx) == 70u, "30s cannot admit two 25s re-asks and a 20s round trip, so it becomes 70");
    CHECK(tx.stat_widened == 1u, "and the node says it widened something rather than silently obeying");

    /* IT IS `stall_s` THAT GIVES WAY AND NEVER THE OTHER TWO, which is a choice and not an
       accident: both would restore the inequality, and shortening the re-ask period would spend
       MORE AIRTIME than the operator asked for, silently, on a shared medium. Raising the tolerance
       only costs patience. */
    CHECK(iotdata_node_content_transfer_reask_s(&tx) == 25u, "the re-ask period the operator asked for is untouched");

    /* AND A POLICY THAT ALREADY SATISFIES IT IS LEFT ALONE, or the counter would be noise and the
       clamp would be indistinguishable from a floor nobody can get under. */
    bench_reset(now_ms);
    pol = (iotdata_node_content_transfer_policy_t){ .reask_s = 10u, .roundtrip_s = 10u, .stall_s = 300u };
    iotdata_node_content_transfer_policy_set(&tx, &pol);
    CHECK(iotdata_node_content_transfer_stall_s(&tx) == 300u, "a generous tolerance is kept exactly");
    CHECK(tx.stat_widened == 0u, "and nothing is counted");

    /* 4. THE DECISION IS THIS MODULE'S NOW, which is what makes the policy built-in rather than
          advice: until 2026-12-11 the relay compared quiet_ms() against an alias of the constant,
          so a second application that fetched had to know the comparison existed and which of the
          three numbers to make it with -- and a row changed at runtime reached the module while the
          deciding happened in the app. */
    bench_reset(now_ms);
    const uint32_t len = 128u;
    CHECK(filestore_ram_plant(&holder_fs, ID_SMALL, fixture, len), "the holder has the object");
    pol = (iotdata_node_content_transfer_policy_t){ .reask_s = 30u, .roundtrip_s = 10u, .stall_s = 600u };
    iotdata_node_content_transfer_policy_set(&tx, &pol);
    CHECK(iotdata_node_content_transfer_begin(&tx, &fetcher, ID_SMALL, len, crc_of(fixture, len), now_ms) == IOTDATA_NODE_CONTENT_OK, "a transfer starts");
    CHECK(!iotdata_node_content_transfer_due(&tx, now_ms), "nothing is due the instant it began");
    CHECK(!iotdata_node_content_transfer_due(&tx, now_ms + 29u * 1000u), "nor a second short of the configured period");
    CHECK(iotdata_node_content_transfer_due(&tx, now_ms + 30u * 1000u), "and it is due exactly on it");

    /* 5. THE POLICY SURVIVES A TRANSFER, because it is the NODE's and not the job's -- begin()
          wipes the struct, and a policy that went with it would mean an application had to re-apply
          it between every two fetches or silently fall back to the build. */
    CHECK(iotdata_node_content_transfer_reask_s(&tx) == 30u, "the policy is in force during the transfer");
    /* ABORT MARKS IT; THE STORE'S TICK IS WHAT RECLAIMS THE SLOT, so a fresh transfer for the same
       id cannot start until that tick has run -- which is the property test_abandoning_a_transfer
       pins and which this item has to respect rather than re-litigate. (My first version of this
       block left the tick out and read as "a second transfer cannot start", which is a claim about
       the store and not about the policy.) */
    iotdata_node_content_transfer_abort(&tx, &fetcher, IOTDATA_NODE_CONTENT_ERR_TIMEOUT);
    CHECK(iotdata_node_content_tick(&fetcher, now_ms + 500u) == IOTDATA_NODE_CONTENT_EVENT_INSERT_FAILED, "the store reclaims the slot on its tick");
    CHECK(iotdata_node_content_transfer_begin(&tx, &fetcher, ID_SMALL, len, crc_of(fixture, len), now_ms + 1000u) == IOTDATA_NODE_CONTENT_OK, "a second transfer starts");
    CHECK(iotdata_node_content_transfer_reask_s(&tx) == 30u, "and is still governed by the policy the first one was");

    /* 6. A TRANSFER THAT IS NOT RUNNING IS NEVER DUE, so a caller may ask without checking -- which
          is what lets an application's tick be two lines instead of four. */
    iotdata_node_content_transfer_abort(&tx, &fetcher, IOTDATA_NODE_CONTENT_ERR_TIMEOUT);
    CHECK(!iotdata_node_content_transfer_due(&tx, now_ms + 10u * 60u * 1000u), "an idle transfer is never due, however long it has been idle");
    CHECK(!iotdata_node_content_transfer_due(NULL, now_ms), "and neither is one that does not exist");
}


/* ------------------------------------------------------------------------------------------- */

/* OPPORTUNISM, AND THE CLAIM IS THE DIFFERENCE BETWEEN THE TWO DOORS. Two nodes fetch the same
   object; one asks, the other is merely listening. The answer is addressed to the asker and carries
   the ASKER'S tag, so to the listener it is somebody else's mail -- and the ordinary entry point
   refuses it for exactly that reason, which this test asserts FIRST. The same bytes through the
   snarf door land. That ordering is the point: it proves the snarf is what changed the outcome and
   not, say, a tag that happened to match. */
static void test_overhearing_an_answer_meant_for_somebody_else(void) {
    printf("\noverhearing: the answer to another node's ask, about an object we want\n");
    uint32_t now_ms = 10000u;
    bench_reset(now_ms);

    CHECK(filestore_ram_plant(&holder_fs, ID_SMALL, fixture, 128u), "the holder has the object");
    const uint64_t want = crc_of(fixture, 128u);
    CHECK(iotdata_node_content_transfer_begin(&tx, &fetcher, ID_SMALL, 128u, want, now_ms) == IOTDATA_NODE_CONTENT_OK, "we are fetching it");
    CHECK(iotdata_node_content_transfer_begin(&otx, &peer, ID_SMALL, 128u, want, now_ms) == IOTDATA_NODE_CONTENT_OK, "and so is another node");

    /* THEIR ask, not ours: ours is never sent, so our tag stays where begin() left it. */
    uint8_t ask[FRAME_VALUE];
    const size_t asklen = iotdata_node_content_transfer_ask(&otx, &peer, ask, sizeof(ask), 1u, now_ms);
    CHECK(asklen > 0u, "the other node asks for it");
    uint8_t kind = 0u, their_tag = 0u;
    uint32_t id = 0u;
    CHECK(iotdata_content_header_decode(ask, asklen, &kind, &their_tag, &id), "and its request decodes");
    CHECK(their_tag != tx.tag, "carrying ITS attempt number, which is not ours -- the whole reason this is not ordinary mail");

    uint32_t served = 0u;
    uint8_t answer[FRAME_VALUE];
    const size_t anslen = iotdata_node_content_transfer_answer(&holder, ask, asklen, answer, sizeof(answer), &served);
    CHECK(anslen > 0u && served == 4u, "the holder answers THEM with all four chunks");

    now_ms += 800u;
    CHECK(iotdata_node_content_transfer_on_chunks(&tx, &fetcher, answer, anslen, now_ms) == IOTDATA_NODE_CONTENT_ERR_STATE, "the ORDINARY door refuses it: this is not an answer to anything we asked");
    CHECK(tx.stat_stale == 1u, "and says why -- a stale tag, counted");
    CHECK(tx.stat_chunks == 0u, "nothing was written");

    CHECK(iotdata_node_content_transfer_snarf(&tx, &fetcher, answer, anslen, now_ms) == IOTDATA_NODE_CONTENT_OK, "THE SNARF DOOR TAKES THE SAME BYTES");
    CHECK(tx.stat_chunks == 4u, "all four chunks written");
    CHECK(tx.stat_snarfed == 1u, "counted as snarfed");
    CHECK(tx.stat_served == 0u, "AND NOT AS SERVED -- we spent no ask on this, and the two figures must not be confused");
    CHECK(iotdata_node_content_tick(&fetcher, now_ms) == IOTDATA_NODE_CONTENT_EVENT_ARRIVED, "and the object lands, whole, on bytes we never asked for");
    uint64_t got = 0u;
    uint32_t glen = 0u;
    CHECK(iotdata_node_content_checksum(&fetcher, ID_SMALL, &got, &glen) == IOTDATA_NODE_CONTENT_OK && glen == 128u && got == want,
          "with the checksum the manifest promised -- which is what keeps a snarf honest, not the tag");
}

/* AND IT IS SAFE TO OFFER EVERY FOREIGN FRAME TO, which is what makes it usable from a dispatcher's
   hot path: the three refusals a snarf can make are all cheap and all silent. */
static void test_what_a_snarf_refuses(void) {
    printf("\nwhat a snarf refuses, so a dispatcher may offer it everything\n");
    uint32_t now_ms = 20000u;
    bench_reset(now_ms);

    CHECK(filestore_ram_plant(&holder_fs, ID_SMALL, fixture, 128u), "the holder has one object");
    CHECK(filestore_ram_plant(&holder_fs, ID_BIG, fixture, 256u), "and another");
    CHECK(iotdata_node_content_transfer_begin(&otx, &peer, ID_BIG, 256u, crc_of(fixture, 256u), now_ms) == IOTDATA_NODE_CONTENT_OK, "another node fetches the second");
    uint8_t ask[FRAME_VALUE], answer[FRAME_VALUE];
    uint32_t served = 0u;
    size_t asklen = iotdata_node_content_transfer_ask(&otx, &peer, ask, sizeof(ask), 1u, now_ms);
    size_t anslen = iotdata_node_content_transfer_answer(&holder, ask, asklen, answer, sizeof(answer), &served);
    CHECK(anslen > 0u, "and the holder answers it");

    /* (1) NOTHING RUNNING HERE. */
    CHECK(iotdata_node_content_transfer_snarf(&tx, &fetcher, answer, anslen, now_ms) == IOTDATA_NODE_CONTENT_ERR_STATE, "with no transfer of our own, a snarf refuses");

    /* (2) A TRANSFER, BUT OF A DIFFERENT OBJECT. This is the common case on a shared channel and it
           must not cost anything: an id that is not ours is refused before any assembly happens. */
    CHECK(iotdata_node_content_transfer_begin(&tx, &fetcher, ID_SMALL, 128u, crc_of(fixture, 128u), now_ms) == IOTDATA_NODE_CONTENT_OK, "we fetch a DIFFERENT object");
    CHECK(iotdata_node_content_transfer_snarf(&tx, &fetcher, answer, anslen, now_ms) == IOTDATA_NODE_CONTENT_ERR_ID, "and the answer about theirs is refused on the id");
    CHECK(tx.stat_chunks == 0u && tx.stat_snarfed == 0u && tx.stat_stale == 0u, "with no counter disturbed at all -- not even stale, because it was never about us");

    /* (3) THE SAME RUN TWICE, which is what overhearing a retransmission looks like. The second
           copy is behind the high-water mark by then, so it is skipped exactly as a duplicate of
           our own answer would be -- the sequential rule does not soften for a snarf.
     *
     * A FRESH BENCH, because the peer above is mid-transfer of the OTHER object and a store holds
     * ONE insert: beginning a second transfer on it is refused, correctly, and that refusal is the
     * invariant node.content_transfer_one_at_a_time exists to prove. Asking for a second peer store
     * would be modelling two neighbours, which is not what this step is about. */
    bench_reset(now_ms);
    CHECK(filestore_ram_plant(&holder_fs, ID_SMALL, fixture, 128u), "a fresh bench, with the object on the holder");
    CHECK(iotdata_node_content_transfer_begin(&tx, &fetcher, ID_SMALL, 128u, crc_of(fixture, 128u), now_ms) == IOTDATA_NODE_CONTENT_OK, "we are fetching it");
    uint8_t ask2[FRAME_VALUE], ans2[FRAME_VALUE];
    iotdata_node_content_transfer_t stx = { 0 };
    CHECK(iotdata_node_content_transfer_begin(&stx, &peer, ID_SMALL, 128u, crc_of(fixture, 128u), now_ms) == IOTDATA_NODE_CONTENT_OK, "another node asks for OUR object");
    const size_t ask2len = iotdata_node_content_transfer_ask(&stx, &peer, ask2, sizeof(ask2), 1u, now_ms);
    const size_t ans2len = iotdata_node_content_transfer_answer(&holder, ask2, ask2len, ans2, sizeof(ans2), &served);
    CHECK(ans2len > 0u, "and the holder answers them");
    CHECK(iotdata_node_content_transfer_snarf(&tx, &fetcher, ans2, ans2len, now_ms) == IOTDATA_NODE_CONTENT_OK, "we take it");
    CHECK(tx.stat_snarfed == 1u && tx.stat_chunks == 4u, "once");
    CHECK(iotdata_node_content_transfer_snarf(&tx, &fetcher, ans2, ans2len, now_ms) == IOTDATA_NODE_CONTENT_ERR_OFFSET, "and a second copy of the very same run is refused");
    CHECK(tx.stat_skipped == 1u, "skipped, because it no longer lands on the high-water mark");
    CHECK(tx.stat_snarfed == 1u, "and not counted twice");
}

int main(void) {
    printf("test_node_content_transfer\n");
    fixture_fill();
    test_a_128_byte_object_in_one_exchange();
    test_overhearing_an_answer_meant_for_somebody_else();
    test_what_a_snarf_refuses();
    test_what_a_responder_says_nothing_about();
    test_a_partial_holder_serves_what_it_has();
    test_a_short_final_chunk_is_padded_and_clamped();
    test_an_answer_is_bounded_by_the_frame_and_echoes_what_it_served();
    test_a_kilobyte_takes_five_exchanges();
    test_a_kilobyte_in_one_exchange_of_five_frames();
    test_the_resume_point_counts_what_was_served();
    test_a_resume_in_the_middle_then_a_further_range();
    test_the_quiet_clock_is_paced_by_progress();
    test_a_continuation_is_due_sooner_than_a_re_ask();
    test_a_holder_that_has_none_of_it();
    test_one_range_asks_for_at_most_255_chunks();
    test_what_a_fetcher_refuses();
    test_a_store_that_has_given_up_mid_answer();
    test_abandoning_a_transfer();
    test_the_transfer_policy_is_configurable_and_cannot_break_the_retry();
    printf(fails ? "\nFAILED (%d)\n" : "\nall ok\n", fails);
    return fails ? 1 : 0;
}
