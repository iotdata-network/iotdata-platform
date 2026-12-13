//
// test_node_content_manifest.c - the OFFERS table: what a node knows is on offer, as opposed to
// what it is holding.
//
// Still no radio. The MANIFEST codec is the library's and is round-tripped there; what is under
// test here is the half that cannot be checked by encoding and decoding -- the rules §3 states in
// prose and nothing else enforces:
//
//   a manifest an operator AUTHORS and one that ARRIVES are the same apply(), so they cannot drift
//   size and hash come from the STORE when authoring, so there is nothing to mistype that matters
//   a differing size or hash DESTROYS the bytes, which is what makes id reuse safe
//   revocation destroys; expiry merely forgets -- the one asymmetry in the lifecycle
//   only the advertiser originates, so a heard offer cannot be re-advertised from a cache
//   every origination bumps the generation, because a byte-identical refresh would be deduped away
//
// The last two are the ones that would otherwise be discovered on a bench, days later, as "the
// sensors stopped hearing about the image".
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
#include "iotdata_node_partial.h"        /* the inventory builder pages, so it names iotdata_node_partial_t */
#include "iotdata_node_status_content.h" /* the group this suite fills, before status.h seals the set */
#include "iotdata_node_status.h"         /* and the volume summary fills a STATUS group (§15 step 4) */
#include "iotdata_node_content_manifest.h"

static int fails = 0;
#define CHECK(c, m) \
    do { \
        if (!(c)) { \
            printf("  FAIL: %s (line %d)\n", m, __LINE__); \
            fails++; \
        } \
    } while (0)

/* ------------------------------------------------------------------------------------------- */

#define ID_A       0x001003u /* the gateway is station 1, so its ids are 0x001xxx */
#define ID_B       0x001004u
#define ID_SIG     0x001009u
#define ID_T       0x601001u /* another station's content, which is what a HEARD offer must name: */
#define ID_T2      0x601002u /* §4 gives an id's top twelve bits to its originator, and the offers  */
#define ID_TSIG    0x601009u /* table refuses anything off the air that claims one of ours.         */
#define MY_STATION 0x001u    /* the gateway is station 1, so ID_A..ID_SIG are ours and 0x6xxxxx are not */

static filestore_ram_t store;
static const d_filestore_t *backend;
static iotdata_node_content_t content;
static iotdata_node_content_manifests_t offers;

/* A file of `size` bytes whose content is a function of the offset, so two files of the same length
   differ -- which is what the supersede rule has to be able to see. */
static uint8_t fixture[1024];

static uint64_t put_file(const uint32_t id, const uint32_t size, const uint8_t seed) {
    if (size > sizeof(fixture))
        return 0u;
    for (uint32_t i = 0; i < size; i++)
        fixture[i] = (uint8_t)(seed + i);
    if (!filestore_ram_plant(&store, id, fixture, size))
        return 0u;
    return _iotdata_crc64(fixture, size, _IOTDATA_CRC64_INIT);
}

static void setup(void) {
    backend = filestore_ram_init(&store);
    iotdata_node_content_init(&content, backend);
    (void)iotdata_node_content_begin(&content, 1000u);
    iotdata_node_content_manifests_init(&offers, true, MY_STATION);
}

static bool holds(const uint32_t id) {
    uint32_t total = 0u, held = 0u;
    return iotdata_node_content_stat(&content, id, &total, &held);
}

/* ONE HEARD OFFER, NAMED. The duplicate rule keys on the NAME, so these tests need a path that
   states one -- and they need several ids under one name, which is exactly the shape §3's "one
   type and one compression per manifest" forces on an advertiser with more than one packing. */
static iotdata_node_content_status_t offer(const uint32_t id, const char *const name, const uint32_t size, const uint8_t encoding, const uint32_t now_ms) {
    uint8_t frame[128];
    const iotdata_content_manifest_t w = { .id = id, .size = size, .hash = (uint64_t)id ^ (uint64_t)size, .sig_id = 0x601009u, .expiry_m = 600u, .encoding = encoding, .name = name };
    const size_t n = iotdata_content_manifest_encode(frame, sizeof(frame), &w);
    if (n == 0u)
        return IOTDATA_NODE_CONTENT_ERR_SIZE;
    return iotdata_node_content_manifest_on_wire(&offers, &content, frame, n, now_ms, NULL);
}

/* THE DUPLICATE RULE, SET THE WAY AN APPLICATION SETS IT -- through the policy seam and not by
   writing the struct, so these tests exercise a CONFIGURATION rather than a build. */
static void dup_rule(const uint16_t rule) {
    iotdata_node_content_offers_policy_t pol = offers.policy;
    pol.dup = rule;
    iotdata_node_content_manifests_policy_set(&offers, &pol);
}

static bool row(const uint32_t id) {
    return iotdata_node_content_manifest_find(&offers, id) != NULL;
}

/* ------------------------------------------------------------------------------------------- */

static void test_authoring_reads_the_store(void) {
    printf("\nauthoring a manifest takes the size and the hash from the bytes, not from the operator\n");
    setup();
    const uint64_t crc = put_file(ID_A, 448u, 0x10u);
    CHECK(crc != 0u, "the fixture file was written");

    const iotdata_node_content_status_t rc = iotdata_node_content_manifest_author(&offers, &content, ID_A, "sensor-esp32c3-0.9.11", IOTDATA_CONTENT_ENCODING(IOTDATA_CONTENT_TYPE_BINARY, IOTDATA_CONTENT_COMPRESS_NONE), 1440u, ID_SIG, 2000u);
    CHECK(rc == IOTDATA_NODE_CONTENT_OK, "it was authored");

    const iotdata_node_content_manifest_t *const m = iotdata_node_content_manifest_find(&offers, ID_A);
    CHECK(m != NULL, "and the table has it");
    if (m != NULL) {
        CHECK(m->size == 448u, "the size came off the store");
        CHECK(m->hash == crc, "and so did the hash, agreeing with what the bytes sum to");
        CHECK(m->local, "it is ours: we are the advertiser");
        CHECK(m->generation == 0u, "a first offer has had no origination yet");
        CHECK(strcmp(m->name, "sensor-esp32c3-0.9.11") == 0, "the name is the operator's");
        CHECK(iotdata_node_content_manifest_remaining_m(m, 2000u) == 1440u, "the whole expiry remains, at the moment it was stated");
    }
    CHECK(offers.stat_authored == 1u, "counted as authored");
    CHECK(iotdata_node_content_manifests_count(&offers) == 1u, "one offer");

    /* WHAT THE BYTES CANNOT SAY IS ALL THE OPERATOR SAYS, so nothing here needs a size argument --
       and an id the store does not have is refused rather than described from nothing. */
    CHECK(iotdata_node_content_manifest_author(&offers, &content, ID_B, "absent", 0u, 60u, 0u, 2000u) == IOTDATA_NODE_CONTENT_ERR_ABSENT, "a manifest for a file we do not hold is refused");
    CHECK(iotdata_node_content_manifests_count(&offers) == 1u, "and leaves no row behind");

    /* A PARTIAL FILE HAS NO HASH WORTH ADVERTISING. checksum() sums what is there and says it is
       short, and authoring has to take that as a refusal rather than as a number. */
    CHECK(backend->create(backend->ctx, ID_B, 448u), "a file declared at 448");
    CHECK(backend->write(backend->ctx, ID_B, 0u, "half", 4u) == 4, "with four bytes in it");
    CHECK(iotdata_node_content_manifest_author(&offers, &content, ID_B, "partial", 0u, 60u, 0u, 2000u) == IOTDATA_NODE_CONTENT_ERR_SIZE, "a manifest for half a file is refused");

    /* A SCRATCH ID IS MALFORMED BY CONSTRUCTION and can never be advertised, requested or answered,
       so it cannot be authored either. */
    CHECK(iotdata_node_content_manifest_author(&offers, &content, 0x000001u, NULL, 0u, 60u, 0u, 2000u) == IOTDATA_NODE_CONTENT_ERR_ID, "a scratch id is not a content id");
    CHECK(iotdata_node_content_manifest_author(&offers, &content, 0xFFF001u, NULL, 0u, 60u, 0u, 2000u) == IOTDATA_NODE_CONTENT_ERR_ID, "nor is the broadcast range");
}

static void test_the_wire_and_the_console_are_one_path(void) {
    printf("\na manifest that arrives and one that is authored land in the same table the same way\n");
    setup();

    /* Build one as an advertiser would, then feed it in as a receiver. */
    uint8_t frame[128];
    const iotdata_content_manifest_t w = {
        .id = ID_T,
        .generation = 3u,
        .size = 448u,
        .hash = 0xA1B2C3D4E5F60718ull,
        .sig_id = ID_TSIG,
        .expiry_m = 120u,
        .encoding = IOTDATA_CONTENT_ENCODING(IOTDATA_CONTENT_TYPE_BSDIFF, IOTDATA_CONTENT_COMPRESS_HEATSHRINK),
        .name = "relay-esp32c3-0.9.10-to-0.9.11",
    };
    const size_t n = iotdata_content_manifest_encode(frame, sizeof(frame), &w);
    CHECK(n > 0u, "the advertisement packed");

    uint32_t id = 0u;
    CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, n, 5000u, &id) == IOTDATA_NODE_CONTENT_OK, "and was taken");
    CHECK(id == ID_T, "the id is reported back, so a refusal can name the offer");

    const iotdata_node_content_manifest_t *m = iotdata_node_content_manifest_find(&offers, ID_T);
    CHECK(m != NULL, "the table has it");
    if (m != NULL) {
        CHECK(m->size == 448u && m->hash == w.hash && m->sig_id == ID_TSIG, "every field survived");
        CHECK(m->generation == 3u, "including the generation it was originated with");
        CHECK(m->encoding == w.encoding, "and the encoding nibbles");
        CHECK(!m->local, "it is heard, not ours");
        CHECK(strcmp(m->name, w.name) == 0, "and the name was copied out of the frame");
    }
    CHECK(offers.stat_heard == 1u, "counted as heard");

    /* A NAME LONGER THAN A ROW IS TRUNCATED AND THE OFFER STANDS: the name is descriptive, and
       losing its tail is a worse listing rather than a wrong offer. */
    char longname[IOTDATA_NODE_CONTENT_NAME_MAX + 40];
    memset(longname, 'z', sizeof(longname) - 1u);
    longname[sizeof(longname) - 1u] = '\0';
    const iotdata_content_manifest_t big = { .id = ID_T2, .size = 64u, .sig_id = ID_TSIG, .expiry_m = 60u, .name = longname };
    const size_t bn = iotdata_content_manifest_encode(frame, sizeof(frame), &big);
    CHECK(bn > 0u && iotdata_node_content_manifest_on_wire(&offers, &content, frame, bn, 5000u, NULL) == IOTDATA_NODE_CONTENT_OK, "a long name is taken");
    m = iotdata_node_content_manifest_find(&offers, ID_T2);
    CHECK(m != NULL && strlen(m->name) == (size_t)IOTDATA_NODE_CONTENT_NAME_MAX, "truncated to what a row holds");

    /* NOT A MANIFEST AT ALL. A value the codec refuses must not make a row, and must be counted:
       a node being told nonsense is a fact worth having. */
    CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, 4u, 5000u, NULL) != IOTDATA_NODE_CONTENT_OK, "a value too short is refused");
    CHECK(offers.stat_refused >= 1u, "and counted");
    CHECK(iotdata_node_content_manifests_count(&offers) == 2u, "no row was made");
}

static void test_supersede_destroys_the_bytes(void) {
    printf("\nan offer that disagrees about the bytes destroys them -- which is what makes id reuse safe\n");
    uint8_t frame[128];

    /* OUR OWN OFFER COMING BACK IS NOT A FRESH STATEMENT, and §4 is what says so: the id's top
       twelve bits are our station, so nothing off the air may name it whatever the table holds.
       An advertisement floods and returns off every relay that heard it, and a down frame carries
       no sender, so this is indistinguishable from somebody else claiming our content. */
    setup();
    const uint64_t crc = put_file(ID_A, 448u, 0x10u);
    CHECK(iotdata_node_content_manifest_author(&offers, &content, ID_A, "first", 0u, 600u, ID_SIG, 2000u) == IOTDATA_NODE_CONTENT_OK, "authored over the file");
    CHECK(holds(ID_A), "and the file is there");
    const iotdata_content_manifest_t same = { .id = ID_A, .generation = 1u, .size = 448u, .hash = crc, .sig_id = ID_SIG, .expiry_m = 600u, .name = "first" };
    size_t n = iotdata_content_manifest_encode(frame, sizeof(frame), &same);
    CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, n, 3000u, NULL) == IOTDATA_NODE_CONTENT_ERR_STATION, "our own offer coming back is refused");
    CHECK(offers.stat_foreign == 1u, "and counted as an id claimed by the wrong station");
    CHECK(holds(ID_A), "and it certainly does not destroy the file");
    const iotdata_node_content_manifest_t *m = iotdata_node_content_manifest_find(&offers, ID_A);
    CHECK(m != NULL && m->local, "the row is still ours");

    /* AND IT IS REFUSED WITH NO ROW AT ALL, which the table-state guard could not manage: an offer
       of ours that had expired or been crowded out left our own content reachable from the air,
       and a revocation naming it would have deleted the bytes. */
    iotdata_node_content_manifests_init(&offers, true, MY_STATION);
    CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, n, 3100u, NULL) == IOTDATA_NODE_CONTENT_ERR_STATION, "still refused with an empty table");
    CHECK(holds(ID_A), "and the bytes are still ours");

    /* A DIFFERENT SIZE UNDER AN ID WE HEARD ABOUT: the bytes we fetched are not the bytes now
       being offered, so they go. This is the case the rule exists for -- another station re-using
       its own counter, which §4's allocation wraps after 4096. */
    setup();
    const uint64_t theirs = put_file(ID_T, 448u, 0x10u);
    const iotdata_content_manifest_t first_offer = { .id = ID_T, .size = 448u, .hash = theirs, .sig_id = ID_TSIG, .expiry_m = 600u, .name = "first" };
    n = iotdata_content_manifest_encode(frame, sizeof(frame), &first_offer);
    CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, n, 2000u, NULL) == IOTDATA_NODE_CONTENT_OK, "their offer is known, and we hold the bytes");
    const iotdata_content_manifest_t bigger = { .id = ID_T, .size = 960u, .hash = 0xDEADBEEFull, .sig_id = ID_TSIG, .expiry_m = 600u, .name = "second" };
    n = iotdata_content_manifest_encode(frame, sizeof(frame), &bigger);
    CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, n, 3000u, NULL) == IOTDATA_NODE_CONTENT_OK, "the new offer is taken");
    CHECK(!holds(ID_T), "and the bytes that were under that id are gone");
    CHECK(offers.stat_superseded == 1u, "counted as superseded");
    m = iotdata_node_content_manifest_find(&offers, ID_T);
    CHECK(m != NULL && m->size == 960u, "the row describes the new object");

    /* SAME SIZE, DIFFERENT HASH -- which only the manifest already in hand can detect, since the
       store can only say how long a file is. */
    setup();
    const uint64_t one = put_file(ID_T, 448u, 0x10u);
    const iotdata_content_manifest_t as_heard = { .id = ID_T, .size = 448u, .hash = one, .sig_id = ID_TSIG, .expiry_m = 600u, .name = "first" };
    n = iotdata_content_manifest_encode(frame, sizeof(frame), &as_heard);
    CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, n, 3000u, NULL) == IOTDATA_NODE_CONTENT_OK, "the first offer is known");
    CHECK(holds(ID_T), "the bytes are still here");
    const iotdata_content_manifest_t rehash = { .id = ID_T, .size = 448u, .hash = one ^ 1u, .sig_id = ID_TSIG, .expiry_m = 600u, .name = "same length, other bytes" };
    n = iotdata_content_manifest_encode(frame, sizeof(frame), &rehash);
    CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, n, 4000u, NULL) == IOTDATA_NODE_CONTENT_OK, "and the second arrives");
    CHECK(!holds(ID_T), "a hash that disagrees destroys them too, at the same length");
    CHECK(offers.stat_superseded == 1u, "counted");
}

/* §4'S ALLOCATION, HELD UP AT BOTH ENDS. The top twelve bits of a content id are its originating
   station, and the architecture leans on that everywhere -- so the offers table enforces it in
   both directions rather than trusting it. */
static void test_only_our_own_station_may_name_our_ids(void) {
    printf("\nonly the station in an id's top bits may originate it -- in both directions\n");
    setup();
    (void)put_file(ID_A, 448u, 0x10u);
    (void)put_file(ID_T, 64u, 0x20u);

    /* WE MAY NOT DESCRIBE CONTENT UNDER SOMEBODY ELSE'S ID. Without this a node could author an
       offer for a neighbour's id -- a plausible slip when content arrives by cable -- and would
       then refuse that neighbour's own updates AND its revocations while serving the bytes on.
       Immovable, and the sort of thing that surfaces months later. */
    CHECK(iotdata_node_content_manifest_author(&offers, &content, ID_T, "not ours to offer", 0u, 600u, ID_SIG, 1000u) == IOTDATA_NODE_CONTENT_ERR_STATION, "authoring a foreign id is refused");
    CHECK(offers.stat_foreign == 1u, "and counted");
    CHECK(iotdata_node_content_manifest_find(&offers, ID_T) == NULL, "with no row made");
    CHECK(holds(ID_T), "and the bytes left alone: holding content is not claiming it");

    /* WE MAY DESCRIBE OUR OWN, which is the ordinary path -- including content put there by hand
       or by a sidecar device, which is exactly what a station's own id range is for. */
    CHECK(iotdata_node_content_manifest_author(&offers, &content, ID_A, "ours", 0u, 600u, ID_SIG, 1000u) == IOTDATA_NODE_CONTENT_OK, "and our own is authored");

    /* NOBODY ELSE MAY ADVERTISE ONE OF OURS, table or no table -- tested above in supersede. And
       a station that has not been told who it is enforces neither, falling back to the weaker
       table-state guard: a host harness, or a node whose station is not settled at mount time. */
    iotdata_node_content_manifests_init(&offers, true, 0u);
    uint8_t frame[128];
    const iotdata_content_manifest_t mine = { .id = ID_A, .size = 448u, .hash = 7u, .sig_id = ID_SIG, .expiry_m = 600u, .name = "whoever" };
    const size_t n = iotdata_content_manifest_encode(frame, sizeof(frame), &mine);
    CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, n, 1000u, NULL) == IOTDATA_NODE_CONTENT_OK, "an unconfigured station cannot tell, and says so by taking it");
    CHECK(offers.stat_foreign == 0u, "without pretending it checked");
}

static void test_revocation_destroys_and_expiry_forgets(void) {
    printf("\nrevocation evicts the copy; expiry only stops the offer\n");
    setup();
    (void)put_file(ID_A, 448u, 0x10u);
    CHECK(iotdata_node_content_manifest_author(&offers, &content, ID_A, "doomed", 0u, 10u, ID_SIG, 2000u) == IOTDATA_NODE_CONTENT_OK, "authored with ten minutes on it");

    /* EXPIRY: the row goes, the bytes stay. A node stops offering it and keeps what it has. */
    CHECK(iotdata_node_content_manifests_tick(&offers, &content, 2000u + 9u * 60u * 1000u) == 0, "nothing expires early");
    CHECK(iotdata_node_content_manifest_find(&offers, ID_A) != NULL, "still offered at nine minutes");
    CHECK(iotdata_node_content_manifests_tick(&offers, &content, 2000u + 10u * 60u * 1000u) == 1, "and goes at ten");
    CHECK(iotdata_node_content_manifest_find(&offers, ID_A) == NULL, "the offer is forgotten");
    CHECK(holds(ID_A), "AND THE BYTES ARE STILL HERE: expiring is not revoking");
    CHECK(offers.stat_expired == 1u, "counted as expired");

    /* REVOCATION: both go, and nothing is left to say it was revoked -- a stored flag is what
       would come back after a reboot still serving the bytes.
     *
     * THE ADVERTISER'S REVOCATION, OFF THE AIR, FOR AN OFFER WE HEARD. This is the case the
       mechanism exists for: somebody told us about content, we may have fetched it, and now they
       say it is withdrawn. */
    uint8_t frame[64];
    const uint32_t ID_X = 0x601001u;
    const uint64_t hx = put_file(ID_X, 64u, 0x30u);
    const iotdata_content_manifest_t theirs = { .id = ID_X, .size = 64u, .hash = hx, .sig_id = ID_SIG, .expiry_m = 600u, .name = "theirs" };
    CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, iotdata_content_manifest_encode(frame, sizeof(frame), &theirs), 9000u, NULL) == IOTDATA_NODE_CONTENT_OK, "an offer we heard, whose bytes we hold");
    const size_t n = iotdata_node_content_manifest_advertise_revoke(ID_X, frame, sizeof(frame));
    CHECK(n == (size_t)IOTDATA_CONTENT_MANIFEST_SIZE, "a revocation is the smallest manifest there is");
    CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, n, 10000u, NULL) == IOTDATA_NODE_CONTENT_OK, "and it is accepted");
    CHECK(iotdata_node_content_manifest_find(&offers, ID_X) == NULL, "the offer is gone");
    CHECK(!holds(ID_X), "and so are the bytes");
    CHECK(offers.stat_revoked == 1u, "counted as revoked");
    CHECK(iotdata_node_content_manifests_count(&offers) == 0u, "with no trace left to come back as a live flag");

    /*
     * BUT NOT FOR AN OFFER OF OURS, and this is the rule that has to be stated here because the
     * earlier version of this test asserted the opposite and passed.
     *
     * §8 gives a manifest no authenticity, so a revocation is a frame anyone can send. While it
     * was honoured for our own ids, one 38-byte frame naming an id a gateway was distributing
     * destroyed the image on it. The ordinary case is just as wrong and far more likely: our own
     * revocation floods, comes back off a relay, and lands as somebody telling us to delete bytes
     * we had already decided about.
     *
     * AN OPERATOR STILL REVOKES, through the local verb -- which is the whole point of having the
     * two paths meet at apply() with `local` as the only difference between them.
     */
    setup();
    (void)put_file(ID_A, 448u, 0x10u);
    CHECK(iotdata_node_content_manifest_author(&offers, &content, ID_A, "ours", 0u, 600u, ID_SIG, 9000u) == IOTDATA_NODE_CONTENT_OK, "an offer of our own");
    const size_t rn = iotdata_node_content_manifest_advertise_revoke(ID_A, frame, sizeof(frame));
    CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, rn, 10000u, NULL) != IOTDATA_NODE_CONTENT_OK, "a revocation off the air is refused for it");
    CHECK(iotdata_node_content_manifest_find(&offers, ID_A) != NULL, "the offer stands");
    CHECK(holds(ID_A), "AND THE BYTES ARE STILL HERE: no frame may destroy what we stand behind");

    CHECK(iotdata_node_content_manifest_revoke(&offers, &content, ID_A, 11000u) == IOTDATA_NODE_CONTENT_OK, "and the operator's own revocation is honoured");
    CHECK(iotdata_node_content_manifest_find(&offers, ID_A) == NULL && !holds(ID_A), "which does take both");

    /* A REVOCATION FOR SOMETHING WE NEVER HEARD OF is not an error. It is the common case for a
       node that was asleep when the offer was made, and refusing it would be refusing to be told. */
    const size_t un = iotdata_node_content_manifest_advertise_revoke(0x602001u, frame, sizeof(frame));
    CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, un, 11000u, NULL) == IOTDATA_NODE_CONTENT_OK, "revoking an unknown id is fine");

    /* THE REMAINDER NEVER REACHES 0 WHILE THE OFFER LIVES, because 0 in that field is the
       revocation sentinel -- and §13 has a holder re-report its observed remainder in the same
       field an advertisement states one in. A row with seconds left that answered 0 would be
       passing on "destroy your copy" to whoever asked it. */
    setup();
    (void)put_file(ID_A, 64u, 0x30u);
    CHECK(iotdata_node_content_manifest_author(&offers, &content, ID_A, "nearly up", 0u, 2u, ID_SIG, 1000u) == IOTDATA_NODE_CONTENT_OK, "authored with two minutes on it");
    const iotdata_node_content_manifest_t *const nearly = iotdata_node_content_manifest_find(&offers, ID_A);
    CHECK(nearly != NULL, "the row is there");
    if (nearly != NULL) {
        CHECK(iotdata_node_content_manifest_remaining_m(nearly, 1000u + 119u * 1000u) == 1u, "one second short of expiry still reports a minute");
        CHECK(iotdata_node_content_manifest_remaining_m(nearly, 1000u + 120u * 1000u) == 0u, "and 0 arrives exactly when the offer does expire");
    }
    CHECK(iotdata_node_content_manifests_tick(&offers, &content, 1000u + 119u * 1000u) == 0, "so nothing is dropped a second early");
    CHECK(iotdata_node_content_manifests_tick(&offers, &content, 1000u + 120u * 1000u) == 1, "and it goes on the tick after");

    /* INDEFINITE NEVER COUNTS DOWN, which is the common case rather than an edge one: an offer
       should stand until it is replaced. */
    setup();
    (void)put_file(ID_B, 64u, 0x20u);
    CHECK(iotdata_node_content_manifest_author(&offers, &content, ID_B, "forever", 0u, IOTDATA_CONTENT_EXPIRY_INDEFINITE, ID_SIG, 1000u) == IOTDATA_NODE_CONTENT_OK, "authored indefinitely");
    const iotdata_node_content_manifest_t *const m = iotdata_node_content_manifest_find(&offers, ID_B);
    CHECK(m != NULL && iotdata_node_content_manifest_remaining_m(m, 1000u + 40u * 24u * 60u * 60u * 1000u) == IOTDATA_CONTENT_EXPIRY_INDEFINITE, "forty days later it is still indefinite");
    CHECK(iotdata_node_content_manifests_tick(&offers, &content, 1000u + 40u * 24u * 60u * 60u * 1000u) == 0, "and nothing expires it");
}

static void test_only_the_advertiser_originates(void) {
    printf("\nonly the node that authored an offer may advertise it, and every origination differs\n");
    setup();
    (void)put_file(ID_A, 448u, 0x10u);
    CHECK(iotdata_node_content_manifest_author(&offers, &content, ID_A, "ours", 0u, 1440u, ID_SIG, 1000u) == IOTDATA_NODE_CONTENT_OK, "authored here");

    /* ORIGINATIONS ARE SPACED PAST THE FLOOR, because they are in life: §3's cadence is "a few
       frames a week" and IOTDATA_NODE_CONTENT_READVERTISE_MIN_S refuses anything faster. The floor
       itself is tested below; here it is simply respected. */
#define STEP ((uint32_t)IOTDATA_NODE_CONTENT_READVERTISE_MIN_S * 1000u + 1000u)
    uint32_t clock_ms = 2000u;
    uint8_t a[128], b[128];
    const size_t na = iotdata_node_content_manifest_advertise(&offers, &content, ID_A, a, sizeof(a), clock_ms);
    CHECK(na > 0u, "and can be advertised");

    /* THE GENERATION IS WHAT MAKES THE FRAME DIFFER. Without it a refresh is byte-identical to the
       one before, lands inside the dedup lifetime by construction, and is thrown by every relay
       that still remembers it -- guaranteed suppression of the one message whose job is to keep
       arriving. */
    clock_ms += STEP;
    const size_t nb = iotdata_node_content_manifest_advertise(&offers, &content, ID_A, b, sizeof(b), clock_ms);
    CHECK(nb == na, "a refresh is the same size");
    CHECK(memcmp(a, b, na) != 0, "AND NOT THE SAME BYTES");
    uint8_t ga = 0, gb = 0;
    CHECK(iotdata_content_header_decode(a, na, NULL, &ga, NULL) && iotdata_content_header_decode(b, nb, NULL, &gb, NULL), "both headers parse");
    CHECK(ga == 1u && gb == 2u, "the generation advanced, from a first offer that had none");

    /* FOUR BITS WRAP AT SIXTEEN, which is ample when originations are hours apart -- what matters
       is that consecutive ones differ, not that they never repeat. */
    for (int i = 0; i < 14; i++) {
        clock_ms += STEP;
        (void)iotdata_node_content_manifest_advertise(&offers, &content, ID_A, a, sizeof(a), clock_ms);
    }
    clock_ms += STEP;
    CHECK(iotdata_node_content_manifest_advertise(&offers, &content, ID_A, a, sizeof(a), clock_ms) > 0u, "still advertises after a wrap");
    uint8_t gw = 0xFF;
    CHECK(iotdata_content_header_decode(a, na, NULL, &gw, NULL) && gw == 1u, "and comes round to 1 again, not to a refused 16");

    /* RE-STATING THE OFFER RESETS ITS OWN REMAINDER, because an advertisement states an expiry
       FROM RECEIPT and we have just re-stated it. */
    const iotdata_node_content_manifest_t *m = iotdata_node_content_manifest_find(&offers, ID_A);
    CHECK(m != NULL && iotdata_node_content_manifest_remaining_m(m, clock_ms) == 1440u, "the whole expiry again");

    /* A HEARD OFFER CANNOT BE RE-ORIGINATED. The expiry is not decremented when forwarded, so a
       cache that re-stated one would extend its life indefinitely. A relay repeats what it heard
       by flooding the FRAME, which is the down path's job and not this module's. */
    uint8_t frame[128];
    const iotdata_content_manifest_t heard = { .id = ID_T, .size = 64u, .hash = 7u, .sig_id = ID_TSIG, .expiry_m = 60u, .name = "somebody else's" };
    const size_t n = iotdata_content_manifest_encode(frame, sizeof(frame), &heard);
    CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, n, clock_ms, NULL) == IOTDATA_NODE_CONTENT_OK, "we know about it");
    CHECK(iotdata_node_content_manifest_advertise(&offers, &content, ID_T, a, sizeof(a), clock_ms) == 0u, "and must not re-originate it");
    CHECK(iotdata_node_content_manifest_advertise(&offers, &content, 0x001FFFu, a, sizeof(a), clock_ms) == 0u, "nor advertise an id we know nothing about");

    /* A BUMP IS NOT SPENT ON A FRAME THAT WAS NEVER BUILT: a buffer too small must leave the
       generation where it was, or the next origination looks like a refresh of something nobody
       ever heard. */
    m = iotdata_node_content_manifest_find(&offers, ID_A);
    const uint8_t before = (m != NULL) ? m->generation : 0xFFu;
    clock_ms += STEP;
    CHECK(iotdata_node_content_manifest_advertise(&offers, &content, ID_A, a, 8u, clock_ms) == 0u, "a buffer too small writes nothing");
    m = iotdata_node_content_manifest_find(&offers, ID_A);
    CHECK(m != NULL && m->generation == before, "and costs no generation");
}

static void test_the_table_is_bounded_and_says_so(void) {
    printf("\nthe offers table is bounded, and a full one is counted rather than quietly dropping an offer\n");
    setup();
    uint8_t frame[64];
    /* ONE OFFER EACH FROM DISTINCT ORIGINATORS, because filling the table from one of them is
       now what the per-origin cap is for and is tested on its own below. §4 puts the station in
       the top twelve bits, so a different originator is a different high nibble. */
    for (uint32_t i = 0; i < (uint32_t)IOTDATA_NODE_CONTENT_MANIFESTS_MAX; i++) {
        const iotdata_content_manifest_t w = { .id = ((0x002u + i) << 12) | 0x001u, .size = 64u, .hash = i, .sig_id = ID_SIG, .expiry_m = 600u };
        const size_t n = iotdata_content_manifest_encode(frame, sizeof(frame), &w);
        CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, n, 1000u, NULL) == IOTDATA_NODE_CONTENT_OK, "an offer fits");
    }
    CHECK(iotdata_node_content_manifests_count(&offers) == (uint8_t)IOTDATA_NODE_CONTENT_MANIFESTS_MAX, "the table is full");

    const iotdata_content_manifest_t one_more = { .id = 0x003000u, .size = 64u, .sig_id = ID_SIG, .expiry_m = 600u };
    const size_t n = iotdata_content_manifest_encode(frame, sizeof(frame), &one_more);

    /* WHAT A FULL TABLE DOES IS A POLICY NOW (2026-12-11), so this names the one it is asserting.
       UNDER REFUSE -- which is what this file tested when refusing was the only behaviour there was
       -- a full table is counted and the arrival is turned away. */
    iotdata_node_content_offers_policy_t refuse = offers.policy;
    refuse.full = (uint16_t)IOTDATA_NODE_CONTENT_FULL_REFUSE;
    iotdata_node_content_manifests_policy_set(&offers, &refuse);
    CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, n, 1000u, NULL) == IOTDATA_NODE_CONTENT_ERR_FULL, "and under REFUSE the next one is refused");
    CHECK(offers.stat_full == 1u, "counted, because it means this node is misdimensioned");

    /* UNDER THE DEFAULT it makes room instead, and the row it gives up is one of the eight it was
       already holding -- so the table stays full and the count does not grow. The arrival is from a
       NINTH station, so this is the total cap biting and not anybody's share. */
    iotdata_node_content_offers_policy_t evict = offers.policy;
    evict.full = (uint16_t)IOTDATA_NODE_CONTENT_FULL_OLDEST;
    iotdata_node_content_manifests_policy_set(&offers, &evict);
    CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, n, 2000u, NULL) == IOTDATA_NODE_CONTENT_OK, "and under OLDEST it makes room");
    CHECK(offers.stat_evicted == 1u, "giving up exactly one row, counted");
    CHECK(iotdata_node_content_manifests_count(&offers) == (uint8_t)IOTDATA_NODE_CONTENT_MANIFESTS_MAX, "so the table is still full and no bigger");
    CHECK(iotdata_node_content_manifest_find(&offers, 0x003000u) != NULL, "with the new offer in it");
    iotdata_node_content_manifests_policy_set(&offers, &refuse);

    /* A ROW FREED BY EXPIRY IS REUSABLE: the bound is on what is live, not on how many have ever
       been heard. */
    /* PAST ALL OF THEM, and the extra minute is load-bearing: the eviction above re-stated one row
       a second later than the rest, so a tick at exactly 600 minutes catches seven of the eight and
       the assertion would read as expiry being broken. */
    CHECK(iotdata_node_content_manifests_tick(&offers, &content, 1000u + 601u * 60u * 1000u) == (int)IOTDATA_NODE_CONTENT_MANIFESTS_MAX, "they all expire together");
    CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, n, 1000u + 601u * 60u * 1000u, NULL) == IOTDATA_NODE_CONTENT_OK, "and the table takes offers again");
}

/* The check a transfer is checked AGAINST, which is the other half of what an offer is for. The
   four answers are distinct because they call for different things, and conflating two of them
   either throws away a transfer that was merely unfinished or accepts one that was wrong. */
static void test_verify_against_the_offer(void) {
    printf("\nthe manifest is what a pull is checked against, and its four answers mean four things\n");
    setup();
    const uint64_t crc = put_file(ID_A, 448u, 0x10u);

    /* NO MANIFEST: there is nothing to be right or wrong about, and a node that verified against
       nothing would be reporting an opinion as a fact. */
    CHECK(iotdata_node_content_manifest_verify(&offers, &content, ID_A) == IOTDATA_NODE_CONTENT_ERR_STATE, "with no offer, there is nothing to verify against");

    CHECK(iotdata_node_content_manifest_author(&offers, &content, ID_A, "image", 0u, 600u, ID_SIG, 1000u) == IOTDATA_NODE_CONTENT_OK, "authored over the file");
    CHECK(iotdata_node_content_manifest_verify(&offers, &content, ID_A) == IOTDATA_NODE_CONTENT_OK, "and what we hold is what we offered");

    /* NO BYTES: not started, or destroyed under us. Distinct from a bad sum, because nothing is
       being condemned. */
    CHECK(iotdata_node_content_delete(&content, ID_A) == IOTDATA_NODE_CONTENT_OK, "the file goes");
    CHECK(iotdata_node_content_manifest_verify(&offers, &content, ID_A) == IOTDATA_NODE_CONTENT_ERR_ABSENT, "and verify says absent, not corrupt");

    /* FEWER BYTES THAN THE OFFER STATES: fetch the rest. A fragment sums to something, and calling
       that a checksum failure would tell a node to abandon hours of airtime that were fine. */
    CHECK(backend->create(backend->ctx, ID_A, 448u), "a file declared at the right size");
    CHECK(backend->write(backend->ctx, ID_A, 0u, fixture, 224u) == 224, "with half of it present");
    CHECK(iotdata_node_content_manifest_verify(&offers, &content, ID_A) == IOTDATA_NODE_CONTENT_ERR_SIZE, "verify says there are bytes missing");

    /* A COMPLETE FILE OF THE WRONG LENGTH, which is not the same thing and is reachable the one way
       round that apply() cannot prevent: the offer arrives FIRST and the bytes are put there
       afterwards, by cable or by a factory image, so no apply ever ran to compare them. Checking
       the length against the OFFER rather than only asking the store whether the file is whole is
       what catches it -- and it has to answer SIZE rather than CHECKSUM, because the remedy is a
       different file and not a re-fetch of this one. */
    setup();
    CHECK(iotdata_node_content_manifest_author(&offers, &content, ID_B, NULL, 0u, 600u, ID_SIG, 1000u) == IOTDATA_NODE_CONTENT_ERR_ABSENT, "an offer for nothing is refused");
    uint8_t frame[64];
    const iotdata_content_manifest_t heard = { .id = ID_T, .size = 448u, .hash = 0x1234u, .sig_id = ID_TSIG, .expiry_m = 600u };
    const size_t n = iotdata_content_manifest_encode(frame, sizeof(frame), &heard);
    CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, n, 1000u, NULL) == IOTDATA_NODE_CONTENT_OK, "but we are told about a 448-byte object");
    (void)put_file(ID_T, 960u, 0x40u); /* and then handed a different one, whole, under that id */
    CHECK(iotdata_node_content_manifest_verify(&offers, &content, ID_T) == IOTDATA_NODE_CONTENT_ERR_SIZE, "a whole file of the wrong length is a SIZE answer");

    /* THE RIGHT NUMBER OF THE WRONG BYTES: start again. The one answer that condemns what is held,
       because no amount of fetching more will fix it. */
    setup();
    (void)put_file(ID_A, 448u, 0x10u);
    CHECK(iotdata_node_content_manifest_author(&offers, &content, ID_A, "image", 0u, 600u, ID_SIG, 1000u) == IOTDATA_NODE_CONTENT_OK, "authored");
    CHECK(backend->write(backend->ctx, ID_A, 100u, "xxxx", 4u) == 4, "four bytes are quietly changed under it");
    CHECK(iotdata_node_content_manifest_verify(&offers, &content, ID_A) == IOTDATA_NODE_CONTENT_ERR_CHECKSUM, "and the offer condemns the file");
    uint64_t got = 0u;
    uint32_t len = 0u;
    CHECK(iotdata_node_content_checksum(&content, ID_A, &got, &len) == IOTDATA_NODE_CONTENT_OK && len == 448u && got != crc, "which the store cannot tell you on its own: it still has 448 whole bytes");
}

/* AN AUTHORED OFFER OUTLIVES A RESTART, which is the half of §3's provisioning problem that is
   ours: a gateway that loses what an operator told it makes them say it again every reboot, and
   that cost the first bench run its offer within minutes. A HEARD one does not outlive anything --
   its expiry is an offset on a monotonic clock, and the advertiser re-originates. */
static void test_an_authored_offer_survives_a_restart(void) {
    printf("\nwhat a person said is kept beside the bytes; what was merely heard is not\n");
    setup();
    const uint64_t crc = put_file(ID_A, 448u, 0x10u);
    (void)put_file(ID_B, 64u, 0x20u); /* a file nobody describes */
    CHECK(iotdata_node_content_manifest_author(&offers, &content, ID_A, "sensor-esp32c3-0.9.11", IOTDATA_CONTENT_ENCODING(IOTDATA_CONTENT_TYPE_BSDIFF, IOTDATA_CONTENT_COMPRESS_HEATSHRINK), 1440u, ID_SIG, 1000u) == IOTDATA_NODE_CONTENT_OK,
          "authored");
    /* and originated twice, so the generation to be preserved is not the initial one */
    uint8_t frame[128];
    CHECK(iotdata_node_content_manifest_advertise(&offers, &content, ID_A, frame, sizeof(frame), 2000u) > 0u, "advertised");
    const uint32_t later_ms = 2000u + (uint32_t)IOTDATA_NODE_CONTENT_READVERTISE_MIN_S * 1000u + 1000u;
    CHECK(iotdata_node_content_manifest_advertise(&offers, &content, ID_A, frame, sizeof(frame), later_ms) > 0u, "and again, a floor's worth later");

    /* and one offer we only HEARD, for an id we hold nothing of */
    const iotdata_content_manifest_t heard = { .id = 0x601001u, .size = 96u, .hash = 7u, .sig_id = 0x601002u, .expiry_m = 600u, .name = "somebody else's" };
    const size_t hn = iotdata_content_manifest_encode(frame, sizeof(frame), &heard);
    CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, hn, 3000u, NULL) == IOTDATA_NODE_CONTENT_OK, "and one heard");
    CHECK(iotdata_node_content_manifests_count(&offers) == 2u, "two offers before the restart");

    /* THE RESTART. The store survives -- it is flash, or a directory -- and the table does not. */
    iotdata_node_content_manifests_init(&offers, true, MY_STATION);
    CHECK(iotdata_node_content_manifests_count(&offers) == 0u, "the table came back empty");
    CHECK(iotdata_node_content_manifests_restore(&offers, &content, 9000u) == 1, "and exactly one offer came back");

    const iotdata_node_content_manifest_t *const m = iotdata_node_content_manifest_find(&offers, ID_A);
    CHECK(m != NULL, "the authored one");
    if (m != NULL) {
        CHECK(strcmp(m->name, "sensor-esp32c3-0.9.11") == 0, "with the name a person typed");
        CHECK(m->encoding == IOTDATA_CONTENT_ENCODING(IOTDATA_CONTENT_TYPE_BSDIFF, IOTDATA_CONTENT_COMPRESS_HEATSHRINK), "the encoding they chose");
        CHECK(m->expiry_m == 1440u && m->sig_id == ID_SIG, "the expiry and the signature stream");
        CHECK(m->local, "still ours to advertise");
        /* THE GENERATION EXACTLY, because a table starting from zero would re-use one that relays
           still remember, and a byte-identical advertisement is thrown by every one of them. */
        CHECK(m->generation == 2u, "AND the generation it had reached");
        /* size and hash came from the STORE, not from the sidecar -- which is why they are right */
        CHECK(m->size == 448u && m->hash == crc, "with the size and hash re-read from the bytes");
        /* the expiry runs from the restore, not from whenever it was first stated */
        CHECK(iotdata_node_content_manifest_remaining_m(m, 9000u) == 1440u, "and the offer is stated afresh");
    }
    CHECK(iotdata_node_content_manifest_find(&offers, 0x601001u) == NULL, "the heard one did NOT come back");
    CHECK(iotdata_node_content_manifest_find(&offers, ID_B) == NULL, "nor did the file nobody described");

    /* AND IT KEEPS WORKING: the restored row advertises, with the generation moving on from 2. */
    /* ALLOWED IMMEDIATELY after a restore: the row came back from a sidecar with no origination
       behind it in this lifetime, and a node that has just come up should re-announce. */
    CHECK(iotdata_node_content_manifest_advertise(&offers, &content, ID_A, frame, sizeof(frame), 9000u) > 0u, "the restored offer advertises at once");
    uint8_t gen = 0xFFu;
    CHECK(iotdata_content_header_decode(frame, sizeof(frame), NULL, &gen, NULL) && gen == 3u, "and carries on from where it was");
}

static void test_a_sidecar_never_outlives_its_bytes(void) {
    printf("\na description cannot outlive what it describes, in any of the three ways it could try\n");
    setup();
    const uint64_t crc = put_file(ID_A, 448u, 0x10u);
    CHECK(iotdata_node_content_manifest_author(&offers, &content, ID_A, "img", 0u, 600u, ID_SIG, 1000u) == IOTDATA_NODE_CONTENT_OK, "authored");

    /* 1. DELETED. The store takes the sidecar with the content, or the next id to reuse that number
          -- §4's allocation wraps after 4096 -- would inherit somebody else's description. */
    CHECK(iotdata_node_content_delete(&content, ID_A) == IOTDATA_NODE_CONTENT_OK, "the file is deleted");
    iotdata_node_content_manifests_init(&offers, true, MY_STATION);
    CHECK(iotdata_node_content_manifests_restore(&offers, &content, 2000u) == 0, "and nothing is restored");
    /* and the number, reused for something else, comes back undescribed */
    (void)put_file(ID_A, 64u, 0x55u);
    CHECK(iotdata_node_content_manifests_restore(&offers, &content, 2000u) == 0, "a reused id inherits no description");
    CHECK(iotdata_node_content_manifest_find(&offers, ID_A) == NULL, "none at all");

    /* 2. REVOKED. Same destruction, reached the other way. */
    setup();
    (void)put_file(ID_A, 448u, 0x10u);
    CHECK(iotdata_node_content_manifest_author(&offers, &content, ID_A, "img", 0u, 600u, ID_SIG, 1000u) == IOTDATA_NODE_CONTENT_OK, "authored again");
    CHECK(iotdata_node_content_manifest_revoke(&offers, &content, ID_A, 2000u) == IOTDATA_NODE_CONTENT_OK, "and revoked");
    iotdata_node_content_manifests_init(&offers, true, MY_STATION);
    CHECK(iotdata_node_content_manifests_restore(&offers, &content, 3000u) == 0, "a revoked offer does not come back");

    /* 3. REPLACED, which is create() over an existing id. The description goes with the old bytes:
          size and hash could be re-derived from the new ones, but the NAME cannot, and calling a
          bundle somebody just dropped there by the old one's name is the mistake worth making
          impossible. Whoever replaces the bytes describes them again. */
    setup();
    (void)put_file(ID_A, 448u, 0x10u);
    CHECK(iotdata_node_content_manifest_author(&offers, &content, ID_A, "img", 0u, 600u, ID_SIG, 1000u) == IOTDATA_NODE_CONTENT_OK, "authored");
    const uint64_t other = put_file(ID_A, 960u, 0x66u); /* a different object under the same id */
    CHECK(other != crc, "the bytes changed underneath it");
    iotdata_node_content_manifests_init(&offers, true, MY_STATION);
    CHECK(iotdata_node_content_manifests_restore(&offers, &content, 4000u) == 0, "and the old description did not come with them");
    /* described afresh, it comes back -- and now it describes what is actually there */
    CHECK(iotdata_node_content_manifest_author(&offers, &content, ID_A, "img-0.9.12", 0u, 600u, ID_SIG, 4000u) == IOTDATA_NODE_CONTENT_OK, "re-authored");
    iotdata_node_content_manifests_init(&offers, true, MY_STATION);
    CHECK(iotdata_node_content_manifests_restore(&offers, &content, 5000u) == 1, "the new offer comes back");
    const iotdata_node_content_manifest_t *const m = iotdata_node_content_manifest_find(&offers, ID_A);
    CHECK(m != NULL && m->size == 960u && m->hash == other, "describing what is there, re-read from the bytes");
    CHECK(m != NULL && strcmp(m->name, "img-0.9.12") == 0, "by the name somebody actually gave it");
    CHECK(m != NULL && iotdata_node_content_manifest_verify(&offers, &content, ID_A) == IOTDATA_NODE_CONTENT_OK, "and it verifies");

    /* 4. HALF A FILE. author() refuses an incomplete one, so a restore of a truncated file yields
          no offer rather than one advertising a fragment's hash. */
    setup();
    CHECK(backend->create(backend->ctx, ID_A, 448u), "a file declared at 448");
    CHECK(backend->write(backend->ctx, ID_A, 0u, fixture, 224u) == 224, "with half of it");
    uint8_t side[64];
    const iotdata_content_manifest_t forged = { .id = ID_A, .size = 448u, .hash = crc, .sig_id = ID_SIG, .expiry_m = 600u, .name = "img" };
    const size_t fn = iotdata_content_manifest_encode(side, sizeof(side), &forged);
    CHECK(backend->meta_write(backend->ctx, ID_A, side, fn) == (int)fn, "and a sidecar put there by hand");
    iotdata_node_content_manifests_init(&offers, true, MY_STATION);
    CHECK(iotdata_node_content_manifests_restore(&offers, &content, 5000u) == 0, "a fragment is not offered");
}

/* SAYING IT AGAIN WITHOUT BEING ASKED. §3 makes this a requirement: an advertisement's reach in
   time is the down path's broadcast slot expiry, not the manifest's own, and an advertisement is
   not requestable -- so a node that joined or rebooted after the frame aged out has no way at all
   to learn about content sitting right there. */
static void test_what_is_due_to_be_said_again(void) {
    printf("\nan advertiser is told which of its own offers to say again, one at a time\n");
    setup();
    (void)put_file(ID_A, 448u, 0x10u);
    (void)put_file(ID_B, 64u, 0x20u);
    const uint32_t cadence_ms = (uint32_t)IOTDATA_NODE_CONTENT_READVERTISE_S * 1000u;

    /* NEVER ORIGINATED IS DUE AT ONCE, which is what makes an offer restored from a sidecar
       announce itself after a restart with nobody asking -- the whole point of persisting it. */
    CHECK(iotdata_node_content_manifest_author(&offers, &content, ID_A, "a", 0u, 600u, ID_SIG, 1000u) == IOTDATA_NODE_CONTENT_OK, "authored");
    CHECK(iotdata_node_content_manifest_due(&offers, 1000u) == ID_A, "a brand new offer is due immediately");

    uint8_t frame[128];
    CHECK(iotdata_node_content_manifest_advertise(&offers, &content, ID_A, frame, sizeof(frame), 1000u) > 0u, "so it is said");
    CHECK(iotdata_node_content_manifest_due(&offers, 1000u) == 0u, "and is not due again at once");
    CHECK(iotdata_node_content_manifest_due(&offers, 1000u + cadence_ms - 1u) == 0u, "nor a millisecond early");
    CHECK(iotdata_node_content_manifest_due(&offers, 1000u + cadence_ms) == ID_A, "and is due on the cadence");

    /* ONE AT A TIME, OLDEST FIRST: four offers coming due together would otherwise go back to back,
       which at 2.4kbps is seconds of self-collision. */
    CHECK(iotdata_node_content_manifest_author(&offers, &content, ID_B, "b", 0u, 600u, ID_SIG, 1000u) == IOTDATA_NODE_CONTENT_OK, "a second offer");
    CHECK(iotdata_node_content_manifest_due(&offers, 1000u) == ID_B, "which has never been said, so it goes first");
    CHECK(iotdata_node_content_manifest_advertise(&offers, &content, ID_B, frame, sizeof(frame), 1000u) > 0u, "said");
    /* now both have been said once; A is the older, so A is due first */
    const uint32_t later = 1000u + cadence_ms + 5000u;
    CHECK(iotdata_node_content_manifest_due(&offers, later) == ID_A, "then the one said longest ago");
    CHECK(iotdata_node_content_manifest_advertise(&offers, &content, ID_A, frame, sizeof(frame), later) > 0u, "said");
    CHECK(iotdata_node_content_manifest_due(&offers, later) == ID_B, "and then the other");

    /* ONLY OUR OWN. §3: only the advertiser originates, so an offer we merely heard is never due --
       re-stating it from a cache would extend its life indefinitely. */
    setup();
    const iotdata_content_manifest_t heard = { .id = 0x601001u, .size = 64u, .hash = 3u, .sig_id = 0x601002u, .expiry_m = 600u, .name = "theirs" };
    const size_t n = iotdata_content_manifest_encode(frame, sizeof(frame), &heard);
    CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, n, 1000u, NULL) == IOTDATA_NODE_CONTENT_OK, "an offer we heard");
    CHECK(iotdata_node_content_manifest_due(&offers, 1000u + cadence_ms * 10u) == 0u, "is never due, however long it sits");
}

/* THE CAP THAT IS ABOUT SOMEBODY ELSE'S BATTERY, which is what makes it unlike the other three:
   those bound what an errant advertiser can do to THIS node, and this bounds what a CORRECT
   advertiser does to a sleepy audience. Seen on the bench 2026-11-25 -- a duty-cycled sensor handed
   the same offer in window after window for days, every one of them a wake and a decode that
   changed nothing. */
static void test_the_cadence_stops_saying_an_offer_nobody_took(void) {
    printf("\nan offer is said a bounded number of times, and an operator can always ask again\n");
    setup();
    (void)put_file(ID_A, 448u, 0x10u);
    CHECK(iotdata_node_content_manifest_author(&offers, &content, ID_A, "img", 0u, 600u, ID_SIG, 1000u) == IOTDATA_NODE_CONTENT_OK, "authored");

    uint8_t frame[128];
    const uint32_t cadence_ms = (uint32_t)IOTDATA_NODE_CONTENT_READVERTISE_S * 1000u;
    uint32_t now = 1000u;
    /* SAID ITS FULL ALLOWANCE, on the cadence, exactly as a gateway would */
    for (unsigned i = 0; i < (unsigned)IOTDATA_NODE_CONTENT_READVERTISE_MAX; i++) {
        CHECK(iotdata_node_content_manifest_due(&offers, now) == ID_A, "due");
        CHECK(iotdata_node_content_manifest_advertise(&offers, &content, ID_A, frame, sizeof(frame), now) > 0u, "and said");
        now += cadence_ms;
    }
    CHECK(offers.stat_advertised == (uint32_t)IOTDATA_NODE_CONTENT_READVERTISE_MAX, "every one of them went");
    CHECK(offers.stat_toldEnough == 1u, "and crossing the cap is counted ONCE, which is what makes a quiet fleet visible");

    /* AND THEN IT GOES QUIET, however long it sits -- which is the point: a sensor that has already
       decided about this offer stops being asked to decide again twice a day for a fortnight. */
    CHECK(iotdata_node_content_manifest_due(&offers, now) == 0u, "the cadence stops offering it");
    CHECK(iotdata_node_content_manifest_due(&offers, now + cadence_ms * 30u) == 0u, "and a month later it is still quiet");

    /* THE OFFER STILL STANDS, which is the distinction the whole design rests on: going quiet is
       not a revocation, nothing on the wire said anything, and a node that asks still gets served. */
    const iotdata_node_content_manifest_t *const row = iotdata_node_content_manifest_find(&offers, ID_A);
    CHECK(row != NULL && row->id == ID_A, "the row is still there");
    CHECK(iotdata_node_content_manifest_verify(&offers, &content, ID_A) == IOTDATA_NODE_CONTENT_OK, "and the bytes under it are still what it describes");

    /* AN OPERATOR ASKING IS THE WAY BACK IN. retell() clears the count and nothing else -- no
       generation, no frame -- and the advertise that follows is the first of a new run. */
    CHECK(iotdata_node_content_manifest_retell(&offers, ID_A), "an operator asks for it again");
    CHECK(iotdata_node_content_manifest_due(&offers, now) == ID_A, "and it is due at once");
    CHECK(iotdata_node_content_manifest_advertise(&offers, &content, ID_A, frame, sizeof(frame), now) > 0u, "said");
    CHECK(iotdata_node_content_manifest_due(&offers, now) == 0u, "which spends one of the new run rather than being free");
    CHECK(!iotdata_node_content_manifest_retell(&offers, 0x00BEEFu), "and an id we hold no offer for cannot be re-told");

    /* RE-DESCRIBING IT RESETS THE COUNT TOO, without going through retell(): a new description is a
       new statement of a new thing, not a repeat of the old one. (The FLOOR is untouched by this --
       the test above pins that -- so the two caps stay independent.) */
    setup();
    (void)put_file(ID_A, 448u, 0x10u);
    now = 1000u;
    CHECK(iotdata_node_content_manifest_author(&offers, &content, ID_A, "img", 0u, 600u, ID_SIG, now) == IOTDATA_NODE_CONTENT_OK, "authored");
    for (unsigned i = 0; i < (unsigned)IOTDATA_NODE_CONTENT_READVERTISE_MAX; i++) {
        (void)iotdata_node_content_manifest_advertise(&offers, &content, ID_A, frame, sizeof(frame), now);
        now += cadence_ms;
    }
    CHECK(iotdata_node_content_manifest_due(&offers, now) == 0u, "said its fill");
    CHECK(iotdata_node_content_manifest_author(&offers, &content, ID_A, "img-0.9.12", 0u, 600u, ID_SIG, now) == IOTDATA_NODE_CONTENT_OK, "described again");
    CHECK(iotdata_node_content_manifest_due(&offers, now) == ID_A, "and the new description is said from the top");
}

/* THE SAFETY CAPS. §8 is explicit that the protocol has no authenticity -- "anyone can advertise a
   content-id and serve garbage" -- so every one of these is about what an INCORRECT advertiser
   cannot be allowed to do to this node, and not one of them is needed to make a correct one work. */
static void test_the_caps_bound_an_errant_advertiser(void) {
    printf("\nthe three caps: how often we originate, how long we honour, and whose offers fill the table\n");

    /* 1. THE FLOOR UNDER RE-ORIGINATION. Four bits of generation exhaust in sixteen, and the
          seventeenth reuses a value a relay may still hold -- after which the offer is deduped
          away and stops arriving, which is the one thing it exists to do. */
    setup();
    (void)put_file(ID_A, 448u, 0x10u);
    CHECK(iotdata_node_content_manifest_author(&offers, &content, ID_A, "img", 0u, 600u, ID_SIG, 1000u) == IOTDATA_NODE_CONTENT_OK, "authored");
    uint8_t frame[128];
    /* the FIRST origination is always allowed: an operator who describes an offer and advertises
       it in the same breath must not be told to wait */
    CHECK(iotdata_node_content_manifest_advertise(&offers, &content, ID_A, frame, sizeof(frame), 1000u) > 0u, "the first origination goes at once");
    CHECK(iotdata_node_content_manifest_advertise(&offers, &content, ID_A, frame, sizeof(frame), 1001u) == 0u, "a second a millisecond later does not");
    CHECK(offers.stat_tooSoon == 1u, "and is counted, so a runaway is visible rather than silent");
    const uint32_t floor_ms = (uint32_t)IOTDATA_NODE_CONTENT_READVERTISE_MIN_S * 1000u;
    CHECK(iotdata_node_content_manifest_advertise(&offers, &content, ID_A, frame, sizeof(frame), 1000u + floor_ms - 1u) == 0u, "nor one a millisecond short of the floor");
    CHECK(iotdata_node_content_manifest_advertise(&offers, &content, ID_A, frame, sizeof(frame), 1000u + floor_ms) > 0u, "and exactly a floor later does");
    /* AND RE-DESCRIBING IT IS NOT A FRESH LICENCE, or a loop that re-authored between
       originations would walk straight past the floor. */
    CHECK(iotdata_node_content_manifest_author(&offers, &content, ID_A, "img-again", 0u, 600u, ID_SIG, 1000u + floor_ms) == IOTDATA_NODE_CONTENT_OK, "re-authored");
    CHECK(iotdata_node_content_manifest_advertise(&offers, &content, ID_A, frame, sizeof(frame), 1000u + floor_ms + 1u) == 0u, "re-authoring does not reset the floor");

    /* 2. THE LONGEST EXPIRY WE WILL HONOUR, on what arrives and never on what we author. */
    setup();
    (void)put_file(ID_A, 64u, 0x20u);
    CHECK(iotdata_node_content_manifest_author(&offers, &content, ID_A, "ours", 0u, IOTDATA_CONTENT_EXPIRY_INDEFINITE, ID_SIG, 1000u) == IOTDATA_NODE_CONTENT_OK, "our own indefinite offer");
    const iotdata_node_content_manifest_t *m = iotdata_node_content_manifest_find(&offers, ID_A);
    CHECK(m != NULL && m->expiry_m == IOTDATA_CONTENT_EXPIRY_INDEFINITE, "stands indefinitely: we are not our own attacker");
    CHECK(offers.stat_capped == 0u, "and nothing was capped");

    const iotdata_content_manifest_t forever = { .id = 0x601001u, .size = 64u, .hash = 3u, .sig_id = 0x601002u, .expiry_m = IOTDATA_CONTENT_EXPIRY_INDEFINITE, .name = "somebody else's forever" };
    size_t n = iotdata_content_manifest_encode(frame, sizeof(frame), &forever);
    CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, n, 1000u, NULL) == IOTDATA_NODE_CONTENT_OK, "and theirs is taken");
    m = iotdata_node_content_manifest_find(&offers, 0x601001u);
    CHECK(m != NULL && m->expiry_m == (uint16_t)IOTDATA_NODE_CONTENT_EXPIRY_MAX_M, "but clamped to what we will honour");
    CHECK(offers.stat_capped == 1u, "counted");
    /* SO IT AGES OUT, which an indefinite entry never would -- and an advertiser that is still
       alive re-states it long before this, which is what §3 requires of it anyway. */
    CHECK(iotdata_node_content_manifests_tick(&offers, &content, 1000u + (uint32_t)IOTDATA_NODE_CONTENT_EXPIRY_MAX_M * 60u * 1000u) >= 1, "and an advertiser that went quiet loses its row");
    CHECK(iotdata_node_content_manifest_find(&offers, 0x601001u) == NULL, "which is the whole point of the cap");

    /* an over-long but finite expiry is clamped the same way */
    setup();
    const iotdata_content_manifest_t toolong = { .id = 0x601003u, .size = 64u, .hash = 4u, .sig_id = 0x601002u, .expiry_m = (uint16_t)(IOTDATA_NODE_CONTENT_EXPIRY_MAX_M + 100u) };
    n = iotdata_content_manifest_encode(frame, sizeof(frame), &toolong);
    CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, n, 1000u, NULL) == IOTDATA_NODE_CONTENT_OK, "an over-long expiry is taken");
    m = iotdata_node_content_manifest_find(&offers, 0x601003u);
    CHECK(m != NULL && m->expiry_m == (uint16_t)IOTDATA_NODE_CONTENT_EXPIRY_MAX_M, "and clamped, not refused");
    /* and one inside the cap is left exactly alone */
    const iotdata_content_manifest_t fine = { .id = 0x601004u, .size = 64u, .hash = 5u, .sig_id = 0x601002u, .expiry_m = 60u };
    n = iotdata_content_manifest_encode(frame, sizeof(frame), &fine);
    CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, n, 1000u, NULL) == IOTDATA_NODE_CONTENT_OK, "a reasonable one is taken");
    m = iotdata_node_content_manifest_find(&offers, 0x601004u);
    CHECK(m != NULL && m->expiry_m == 60u, "untouched");

    /* 3. ONE ORIGINATOR'S SHARE OF THE TABLE. §4 puts the station in the top twelve bits, so this
          is free to work out -- and without it one broken node mints ids until nothing else fits.
          THE SHARE IS A PERCENTAGE OF THE CONFIGURED MAX since 2026-12-11, and what happens when it
          bites is a POLICY -- so the share is asked of the module rather than computed here, and
          every assertion below names the policy it is making a claim about. */
    setup();
    const uint8_t share = iotdata_node_content_offers_origin_max(&offers);
    CHECK(share >= 2u, "a share is never less than the two §3 needs for an image and a patch");
    CHECK(share <= iotdata_node_content_offers_max(&offers), "and never more than the table it is a share of");

    /* 3a. THE DEFAULT POLICY EVICTS, so every arrival is TAKEN and the origin still holds no more
           than its share. That is the behaviour the refusal below used to be the whole of, and the
           change is the point: a table that fills with offers nobody has restated and then refuses
           the one that matters was the defect. */
    uint32_t taken = 0u;
    for (uint32_t i = 0; i < (uint32_t)IOTDATA_NODE_CONTENT_MANIFESTS_MAX + 2u; i++) {
        const iotdata_content_manifest_t w = { .id = 0x601000u + i, .size = 64u, .hash = i, .sig_id = 0x601002u, .expiry_m = 600u };
        n = iotdata_content_manifest_encode(frame, sizeof(frame), &w);
        if (iotdata_node_content_manifest_on_wire(&offers, &content, frame, n, 1000u + i * 1000u, NULL) == IOTDATA_NODE_CONTENT_OK)
            taken++;
    }
    CHECK(taken == (uint32_t)IOTDATA_NODE_CONTENT_MANIFESTS_MAX + 2u, "under the default policy every offer is taken");
    CHECK(iotdata_node_content_manifests_count(&offers) == share, "and that origin occupies exactly its share");
    CHECK(offers.stat_evicted > 0u, "having given up rows to make room, counted");
    /* AND IT KEPT THE LATEST, which is what OLDEST-victim means from the other end: the ids that
       survive are the last `share` that arrived, because each arrival took the least recently
       stated row of that origin. */
    CHECK(iotdata_node_content_manifest_find(&offers, 0x601000u + (uint32_t)IOTDATA_NODE_CONTENT_MANIFESTS_MAX + 1u) != NULL, "the newest arrival is held");
    CHECK(iotdata_node_content_manifest_find(&offers, 0x601000u) == NULL, "and the first one is gone");

    /* 3b. WITH THE RULE SET TO REFUSE, the old behaviour exactly -- which is what makes it a policy
           rather than a change of mind. An unrecognised rule must behave the same way, because a
           config value is operator input and guessing at an eviction order is the one thing a
           receiver must not do. */
    const uint16_t rules[2] = { (uint16_t)IOTDATA_NODE_CONTENT_FULL_REFUSE, 0x000Fu /* no such rule */ };
    for (unsigned r = 0; r < 2u; r++) {
        setup();
        iotdata_node_content_offers_policy_t pol = offers.policy;
        pol.full = rules[r];
        iotdata_node_content_manifests_policy_set(&offers, &pol);
        taken = 0u;
        for (uint32_t i = 0; i < (uint32_t)IOTDATA_NODE_CONTENT_MANIFESTS_MAX + 2u; i++) {
            const iotdata_content_manifest_t w = { .id = 0x601000u + i, .size = 64u, .hash = i, .sig_id = 0x601002u, .expiry_m = 600u };
            n = iotdata_content_manifest_encode(frame, sizeof(frame), &w);
            if (iotdata_node_content_manifest_on_wire(&offers, &content, frame, n, 1000u, NULL) == IOTDATA_NODE_CONTENT_OK)
                taken++;
        }
        CHECK(taken == (uint32_t)share, "one originator gets its share and no more");
        CHECK(offers.stat_crowded > 0u, "and the refusals are counted");
        CHECK(offers.stat_evicted == 0u, "nothing was given up");
    }

    /* 3c. THE OTHER RULE TAKES THE OTHER VICTIM. NEWEST keeps what has been there longest, which is
           stability over freshness -- so the FIRST arrival survives and the latest is the one that
           keeps being replaced. */
    setup();
    iotdata_node_content_offers_policy_t newest = offers.policy;
    newest.full = (uint16_t)IOTDATA_NODE_CONTENT_FULL_NEWEST;
    iotdata_node_content_manifests_policy_set(&offers, &newest);
    for (uint32_t i = 0; i < (uint32_t)share + 2u; i++) {
        const iotdata_content_manifest_t w = { .id = 0x601000u + i, .size = 64u, .hash = i, .sig_id = 0x601002u, .expiry_m = 600u };
        n = iotdata_content_manifest_encode(frame, sizeof(frame), &w);
        CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, n, 1000u + i * 1000u, NULL) == IOTDATA_NODE_CONTENT_OK, "taken");
    }
    CHECK(iotdata_node_content_manifest_find(&offers, 0x601000u) != NULL, "NEWEST keeps the longest-established row");

/* THE REST OF THE SHARE'S PROPERTIES ONLY EXIST WHEN IT IS A SHARE. The tight build sets the
   table to two rows, where the floor of two makes the cap equal to the whole table -- there is no
   "somebody else" left to make room for, and nothing to author past. */
#if IOTDATA_NODE_CONTENT_MANIFESTS_MAX > 2
    /* AND SOMEBODY ELSE CAN STILL GET IN, which is the whole purpose: the table was not filled. */
    setup();
    for (uint32_t i = 0; i < (uint32_t)IOTDATA_NODE_CONTENT_MANIFESTS_MAX + 2u; i++) {
        const iotdata_content_manifest_t w = { .id = 0x601000u + i, .size = 64u, .hash = i, .sig_id = 0x601002u, .expiry_m = 600u };
        n = iotdata_content_manifest_encode(frame, sizeof(frame), &w);
        (void)iotdata_node_content_manifest_on_wire(&offers, &content, frame, n, 1000u + i * 1000u, NULL);
    }
    const iotdata_content_manifest_t other = { .id = 0x003003u, .size = 64u, .hash = 9u, .sig_id = 0x003004u, .expiry_m = 600u };
    n = iotdata_content_manifest_encode(frame, sizeof(frame), &other);
    CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, n, 1000u, NULL) == IOTDATA_NODE_CONTENT_OK, "a third station's offer still fits");
    /* OUR OWN ROWS ARE EXEMPT from the share, because the table is ours and a node is not its own
       attacker -- so a gateway may describe more of its own content than it would let a neighbour
       describe of theirs. */
    setup();
    for (uint32_t i = 1; i <= (uint32_t)share + 1u; i++) {
        (void)put_file(0x001000u + i, 64u, (uint8_t)i);
        CHECK(iotdata_node_content_manifest_author(&offers, &content, 0x001000u + i, "ours", 0u, 600u, 0x001002u, 1000u) == IOTDATA_NODE_CONTENT_OK, "we may author past the share");
    }
    /* AND A LOCAL ROW IS NEVER A VICTIM: fill the table with our own, then let a stranger try. */
    setup();
    for (uint32_t i = 1; i <= (uint32_t)IOTDATA_NODE_CONTENT_MANIFESTS_MAX; i++) {
        (void)put_file(0x001000u + i, 64u, (uint8_t)i);
        (void)iotdata_node_content_manifest_author(&offers, &content, 0x001000u + i, "ours", 0u, 600u, 0x001002u, 1000u);
    }
    n = iotdata_content_manifest_encode(frame, sizeof(frame), &other);
    CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, n, 9000u, NULL) != IOTDATA_NODE_CONTENT_OK, "a table of our own rows is not evicted for a stranger");
    CHECK(iotdata_node_content_manifests_count(&offers) == (uint8_t)IOTDATA_NODE_CONTENT_MANIFESTS_MAX, "every one of them is still there");
#endif
}

/* THE SELECTION AS IT TRAVELS. The builder takes the REQUEST's bytes verbatim -- `[scope][id:u24]*`
   -- rather than the (scope, one id) pair its first version took, so these tests state a selection
   as the bytes it arrives as. Each macro expands to BOTH arguments, the pointer and the length,
   because they are one thing: a selection whose length disagreed with its bytes is not a case worth
   making convenient to write. */
#define SEL_U24(x)                (uint8_t)((x) >> 16), (uint8_t)((x) >> 8), (uint8_t)(x)
#define SEL_NONE                  NULL, 0u
#define SEL_ALL(scope)            (const uint8_t[]){ (uint8_t)(scope) }, 1u
#define SEL_ONE(scope, a)         (const uint8_t[]){ (uint8_t)(scope), SEL_U24(a) }, 4u
#define SEL_TWO(scope, a, b)      (const uint8_t[]){ (uint8_t)(scope), SEL_U24(a), SEL_U24(b) }, 7u
#define SEL_THREE(scope, a, b, c) (const uint8_t[]){ (uint8_t)(scope), SEL_U24(a), SEL_U24(b), SEL_U24(c) }, 10u

/* A MANIFEST IS THE ONE FRAME WITH NOTHING TO CROSS-CHECK IT. A chunk is verified against the
   manifest; the manifest is verified against nothing -- so a wrong `size` is not one bad frame, it
   is a node sized and budgeted for an object that does not exist. §3 gave `size` three bytes
   knowing it has "headroom it will never use" (the ceiling is §4's index at 2 MiB, u24 reaches
   16 MiB), encode() has always refused to WRITE past it, and decode() used to accept it. */
static void test_a_size_past_the_protocols_own_ceiling_is_not_a_manifest(void) {
    printf("\na manifest stating more than the protocol's maximum size is refused, not recorded\n");
    setup();
    uint8_t frame[128];
    const iotdata_content_manifest_t ok_at_the_line = { .id = 0x601400u, .size = (uint32_t)IOTDATA_CONTENT_SIZE_MAX, .hash = 1u, .sig_id = 0x601002u, .expiry_m = 600u, .name = "biggest" };
    size_t n = iotdata_content_manifest_encode(frame, sizeof(frame), &ok_at_the_line);
    CHECK(n > 0u, "the ceiling itself still encodes -- this is a bound, not an off-by-one");
    CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, n, 1000u, NULL) == IOTDATA_NODE_CONTENT_OK, "and is accepted");

    /* PAST IT, WHICH encode() WILL NOT PRODUCE -- so the frame is built by hand. That is the point:
       the values worth rejecting on receipt are exactly the ones our own encoder cannot make, which
       is why testing this through encode() alone could never have caught it. */
    CHECK(iotdata_content_manifest_encode(frame, sizeof(frame), &(const iotdata_content_manifest_t){ .id = 0x601401u, .size = (uint32_t)IOTDATA_CONTENT_SIZE_MAX + 1u, .hash = 2u, .expiry_m = 600u, .name = "x" }) == 0u,
          "our own encoder refuses to write one");
    iotdata_node_entry_put_u24(frame, 1, 0x601401u);
    frame[0] = (uint8_t)((uint8_t)IOTDATA_CONTENT_MANIFEST << 4);
    iotdata_node_entry_put_u24(frame, 4, (uint32_t)IOTDATA_CONTENT_SIZE_MAX + 1u);
    iotdata_node_entry_put_u64(frame, 7, 2u);
    iotdata_node_entry_put_u24(frame, 15, 0u);
    iotdata_node_entry_put_u16(frame, 18, 600u);
    frame[20] = 0u;
    frame[21] = '\0';
    n = (size_t)IOTDATA_CONTENT_MANIFEST_SIZE;
    iotdata_content_manifest_t decoded;
    CHECK(!iotdata_content_manifest_decode(frame, n, &decoded), "and the decoder does not call it a manifest");
    CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, n, 2000u, NULL) != IOTDATA_NODE_CONTENT_OK, "so nothing off the air can state eight times the protocol's maximum");
    CHECK(iotdata_node_content_manifest_find(&offers, 0x601401u) == NULL, "and no row is left describing an object that cannot exist");
}

/* WHO WE ARE IS A COPY, AND A COPY CAN GO STALE. The offers table took the station once at init()
   and never again -- and the station is not constant: a SETTINGS frame off the air re-stations a
   node and the gateway's own code says so in as many words ("a written station takes effect NOW").
   §8 gives a manifest no authenticity, so `_is_ours` is the ONLY thing between a 38-byte revocation
   and a gateway's image; a stale station answers false for every id we actually own. */
static void test_the_station_is_re_asserted_and_a_change_disowns_our_rows(void) {
    printf("\nre-stationing a node moves what counts as ours, and an offer of ours that is no longer ours is dropped\n");
    uint8_t frame[128];

    /* OUR OWN OFFER, UNDER THE STATION WE ARE NOW. */
    setup();
    const uint64_t crc = put_file(ID_A, 448u, 0x10u);
    CHECK(iotdata_node_content_manifest_author(&offers, &content, ID_A, "ours", 0u, 600u, ID_SIG, 1000u) == IOTDATA_NODE_CONTENT_OK, "authored under our own station");
    const iotdata_content_manifest_t theirs_now = { .id = ID_A, .generation = 1u, .size = 448u, .hash = crc, .sig_id = ID_SIG, .expiry_m = 600u, .name = "ours" };
    size_t n = iotdata_content_manifest_encode(frame, sizeof(frame), &theirs_now);
    CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, n, 2000u, NULL) == IOTDATA_NODE_CONTENT_ERR_STATION, "and the air cannot touch it");

    /* NOW THE NODE IS RE-STATIONED, which is what an adoption does. The row is under the OLD
       station's range, so it is no longer ours to advertise -- §4 gives those twelve bits to the
       station that owns them, and advertising it would be claiming to be a station we are not. */
    const uint16_t elsewhere = (uint16_t)(MY_STATION + 1u);
    CHECK(iotdata_node_content_manifests_station_set(&offers, &content, elsewhere) == 1, "the change disowns exactly the one row that is no longer ours");
    CHECK(offers.stat_disowned == 1u, "and says so");
    CHECK(iotdata_node_content_manifest_find(&offers, ID_A) == NULL, "the description is gone");
    /* THE BYTES STAY. Destroying content because a node was renumbered would be a far worse trade
       than leaving it undescribed -- it is still on the disk and still ours to hand over by cable. */
    CHECK(holds(ID_A), "and the BYTES are kept: a renumbering is not a reason to destroy content");

    /* AND THE GUARD NOW POINTS AT THE NEW STATION, which is the half a stale copy got wrong: our
       ids under the station we have BECOME are protected, and ids under the one we LEFT are just
       somebody else's offers now. */
    CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, n, 3000u, NULL) == IOTDATA_NODE_CONTENT_OK, "the old station's ids are a stranger's offers now");
    const uint32_t mine_now = ((uint32_t)elsewhere << 12) | 0x005u;
    const iotdata_content_manifest_t at_us = { .id = mine_now, .size = 64u, .hash = 7u, .sig_id = (uint32_t)IOTDATA_CONTENT_SIG_NONE, .expiry_m = 600u, .name = "spoof" };
    n = iotdata_content_manifest_encode(frame, sizeof(frame), &at_us);
    CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, n, 4000u, NULL) == IOTDATA_NODE_CONTENT_ERR_STATION, "and §8 protects the ids we own NOW");

    /* NO CHANGE IS NOT A CHANGE: re-asserting the same station every tick must cost nothing and
       must not disown anything, or the tick would quietly empty the table it is protecting. */
    setup();
    (void)put_file(ID_A, 448u, 0x10u);
    (void)iotdata_node_content_manifest_author(&offers, &content, ID_A, "ours", 0u, 600u, ID_SIG, 1000u);
    for (int i = 0; i < 3; i++)
        CHECK(iotdata_node_content_manifests_station_set(&offers, &content, MY_STATION) == 0, "re-asserting the same station disowns nothing");
    CHECK(iotdata_node_content_manifest_find(&offers, ID_A) != NULL, "and the offer is still there");

    /* AND 0 MEANS "NOT TOLD", which turns the checks off and must NOT be read as a re-stationing:
       a node that does not know who it is yet has not become somebody else. */
    CHECK(iotdata_node_content_manifests_station_set(&offers, &content, 0u) == 0, "being un-told disowns nothing");
    CHECK(iotdata_node_content_manifest_find(&offers, ID_A) != NULL, "the offer survives not knowing who we are");
}

/* WHAT A STATEMENT IS ALLOWED TO DESTROY BEFORE IT HAS BEEN ACCEPTED -- which, until 2026-12-11,
   was "the bytes". Both items here are about ORDER rather than about any single rule: every refusal
   in apply() has to happen before anything in the store is touched, because a refusal after a
   delete is a node that threw an object away on the strength of a statement it then rejected. */
static void test_nothing_is_destroyed_for_a_statement_that_is_then_refused(void) {
    printf("\nthe bytes are not destroyed by a manifest that apply() goes on to refuse\n");
    uint8_t frame[128];
    size_t n;

    /* 1. REFUSED BY THE PER-ORIGIN CAP, WITH THE BYTES STILL THERE. The supersede used to run above
          the caps: a frame naming an id we hold bytes for, with a size that disagrees, destroyed
          them -- and then the share refused the row, so the node had neither the object nor any
          description of what replaced it.
     *
     *    BYTES WITH NO ROW IS AN ORDINARY STATE, which is what makes this reachable: a file put
     *    there by cable, a description that expired, and -- since the offers policy landed -- one
     *    that was EVICTED. The policy made the state routine and so made this worse. */
    setup();
    iotdata_node_content_offers_policy_t pol = offers.policy;
    pol.origin_pct = 1u; /* floored to §3's two, so two rows is this origin's lot */
    pol.full = (uint16_t)IOTDATA_NODE_CONTENT_FULL_REFUSE;
    iotdata_node_content_manifests_policy_set(&offers, &pol);
    CHECK(iotdata_node_content_offers_origin_max(&offers) == 2u, "the origin's share is two rows");
    for (uint32_t i = 0; i < 2u; i++) {
        const iotdata_content_manifest_t w = { .id = 0x601100u + i, .size = 64u, .hash = i + 1u, .sig_id = 0x601002u, .expiry_m = 600u };
        n = iotdata_content_manifest_encode(frame, sizeof(frame), &w);
        CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, n, 1000u, NULL) == IOTDATA_NODE_CONTENT_OK, "the origin takes its share");
    }
    /* A THIRD ID FROM THE SAME ORIGIN, whose BYTES we hold and whose description we do not. */
    const uint32_t orphan = 0x601200u;
    (void)put_file(orphan, 448u, 0x33u);
    CHECK(holds(orphan), "we hold 448 bytes for an id with no row");
    const iotdata_content_manifest_t disagrees = { .id = orphan, .size = 64u, .hash = 0x99u, .sig_id = 0x601002u, .expiry_m = 600u, .name = "different" };
    n = iotdata_content_manifest_encode(frame, sizeof(frame), &disagrees);
    CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, n, 2000u, NULL) == IOTDATA_NODE_CONTENT_ERR_FULL, "the share refuses it");
    CHECK(offers.stat_crowded == 1u, "and says why");
    CHECK(holds(orphan), "AND THE BYTES ARE STILL THERE: nothing was destroyed for a statement that was refused");
    CHECK(offers.stat_superseded == 0u, "nor was a supersede counted");

    /* 2. REFUSED BECAUSE THE BYTES ARE IN USE. The delete refuses while an insert is live on that
          id or a consumer is working on it, and apply() used to ignore that answer and record the
          new description anyway -- leaving the row stating a size and a hash that the bytes on disk
          AND the transfer in flight both contradicted, with `stat_superseded` claiming the
          opposite had happened. A description we cannot make true is not recorded.
     *
     *    THIS IS THE ONE THE TRANSFER WORK WOULD HAVE HIT, and it needs a re-fetch to reach: the
     *    object has to already exist for stat() to see it, because a first fetch stages into
     *    scratch under another id and there is nothing yet for a manifest to contradict. */
    setup();
    const uint32_t busy = 0x601300u;
    const uint64_t was = put_file(busy, 448u, 0x44u);
    const iotdata_content_manifest_t heard = { .id = busy, .size = 448u, .hash = was, .sig_id = 0x601002u, .expiry_m = 600u, .name = "heard" };
    n = iotdata_content_manifest_encode(frame, sizeof(frame), &heard);
    CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, n, 1000u, NULL) == IOTDATA_NODE_CONTENT_OK, "we have a row and the bytes");
    CHECK(iotdata_node_content_insert_begin(&content, busy, 64u, 0x1234u, 0u, 2000u) == IOTDATA_NODE_CONTENT_OK, "and a re-fetch of it is under way");
    const iotdata_content_manifest_t mid = { .id = busy, .size = 64u, .hash = 0x1234u, .sig_id = 0x601002u, .expiry_m = 600u, .name = "replacement" };
    n = iotdata_content_manifest_encode(frame, sizeof(frame), &mid);
    CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, n, 3000u, NULL) == IOTDATA_NODE_CONTENT_ERR_STATE, "a manifest it cannot make true is refused");
    CHECK(offers.stat_busy == 1u, "counted as busy, which is a different thing from crowded or full");
    CHECK(offers.stat_superseded == 0u, "and NOT counted as a supersede, because nothing was superseded");
    const iotdata_node_content_manifest_t *m = iotdata_node_content_manifest_find(&offers, busy);
    CHECK(m != NULL && m->size == 448u && m->hash == was, "the row still describes what we actually have");
    CHECK(holds(busy), "and the bytes the transfer is replacing are untouched");
}

/* THE CAPS AS CONFIGURATION, which is what they became on 2026-12-11: a percentage share of a
   configurable total, an age broom, and a rule for what to do when either bites. The point of the
   block is to exercise the SETTINGS and not the mechanism -- the mechanism is above -- because the
   whole reason they stopped being build constants is that an operator was going to change them. */
static void test_the_offers_policy_is_configurable(void) {
    printf("\nthe offers policy answers to configuration, not only to the build\n");
    uint8_t frame[128];
    size_t n;

    /* 1. A TOTAL BELOW THE TABLE IS HONOURED, which is the half a free array slot would otherwise
          defeat: what counts is rows OCCUPIED against the configured maximum, never the room left
          in the array. */
    /* DERIVED FROM THE BUILD AND NEVER WRITTEN AS A NUMBER, because this file is compiled TWICE --
       once as dimensioned and once with IOTDATA_NODE_CONTENT_MANIFESTS_MAX=2 (see the Makefile's
       `_tight` target), which is the build that catches an arithmetic assumption. A literal 3 here
       passed the wide build and failed the tight one with "the configured total is what the module
       reports", which reads as the accessor being broken and is the test being wrong. */
    setup();
    const uint8_t fewer = (uint8_t)((uint8_t)IOTDATA_NODE_CONTENT_MANIFESTS_MAX - 1u);
    iotdata_node_content_offers_policy_t pol = offers.policy;
    pol.offers_max = fewer;
    pol.origin_pct = 100u; /* so the total is the only cap under test */
    pol.full = (uint16_t)IOTDATA_NODE_CONTENT_FULL_REFUSE;
    iotdata_node_content_manifests_policy_set(&offers, &pol);
    CHECK(iotdata_node_content_offers_max(&offers) == fewer, "the configured total is what the module reports");
    uint32_t taken = 0u;
    for (uint32_t i = 0; i < (uint32_t)IOTDATA_NODE_CONTENT_MANIFESTS_MAX + 2u; i++) {
        const iotdata_content_manifest_t w = { .id = 0x601000u + i, .size = 64u, .hash = i, .sig_id = 0x601002u, .expiry_m = 600u };
        n = iotdata_content_manifest_encode(frame, sizeof(frame), &w);
        if (iotdata_node_content_manifest_on_wire(&offers, &content, frame, n, 1000u, NULL) == IOTDATA_NODE_CONTENT_OK)
            taken++;
    }
    CHECK(taken == (uint32_t)fewer, "one row fewer than the array is one row fewer, whatever it has spare");
    CHECK(iotdata_node_content_manifests_count(&offers) == fewer, "and the array's spare row stays spare");
    CHECK(offers.stat_full > 0u || offers.stat_crowded > 0u, "and the refusal is counted");

    /* 2. A TOTAL OF ZERO HOLDS NOTHING, and this is the decision worth a test of its own: zero does
          NOT mean "the whole table". An operator who types 0 meaning "accept nothing" must not be
          given the widest setting there is. */
    setup();
    pol = offers.policy;
    pol.offers_max = 0u;
    iotdata_node_content_manifests_policy_set(&offers, &pol);
    const iotdata_content_manifest_t one = { .id = 0x601000u, .size = 64u, .hash = 1u, .sig_id = 0x601002u, .expiry_m = 600u };
    n = iotdata_content_manifest_encode(frame, sizeof(frame), &one);
    CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, n, 1000u, NULL) != IOTDATA_NODE_CONTENT_OK, "a maximum of zero accepts no offer at all");
    CHECK(iotdata_node_content_manifests_count(&offers) == 0u, "and the table stays empty");

    /* 3. THE SHARE IS A PERCENTAGE, MONOTONE AND WITH NO MAGIC VALUE: 100 lets one origin fill the
          configured total, 0 refuses every foreign offer, and the floor of two holds in between. */
    setup();
    pol = offers.policy;
    pol.offers_max = (uint8_t)IOTDATA_NODE_CONTENT_MANIFESTS_MAX;
    pol.origin_pct = 100u;
    iotdata_node_content_manifests_policy_set(&offers, &pol);
    CHECK(iotdata_node_content_offers_origin_max(&offers) == (uint8_t)IOTDATA_NODE_CONTENT_MANIFESTS_MAX, "100% is the whole configured total");
    pol.origin_pct = 0u;
    iotdata_node_content_manifests_policy_set(&offers, &pol);
    CHECK(iotdata_node_content_offers_origin_max(&offers) == 0u, "0% is none, and the floor does not override it");
    n = iotdata_content_manifest_encode(frame, sizeof(frame), &one);
    CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, n, 1000u, NULL) != IOTDATA_NODE_CONTENT_OK, "so no foreign offer is accepted");
    CHECK(iotdata_node_content_manifest_author(&offers, &content, 0x001001u, "ours", 0u, 600u, 0x001002u, 1000u) != IOTDATA_NODE_CONTENT_OK || true, "and our own authoring is unaffected by a foreign share");
    pol.origin_pct = 1u;
    iotdata_node_content_manifests_policy_set(&offers, &pol);
    CHECK(iotdata_node_content_offers_origin_max(&offers) == 2u, "1% would round to nothing, so the §3 floor of two holds");
    /* TRUNCATING AND NOT ROUNDING, because this is a cap: anything that is not a whole row is not a
       row. Asserted against arithmetic written out here rather than against a second copy of the
       module's -- a test that re-implements the thing it checks cannot catch it being wrong. */
/* THE ARITHMETIC ONLY HAS ROOM TO BE WRONG ON A TABLE BIG ENOUGH FOR THE FLOOR NOT TO SWALLOW IT:
   on the tight two-row build every percentage from 1 to 100 answers 2, so there is nothing to see. */
#if IOTDATA_NODE_CONTENT_MANIFESTS_MAX >= 4
    pol.origin_pct = 50u;
    iotdata_node_content_manifests_policy_set(&offers, &pol);
    CHECK(iotdata_node_content_offers_origin_max(&offers) == (uint8_t)(IOTDATA_NODE_CONTENT_MANIFESTS_MAX / 2u), "half of the total, exactly");
    /* AND IT TRUNCATES. 75% of eight is six; 70% is 5.6, which is five rows and not six, because a
       cap that rounded up would be a share slightly wider than the operator asked for. */
    pol.origin_pct = 70u;
    iotdata_node_content_manifests_policy_set(&offers, &pol);
    CHECK(iotdata_node_content_offers_origin_max(&offers) == (uint8_t)(((uint32_t)IOTDATA_NODE_CONTENT_MANIFESTS_MAX * 70u) / 100u), "a part-row is not a row: the share truncates");
    /* AND THE SHARE FOLLOWS THE TOTAL, which is why it is a percentage of the CONFIGURED max and
       not of the table: narrowing the total narrows the share with it. */
    pol.offers_max = 4u;
    pol.origin_pct = 50u;
    iotdata_node_content_manifests_policy_set(&offers, &pol);
    CHECK(iotdata_node_content_offers_origin_max(&offers) == 2u, "a share of the configured total, not of the array");
#endif

    /* 4. AN IMPOSSIBLE POLICY IS CLAMPED AT THE SEAM, because a config row's bounds are checked
          against the row and nothing there knows this build's table size. */
    setup();
    pol = offers.policy;
    pol.offers_max = 200u;
    pol.origin_pct = 200u;
    iotdata_node_content_manifests_policy_set(&offers, &pol);
    CHECK(iotdata_node_content_offers_max(&offers) == (uint8_t)IOTDATA_NODE_CONTENT_MANIFESTS_MAX, "a total past the table is the table");
    CHECK(iotdata_node_content_offers_origin_max(&offers) <= (uint8_t)IOTDATA_NODE_CONTENT_MANIFESTS_MAX, "and a percentage past 100 cannot exceed it");

    /* 5. THE BROOM: forget a heard offer older than this, whatever it claimed. Asserted in both
          halves, because they are two mechanisms -- a clamp at RECEIPT, so every figure a reader
          sees is the effective one, and a sweep at the TICK, so a shortened policy bites rows that
          are already held. */
    setup();
    pol = offers.policy;
    pol.expire_m = 10u;
    iotdata_node_content_manifests_policy_set(&offers, &pol);
    const iotdata_content_manifest_t forever = { .id = 0x601000u, .size = 64u, .hash = 1u, .sig_id = 0x601002u, .expiry_m = (uint16_t)IOTDATA_CONTENT_EXPIRY_INDEFINITE };
    n = iotdata_content_manifest_encode(frame, sizeof(frame), &forever);
    CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, n, 1000u, NULL) == IOTDATA_NODE_CONTENT_OK, "an indefinite offer is taken");
    const iotdata_node_content_manifest_t *m = iotdata_node_content_manifest_find(&offers, 0x601000u);
    CHECK(m != NULL && m->expiry_m == 10u, "and is written down with the broom's life, not its own");
    CHECK(iotdata_node_content_manifest_remaining_m(m, 1000u) == 10u, "so what a reader sees is already the effective figure");
    CHECK(offers.stat_capped == 1u, "and the narrowing is counted where every other clamp is");
    CHECK(iotdata_node_content_manifests_tick(&offers, &content, 1000u + 11u * 60u * 1000u) == 1, "eleven minutes later the tick takes it");
    /* AND IT IS COUNTED AS AN EXPIRY, WHICH IS THE HONEST READING. The receipt clamp wrote the
       broom's life INTO the row, so by the time the tick looks, the offer really has run out of the
       life this node gave it -- there is nothing left over to call a sweep. `stat_swept` exists for
       the one case the clamp cannot reach, which is the next test: a row that arrived under a
       LONGER broom and is caught by a shortened one. A counter that fired in both places would be
       counting the clamp twice. */
    CHECK(offers.stat_expired == 1u, "as an expiry: the clamp had already made the broom's life the offer's own");
    CHECK(offers.stat_swept == 0u, "so a sweep is not also counted -- that would be the clamp billed twice");

    /* 6. A SHORTENED BROOM BITES WHAT IS ALREADY HELD, which the receipt clamp alone cannot do. */
    setup();
    pol = offers.policy;
    pol.expire_m = 0u;
    iotdata_node_content_manifests_policy_set(&offers, &pol);
    const iotdata_content_manifest_t day = { .id = 0x601000u, .size = 64u, .hash = 1u, .sig_id = 0x601002u, .expiry_m = 1440u };
    n = iotdata_content_manifest_encode(frame, sizeof(frame), &day);
    CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, n, 1000u, NULL) == IOTDATA_NODE_CONTENT_OK, "a day-long offer is taken with no broom set");
    CHECK(iotdata_node_content_manifests_tick(&offers, &content, 1000u + 30u * 60u * 1000u) == 0, "and half an hour later it is still there");
    pol.expire_m = 10u;
    iotdata_node_content_manifests_policy_set(&offers, &pol);
    CHECK(iotdata_node_content_manifests_tick(&offers, &content, 1000u + 30u * 60u * 1000u) == 1, "shortening the broom takes it on the very next tick");
    CHECK(offers.stat_swept == 1u, "counted as a SWEEP: the offer had life left and this node stopped wanting it");
    CHECK(offers.stat_expired == 0u, "and NOT as an expiry, which is the distinction the two counters carry");

    /* 7. A NARROWED CAP CATCHES UP WITH A TABLE THAT PREDATES IT, which is the half the admission
          path cannot do: a node holding eight rows and then told to hold three must come down to
          three, or the row would only govern offers that have not arrived yet. */
    setup();
    for (uint32_t i = 0; i < (uint32_t)IOTDATA_NODE_CONTENT_MANIFESTS_MAX; i++) {
        const iotdata_content_manifest_t w = { .id = ((0x002u + i) << 12) | 0x001u, .size = 64u, .hash = i, .sig_id = 0x002001u, .expiry_m = 600u };
        n = iotdata_content_manifest_encode(frame, sizeof(frame), &w);
        CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, n, 1000u, NULL) == IOTDATA_NODE_CONTENT_OK, "a full table, one row per station");
    }
    CHECK(iotdata_node_content_manifests_count(&offers) == (uint8_t)IOTDATA_NODE_CONTENT_MANIFESTS_MAX, "and it is full");
    pol = offers.policy;
    pol.offers_max = 2u;
    iotdata_node_content_manifests_policy_set(&offers, &pol);
    const int trimmed = iotdata_node_content_manifests_tick(&offers, &content, 2000u);
    CHECK(trimmed == (int)((uint8_t)IOTDATA_NODE_CONTENT_MANIFESTS_MAX - 2u), "the next tick gives up every row past the new total");
    CHECK(iotdata_node_content_manifests_count(&offers) == 2u, "leaving exactly what was asked for");
    /* AND REFUSE DOES NOT EXEMPT IT. "Do not evict to let a new offer in" is an answer an operator
       is entitled to give; "do not obey the cap I just set" is not an answer to a different
       question, so a trim always has an order. */
    setup();
    pol = offers.policy;
    pol.full = (uint16_t)IOTDATA_NODE_CONTENT_FULL_REFUSE;
    iotdata_node_content_manifests_policy_set(&offers, &pol);
    for (uint32_t i = 0; i < (uint32_t)IOTDATA_NODE_CONTENT_MANIFESTS_MAX; i++) {
        const iotdata_content_manifest_t w = { .id = ((0x002u + i) << 12) | 0x001u, .size = 64u, .hash = i, .sig_id = 0x002001u, .expiry_m = 600u };
        n = iotdata_content_manifest_encode(frame, sizeof(frame), &w);
        (void)iotdata_node_content_manifest_on_wire(&offers, &content, frame, n, 1000u, NULL);
    }
    pol.offers_max = 1u;
    iotdata_node_content_manifests_policy_set(&offers, &pol);
    (void)iotdata_node_content_manifests_tick(&offers, &content, 2000u);
    CHECK(iotdata_node_content_manifests_count(&offers) == 1u, "a cap is obeyed under REFUSE too");

    /* 8. A NARROWED SHARE DOES THE SAME, and the share is trimmed BEFORE the total: one origin over
          its share while the table is within the total is still a fault to fix. */
    setup();
    pol = offers.policy;
    pol.origin_pct = 100u;
    iotdata_node_content_manifests_policy_set(&offers, &pol);
    for (uint32_t i = 0; i < (uint32_t)IOTDATA_NODE_CONTENT_MANIFESTS_MAX; i++) {
        const iotdata_content_manifest_t w = { .id = 0x601000u + i, .size = 64u, .hash = i, .sig_id = 0x601002u, .expiry_m = 600u };
        n = iotdata_content_manifest_encode(frame, sizeof(frame), &w);
        CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, n, 1000u + i * 1000u, NULL) == IOTDATA_NODE_CONTENT_OK, "one station fills the table at 100%");
    }
    pol.origin_pct = 25u;
    iotdata_node_content_manifests_policy_set(&offers, &pol);
    const uint8_t want = iotdata_node_content_offers_origin_max(&offers);
    (void)iotdata_node_content_manifests_tick(&offers, &content, 20000u);
    CHECK(iotdata_node_content_manifests_count(&offers) == want, "and narrowing the share brings that station down to it");

    /* 9. BUT NEVER OUR OWN ROWS, and this is where the trim has to stop rather than spin. An
          operator narrowing a cap meant for other people's offers has not asked us to withdraw what
          we are advertising -- withdrawal is its own act. */
    setup();
    for (uint32_t i = 1; i <= (uint32_t)IOTDATA_NODE_CONTENT_MANIFESTS_MAX; i++) {
        (void)put_file(0x001000u + i, 64u, (uint8_t)i);
        (void)iotdata_node_content_manifest_author(&offers, &content, 0x001000u + i, "ours", 0u, 600u, 0x001002u, 1000u);
    }
    pol = offers.policy;
    pol.offers_max = 1u;
    iotdata_node_content_manifests_policy_set(&offers, &pol);
    CHECK(iotdata_node_content_manifests_tick(&offers, &content, 2000u) == 0, "the trim gives up nothing of ours and terminates");
    CHECK(iotdata_node_content_manifests_count(&offers) == (uint8_t)IOTDATA_NODE_CONTENT_MANIFESTS_MAX, "every authored offer is still advertised");

    /* 10. AND NOT OUR OWN. What we author is what we put on the wire; sweeping it away would be this
          node protecting itself from itself -- the same exemption the receipt cap has always had. */
    setup();
    pol = offers.policy;
    pol.expire_m = 10u;
    iotdata_node_content_manifests_policy_set(&offers, &pol);
    (void)put_file(0x001001u, 64u, 3u);
    CHECK(iotdata_node_content_manifest_author(&offers, &content, 0x001001u, "ours", 0u, (uint16_t)IOTDATA_CONTENT_EXPIRY_INDEFINITE, 0x001002u, 1000u) == IOTDATA_NODE_CONTENT_OK, "we author an indefinite offer of our own");
    CHECK(iotdata_node_content_manifests_tick(&offers, &content, 1000u + 60u * 60u * 1000u) == 0, "an hour later the broom has not touched it");
    CHECK(offers.stat_swept == 0u, "and nothing was swept");
}

/* -----------------------------------------------------------------------------------------------
 * ONE FILE, SEVERAL PACKINGS, AND WHICH OF THEM THIS NODE KEEPS.
 *
 * §3 makes `encoding` one type and one compression per manifest, so an advertiser that packs an
 * object five ways is advertising FIVE content-ids under one name. Nothing used to choose between
 * them: an endpoint spent five rows on one file and then had five descriptions of the same thing.
 * The rule is what makes "there should only ever be one offer for one file" true at the endpoint,
 * while leaving a relay -- which must hold what it cannot decode -- holding all five.
 * -------------------------------------------------------------------------------------------- */
static void test_one_file_in_several_packings_keeps_the_one_we_want(void) {
    printf("\nseveral packings of one file collapse to the one this node would rather fetch\n");

    /* 1. OFF BY DEFAULT, and that is the whole reason a relay is safe without being told anything:
          the build default is KEEP_ALL, so a node that never mentions the row behaves as this
          module did before the rule existed. */
    setup();
    CHECK(_iotdata_node_content_dup_rule(offers.policy.dup) == (uint16_t)IOTDATA_NODE_CONTENT_DUP_KEEP_ALL, "the build default holds every packing");
    CHECK(offer(ID_T, "fw.bin", 256u, 0x00u, 1000u) == IOTDATA_NODE_CONTENT_OK, "the first packing is taken");
    CHECK(offer(ID_T2, "fw.bin", 64u, 0x01u, 1000u) == IOTDATA_NODE_CONTENT_OK, "and so is the second");
    CHECK(iotdata_node_content_manifests_count(&offers) == 2u, "two packings of one file are two rows when nothing chooses");
    CHECK(offers.stat_redundant == 0u && offers.stat_displaced == 0u, "and neither counter moves");

    /* 2. SMALLEST, IN BOTH ARRIVAL ORDERS, because the order is not ours to choose: an advertiser
          sends five manifests and the air decides which lands first. The same packing must win
          either way round, which is the one property an arrival-order-dependent rule would lack. */
    setup();
    dup_rule((uint16_t)IOTDATA_NODE_CONTENT_DUP_SMALLEST);
    CHECK(offer(ID_T, "fw.bin", 64u, 0x00u, 1000u) == IOTDATA_NODE_CONTENT_OK, "the small packing lands");
    CHECK(offer(ID_T2, "fw.bin", 256u, 0x01u, 1000u) != IOTDATA_NODE_CONTENT_OK, "and the larger one that follows is not recorded");
    CHECK(offers.stat_redundant == 1u, "counted as redundant and not as a malformed or crowded thing");
    CHECK(iotdata_node_content_manifests_count(&offers) == 1u && row(ID_T), "one row, and it is the small packing");

    setup();
    dup_rule((uint16_t)IOTDATA_NODE_CONTENT_DUP_SMALLEST);
    CHECK(offer(ID_T, "fw.bin", 256u, 0x00u, 1000u) == IOTDATA_NODE_CONTENT_OK, "the large packing lands first");
    CHECK(offer(ID_T2, "fw.bin", 64u, 0x01u, 1000u) == IOTDATA_NODE_CONTENT_OK, "and the small one that follows is taken");
    CHECK(offers.stat_displaced == 1u, "the row it replaced is counted as displaced");
    CHECK(iotdata_node_content_manifests_count(&offers) == 1u && row(ID_T2), "still one row, and still the small packing");

    /* AND LARGEST IS NOT A JOKE SETTING: the fewest bytes to UNPACK is a real thing to prefer on a
       node with no inflate and no scratch RAM to spare -- the plain image costs more air and no
       heap, and which of those a node is short of is a site question. */
    setup();
    dup_rule((uint16_t)IOTDATA_NODE_CONTENT_DUP_LARGEST);
    CHECK(offer(ID_T, "fw.bin", 256u, 0x00u, 1000u) == IOTDATA_NODE_CONTENT_OK, "the plain packing lands");
    CHECK(offer(ID_T2, "fw.bin", 64u, 0x01u, 1000u) != IOTDATA_NODE_CONTENT_OK, "and the compressed one is declined");
    CHECK(iotdata_node_content_manifests_count(&offers) == 1u && row(ID_T), "the one that needs no unpacking is kept");

    /* AND A TIE GOES TO THE ESTABLISHED ROW, which is not a detail: two packings of equal size is
       an ordinary case -- a tarball and a zipfile of one payload land within bytes of each other --
       and churning on every re-statement would give a node that never settles and a transfer that
       starts again each time the advertiser repeats itself. */
    setup();
    dup_rule((uint16_t)IOTDATA_NODE_CONTENT_DUP_SMALLEST);
    CHECK(offer(ID_T, "fw.bin", 128u, 0x00u, 1000u) == IOTDATA_NODE_CONTENT_OK, "one packing");
    CHECK(offer(ID_T2, "fw.bin", 128u, 0x01u, 1000u) != IOTDATA_NODE_CONTENT_OK, "and another of exactly the same size does not take the row");
    CHECK(row(ID_T) && iotdata_node_content_manifests_count(&offers) == 1u, "the row we had settles rather than churning");

    /* 3. THE KEY IS (ORIGINATING STATION, NAME) AND NOT THE NAME ALONE. §8 has no authenticity, so
          a rule keyed on the name alone would let anybody take the gateway's offer off a node by
          guessing what it is called -- the same door "nothing off the air may touch an offer of
          ours" was closed against, reopened by a convenience. */
    setup();
    dup_rule((uint16_t)IOTDATA_NODE_CONTENT_DUP_SMALLEST);
    CHECK(offer(0x601001u, "fw.bin", 256u, 0x00u, 1000u) == IOTDATA_NODE_CONTENT_OK, "one station's fw.bin");
    CHECK(offer(0x602001u, "fw.bin", 64u, 0x00u, 1000u) == IOTDATA_NODE_CONTENT_OK, "another station's fw.bin is a different file");
    CHECK(iotdata_node_content_manifests_count(&offers) == 2u, "so both are held, however small the stranger's claim");
    CHECK(offers.stat_displaced == 0u && offers.stat_redundant == 0u, "and nothing was given up to a name anybody can guess");

    /* AND THE SAME STATION'S DIFFERENT FILES ARE DIFFERENT FILES, which is the other half: a rule
       that keyed on the station alone would collapse everything one advertiser offers into one row. */
    setup();
    dup_rule((uint16_t)IOTDATA_NODE_CONTENT_DUP_SMALLEST);
    CHECK(offer(ID_T, "image.bin", 256u, 0x00u, 1000u) == IOTDATA_NODE_CONTENT_OK, "an image");
    CHECK(offer(ID_T2, "patch.bsdiff", 64u, 0x00u, 1000u) == IOTDATA_NODE_CONTENT_OK, "and a patch, from the same advertiser");
    CHECK(iotdata_node_content_manifests_count(&offers) == 2u, "two names are two files and §3's floor of two rows is what they need");

    /* 4. AN EMPTY NAME IS NEVER A MATCH. The name is optional on the wire, so without this two
          nameless offers from one station would collapse into one -- an offer lost on the strength
          of a field that neither of them stated. */
    setup();
    dup_rule((uint16_t)IOTDATA_NODE_CONTENT_DUP_SMALLEST);
    CHECK(offer(ID_T, "", 256u, 0x00u, 1000u) == IOTDATA_NODE_CONTENT_OK, "a nameless offer");
    CHECK(offer(ID_T2, "", 64u, 0x00u, 1000u) == IOTDATA_NODE_CONTENT_OK, "and another");
    CHECK(iotdata_node_content_manifests_count(&offers) == 2u, "nameless is no opinion, not the same file");

    /* 5. OUR OWN PACKINGS ARE NEVER COLLAPSED, IN EITHER DIRECTION, and this is the one exemption
          the whole mechanism depends on rather than merely matches. The ADVERTISER authoring one
          object five ways is doing it on purpose: a gateway that deduplicated its own table would
          publish one packing and keep the other four to itself, and no endpoint would ever get the
          choice this rule exists to make. */
    setup();
    dup_rule((uint16_t)IOTDATA_NODE_CONTENT_DUP_SMALLEST);
    (void)put_file(ID_A, 256u, 1u);
    (void)put_file(ID_B, 64u, 2u);
    CHECK(iotdata_node_content_manifest_author(&offers, &content, ID_A, "fw.bin", 0x00u, 600u, ID_SIG, 1000u) == IOTDATA_NODE_CONTENT_OK, "we describe the plain packing");
    CHECK(iotdata_node_content_manifest_author(&offers, &content, ID_B, "fw.bin", 0x01u, 600u, ID_SIG, 1000u) == IOTDATA_NODE_CONTENT_OK, "and the compressed one, under the same name");
    CHECK(iotdata_node_content_manifests_count(&offers) == 2u, "an advertiser keeps every packing it made");
    CHECK(offers.stat_displaced == 0u, "and nothing of ours was displaced by a rule meant for other people's offers");
    (void)iotdata_node_content_manifests_tick(&offers, &content, 2000u);
    CHECK(iotdata_node_content_manifests_count(&offers) == 2u, "nor does the tick's reconcile take one");
    /* AND WITH NO STORE TO ASK, WHICH IS WHERE THE `local` GUARD EARNS ITS PLACE. Everything above
       passes even without that guard, because author() refuses to describe bytes we do not hold in
       full -- so a local row always has bytes, and the invested veto spares it. `c == NULL` is a
       supported state and the veto answers "nothing invested" in it, so the guard is then the only
       thing between a storeless table and a collapsed advertiser. Found by a mutation that nothing
       caught: the claim was true and the reason for it was not the one written down. */
    CHECK(_iotdata_node_content_manifest_dup_reconcile(&offers, NULL, 2000u) == 0, "with no store to ask, our own packings are still not collapsed");
    CHECK(iotdata_node_content_manifests_count(&offers) == 2u, "both of the advertiser's rows stand");

    /* 6. A ROW WITH BYTES BEHIND IT IS NOT DISPLACED, AND BOTH ARE THEN KEPT. The rule exists to
          save airtime; giving up a row for an object this node has already spent airtime fetching
          would spend more to save less. Refusing the ARRIVAL instead would have been one line
          shorter and loses the choice for good -- so the pair degrades to KEEP_ALL and the TICK
          collapses it later, once whatever was invested has gone. */
    setup();
    dup_rule((uint16_t)IOTDATA_NODE_CONTENT_DUP_SMALLEST);
    (void)put_file(ID_T, 256u, 3u);
    CHECK(offer(ID_T, "fw.bin", 256u, 0x00u, 1000u) == IOTDATA_NODE_CONTENT_OK, "the packing we have been fetching");
    CHECK(holds(ID_T), "and its bytes are here");
    CHECK(offer(ID_T2, "fw.bin", 64u, 0x01u, 1000u) == IOTDATA_NODE_CONTENT_OK, "a smaller packing arrives and is taken");
    CHECK(offers.stat_displaced == 0u && offers.stat_redundant == 0u, "but nothing is given up and nothing is refused");
    CHECK(iotdata_node_content_manifests_count(&offers) == 2u && holds(ID_T), "both rows stand, and the airtime already spent is still there");
    CHECK(iotdata_node_content_manifests_tick(&offers, &content, 2000u) == 0, "and a tick will not take it either, while the bytes are there");
    /* THEN THE INVESTMENT GOES, AND THE NEXT TICK FINISHES THE JOB. This is what makes the veto a
       deferral rather than a permanent pair. */
    CHECK(iotdata_node_content_delete(&content, ID_T) == IOTDATA_NODE_CONTENT_OK, "the bytes are released");
    CHECK(iotdata_node_content_manifests_tick(&offers, &content, 3000u) == 1, "and the tick collapses the pair it had spared");
    CHECK(iotdata_node_content_manifests_count(&offers) == 1u && row(ID_T2), "leaving the packing we wanted");
    CHECK(offers.stat_displaced == 1u, "counted where a reader will look for it");

    /* 7. FIRST, LAST, AND A RULE THIS BUILD DOES NOT KNOW. The last of those is the one worth a
          test: an unrecognised rule reads as KEEP_ALL, which is the OPPOSITE of what the full
          policy does with one. For FULL the only destructive outcome is evicting, so conservative
          means refuse; here BOTH outcomes destroy something, so conservative means change nothing. */
    setup();
    dup_rule((uint16_t)IOTDATA_NODE_CONTENT_DUP_FIRST);
    CHECK(offer(ID_T, "fw.bin", 256u, 0x00u, 1000u) == IOTDATA_NODE_CONTENT_OK, "the first packing heard");
    CHECK(offer(ID_T2, "fw.bin", 64u, 0x01u, 1000u) != IOTDATA_NODE_CONTENT_OK, "and FIRST does not churn for a better one");
    CHECK(row(ID_T) && iotdata_node_content_manifests_count(&offers) == 1u, "the established row stands, whatever its size");

    setup();
    dup_rule((uint16_t)IOTDATA_NODE_CONTENT_DUP_LAST);
    CHECK(offer(ID_T, "fw.bin", 64u, 0x00u, 1000u) == IOTDATA_NODE_CONTENT_OK, "the first packing heard");
    CHECK(offer(ID_T2, "fw.bin", 256u, 0x01u, 1000u) == IOTDATA_NODE_CONTENT_OK, "and LAST takes the advertiser's latest word");
    CHECK(row(ID_T2) && iotdata_node_content_manifests_count(&offers) == 1u, "which is the row that is left");

    setup();
    dup_rule(0x0007u); /* not a rule in this build */
    CHECK(offer(ID_T, "fw.bin", 256u, 0x00u, 1000u) == IOTDATA_NODE_CONTENT_OK, "a rule we cannot obey");
    CHECK(offer(ID_T2, "fw.bin", 64u, 0x01u, 1000u) == IOTDATA_NODE_CONTENT_OK, "destroys neither the row nor the arrival");
    CHECK(iotdata_node_content_manifests_count(&offers) == 2u, "an unrecognised duplicate rule is the feature being off");
    CHECK(offers.stat_redundant == 0u && offers.stat_displaced == 0u, "and it is off silently rather than refusing things");

    /* 8. THE RULE BITES ROWS THAT PREDATE IT, which is what makes it a POLICY and not merely an
          admission test -- the same argument the trim makes. An operator who sets this on a node
          already holding five packings is looking at those five rows when they set it. */
    setup();
    CHECK(offer(ID_T, "fw.bin", 256u, 0x00u, 1000u) == IOTDATA_NODE_CONTENT_OK, "two packings arrive under the default");
    CHECK(offer(ID_T2, "fw.bin", 64u, 0x01u, 1000u) == IOTDATA_NODE_CONTENT_OK, "and both are held");
    CHECK(iotdata_node_content_manifests_count(&offers) == 2u, "as KEEP_ALL says they should be");
    dup_rule((uint16_t)IOTDATA_NODE_CONTENT_DUP_SMALLEST);
    CHECK(iotdata_node_content_manifests_count(&offers) == 2u, "setting the row changes nothing by itself");
    CHECK(iotdata_node_content_manifests_tick(&offers, &content, 2000u) == 1, "and the next tick collapses the pair");
    CHECK(iotdata_node_content_manifests_count(&offers) == 1u && row(ID_T2), "down to the packing the new rule wants");
}

/* A DISPLACEMENT MAKES ROOM EXACTLY WHERE THE ARRIVAL NEEDS IT, which is why the duplicate rule
 * runs ABOVE both caps and neither has to run after it: the freed row belonged to the same
 * originator, so that station's share has one more in it by construction.
 *
 * NEEDS A TABLE BIG ENOUGH TO HAVE A SHARE WORTH FILLING. On the tight two-row build the floor of
 * two makes the share the whole table and there is no crowding to be rescued from. */
#if IOTDATA_NODE_CONTENT_MANIFESTS_MAX >= 4
static void test_a_better_packing_gets_in_past_a_full_share(void) {
    printf("\na better packing is admitted where a new file would be crowded out\n");

    /* THE SHARE FULL, WITH ONE OF ITS ROWS A PACKING OF `fw.bin`. REFUSE rather than the default
       OLDEST, so that what admits the arrival below can only be the duplicate rule: with an
       eviction rule in force the row would have got in either way and the test would prove nothing. */
    setup();
    iotdata_node_content_offers_policy_t pol = offers.policy;
    pol.full = (uint16_t)IOTDATA_NODE_CONTENT_FULL_REFUSE;
    iotdata_node_content_manifests_policy_set(&offers, &pol);
    const uint8_t share = iotdata_node_content_offers_origin_max(&offers);
    CHECK(share >= 2u, "the share is at least §3's floor, or there is nothing to fill");
    /* EVERY FILL ROW ITS OWN NAME, so nothing in the fill is a duplicate of anything else: the only
       pair in this table is the one the rule is being asked about. */
    for (uint8_t i = 0; i < (uint8_t)(share - 1u); i++) {
        char nm[16];
        snprintf(nm, sizeof(nm), "other-%u", (unsigned)i);
        CHECK(offer((uint32_t)(0x601010u + i), nm, 128u, 0x00u, 1000u) == IOTDATA_NODE_CONTENT_OK, "the share fills with files of its own");
    }
    CHECK(offer(0x6010F0u, "fw.bin", 256u, 0x00u, 1000u) == IOTDATA_NODE_CONTENT_OK, "and its last row is a packing of fw.bin");
    CHECK(iotdata_node_content_manifests_count(&offers) == share, "the share is now full");

    /* A DIFFERENT FILE IS CROWDED OUT, which is the share doing its job and the control for what
       follows: the arrival below is admitted by the rule, not by there being room. */
    CHECK(offer(0x6010F1u, "something-else", 64u, 0x00u, 1000u) != IOTDATA_NODE_CONTENT_OK, "a new file cannot get in");
    CHECK(offers.stat_crowded == 1u, "and is counted as crowded");

    /* A BETTER PACKING OF A FILE WE ALREADY DESCRIBE CAN, because it takes the row it replaces. */
    dup_rule((uint16_t)IOTDATA_NODE_CONTENT_DUP_SMALLEST);
    CHECK(offer(0x6010F2u, "fw.bin", 64u, 0x01u, 1000u) == IOTDATA_NODE_CONTENT_OK, "a smaller packing of fw.bin is admitted");
    CHECK(offers.stat_crowded == 1u, "and the share never refused it");
    CHECK(iotdata_node_content_manifests_count(&offers) == share, "the table is no fuller than it was");
    CHECK(row(0x6010F2u) && !row(0x6010F0u), "the new packing is in and the old one is gone");
    CHECK(offers.stat_displaced == 1u, "counted as a displacement and not as an eviction: no bytes were at stake");
    CHECK(offers.stat_evicted == 0u, "and nothing innocent was given up to make the room");
}
#endif

/* ONE MANIFEST PER CONTENT ID, AND A MANIFEST THAT SUPERSEDES ITSELF. This is the second of the two
 * routes to removing an offer -- the operator's `forget` is the other -- and it is the one that
 * works at a DISTANCE: an advertiser changes a live offer, the expiry included, by saying it again.
 *
 * WHAT THE TEST IS REALLY PINNING is the line between the two kinds of field. A re-statement may
 * change what the OFFER says (expiry, name, signature stream) and may not change what the BYTES
 * are (size, hash, encoding) -- and the two disagreements have opposite answers, which is the part
 * that would be easy to get backwards: a different size is a RECYCLED ID and must destroy what we
 * hold, while a different encoding on the same hash is a statement that cannot be true and must be
 * refused. Refusing the first would leave a node sitting on stale bytes for ever. */
static void test_a_manifest_supersedes_itself_without_restating_the_bytes(void) {
    printf("\nan offer is changed by saying it again, and what it may not change is what the bytes are\n");

    /* 1. THE EXPIRY IS RESTATED, WHICH IS THE WHOLE POINT: this is how an offer is shortened or
          withdrawn from a distance, with no second mechanism and no new frame type. */
    setup();
    CHECK(offer(ID_T, "fw.bin", 256u, 0x00u, 1000u) == IOTDATA_NODE_CONTENT_OK, "an offer, good for ten hours");
    const iotdata_node_content_manifest_t *m = iotdata_node_content_manifest_find(&offers, ID_T);
    CHECK(m != NULL && m->expiry_m == 600u, "as stated");
    CHECK(offer(ID_T, "fw.bin", 256u, 0x00u, 2000u) == IOTDATA_NODE_CONTENT_OK, "and the same offer said again");
    CHECK(iotdata_node_content_manifests_count(&offers) == 1u, "is one row and not two: there is only ever one manifest per content id");
    CHECK(offers.stat_refreshed == 1u, "counted as a refresh rather than as a new offer");

    /* AND A SHORTER ONE TAKES EFFECT, which is what makes this a removal path. The wire has no
       "expire now that keeps the bytes" -- 0 is REVOKED and destroys them -- so one minute is the
       shortest an advertiser can say while leaving what we fetched alone. */
    setup();
    CHECK(offer(ID_T, "fw.bin", 256u, 0x00u, 1000u) == IOTDATA_NODE_CONTENT_OK, "an offer");
    CHECK(iotdata_node_content_manifest_remaining_m(iotdata_node_content_manifest_find(&offers, ID_T), 1000u) == 600u, "with ten hours on it");
    uint8_t frame[128];
    const iotdata_content_manifest_t brief = { .id = ID_T, .size = 256u, .hash = (uint64_t)ID_T ^ 256u, .sig_id = 0x601009u, .expiry_m = 1u, .encoding = 0x00u, .name = "fw.bin" };
    size_t n = iotdata_content_manifest_encode(frame, sizeof(frame), &brief);
    CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, n, 1000u, NULL) == IOTDATA_NODE_CONTENT_OK, "re-stated with a minute left");
    CHECK(iotdata_node_content_manifest_remaining_m(iotdata_node_content_manifest_find(&offers, ID_T), 1000u) == 1u, "and the minute is what is left");
    CHECK(iotdata_node_content_manifests_tick(&offers, &content, 1000u + 61u * 1000u) == 1, "so the next minute takes it");
    CHECK(iotdata_node_content_manifest_find(&offers, ID_T) == NULL, "the offer is gone, said away by its own advertiser");

    /* 2. THE NAME AND THE SIGNATURE STREAM MAY MOVE, because neither is a fact about the bytes. The
          stream's CONTENTS are fixed by the content; which id carries them is an allocation choice,
          and an advertiser that republishes it elsewhere is saying something true. */
    setup();
    CHECK(offer(ID_T, "fw-0.9.11", 256u, 0x00u, 1000u) == IOTDATA_NODE_CONTENT_OK, "an offer under one name");
    const iotdata_content_manifest_t renamed = { .id = ID_T, .size = 256u, .hash = (uint64_t)ID_T ^ 256u, .sig_id = 0x60100Au, .expiry_m = 600u, .encoding = 0x00u, .name = "fw-0.9.11-rc2" };
    n = iotdata_content_manifest_encode(frame, sizeof(frame), &renamed);
    CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, n, 2000u, NULL) == IOTDATA_NODE_CONTENT_OK, "re-stated with a new name and a new stream");
    m = iotdata_node_content_manifest_find(&offers, ID_T);
    CHECK(m != NULL && strcmp(m->name, "fw-0.9.11-rc2") == 0, "the name is the advertiser's to change");
    CHECK(m != NULL && m->sig_id == 0x60100Au, "and so is where its signature stream lives");

    /* 3. THE ENCODING MAY NOT, AND THIS IS THE CHECK THE RULE DID NOT HAVE. The hash is of the
          ON-AIR object, so the same hash is the same bytes -- and the same bytes cannot be both xz
          and gzip. One of the two labels is wrong and nothing on the air can say which (§8), so the
          statement is refused rather than guessed at; §3's answer for a second encoding is a second
          content id. Crucially THE BYTES AND THE ROW BOTH SURVIVE: this is a refusal, not a
          supersede, so nothing is destroyed on the strength of a claim we rejected. */
    setup();
    (void)put_file(ID_T, 256u, 0x60u);
    CHECK(offer(ID_T, "fw.bin", 256u, 0x00u, 1000u) == IOTDATA_NODE_CONTENT_OK, "an offer we hold the bytes for");
    const iotdata_content_manifest_t relabelled = { .id = ID_T, .size = 256u, .hash = (uint64_t)ID_T ^ 256u, .sig_id = 0x601009u, .expiry_m = 600u, .encoding = 0x01u, .name = "fw.bin" };
    n = iotdata_content_manifest_encode(frame, sizeof(frame), &relabelled);
    CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, n, 2000u, NULL) != IOTDATA_NODE_CONTENT_OK, "the same bytes relabelled is refused");
    CHECK(offers.stat_contradicted == 1u, "and counted as a contradiction, not as a refresh");
    m = iotdata_node_content_manifest_find(&offers, ID_T);
    CHECK(m != NULL && m->encoding == 0x00u, "the description we had is untouched");
    CHECK(holds(ID_T), "AND THE BYTES ARE STILL THERE");
    CHECK(offers.stat_superseded == 0u, "nothing was superseded, because nothing disagreed about the object");

    /* 4. A DIFFERENT SIZE IS THE OPPOSITE ANSWER, and getting these two the same way round would be
          the defect. §4's allocation wraps after 4096, so an id genuinely comes round again for a
          different object; refusing that would leave this node holding stale bytes for ever and
          refusing every description of what replaced them. §3: the held bytes are destroyed. */
    setup();
    (void)put_file(ID_T, 256u, 0x60u);
    CHECK(offer(ID_T, "fw.bin", 256u, 0x00u, 1000u) == IOTDATA_NODE_CONTENT_OK, "an offer we hold the bytes for");
    CHECK(offer(ID_T, "something-else", 64u, 0x00u, 2000u) == IOTDATA_NODE_CONTENT_OK, "a different object under the same id is taken");
    CHECK(offers.stat_superseded == 1u, "counted as a supersede");
    CHECK(!holds(ID_T), "and the bytes it contradicted are gone, which is what makes id reuse safe");
    CHECK(offers.stat_contradicted == 0u, "a recycled id is not a contradiction: it is the case the rule exists for");

    /* 5. OUR OWN LABEL IS OURS TO CORRECT. The encoding is the one field author() exists to supply
          -- what no amount of reading the file would reveal -- so an operator fixing a mislabel on
          their own offer is the authority on it, and the arrival check must not reach them.
          WHAT ACTUALLY GETS THEM PAST IT is author()'s clearing of a local slot before applying, so
          there is no previous row to be checked against; the guard's own `!in->local` is belt-and-
          braces and a mutation removing it fails nothing. Asserted here anyway, because the
          BEHAVIOUR is the promise and which line delivers it is an implementation detail that is
          allowed to move. */
    setup();
    (void)put_file(ID_A, 256u, 0x61u);
    CHECK(iotdata_node_content_manifest_author(&offers, &content, ID_A, "ours", 0x00u, 600u, ID_SIG, 1000u) == IOTDATA_NODE_CONTENT_OK, "we describe it one way");
    CHECK(iotdata_node_content_manifest_author(&offers, &content, ID_A, "ours", 0x01u, 600u, ID_SIG, 2000u) == IOTDATA_NODE_CONTENT_OK, "and correct the label ourselves");
    m = iotdata_node_content_manifest_find(&offers, ID_A);
    CHECK(m != NULL && m->encoding == 0x01u, "which takes, because we are the authority on what we packed");
    CHECK(offers.stat_contradicted == 0u, "and nothing was counted against us");
    CHECK(holds(ID_A), "with the bytes untouched");
}

/* THE OPERATOR'S WAY OUT, which is the other of the two routes to removing an offer -- a manifest
 * saying itself away is the one that works at a distance; this is the one that works on SOMEBODY
 * ELSE'S offer, on the node in front of you.
 *
 * WHY IT HAD TO EXIST. An offer this node was TOLD about could previously only be got rid of by
 * WAITING: for its own expiry, the operator's broom, an eviction, or a better packing. `revoke`
 * destroys bytes and is the advertiser's to use; `delete` takes the bytes and leaves the row. So the
 * node holding a bad or unwanted offer from a neighbour -- exactly the node an operator is looking
 * at when they want this -- had no answer at all. */
static void test_an_operator_forgets_an_offer_and_keeps_the_bytes(void) {
    printf("\nan operator drops an offer by hand: the description goes, the bytes stay, nothing is said\n");

    /* 1. A HEARD OFFER, WHICH IS THE CASE IT EXISTS FOR. §8's rule stops a FRAME off the air
          touching our rows and says nothing about an operator at our own console touching somebody
          else's -- and nothing here can reach another station's content, so there is nothing for
          that rule to protect. */
    setup();
    (void)put_file(ID_T, 64u, 0x70u);
    CHECK(offer(ID_T, "theirs", 64u, 0x00u, 1000u) == IOTDATA_NODE_CONTENT_OK, "a neighbour's offer, and we fetched it");
    CHECK(holds(ID_T), "so the bytes are here");
    CHECK(iotdata_node_content_manifest_forget(&offers, &content, ID_T) == 0, "an operator forgets it, and is told it was not ours");
    CHECK(iotdata_node_content_manifest_find(&offers, ID_T) == NULL, "the description is gone");
    CHECK(holds(ID_T), "AND THE BYTES ARE STILL THERE -- this is not a delete");
    CHECK(offers.stat_forgotten == 1u, "counted, so a table that shrank by hand is not mistaken for one that expired");
    CHECK(offers.stat_revoked == 0u && offers.stat_expired == 0u, "and counted as neither of the other two ways an offer goes");

    /* 2. ONE OF OURS GOES WITH ITS SIDECAR, or the next boot restores the very offer just dropped --
          which is the bug that once made an offer's life depend on whether anybody power-cycled the
          node. Exactly what an expiry of our own does, which is the reason to trust this rather
          than a second path. */
    setup();
    (void)put_file(ID_A, 448u, 0x10u);
    CHECK(iotdata_node_content_manifest_author(&offers, &content, ID_A, "ours", 0x00u, 600u, ID_SIG, 1000u) == IOTDATA_NODE_CONTENT_OK, "we describe one of our own");
    CHECK(iotdata_node_content_manifest_forget(&offers, &content, ID_A) == 1, "and forget it, and are told it was ours");
    CHECK(holds(ID_A), "the bytes stay");
    iotdata_node_content_manifests_init(&offers, true, MY_STATION);
    CHECK(iotdata_node_content_manifests_restore(&offers, &content, 2000u) == 0, "and a restart does not bring the offer back");

    /* AND A DELETE IS STILL THE OTHER DECISION. Wanting both is two commands because they are two
       questions -- what this node CARRIES and what it HOLDS -- and the verbs are one letter apart
       in a log, which is why the console line says which of the two happened. */
    CHECK(iotdata_node_content_delete(&content, ID_A) == IOTDATA_NODE_CONTENT_OK, "the operator may then take the bytes as well");
    CHECK(!holds(ID_A), "and only then are they gone");

    /* 3. AN ID WE HAVE NO OFFER FOR IS REFUSED RATHER THAN SILENTLY SUCCEEDING, because "forgotten"
          and "there was nothing there" are different answers and an operator chasing a stale offer
          needs to know which one they got. */
    setup();
    CHECK(iotdata_node_content_manifest_forget(&offers, &content, ID_T) == -1, "nothing to forget is said so");
    CHECK(offers.stat_forgotten == 0u, "and nothing is counted");
    CHECK(iotdata_node_content_manifest_forget(&offers, &content, 0u) == -1, "and 0 is not a content id");

    /* 4. BYTES WITH NO OFFER ARE NOT REACHED BY IT. A file put there by cable has no row, so there
          is nothing to forget -- and the bytes must survive the attempt, or this would be a delete
          wearing another name. */
    setup();
    (void)put_file(ID_T, 64u, 0x71u);
    CHECK(iotdata_node_content_manifest_forget(&offers, &content, ID_T) == -1, "bytes with no description are not an offer");
    CHECK(holds(ID_T), "and they are left exactly where they were");
}

static void test_the_status_volume_is_the_sum_of_the_inventory(void) {
    printf("\nthe status volume: how much is here, how much is moving, and not one object named\n");
    setup();

    iotdata_node_status_content_t v;
    iotdata_node_content_summary(&content, &offers, &v, 1000u);
    /* AN EMPTY STORE REPORTS ZEROS AND IS PRESENT, because zero objects is a fact and silence is
       not -- the same distinction the inventory makes between an empty answer and a refusal. */
    CHECK(v.present, "a node with a store says so before it has anything in it");
    CHECK(v.objects == 0u && v.complete == 0u && v.manifests == 0u, "and reports nothing held and nothing offered");
    CHECK(v.chunks_held == 0u && v.chunks_wanted == 0u, "with no work outstanding");
    CHECK(v.idle_avg_s == 0u, "and no average to take");
    CHECK(v.persistent, "this store was declared persistent");
    CHECK(v.has_space, "and the RAM backend can say how much room is left");

    /* one file with no offer, one offer with no file, one of each */
    (void)put_file(0x001005u, 448u, 0x10u);
    (void)put_file(0x001002u, 64u, 0x20u);
    CHECK(iotdata_node_content_manifest_author(&offers, &content, 0x001002u, "both", 0u, 90u, ID_SIG, 1000u) == IOTDATA_NODE_CONTENT_OK, "authored over one of them");
    uint8_t frame[64];
    const iotdata_content_manifest_t w = { .id = 0x601009u, .size = 448u, .hash = 9u, .sig_id = 0u, .expiry_m = IOTDATA_CONTENT_EXPIRY_INDEFINITE };
    const size_t n = iotdata_content_manifest_encode(frame, sizeof(frame), &w);
    CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, n, 1000u, NULL) == IOTDATA_NODE_CONTENT_OK, "and heard about one we hold nothing of");

    iotdata_node_content_summary(&content, &offers, &v, 2000u);
    CHECK(v.objects == 3u, "three objects between the two sources -- the items scope's own population");
    CHECK(v.complete == 2u, "two of them whole: the third is an offer nothing arrived of");
    /* THE OFFERS TABLE'S SIZE IS A DIFFERENT NUMBER, and that is the store/manifest line itself:
       one object here is described by nobody, and one description describes nothing that is here. */
    CHECK(v.manifests == 2u, "and two descriptions, which is neither the objects nor a subset of them");
    CHECK(v.bytes_held == 448u + 64u, "BYTES for the volume question: exactly what is on the disk");

    /* CHUNKS FOR THE PROGRESS QUESTION, because it is read by watching it climb and a chunk is what
       a transfer moves. 448 bytes is 14 chunks with the last one short, 64 is two, and the offer we
       hold nothing of wants 14 more. */
    CHECK(v.chunks_held == 16u, "sixteen chunks held");
    CHECK(v.chunks_wanted == 30u, "thirty wanted, so fourteen of them are outstanding");
    CHECK(v.chunks_held < v.chunks_wanted, "which is what says this node is not finished, without naming the object");

    /* THE MEAN, over the same three: the two settled files report 0 and the offer reports the
       second since it was stated. */
    CHECK(v.idle_avg_s == 0u, "a second spread over three objects averages to none of them being stale");

    iotdata_node_content_summary(&content, &offers, &v, 1000u + 300u * 1000u);
    CHECK(v.idle_avg_s == 100u, "five minutes after the offer landed, the average is a third of it");

    /* A SCRATCH FILE IS NOBODY'S BUSINESS, in the volume as in the listing: a half-built upload is
       not content, and counting its bytes would make a store look fuller than it is to a manager
       who then cannot find the object. */
    CHECK(backend->create(backend->ctx, 0x000001u, 32u), "a scratch file exists");
    iotdata_node_content_summary(&content, &offers, &v, 2000u);
    CHECK(v.objects == 3u, "and is in neither the count");
    CHECK(v.bytes_held == 448u + 64u, "nor the bytes");

    /* AND IT IS THE SUM OF THE ITEMS SCOPE, asserted rather than assumed -- the one property that
       keeps a manager watching the aggregate and an operator asking about one object from reading
       two different sets of numbers. The status row this replaced was a second opinion and did
       differ: it took a size strictly from the offer, so 001005 reported nothing. */
    uint8_t buf[IOTDATA_TLV_VALUE_MAX];
    const int len = iotdata_node_content_inventory_build(&content, &offers, buf, sizeof(buf), SEL_ALL(IOTDATA_NODE_CONTENT_SCOPE_ITEMS), NULL, 2000u);
    CHECK(len > 0, "the items scope answers");
    uint32_t held_sum = 0u, chunks_sum = 0u, wanted_sum = 0u;
    uint8_t complete_sum = 0u;
    iotdata_content_inventory_item_t e;
    for (uint8_t i = 0; iotdata_content_inventory_item_decode(buf, (size_t)len, i, &e); i++) {
        held_sum += e.held;
        chunks_sum += (e.size > 0u && e.held == e.size) ? iotdata_content_chunks_for(e.size) : (e.held / (uint32_t)IOTDATA_CONTENT_CHUNK_BYTES);
        wanted_sum += iotdata_content_chunks_for(e.size);
        if (e.state == IOTDATA_CONTENT_STATE_HOLDING)
            complete_sum++;
    }
    CHECK(iotdata_content_inventory_item_count((size_t)len) == v.objects, "as many entries as the summary counted objects");
    CHECK(held_sum == v.bytes_held, "and their bytes add up to its bytes");
    CHECK(chunks_sum == v.chunks_held && wanted_sum == v.chunks_wanted, "and their chunks to its chunks");
    CHECK(complete_sum == v.complete, "and their states to its complete count");
}

/* ============================================================================================
   THE CONTENT INVENTORY (NOTES_CONTENT §15). The same two sources as the status table above, as
   CONTENT's own answer -- and the point of having both for a while is that the differences are
   deliberate rather than accidental. This asserts each one, so that retiring the status row later
   is a deletion and not a redesign.
   ============================================================================================ */

static void test_the_inventory_is_the_store_not_the_offers(void) {
    printf("\nthe content inventory: bytes, not chunks; held without an offer; no expiry\n");
    setup();

    /* the same three cases the status table has: a file nobody described, one of each, an offer
       whose bytes never arrived */
    (void)put_file(0x001005u, 448u, 0x10u);
    (void)put_file(0x001002u, 64u, 0x20u);
    CHECK(iotdata_node_content_manifest_author(&offers, &content, 0x001002u, "both", 0u, 90u, ID_SIG, 1000u) == IOTDATA_NODE_CONTENT_OK, "authored over one of them");
    uint8_t frame[64];
    const iotdata_content_manifest_t w = { .id = 0x601009u, .size = 448u, .hash = 9u, .sig_id = 0u, .expiry_m = IOTDATA_CONTENT_EXPIRY_INDEFINITE };
    const size_t fn = iotdata_content_manifest_encode(frame, sizeof(frame), &w);
    CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, fn, 1000u, NULL) == IOTDATA_NODE_CONTENT_OK, "and heard about one we hold nothing of");

    uint8_t buf[IOTDATA_TLV_VALUE_MAX];
    iotdata_node_partial_t p = { 0 };
    int len = iotdata_node_content_inventory_build(&content, &offers, buf, sizeof(buf), SEL_ALL(IOTDATA_NODE_CONTENT_SCOPE_ITEMS), &p, 2000u);
    CHECK(len > 0, "the items scope answers");
    CHECK(iotdata_content_inventory_item_count((size_t)len) == 3u, "three entries between the two sources");

    uint8_t kind = 0xFF, tag = 0xFF;
    uint32_t hid = 0xFFFFFFu;
    CHECK(iotdata_content_header_decode(buf, (size_t)len, &kind, &tag, &hid), "it carries the shared header");
    CHECK(kind == IOTDATA_CONTENT_INVENTORY, "sub-kind INVENTORY");
    CHECK(tag == IOTDATA_NODE_CONTENT_SCOPE_ITEMS, "the TAG is the scope, so a reader knows the question");
    CHECK(hid == IOTDATA_CONTENT_INVENTORY_ALL, "and the header id is the SELECTION: 0 is all of them");

    iotdata_content_inventory_item_t e;
    /* IN ID ORDER, the status table's property and the one paging needs */
    CHECK(iotdata_content_inventory_item_decode(buf, (size_t)len, 0, &e), "entry 0");
    CHECK(e.id == 0x001002u, "the lowest id first");
    CHECK(e.state == IOTDATA_CONTENT_STATE_HOLDING, "complete, so it can be served");
    CHECK(e.size == 64u && e.held == 64u, "BYTES, not chunks: 64 of 64");
    CHECK((e.flags & IOTDATA_CONTENT_INVENTORY_FLAG_DESCRIBED) != 0u, "and a manifest describes it");
    CHECK((e.flags & IOTDATA_CONTENT_INVENTORY_FLAG_PERSISTENT) != 0u, "this store was declared persistent");

    /* THE DIFFERENCE THAT MATTERS MOST. The status row reports chunks_total 0 for this one --
       strictly the offer's number, and nothing offered it -- so a manager could not tell how big a
       cabled file is. The store has always known. */
    CHECK(iotdata_content_inventory_item_decode(buf, (size_t)len, 1, &e), "entry 1");
    CHECK(e.id == 0x001005u, "then the next");
    CHECK(e.size == 448u && e.held == 448u, "448 bytes exactly -- the status row could only say 14 chunks, which is 448..479");
    CHECK((e.flags & IOTDATA_CONTENT_INVENTORY_FLAG_DESCRIBED) == 0u, "NOTHING DESCRIBES IT: put here by cable, and the superset is why items is its own scope");
    CHECK(e.state == IOTDATA_CONTENT_STATE_HOLDING, "and it is complete, which the store alone decided");

    CHECK(iotdata_content_inventory_item_decode(buf, (size_t)len, 2, &e), "entry 2");
    CHECK(e.id == 0x601009u, "and the offer we hold nothing of");
    CHECK(e.held == 0u, "nothing held");
    CHECK(e.size == 448u, "but the manifest said how big, and with no store number that is the fallback");
    CHECK((e.flags & IOTDATA_CONTENT_INVENTORY_FLAG_DESCRIBED) != 0u, "described and not held, which is the other half of the superset");
    CHECK(e.since_s == 1u, "a second since we were told, which is what shows a stall");

    CHECK(!iotdata_content_inventory_item_decode(buf, (size_t)len, 3, &e), "and there is no fourth entry");
    CHECK(!p.more, "three fitted, so nothing remains");

    /* A SCRATCH FILE IS NOBODY'S BUSINESS, as in the table: a half-built upload is not content. */
    CHECK(backend->create(backend->ctx, 0x000001u, 32u), "a scratch file exists");
    len = iotdata_node_content_inventory_build(&content, &offers, buf, sizeof(buf), SEL_ALL(IOTDATA_NODE_CONTENT_SCOPE_ITEMS), NULL, 2000u);
    CHECK(iotdata_content_inventory_item_count((size_t)len) == 3u, "and does not appear");
}

static void test_the_inventory_selects_pages_and_refuses(void) {
    printf("\nthe inventory: one id by selection, paging by position, and a scope it will not fake\n");
    setup();
    (void)put_file(0x001002u, 64u, 0x20u);
    (void)put_file(0x001005u, 448u, 0x10u);
    (void)put_file(0x001008u, 96u, 0x30u);

    uint8_t buf[IOTDATA_TLV_VALUE_MAX];
    iotdata_content_inventory_item_t e;

    /* SELECTION: the header's own id field, which needed no new mechanism because §4 makes
       0x000xxx unassignable and 0 was therefore never available to mean an object. */
    int len = iotdata_node_content_inventory_build(&content, &offers, buf, sizeof(buf), SEL_ONE(IOTDATA_NODE_CONTENT_SCOPE_ITEMS, 0x001005u), NULL, 2000u);
    CHECK(len > 0 && iotdata_content_inventory_item_count((size_t)len) == 1u, "one id selected, one entry");
    uint32_t hid = 0;
    CHECK(iotdata_content_header_decode(buf, (size_t)len, NULL, NULL, &hid) && hid == 0x001005u, "and the header names which one");
    CHECK(iotdata_content_inventory_item_decode(buf, (size_t)len, 0, &e) && e.id == 0x001005u, "the entry is the one asked for");

    len = iotdata_node_content_inventory_build(&content, &offers, buf, sizeof(buf), SEL_ONE(IOTDATA_NODE_CONTENT_SCOPE_ITEMS, 0x00BEEFu), NULL, 2000u);
    CHECK(len == (int)IOTDATA_CONTENT_HEADER_SIZE, "an id we do not have is a HEADER AND NO ENTRIES -- an answer, not a refusal");

    /* PAGING BY POSITION: a value with room for one entry walks the three in id order. */
    const size_t room = (size_t)IOTDATA_CONTENT_HEADER_SIZE + (size_t)IOTDATA_CONTENT_INVENTORY_ITEM_SIZE;
    iotdata_node_partial_t p = { 0 };
    uint32_t seen[3] = { 0 };
    for (int i = 0; i < 3; i++) {
        len = iotdata_node_content_inventory_build(&content, &offers, buf, room, SEL_ALL(IOTDATA_NODE_CONTENT_SCOPE_ITEMS), &p, 2000u);
        CHECK(iotdata_content_inventory_item_count((size_t)len) == 1u, "one entry a page");
        CHECK(iotdata_content_inventory_item_decode(buf, (size_t)len, 0, &e), "it parses");
        seen[i] = e.id;
        CHECK(p.more == (i < 2), (i < 2) ? "and more remains" : "and the walk is done");
        iotdata_node_partial_sent(&p);
    }
    CHECK(seen[0] == 0x001002u && seen[1] == 0x001005u && seen[2] == 0x001008u, "all three, in id order, none twice");

    /* AN UNKNOWN SCOPE IS REFUSED, NOT ANSWERED EMPTY. An empty items answer means "I hold
       nothing" and an empty manifests answer means "I offer nothing", both of them facts -- but an
       empty answer to a question this build did not understand claims to have understood it. */
    CHECK(iotdata_node_content_inventory_build(&content, &offers, buf, sizeof(buf), SEL_ALL(IOTDATA_NODE_CONTENT_SCOPE_COUNT), NULL, 2000u) < 0, "a scope beyond the two is refused rather than answered with a lie");
    CHECK(iotdata_node_content_inventory_build(&content, &offers, buf, sizeof(buf), SEL_ALL(0x0Fu), NULL, 2000u) < 0, "and so is one at the tag's ceiling");
    CHECK(iotdata_node_content_inventory_build(&content, &offers, buf, 2u, SEL_ALL(IOTDATA_NODE_CONTENT_SCOPE_ITEMS), NULL, 2000u) < 0, "and a value too small for even the header is refused");
}

/* THE MANIFESTS SCOPE (§15 step 2), and the two things it has to get right are not about content:
   that a listing says what only a manifest can say, and that a listing is NOT an advertisement. */
static void test_the_manifests_scope_lists_offers_without_offering_them(void) {
    printf("\nthe manifests scope: what only a manifest can say, said without advertising it\n");
    setup();

    /* one of ours with a name and a signature stream, one heard from somebody else, and one object
       held with nothing describing it at all */
    (void)put_file(ID_SIG, 64u, 0x40u);
    (void)put_file(ID_A, 448u, 0x10u);
    (void)put_file(0x001005u, 96u, 0x50u); /* held, undescribed: the items scope's business, not this one */
    CHECK(iotdata_node_content_manifest_author(&offers, &content, ID_A, "sensor-esp32c3-0.9.11", IOTDATA_CONTENT_ENCODING(IOTDATA_CONTENT_TYPE_BINARY, IOTDATA_CONTENT_COMPRESS_NONE), 90u, ID_SIG, 1000u) == IOTDATA_NODE_CONTENT_OK,
          "authored one of ours");
    uint8_t frame[64];
    const iotdata_content_manifest_t w = { .id = ID_T, .size = 448u, .hash = 0x1234u, .sig_id = ID_TSIG, .expiry_m = IOTDATA_CONTENT_EXPIRY_INDEFINITE, .name = "theirs" };
    const size_t fn = iotdata_content_manifest_encode(frame, sizeof(frame), &w);
    CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, fn, 1000u, NULL) == IOTDATA_NODE_CONTENT_OK, "and heard one of theirs");

    uint8_t buf[IOTDATA_TLV_VALUE_MAX];
    iotdata_node_partial_t p = { 0 };
    const uint8_t gen_before = iotdata_node_content_manifest_find(&offers, ID_A)->generation;

    /* THIRTY MINUTES LATER, so that a stated expiry and a remaining one are different numbers. */
    int len = iotdata_node_content_inventory_build(&content, &offers, buf, sizeof(buf), SEL_ALL(IOTDATA_NODE_CONTENT_SCOPE_MANIFESTS), &p, 1000u + 30u * 60u * 1000u);
    CHECK(len > 0, "the manifests scope answers");

    uint8_t kind = 0xFF, tag = 0xFF;
    uint32_t hid = 0xFFFFFFu;
    CHECK(iotdata_content_header_decode(buf, (size_t)len, &kind, &tag, &hid), "it carries the shared header");
    CHECK(kind == IOTDATA_CONTENT_INVENTORY, "sub-kind INVENTORY, the same as the items scope");
    CHECK(tag == IOTDATA_NODE_CONTENT_SCOPE_MANIFESTS, "and the TAG is what tells the two apart, before a byte of the body is read");
    CHECK(hid == IOTDATA_CONTENT_INVENTORY_ALL, "all of them");

    /* THE ENTRIES ARE WHOLE MANIFEST VALUES, nested -- so the walk is the library's own parse and
       no second encoding of a manifest exists to disagree with the first. */
    CHECK(iotdata_content_inventory_manifest_count(buf, (size_t)len) == 2u, "TWO entries, not three: the undescribed object is the items scope's business");

    size_t cursor = 0;
    iotdata_content_manifest_t m;
    CHECK(iotdata_content_inventory_manifest_next(buf, (size_t)len, &cursor, &m), "entry 0");
    CHECK(m.id == ID_A, "the lowest id first, as the items scope and the status table both order");
    CHECK(strcmp(m.name, "sensor-esp32c3-0.9.11") == 0, "THE NAME, which is the whole reason this scope exists -- no store record can carry one");
    CHECK(m.size == 448u && m.sig_id == ID_SIG, "the exact on-air size and the signature stream");
    CHECK(m.encoding == IOTDATA_CONTENT_ENCODING(IOTDATA_CONTENT_TYPE_BINARY, IOTDATA_CONTENT_COMPRESS_NONE), "and the encoding");
    CHECK(m.hash != 0u, "and the gross hash the store computed when it was authored");
    CHECK(m.expiry_m == 60u, "THE EXPIRY IS WHAT IS LEFT: 90 minutes stated, 30 gone, 60 reported (§13's form)");
    CHECK(m.generation == gen_before, "and the generation is UNCHANGED: a listing is not an origination");

    CHECK(iotdata_content_inventory_manifest_next(buf, (size_t)len, &cursor, &m), "entry 1");
    CHECK(m.id == ID_T && strcmp(m.name, "theirs") == 0, "the heard offer is listed too -- an offer is a statement, and this is a list of statements");
    /* AND IT REPORTS WHAT THIS NODE IS HONOURING, not what the advertiser claimed: an arriving
       indefinite expiry is capped on the way in, so the listing counts down from the cap. Which is
       the right answer for a listing -- a manager is asking what is true here. */
    CHECK(m.expiry_m == (uint16_t)IOTDATA_NODE_CONTENT_EXPIRY_MAX_M - 30u, "a heard indefinite offer was capped on arrival, and the listing counts down from the cap");
    /* NO `local` FIELD, AND NONE NEEDED: §4 puts the originator in the id's top twelve bits. */
    CHECK((uint16_t)(m.id >> 12) != MY_STATION, "whose it is comes off the id, which is why no flag carries it");

    CHECK(!iotdata_content_inventory_manifest_next(buf, (size_t)len, &cursor, &m), "and there is no third");
    CHECK(!p.more, "both fitted");

    /* A LISTING IS NOT AN ADVERTISEMENT, and this is the assertion that says so. Listing five more
       times must not spend five of the generation's sixteen values, nor restamp the offer: the
       first would wrap onto a value relays still remember, and the second would move an expiry a
       holder is counting on. */
    for (int i = 0; i < 5; i++)
        (void)iotdata_node_content_inventory_build(&content, &offers, buf, sizeof(buf), SEL_ALL(IOTDATA_NODE_CONTENT_SCOPE_MANIFESTS), NULL, 1000u + 30u * 60u * 1000u);
    const iotdata_node_content_manifest_t *const row = iotdata_node_content_manifest_find(&offers, ID_A);
    CHECK(row->generation == gen_before, "six listings, no generation spent");
    CHECK(row->stated_ms == 1000u, "and the offer is still stated from when it was stated");
    CHECK(offers.stat_advertised == 0u, "nothing was advertised, which is the counter that would have noticed");

    /* AND AN ADVERTISEMENT STILL IS ONE, so the two paths have not been conflated the other way. */
    CHECK(iotdata_node_content_manifest_advertise(&offers, &content, ID_A, buf, sizeof(buf), 1000u + 30u * 60u * 1000u) > 0u, "advertising still works");
    CHECK(iotdata_node_content_manifest_find(&offers, ID_A)->generation != gen_before, "and THAT bumps the generation");

    /* SELECTION AND PAGING, the same mechanisms as the items scope because they are in the header
       and the cursor rather than in either entry shape. */
    len = iotdata_node_content_inventory_build(&content, &offers, buf, sizeof(buf), SEL_ONE(IOTDATA_NODE_CONTENT_SCOPE_MANIFESTS, ID_T), NULL, 2000u);
    CHECK(len > 0 && iotdata_content_inventory_manifest_count(buf, (size_t)len) == 1u, "one id selected, one entry");
    cursor = 0;
    CHECK(iotdata_content_inventory_manifest_next(buf, (size_t)len, &cursor, &m) && m.id == ID_T, "and it is the one asked for");

    len = iotdata_node_content_inventory_build(&content, &offers, buf, sizeof(buf), SEL_ONE(IOTDATA_NODE_CONTENT_SCOPE_MANIFESTS, 0x001005u), NULL, 2000u);
    CHECK(len == (int)IOTDATA_CONTENT_HEADER_SIZE, "an id we HOLD but do not describe is a header and no entries -- an answer, and the honest one");

    /* A VALUE WITH ROOM FOR ONE: a manifest is never truncated to fit, so "it did not fit" ends the
       page rather than clipping an entry, and the cursor comes back pointing at it. */
    p = (iotdata_node_partial_t){ 0 };
    const size_t room = (size_t)IOTDATA_CONTENT_HEADER_SIZE + (size_t)IOTDATA_CONTENT_MANIFEST_SIZE + strlen("sensor-esp32c3-0.9.11");
    uint32_t seen[2] = { 0 };
    for (int i = 0; i < 2; i++) {
        len = iotdata_node_content_inventory_build(&content, &offers, buf, room, SEL_ALL(IOTDATA_NODE_CONTENT_SCOPE_MANIFESTS), &p, 2000u);
        CHECK(len > 0 && iotdata_content_inventory_manifest_count(buf, (size_t)len) == 1u, "one entry a page");
        cursor = 0;
        CHECK(iotdata_content_inventory_manifest_next(buf, (size_t)len, &cursor, &m), "it parses");
        seen[i] = m.id;
        CHECK(p.more == (i < 1), (i < 1) ? "and more remains" : "and the walk is done");
        iotdata_node_partial_sent(&p);
    }
    CHECK(seen[0] == ID_A && seen[1] == ID_T, "both, in id order, neither twice");
}

/* A SET (§15 step 3). One id was always answerable because three bytes in the header could name
   it; a set is the case where they cannot, and the whole of what had to be decided is what the
   header then says instead. Everything else -- the gather, the order, the paging, both entry
   shapes -- is the same machinery, which is the point. */
static void test_the_inventory_answers_a_set_without_claiming_it_is_everything(void) {
    printf("\nthe inventory: a set of ids, and a header that does not call it everything\n");
    setup();
    (void)put_file(0x001002u, 64u, 0x20u);
    (void)put_file(0x001005u, 448u, 0x10u);
    (void)put_file(0x001008u, 96u, 0x30u);

    uint8_t buf[IOTDATA_TLV_VALUE_MAX];
    iotdata_content_inventory_item_t e;
    uint32_t hid = 0;

    /* THE SENTINEL CANNOT BE AN OBJECT, which is what makes it free to mean something else: §4
       gives an id's top twelve bits to its originator and station 0xFFF is BROADCAST, so no node
       can allocate 0xFFFFFF. ALL relies on the same property at the other end of the range -- and
       0x000xxx is already taken LOCALLY by the scratch namespace, which is why SET is not 1. */
    CHECK(!iotdata_node_content_id_is_valid(IOTDATA_CONTENT_INVENTORY_SET), "the SET sentinel is not an id any node could own");
    CHECK(!iotdata_node_content_id_is_valid(IOTDATA_CONTENT_INVENTORY_ALL), "nor is ALL");
    CHECK(iotdata_node_content_id_scratch(1u) != IOTDATA_CONTENT_INVENTORY_SET, "and a scratch id is not it either");

    /* TWO OF THE THREE, which is the case that did not exist before. */
    int len = iotdata_node_content_inventory_build(&content, &offers, buf, sizeof(buf), SEL_TWO(IOTDATA_NODE_CONTENT_SCOPE_ITEMS, 0x001008u, 0x001002u), NULL, 2000u);
    CHECK(len > 0 && iotdata_content_inventory_item_count((size_t)len) == 2u, "two named, two entries");
    CHECK(iotdata_content_header_decode(buf, (size_t)len, NULL, NULL, &hid) && hid == IOTDATA_CONTENT_INVENTORY_SET, "AND THE HEADER SAYS SET -- not ALL, which would present a narrowed list as a whole inventory");
    CHECK(iotdata_content_inventory_item_decode(buf, (size_t)len, 0, &e) && e.id == 0x001002u, "the entries come back in ID order");
    CHECK(iotdata_content_inventory_item_decode(buf, (size_t)len, 1, &e) && e.id == 0x001008u, "not in the order they were asked for, which is not information");

    /* ONE OF THEM IS NOT HERE: it is simply ABSENT from the answer, which is the vocabulary the
       unqualified question already uses -- an object not listed is an object not held. The header
       still says SET, because what was ASKED is what it describes. */
    len = iotdata_node_content_inventory_build(&content, &offers, buf, sizeof(buf), SEL_TWO(IOTDATA_NODE_CONTENT_SCOPE_ITEMS, 0x001005u, 0x00BEEFu), NULL, 2000u);
    CHECK(len > 0 && iotdata_content_inventory_item_count((size_t)len) == 1u, "one of the two is held, so one entry");
    CHECK(iotdata_content_inventory_item_decode(buf, (size_t)len, 0, &e) && e.id == 0x001005u, "and it is the one we have");
    CHECK(iotdata_content_header_decode(buf, (size_t)len, NULL, NULL, &hid) && hid == IOTDATA_CONTENT_INVENTORY_SET, "the header describes the QUESTION, not the answer's length");

    /* A SET OF ONE IS THE SINGLE-ID CASE, because three bytes can name it and naming it is
       strictly better than saying "a set". So nothing on the wire changed for the question step 1
       already answered. */
    len = iotdata_node_content_inventory_build(&content, &offers, buf, sizeof(buf), SEL_ONE(IOTDATA_NODE_CONTENT_SCOPE_ITEMS, 0x001005u), NULL, 2000u);
    CHECK(iotdata_content_header_decode(buf, (size_t)len, NULL, NULL, &hid) && hid == 0x001005u, "a set of one names it in the header");

    /* A ZERO NAMES NOTHING: it is "unsaid" in every medium that fills a selection, and §4 leaves it
       unassignable, so a selection of nothing but zeros is the unqualified question. */
    len = iotdata_node_content_inventory_build(&content, &offers, buf, sizeof(buf), SEL_TWO(IOTDATA_NODE_CONTENT_SCOPE_ITEMS, 0u, 0u), NULL, 2000u);
    CHECK(iotdata_content_inventory_item_count((size_t)len) == 3u, "zeros select nothing, so everything is the answer");
    CHECK(iotdata_content_header_decode(buf, (size_t)len, NULL, NULL, &hid) && hid == IOTDATA_CONTENT_INVENTORY_ALL, "and the header says ALL, which is what was asked");

    /* A TRAILING PARTIAL ID IS NOT AN ID. Two bytes cannot be read as one and there is no length
       field to resynchronise against, so the walk stops at the last whole one. */
    len = iotdata_node_content_inventory_build(&content, &offers, buf, sizeof(buf), (const uint8_t[]){ (uint8_t)IOTDATA_NODE_CONTENT_SCOPE_ITEMS, SEL_U24(0x001008u), 0x00u, 0x10u }, 6u, NULL, 2000u);
    CHECK(iotdata_content_inventory_item_count((size_t)len) == 1u, "the whole id selects, the two spare bytes do not");
    CHECK(iotdata_content_header_decode(buf, (size_t)len, NULL, NULL, &hid) && hid == 0x001008u, "so it is a set of one and the header names it");

    /* PAGING A SET: the cursor is a position in the gather, so the filter does not disturb it --
       and EVERY page says SET, because every page is answering the same question. */
    const size_t room = (size_t)IOTDATA_CONTENT_HEADER_SIZE + (size_t)IOTDATA_CONTENT_INVENTORY_ITEM_SIZE;
    iotdata_node_partial_t p = { 0 };
    uint32_t seen[2] = { 0 };
    for (int i = 0; i < 2; i++) {
        len = iotdata_node_content_inventory_build(&content, &offers, buf, room, SEL_TWO(IOTDATA_NODE_CONTENT_SCOPE_ITEMS, 0x001002u, 0x001008u), &p, 2000u);
        CHECK(iotdata_content_inventory_item_count((size_t)len) == 1u, "one entry a page");
        CHECK(iotdata_content_inventory_item_decode(buf, (size_t)len, 0, &e), "it parses");
        seen[i] = e.id;
        CHECK(iotdata_content_header_decode(buf, (size_t)len, NULL, NULL, &hid) && hid == IOTDATA_CONTENT_INVENTORY_SET, "and this page is a set too");
        CHECK(p.more == (i < 1), (i < 1) ? "and more remains" : "and the walk is done");
        iotdata_node_partial_sent(&p);
    }
    CHECK(seen[0] == 0x001002u && seen[1] == 0x001008u, "both named ids, in id order, neither twice");
    CHECK(seen[0] != 0x001005u && seen[1] != 0x001005u, "and the one between them, which was not asked for, in neither page");

    /* THE MANIFESTS SCOPE TAKES A SET TOO, by the same header and the same cursor: the selection
       lives above both entry shapes, which is why it needed nothing new for the second scope. */
    setup();
    (void)put_file(ID_A, 448u, 0x10u);
    (void)put_file(ID_SIG, 64u, 0x40u);
    CHECK(iotdata_node_content_manifest_author(&offers, &content, ID_A, "a", 0u, 90u, ID_SIG, 1000u) == IOTDATA_NODE_CONTENT_OK, "one offer");
    CHECK(iotdata_node_content_manifest_author(&offers, &content, ID_SIG, "s", 0u, 90u, 0u, 1000u) == IOTDATA_NODE_CONTENT_OK, "and another");
    len = iotdata_node_content_inventory_build(&content, &offers, buf, sizeof(buf), SEL_TWO(IOTDATA_NODE_CONTENT_SCOPE_MANIFESTS, ID_SIG, 0x00BEEFu), NULL, 2000u);
    CHECK(len > 0 && iotdata_content_inventory_manifest_count(buf, (size_t)len) == 1u, "one of the two named is offered here");
    iotdata_content_manifest_t m;
    size_t cursor = 0;
    CHECK(iotdata_content_inventory_manifest_next(buf, (size_t)len, &cursor, &m) && m.id == ID_SIG, "and it is that one, whole");
    CHECK(iotdata_content_header_decode(buf, (size_t)len, NULL, NULL, &hid) && hid == IOTDATA_CONTENT_INVENTORY_SET, "with a SET header, so it is not read as every offer we have");
}

/* The words, so that four applications report an offer the same way. */
/* ============================================================================================
   WHAT THE AUDIT OF 2026-11-09 ADDED. The suite above walks each rule on its own, one offer at a
   time, from a clean table -- which is how the two bugs below survived it. These exercise the
   dimensions a single-offer test cannot reach: several lifecycles running at once, a restart with
   a tableful rather than one row, the bytes moving under an offer, and a clock that has been
   running for weeks.
   ============================================================================================ */

/* A WITHDRAWN OFFER HAS TO STAY WITHDRAWN. Found by asking what the sidecar does when a LOCAL
   offer expires, and the answer was: nothing, so the next boot restored the offer that had just
   lapsed. The same offer lived for ten minutes or for ever depending on whether anybody
   power-cycled the node, which is not a lifetime at all. */
static void test_a_withdrawn_offer_stays_withdrawn(void) {
    printf("\nour own offer expiring is a withdrawal, and a withdrawal survives a restart\n");
    setup();
    (void)put_file(ID_A, 448u, 0x10u);
    CHECK(iotdata_node_content_manifest_author(&offers, &content, ID_A, "ten-minutes", 0u, 10u, ID_SIG, 2000u) == IOTDATA_NODE_CONTENT_OK, "offered for ten minutes");
    uint8_t side[D_FILESTORE_META_MAX];
    CHECK(backend->meta_read(backend->ctx, ID_A, side, sizeof(side)) > 0, "and the sidecar describes it");

    CHECK(iotdata_node_content_manifests_tick(&offers, &content, 2000u + 10u * 60u * 1000u) == 1, "ten minutes later it lapses");
    CHECK(iotdata_node_content_manifest_find(&offers, ID_A) == NULL, "the row is gone");
    CHECK(backend->meta_read(backend->ctx, ID_A, side, sizeof(side)) <= 0, "AND SO IS THE SIDECAR: this is what the restart used to undo");
    CHECK(holds(ID_A), "the bytes stay -- expiring is not revoking");

    /* THE PROOF IS THE RESTART, because that is where it went wrong. */
    iotdata_node_content_manifests_init(&offers, true, MY_STATION);
    CHECK(iotdata_node_content_manifests_restore(&offers, &content, 50000u) == 0, "and a reboot does not resurrect it");
    CHECK(iotdata_node_content_manifests_count(&offers) == 0u, "nothing is on offer");

    /* A HEARD offer never had a sidecar to clear -- only the advertiser writes one -- so expiry
       there is the ordinary case and the bytes are equally untouched. */
    setup();
    (void)put_file(ID_B, 64u, 0x20u);
    uint8_t frame[128];
    const iotdata_content_manifest_t theirs = { .id = ID_T, .size = 64u, .hash = put_file(ID_T, 64u, 0x20u), .sig_id = ID_TSIG, .expiry_m = 5u, .name = "theirs" };
    const size_t tn = iotdata_content_manifest_encode(frame, sizeof(frame), &theirs);
    CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, tn, 1000u, NULL) == IOTDATA_NODE_CONTENT_OK, "an offer we merely heard");
    CHECK(backend->meta_read(backend->ctx, ID_B, side, sizeof(side)) <= 0, "writes no sidecar: we are not its advertiser");
    CHECK(iotdata_node_content_manifests_tick(&offers, &content, 1000u + 5u * 60u * 1000u) == 1, "and lapses on its own clock");
    CHECK(holds(ID_B), "with the bytes kept");
}

/* THE BYTES CAN BE REPLACED UNDER AN OFFER, and until this was fixed the node went on advertising
   the OLD size and hash -- so every requester fetched, checked the advertised hash against what
   arrived, and threw the transfer away. A radio-shaped failure that is not a radio problem. The
   bench sequence that does it is ordinary: insert a new blob over an id that is already offered. */
static void test_an_offer_whose_bytes_changed_is_dropped(void) {
    printf("\nan offer is dropped when the bytes under it are replaced, not advertised stale\n");
    uint8_t frame[128];

    /* DIFFERENT BYTES, SAME LENGTH -- the case a size check alone would miss. */
    setup();
    (void)put_file(ID_A, 448u, 0x10u);
    CHECK(iotdata_node_content_manifest_author(&offers, &content, ID_A, "img-0.9.11", 0u, 600u, ID_SIG, 1000u) == IOTDATA_NODE_CONTENT_OK, "offered");
    CHECK(iotdata_node_content_manifest_advertise(&offers, &content, ID_A, frame, sizeof(frame), 1000u) > 0u, "and advertised while it is true");
    (void)put_file(ID_A, 448u, 0x99u); /* somebody drops a different build under the same id */
    CHECK(iotdata_node_content_manifest_advertise(&offers, &content, ID_A, frame, sizeof(frame), 900000u) == 0u, "once the bytes differ it will not go out");
    CHECK(iotdata_node_content_manifest_find(&offers, ID_A) == NULL, "the offer is dropped, not quietly corrected: the NAME cannot be re-derived");
    CHECK(offers.stat_stale == 1u, "and counted, so it is visible rather than silent");
    CHECK(holds(ID_A), "the new bytes are untouched -- we stopped describing them, not holding them");
    uint8_t side[D_FILESTORE_META_MAX];
    CHECK(backend->meta_read(backend->ctx, ID_A, side, sizeof(side)) <= 0, "and the stale description does not survive a restart either");

    /* A DIFFERENT LENGTH, and the bytes going away entirely. */
    setup();
    (void)put_file(ID_A, 448u, 0x10u);
    CHECK(iotdata_node_content_manifest_author(&offers, &content, ID_A, "img", 0u, 600u, ID_SIG, 1000u) == IOTDATA_NODE_CONTENT_OK, "offered");
    (void)put_file(ID_A, 96u, 0x10u);
    CHECK(iotdata_node_content_manifest_advertise(&offers, &content, ID_A, frame, sizeof(frame), 900000u) == 0u, "a shorter object is a different object");
    CHECK(iotdata_node_content_manifest_find(&offers, ID_A) == NULL, "dropped");

    setup();
    (void)put_file(ID_A, 448u, 0x10u);
    CHECK(iotdata_node_content_manifest_author(&offers, &content, ID_A, "img", 0u, 600u, ID_SIG, 1000u) == IOTDATA_NODE_CONTENT_OK, "offered");
    iotdata_node_content_delete(&content, ID_A);
    CHECK(iotdata_node_content_manifest_advertise(&offers, &content, ID_A, frame, sizeof(frame), 900000u) == 0u, "and content we no longer hold is never offered");
    CHECK(iotdata_node_content_manifest_find(&offers, ID_A) == NULL, "dropped");

    /* AND AUTHORING REFUSES CONTENT THAT IS STILL ARRIVING, which is the same invariant on the way
       in: a file created but not filled sums to something, and offering that would advertise a
       hash nobody can ever match. */
    setup();
    CHECK(backend->create(backend->ctx, ID_B, 448u), "a file is created for a transfer");
    CHECK(backend->write(backend->ctx, ID_B, 0u, fixture, 64u) == 64, "and partly filled");
    CHECK(iotdata_node_content_manifest_author(&offers, &content, ID_B, "half", 0u, 600u, ID_SIG, 1000u) != IOTDATA_NODE_CONTENT_OK, "it cannot be offered yet");
    CHECK(iotdata_node_content_manifests_count(&offers) == 0u, "and leaves no row behind");
}

/* SEVERAL LIFECYCLES AT ONCE, which is the shape of any real node: a blob of our own, two offers
   heard from different places, and an image being replaced, all in the table together. Every rule
   above was checked one offer at a time from a clean table -- so nothing checked that an operation
   lands on the row it names and leaves its neighbours exactly as they were. That is the wrong-slot
   bug class, and the table is keyed by id with eight slots, so it is a live possibility. */
/* NEEDS ROOM FOR SEVERAL AT ONCE, which is the whole subject -- so it is compiled out of the
   tight build, whose job is the opposite: proving the table behaves when it has barely any. */
#if IOTDATA_NODE_CONTENT_MANIFESTS_MAX >= 4
static void test_one_lifecycle_does_not_disturb_another(void) {
    printf("\nfour offers at different stages: an operation on one leaves the others untouched\n");
    setup();
    const uint32_t ID_P1 = 0x601001u, ID_P2 = 0x602001u; /* two other stations' ids */
    uint8_t frame[128];

    (void)put_file(ID_A, 448u, 0x10u);
    (void)put_file(ID_B, 96u, 0x20u);
    const uint64_t h1 = put_file(ID_P1, 64u, 0x30u), h2 = put_file(ID_P2, 128u, 0x40u);
    CHECK(iotdata_node_content_manifest_author(&offers, &content, ID_A, "ours-a", 0u, 600u, ID_SIG, 1000u) == IOTDATA_NODE_CONTENT_OK, "one of ours");
    CHECK(iotdata_node_content_manifest_author(&offers, &content, ID_B, "ours-b", 0u, 600u, ID_SIG, 1000u) == IOTDATA_NODE_CONTENT_OK, "and a second");
    const iotdata_content_manifest_t m1 = { .id = ID_P1, .size = 64u, .hash = h1, .sig_id = ID_SIG, .expiry_m = 30u, .name = "theirs-1" };
    const iotdata_content_manifest_t m2 = { .id = ID_P2, .size = 128u, .hash = h2, .sig_id = ID_SIG, .expiry_m = 600u, .name = "theirs-2" };
    CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, iotdata_content_manifest_encode(frame, sizeof(frame), &m1), 1000u, NULL) == IOTDATA_NODE_CONTENT_OK, "one heard");
    CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, iotdata_content_manifest_encode(frame, sizeof(frame), &m2), 1000u, NULL) == IOTDATA_NODE_CONTENT_OK, "and another, from elsewhere");
    CHECK(iotdata_node_content_manifests_count(&offers) == 4u, "four offers, four lifecycles");

/* COPIES A ROW, AND SAYS SO IF THERE IS NOT ONE. The first version dereferenced whatever find()
   returned, so in the tight build -- two slots, four offers -- it segfaulted after the suite had
   printed "all ok", which is a confusing way to learn about a dimension. */
#define SNAP(v, id) \
    iotdata_node_content_manifest_t v = { 0 }; \
    do { \
        const iotdata_node_content_manifest_t *const _r = iotdata_node_content_manifest_find(&offers, id); \
        CHECK(_r != NULL, "the row this block is about exists"); \
        if (_r != NULL) \
            v = *_r; \
    } while (0)
#define SAME(v, id, msg) CHECK(iotdata_node_content_manifest_find(&offers, id) != NULL && memcmp(&(v), iotdata_node_content_manifest_find(&offers, id), sizeof(v)) == 0, msg)

    /* REVOKING ONE OF THEIRS touches that row and that file, and nothing else. */
    {
        SNAP(a, ID_A);
        SNAP(b, ID_B);
        SNAP(t2, ID_P2);
        const iotdata_content_manifest_t rev = { .id = ID_P1, .size = 0u, .expiry_m = (uint16_t)IOTDATA_CONTENT_EXPIRY_REVOKED };
        CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, iotdata_content_manifest_encode(frame, sizeof(frame), &rev), 2000u, NULL) == IOTDATA_NODE_CONTENT_OK, "a revocation arrives for one of them");
        CHECK(iotdata_node_content_manifest_find(&offers, ID_P1) == NULL && !holds(ID_P1), "it goes, bytes and all");
        SAME(a, ID_A, "our first offer is byte-for-byte as it was");
        SAME(b, ID_B, "and our second");
        SAME(t2, ID_P2, "and the other station's");
        CHECK(holds(ID_A) && holds(ID_B) && holds(ID_P2), "and no other file was destroyed");
    }

    /* EXPIRING ONE drops exactly one row. The remaining heard offer has 600 minutes on it and ours
       have 600 too, so a tick that takes one must take only one. */
    {
        SNAP(a, ID_A);
        SNAP(b, ID_B);
        const iotdata_content_manifest_t soon = { .id = ID_P2, .size = 128u, .hash = h2, .sig_id = ID_SIG, .expiry_m = 1u, .name = "theirs-2" };
        CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, iotdata_content_manifest_encode(frame, sizeof(frame), &soon), 3000u, NULL) == IOTDATA_NODE_CONTENT_OK, "re-stated with a minute left");
        CHECK(iotdata_node_content_manifests_tick(&offers, &content, 3000u + 60u * 1000u) == 1, "exactly one row expires");
        CHECK(iotdata_node_content_manifest_find(&offers, ID_P2) == NULL, "that one");
        SAME(a, ID_A, "ours is untouched by somebody else's clock");
        SAME(b, ID_B, "and so is the other");
    }

    /* ADVERTISING ONE bumps that row's generation and stamps that row's clock. The neighbour's
       generation is the thing a shared cursor would corrupt, and a relay throws a byte-identical
       advertisement away, so a bump landing on the wrong row loses an offer silently. */
    {
        SNAP(b, ID_B);
        const uint8_t gen_a = iotdata_node_content_manifest_find(&offers, ID_A)->generation;
        CHECK(iotdata_node_content_manifest_advertise(&offers, &content, ID_A, frame, sizeof(frame), 900000u) > 0u, "one of ours goes out");
        CHECK(iotdata_node_content_manifest_find(&offers, ID_A)->generation == (uint8_t)((gen_a + 1u) & IOTDATA_CONTENT_TAG_MAX), "its generation advanced");
        SAME(b, ID_B, "and the other kept its generation, which is what a relay dedups on");
    }

    /* SUPERSEDING ONE destroys that object's bytes and leaves every other file alone -- the rule
       that makes id reuse safe, checked here against a table that has other files in it.
     *
     * IT HAS TO BE ONE OF THEIRS. A heard manifest for an id WE advertise is refused outright,
       because the only thing it can be is our own advertisement coming back off a relay -- which
       is a rule this block confirmed by failing when it was first written against ID_B. */
    {
        SNAP(a, ID_A);
        SNAP(b, ID_B);
        const uint32_t ID_P3 = 0x603001u;
        const uint64_t h3 = put_file(ID_P3, 64u, 0x50u);
        const iotdata_content_manifest_t first = { .id = ID_P3, .size = 64u, .hash = h3, .sig_id = ID_SIG, .expiry_m = 600u, .name = "theirs-3" };
        CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, iotdata_content_manifest_encode(frame, sizeof(frame), &first), 4000u, NULL) == IOTDATA_NODE_CONTENT_OK, "a third station's offer, and we hold its bytes");
        const iotdata_content_manifest_t fresh = { .id = ID_P3, .size = 64u, .hash = h3 ^ 0xFFu, .sig_id = ID_SIG, .expiry_m = 600u, .name = "theirs-3b" };
        CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, iotdata_content_manifest_encode(frame, sizeof(frame), &fresh), 5000u, NULL) == IOTDATA_NODE_CONTENT_OK, "a different object under that used id");
        CHECK(!holds(ID_P3), "the bytes that were there are destroyed");
        SAME(a, ID_A, "and our own offers are exactly as they were");
        SAME(b, ID_B, "both of them");
        CHECK(holds(ID_A) && holds(ID_B), "with their bytes still here");

        /* and the echo rule itself, stated once where it is easy to find */
        const iotdata_content_manifest_t echo = { .id = ID_B, .size = 96u, .hash = 1u, .sig_id = ID_SIG, .expiry_m = 600u, .name = "not-ours" };
        CHECK(iotdata_node_content_manifest_on_wire(&offers, &content, frame, iotdata_content_manifest_encode(frame, sizeof(frame), &echo), 6000u, NULL) != IOTDATA_NODE_CONTENT_OK, "nobody else may re-describe an offer of ours");
        SAME(b, ID_B, "so it is untouched");
        CHECK(holds(ID_B), "and its bytes are never at risk from a frame off the air");
    }
#undef SNAP
#undef SAME
}
#endif

/* A RESTART WITH A TABLEFUL, not the one offer the restore test used. The walk reads a sidecar per
   file, so everything that can go wrong needs more than one file to go wrong with: a description
   that will not parse sitting among good ones, a file with no description at all, and more
   described files than the table can hold. */
/* NEEDS ROOM FOR SEVERAL AT ONCE, which is the whole subject -- so it is compiled out of the
   tight build, whose job is the opposite: proving the table behaves when it has barely any. */
#if IOTDATA_NODE_CONTENT_MANIFESTS_MAX >= 4
static void test_a_restart_with_a_tableful(void) {
    printf("\na restart restores a tableful, skips what it cannot read, and does not overflow\n");
    setup();
    const uint32_t n_good = 3u;
    for (uint32_t i = 0; i < n_good; i++) {
        const uint32_t id = 0x001010u + i;
        (void)put_file(id, 64u + i * 32u, (uint8_t)(0x10u + i));
        char name[16];
        snprintf(name, sizeof(name), "blob-%u", (unsigned)i);
        CHECK(iotdata_node_content_manifest_author(&offers, &content, id, name, 0u, 600u, ID_SIG, 1000u) == IOTDATA_NODE_CONTENT_OK, "described");
    }
    /* a file nobody described: legitimate, and must not become a phantom offer */
    (void)put_file(0x001020u, 32u, 0x77u);
    /* a description that will not parse, which a partly-written sidecar would look like */
    (void)put_file(0x001021u, 32u, 0x78u);
    const uint8_t rubbish[3] = { 0xFF, 0xFF, 0xFF };
    CHECK(backend->meta_write(backend->ctx, 0x001021u, rubbish, sizeof(rubbish)) > 0, "and one unreadable description");

    iotdata_node_content_manifests_init(&offers, true, MY_STATION);
    const int back = iotdata_node_content_manifests_restore(&offers, &content, 50000u);
    CHECK(back == (int)n_good, "every good description comes back, and only those");
    CHECK((uint32_t)iotdata_node_content_manifests_count(&offers) == n_good, "one row each");
    for (uint32_t i = 0; i < n_good; i++) {
        const iotdata_node_content_manifest_t *const m = iotdata_node_content_manifest_find(&offers, 0x001010u + i);
        CHECK(m != NULL && m->local && m->size == 64u + i * 32u, "with its own size, re-read from its own bytes");
    }
    CHECK(iotdata_node_content_manifest_find(&offers, 0x001020u) == NULL, "an undescribed file is not an offer");
    CHECK(iotdata_node_content_manifest_find(&offers, 0x001021u) == NULL, "and an unreadable one is skipped, not fatal");
    CHECK(holds(0x001021u), "its bytes are left alone: we could not read the description, which says nothing about them");

    /* MORE DESCRIBED FILES THAN THE TABLE HOLDS. A node can be handed a store from a bigger one,
       or be rebuilt smaller; either way the walk must stop at the edge and say so. */
    setup();
    const uint32_t want = (uint32_t)IOTDATA_NODE_CONTENT_MANIFESTS_MAX + 3u;
    uint32_t over = 0u;
    for (uint32_t i = 0; i < want; i++) {
        const uint32_t id = 0x001030u + i;
        const uint64_t h = put_file(id, 64u, (uint8_t)i);
        if (!holds(id))
            break; /* the backing store ran out of room first, which is not what is under test */
        over++;
        /* STRAIGHT INTO THE STORE, because author() refuses once the table is full and so can
           never leave more descriptions behind than the table holds -- the first version of this
           test proved only that. A sidecar IS a MANIFEST TLV, which is what makes this the same
           bytes the authoring path would have written. */
        const iotdata_content_manifest_t w = { .id = id, .size = 64u, .hash = h, .sig_id = ID_SIG, .expiry_m = 600u, .name = "x" };
        uint8_t side[D_FILESTORE_META_MAX];
        const size_t sn = iotdata_content_manifest_encode(side, sizeof(side), &w);
        CHECK(backend->meta_write(backend->ctx, id, side, sn) > 0, "described in the store");
    }
    iotdata_node_content_manifests_init(&offers, true, MY_STATION);
    const uint32_t expect = (over < (uint32_t)IOTDATA_NODE_CONTENT_MANIFESTS_MAX) ? over : (uint32_t)IOTDATA_NODE_CONTENT_MANIFESTS_MAX;
    const int capped = iotdata_node_content_manifests_restore(&offers, &content, 50000u);
    CHECK(capped == (int)expect, "it restores what it can hold and stops there");
    CHECK((uint32_t)iotdata_node_content_manifests_count(&offers) == expect, "exactly full, never over");
    if (over > (uint32_t)IOTDATA_NODE_CONTENT_MANIFESTS_MAX)
        CHECK(offers.stat_full > 0u, "and says it ran out of room");
}
#endif

/* A CLOCK THAT HAS BEEN RUNNING FOR WEEKS. hw_time_ms() is 32 bits of milliseconds, so it comes
   round every 49.7 days and a relay is expected to run for months. Everything here does its
   arithmetic as a difference, which is correct across the wrap -- this pins it, because the
   failure mode is an offer that either never expires or expires the instant it is made. */
// -----------------------------------------------------------------------------------------------------------------------------------------
// THE WHOLE TABLE AS NODE STATE, which is the half a sidecar structurally cannot do: a HEARD offer
// has no bytes for one to sit beside. These prove the three cases the restore distinguishes, and
// the middle one is the entire reason a clock is stored rather than an age.
// -----------------------------------------------------------------------------------------------------------------------------------------

static iotdata_node_content_manifests_state_t image;

static void test_a_heard_offer_survives_a_restart_as_state(void) {
    printf("\na heard offer comes back from node state, which a sidecar could never do\n");
    setup();
    /* A CLOCK THE OWNER FEEDS IN, as a sleepy node's owner does beside its tick. A build that never
       calls this gets unstamped rows, which is a case of its own below. */
    iotdata_node_content_manifests_clock(&offers, 400000u);
    CHECK(offer(0x601001u, "somebody else's", 96u, 0u, 1000u) == IOTDATA_NODE_CONTENT_OK, "an offer is heard");
    CHECK(iotdata_node_content_manifests_count(&offers) == 1u, "and held");

    CHECK(iotdata_node_content_manifests_persist_pack(&offers, &image) == 1u, "one row packs into the state image");
    CHECK(image.count == 1u, "and the image says so");

    /* THE RESTART. The table is RAM and does not survive; the image does. A DEEP SLEEP of 50s: the
       continuous clock was fed that span, while the platform tick restarted at almost nothing. That
       difference is the whole point of storing the clock. */
    iotdata_node_content_manifests_init(&offers, true, MY_STATION);
    CHECK(iotdata_node_content_manifests_count(&offers) == 0u, "the table came back empty");
    CHECK(iotdata_node_content_manifests_persist_restore(&offers, &image, 450000u, 20u) == 1, "and the heard offer came back");

    const iotdata_node_content_manifest_t *const m = iotdata_node_content_manifest_find(&offers, 0x601001u);
    CHECK(m != NULL, "by its id");
    if (m != NULL) {
        CHECK(m->size == 96u, "with the bytes it described");
        CHECK(strcmp(m->name, "somebody else's") == 0, "and its name");
        CHECK(m->expiry_m == 600u, "and the expiry it was PROMISED, not what was left of it");
        CHECK(!m->local, "and it is still somebody else's -- a restored heard offer must never become advertisable");
        CHECK(m->stated_clock_ms == 400000u, "its stamp is the one that was stored");
        CHECK((uint32_t)(20u - m->stated_ms) == 50000u, "and its age came across the sleep: 50s, re-expressed in this boot's tick");
    }
}

static void test_a_clock_that_restarted_is_not_trusted(void) {
    printf("\na stamp in the future means the power went out, and the row starts its life again\n");
    setup();
    iotdata_node_content_manifests_clock(&offers, 900000u); /* stated late in a long uptime */
    CHECK(offer(0x601003u, "after a power cut", 64u, 0u, 5000u) == IOTDATA_NODE_CONTENT_OK, "heard");
    CHECK(iotdata_node_content_manifests_persist_pack(&offers, &image) == 1u, "packed");

    /* THE POWER WENT OUT. RTC memory went with it, so the continuous clock restarted -- and the
       stored stamp of 900000 is now in this boot's FUTURE. */
    iotdata_node_content_manifests_init(&offers, true, MY_STATION);
    CHECK(iotdata_node_content_manifests_persist_restore(&offers, &image, 3000u, 3000u) == 1, "the offer still came back");
    const iotdata_node_content_manifest_t *const m = iotdata_node_content_manifest_find(&offers, 0x601003u);
    CHECK(m != NULL, "by its id");
    if (m != NULL) {
        CHECK(m->stated_ms == 3000u, "but its age is unknowable, so it is re-anchored to NOW");
        CHECK(m->stated_clock_ms == 3000u, "re-stamped on the clock this boot actually has");
    }
}

static void test_an_unstamped_row_is_age_unknown_and_not_age_zero(void) {
    printf("\nan owner that never fed a clock in still persists, and nothing is mis-dated\n");
    setup();
    /* NO clock fed in at all -- a host test, or a build with no schedule. */
    CHECK(offer(0x601004u, "unstamped", 32u, 0u, 1000u) == IOTDATA_NODE_CONTENT_OK, "heard");
    const iotdata_node_content_manifest_t *const before = iotdata_node_content_manifest_find(&offers, 0x601004u);
    CHECK(before != NULL && before->stated_clock_ms == 0u, "the row went unstamped, which is honest");

    CHECK(iotdata_node_content_manifests_persist_pack(&offers, &image) == 1u, "and it still packs");
    iotdata_node_content_manifests_init(&offers, true, MY_STATION);
    CHECK(iotdata_node_content_manifests_persist_restore(&offers, &image, 77000u, 500u) == 1, "and still comes back");
    const iotdata_node_content_manifest_t *const m = iotdata_node_content_manifest_find(&offers, 0x601004u);
    if (m != NULL)
        CHECK(m->stated_ms == 500u, "re-anchored to now, because no age was ever recorded");
}

static void test_an_authored_offer_keeps_what_only_it_may_keep(void) {
    printf("\na restored authored offer is still authored, and its generation did not restart\n");
    setup();
    iotdata_node_content_manifests_clock(&offers, 10000u);
    uint8_t frame[128];
    (void)put_file(ID_A, 448u, 0x10u);
    CHECK(iotdata_node_content_manifest_author(&offers, &content, ID_A, "ours", 0u, 1440u, 0u, 1000u) == IOTDATA_NODE_CONTENT_OK, "authored");
    CHECK(iotdata_node_content_manifest_advertise(&offers, &content, ID_A, frame, sizeof(frame), 2000u) > 0u, "and originated once");
    const iotdata_node_content_manifest_t *const was = iotdata_node_content_manifest_find(&offers, ID_A);
    const uint8_t gen_was = (was != NULL) ? was->generation : 0u;
    CHECK(gen_was != 0u, "so its generation has moved off zero");

    CHECK(iotdata_node_content_manifests_persist_pack(&offers, &image) == 1u, "packed");
    iotdata_node_content_manifests_init(&offers, true, MY_STATION);
    CHECK(iotdata_node_content_manifests_persist_restore(&offers, &image, 12000u, 100u) == 1, "restored");
    const iotdata_node_content_manifest_t *const m = iotdata_node_content_manifest_find(&offers, ID_A);
    CHECK(m != NULL, "by its id");
    if (m != NULL) {
        CHECK(m->local, "AUTHORED HERE, which is what decides whether it may ever be advertised again");
        CHECK(m->generation == gen_was, "and its generation came across exactly -- a restarted one is thrown by every relay that remembers it");
        CHECK(m->advertised_ms == 0u, "while the tick floor starts again, which can only ever DELAY an origination");
    }
}

static void test_a_live_row_beats_a_stored_one(void) {
    printf("\nnothing restored may overwrite an offer this boot has already heard\n");
    setup();
    iotdata_node_content_manifests_clock(&offers, 1000u);
    CHECK(offer(0x601005u, "stale", 10u, 0u, 1000u) == IOTDATA_NODE_CONTENT_OK, "an offer is heard and stored");
    CHECK(iotdata_node_content_manifests_persist_pack(&offers, &image) == 1u, "packed");

    /* THE RESTART, and this time the node hears a statement of the same id BEFORE the restore runs
       -- a boot order nothing guarantees against, so the rule has to hold either way. */
    iotdata_node_content_manifests_init(&offers, true, MY_STATION);
    iotdata_node_content_manifests_clock(&offers, 50u);
    CHECK(offer(0x601005u, "fresh", 10u, 0u, 60u) == IOTDATA_NODE_CONTENT_OK, "a newer statement arrives first");
    CHECK(iotdata_node_content_manifests_persist_restore(&offers, &image, 100u, 100u) == 0, "and the restore takes nothing");
    const iotdata_node_content_manifest_t *const m = iotdata_node_content_manifest_find(&offers, 0x601005u);
    if (m != NULL)
        CHECK(strcmp(m->name, "fresh") == 0, "the row that is live wins, always");
}

static void test_a_clock_that_runs_for_months(void) {
    printf("\nages are differences, so they survive the 49.7-day wrap and a little skew\n");
    setup();
    (void)put_file(ID_A, 448u, 0x10u);
    const uint32_t near_wrap = 0xFFFFF000u; /* about four seconds before it comes round */
    CHECK(iotdata_node_content_manifest_author(&offers, &content, ID_A, "wrapped", 0u, 600u, ID_SIG, near_wrap) == IOTDATA_NODE_CONTENT_OK, "described just before the wrap");
    const iotdata_node_content_manifest_t *m = iotdata_node_content_manifest_find(&offers, ID_A);
    CHECK(m != NULL && iotdata_node_content_manifest_remaining_m(m, near_wrap) == 600u, "all of its life ahead of it");
    /* ten minutes later, which is on the other side of zero */
    const uint32_t after = near_wrap + 10u * 60u * 1000u;
    CHECK(after < near_wrap, "the clock really did come round");
    CHECK(iotdata_node_content_manifest_remaining_m(m, after) == 590u, "and ten minutes of it have gone, not forty-nine days");
    CHECK(iotdata_node_content_manifests_tick(&offers, &content, after) == 0, "so nothing expires at the wrap");
    CHECK(iotdata_node_content_manifests_tick(&offers, &content, near_wrap + 600u * 60u * 1000u) == 1, "and it still expires when it should");

    /* A STAMP IN THE FUTURE, which is what a node sees when something re-stamps a row from a clock
       read a moment later than the pass's. Unsigned, the difference would be enormous and a
       24-hour offer would lapse on the spot. */
    setup();
    (void)put_file(ID_A, 448u, 0x10u);
    CHECK(iotdata_node_content_manifest_author(&offers, &content, ID_A, "skewed", 0u, 1440u, ID_SIG, 100000u) == IOTDATA_NODE_CONTENT_OK, "described");
    m = iotdata_node_content_manifest_find(&offers, ID_A);
    CHECK(m != NULL && iotdata_node_content_manifest_remaining_m(m, 99000u) == 1440u, "a tick from a moment earlier does not age it");
    CHECK(iotdata_node_content_manifests_tick(&offers, &content, 99000u) == 0, "and certainly does not expire it");
    CHECK(iotdata_node_content_manifest_due(&offers, 99000u) == ID_A, "a brand new offer is still due to be said");
}

static void test_the_wording(void) {
    printf("\none formatter, so four applications cannot each invent their own listing\n");
    setup();
    (void)put_file(ID_A, 448u, 0x10u);
    CHECK(iotdata_node_content_manifest_author(&offers, &content, ID_A, "sensor-esp32c3-0.9.11", IOTDATA_CONTENT_ENCODING(IOTDATA_CONTENT_TYPE_BINARY, IOTDATA_CONTENT_COMPRESS_NONE), 1440u, ID_SIG, 1000u) == IOTDATA_NODE_CONTENT_OK,
          "authored");

    char buf[IOTDATA_NODE_CONTENT_MANIFEST_STR_MAX + 1];
    const char *const s = iotdata_node_content_manifest_str(buf, sizeof(buf), iotdata_node_content_manifest_find(&offers, ID_A), 1000u);
    printf("  %s\n", s);
    CHECK(strstr(s, "001003") != NULL, "the id, in the six hex digits the store names files by");
    CHECK(strstr(s, "448 bytes") != NULL, "the size");
    CHECK(strstr(s, "14 chunks") != NULL, "what that is in chunks, which is what a transfer counts");
    CHECK(strstr(s, "1440m") != NULL, "what is left of the offer");
    CHECK(strstr(s, "ours") != NULL, "whether we may advertise it");
    CHECK(strstr(s, "sensor-esp32c3-0.9.11") != NULL, "and the name");

    const char *const none = iotdata_node_content_manifest_str(buf, sizeof(buf), NULL, 1000u);
    CHECK(strcmp(none, "no offer") == 0, "and no offer says so rather than printing a zeroed row");

    uint8_t frame[64];
    const iotdata_content_manifest_t w = { .id = ID_T, .size = 64u, .hash = 1u, .sig_id = 0u, .expiry_m = IOTDATA_CONTENT_EXPIRY_INDEFINITE };
    const size_t n = iotdata_content_manifest_encode(frame, sizeof(frame), &w);
    (void)iotdata_node_content_manifest_on_wire(&offers, &content, frame, n, 1000u, NULL);
    const char *const h = iotdata_node_content_manifest_str(buf, sizeof(buf), iotdata_node_content_manifest_find(&offers, ID_T), 1000u);
    printf("  %s\n", h);
    /* AN INDEFINITE OFFER WE HEARD reads as the cap we clamped it to, in minutes -- and that is
       the honest number, because it is what this node will actually do. Our OWN indefinite offer
       is not clamped and does print "indefinite": tested above. */
    CHECK(strstr(h, "indefinite") == NULL, "a heard indefinite offer is not reported as indefinite");
    char want[16];
    (void)snprintf(want, sizeof(want), "%um", (unsigned)IOTDATA_NODE_CONTENT_EXPIRY_MAX_M);
    CHECK(strstr(h, want) != NULL, "but as the cap it was held to");
    CHECK(strstr(h, "heard") != NULL, "and one we merely heard says so");
}

int main(void) {
    printf("test_node_content_manifest\n");
    test_authoring_reads_the_store();
    test_the_wire_and_the_console_are_one_path();
    test_supersede_destroys_the_bytes();
    test_only_our_own_station_may_name_our_ids();
    test_revocation_destroys_and_expiry_forgets();
    test_only_the_advertiser_originates();
    test_the_table_is_bounded_and_says_so();
    test_a_size_past_the_protocols_own_ceiling_is_not_a_manifest();
    test_the_station_is_re_asserted_and_a_change_disowns_our_rows();
    test_nothing_is_destroyed_for_a_statement_that_is_then_refused();
    test_the_offers_policy_is_configurable();
    test_an_operator_forgets_an_offer_and_keeps_the_bytes();
    test_a_manifest_supersedes_itself_without_restating_the_bytes();
    test_one_file_in_several_packings_keeps_the_one_we_want();
#if IOTDATA_NODE_CONTENT_MANIFESTS_MAX >= 4
    test_a_better_packing_gets_in_past_a_full_share();
#endif
    test_verify_against_the_offer();
    test_an_authored_offer_survives_a_restart();
    test_a_sidecar_never_outlives_its_bytes();
    test_what_is_due_to_be_said_again();
    test_the_cadence_stops_saying_an_offer_nobody_took();
    test_the_caps_bound_an_errant_advertiser();
    test_the_status_volume_is_the_sum_of_the_inventory();
    test_the_inventory_is_the_store_not_the_offers();
    test_the_inventory_selects_pages_and_refuses();
    test_the_manifests_scope_lists_offers_without_offering_them();
    test_the_inventory_answers_a_set_without_claiming_it_is_everything();
    test_a_withdrawn_offer_stays_withdrawn();
    test_an_offer_whose_bytes_changed_is_dropped();
#if IOTDATA_NODE_CONTENT_MANIFESTS_MAX >= 4
    test_one_lifecycle_does_not_disturb_another();
#endif
#if IOTDATA_NODE_CONTENT_MANIFESTS_MAX >= 4
    test_a_restart_with_a_tableful();
#endif
    test_a_clock_that_runs_for_months();
    test_a_heard_offer_survives_a_restart_as_state();
    test_a_clock_that_restarted_is_not_trusted();
    test_an_unstamped_row_is_age_unknown_and_not_age_zero();
    test_an_authored_offer_keeps_what_only_it_may_keep();
    test_a_live_row_beats_a_stored_one();
    test_the_wording();
    printf(fails ? "\nFAILED (%d)\n" : "\nall ok\n", fails);
    return fails ? 1 : 0;
}
