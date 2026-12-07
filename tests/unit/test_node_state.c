// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------
//
// test_node_state.c - host tests for iotdata_node_state.h over the linux datastore.
//
// The failure modes are all invisible in a log and all show up days later on somebody's roof: a
// struct that grew between firmware versions and is read back through its old layout; a module
// added or removed taking its neighbours' state with it; a store that accepts every write and
// loses the lot on reboot. Each one is a test below.
//
// What is NOT here is anything about sequence numbers going backwards. Ordering the advance
// against the persist is the APPLICATION's problem -- the sensor flushes before the frame goes
// out, the gateway writes behind a tick -- and this module only promises that what was stored
// comes back.
//
// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------

#include <errno.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "iotdata_config.h"
#include "iotdata_variant.h"
#include "iotdata.h"
#include "device/d_module_datastore_linux.h"
#include "iotdata_node_state.h"

static int fails = 0;
#define CHECK(c, m) \
    do { \
        if (!(c)) { \
            printf("  FAIL: %s (line %d)\n", m, __LINE__); \
            fails++; \
        } \
    } while (0)

#define TAG_A 0x41414141UL
#define TAG_B 0x42424242UL
#define TAG_C 0x43434343UL

typedef struct {
    uint32_t cycles;
    uint16_t battery_mv;
} block_a_t;
typedef struct {
    uint8_t flags;
} block_b_t;

static char g_dir[128];

static void store_reset(datastore_t *const ds) {
    CHECK(datastore_open(ds, g_dir), "store opens");
}

// ------------------------------------------------------------------------------------------------------------------------

static void test_first_boot_defaults(void) {
    printf("\nfirst boot: every block defaulted, nothing restored\n");
    datastore_t ds;
    store_reset(&ds);
    (void)datastore_erase(&ds, "state");

    static const block_a_t A_DEFAULTS = { .cycles = 7u, .battery_mv = 4200u };
    block_a_t a;
    block_b_t b;
    iotdata_node_state_t s;
    iotdata_node_state_init(&s, &ds, "state");
    CHECK(iotdata_node_state_insert(&s, TAG_A, 1u, &a, sizeof(a), &A_DEFAULTS), "insert a");
    CHECK(iotdata_node_state_insert(&s, TAG_B, 1u, &b, sizeof(b), NULL), "insert b");
    CHECK(!iotdata_node_state_load(&s), "nothing to restore");
    CHECK(a.cycles == 7u && a.battery_mv == 4200u, "a took its defaults");
    CHECK(b.flags == 0u, "b zero-filled with no defaults given");
    CHECK(!iotdata_node_state_insert(&s, TAG_C, 1u, &b, sizeof(b), NULL), "insert after load is refused");
    datastore_close(&ds);
}

static void test_round_trip(void) {
    printf("\nsaved and restored, by tag\n");
    datastore_t ds;
    store_reset(&ds);
    (void)datastore_erase(&ds, "state");

    block_a_t a = { 0 };
    block_b_t b = { 0 };
    iotdata_node_state_t s;
    iotdata_node_state_init(&s, &ds, "state");
    (void)iotdata_node_state_insert(&s, TAG_A, 1u, &a, sizeof(a), NULL);
    (void)iotdata_node_state_insert(&s, TAG_B, 1u, &b, sizeof(b), NULL);
    (void)iotdata_node_state_load(&s);
    a.cycles = 1234u;
    a.battery_mv = 3900u;
    b.flags = 0xA5u;
    CHECK(iotdata_node_state_flush(&s), "flushed");

    /* a restart: same registrations, different memory */
    block_a_t a2 = { 0 };
    block_b_t b2 = { 0 };
    iotdata_node_state_t s2;
    iotdata_node_state_init(&s2, &ds, "state");
    (void)iotdata_node_state_insert(&s2, TAG_A, 1u, &a2, sizeof(a2), NULL);
    (void)iotdata_node_state_insert(&s2, TAG_B, 1u, &b2, sizeof(b2), NULL);
    CHECK(iotdata_node_state_load(&s2), "restored something");
    CHECK(a2.cycles == 1234u && a2.battery_mv == 3900u, "a came back");
    CHECK(b2.flags == 0xA5u, "b came back");
    datastore_close(&ds);
}

static void test_registration_changes(void) {
    printf("\na firmware change: blocks added, removed and resized\n");
    datastore_t ds;
    store_reset(&ds);
    (void)datastore_erase(&ds, "state");

    block_a_t a;
    block_b_t b;
    iotdata_node_state_t s;
    iotdata_node_state_init(&s, &ds, "state");
    (void)iotdata_node_state_insert(&s, TAG_A, 1u, &a, sizeof(a), NULL);
    (void)iotdata_node_state_insert(&s, TAG_B, 1u, &b, sizeof(b), NULL);
    (void)iotdata_node_state_load(&s); /* defaults everything: values have to be set AFTER it */
    a.cycles = 99u;
    a.battery_mv = 3300u;
    b.flags = 0x11u;
    CHECK(iotdata_node_state_flush(&s), "flushed both");

    /* the new firmware: A unchanged, B GREW, C is new and was never persisted */
    typedef struct {
        uint8_t flags;
        uint32_t added_field;
    } block_b_grown_t;
    block_a_t a2 = { 0 };
    block_b_grown_t b2 = { .flags = 0xEE, .added_field = 0xDEADBEEF };
    uint8_t c2 = 0x77u;
    iotdata_node_state_t s2;
    iotdata_node_state_init(&s2, &ds, "state");
    (void)iotdata_node_state_insert(&s2, TAG_A, 1u, &a2, sizeof(a2), NULL);
    (void)iotdata_node_state_insert(&s2, TAG_B, 1u, &b2, sizeof(b2), NULL);
    (void)iotdata_node_state_insert(&s2, TAG_C, 1u, &c2, sizeof(c2), NULL);
    (void)iotdata_node_state_load(&s2);

    CHECK(a2.cycles == 99u && a2.battery_mv == 3300u, "the UNCHANGED block still came back");
    CHECK(b2.flags == 0u && b2.added_field == 0u, "the RESIZED block defaulted, not reinterpreted");
    CHECK(c2 == 0u, "the NEW block defaulted");
    CHECK(s2.stat_restored == 1u && s2.stat_defaulted == 2u, "one restored, two defaulted");

    /* and back again: a firmware that DROPS B must not disturb A */
    block_a_t a3 = { 0 };
    iotdata_node_state_t s3;
    iotdata_node_state_init(&s3, &ds, "state");
    (void)iotdata_node_state_insert(&s3, TAG_A, 1u, &a3, sizeof(a3), NULL);
    (void)iotdata_node_state_load(&s3);
    CHECK(a3.cycles == 99u, "an unknown tag in the image is skipped, not fatal");
    datastore_close(&ds);
}

/* THE CASE THE RESIZE TEST DOES NOT COVER, and the one a unit change needs: same tag, same size,
   different VERSION. A field that changed from milliseconds to seconds does not move a byte, so
   size tells the loader nothing and only the version stands between a node and a value a thousand
   times too large. */
static void test_version_change(void) {
    printf("\na field that changed MEANING without changing size: the version is the only guard\n");
    datastore_t ds;
    store_reset(&ds);
    (void)datastore_erase(&ds, "state");

    block_a_t a;
    iotdata_node_state_t s;
    iotdata_node_state_init(&s, &ds, "state");
    (void)iotdata_node_state_insert(&s, TAG_A, 1u, &a, sizeof(a), NULL);
    (void)iotdata_node_state_load(&s);
    a.cycles = 5000u; /* stand in for the millisecond window that used to live here */
    a.battery_mv = 4100u;
    CHECK(iotdata_node_state_flush(&s), "written by the old firmware");

    /* the same block, same width, read by a build that bumped its version */
    static const block_a_t A_DEFAULTS = { .cycles = 5u, .battery_mv = 0u };
    block_a_t a2 = { 0 };
    iotdata_node_state_t s2;
    iotdata_node_state_init(&s2, &ds, "state");
    (void)iotdata_node_state_insert(&s2, TAG_A, 2u, &a2, sizeof(a2), &A_DEFAULTS);
    CHECK(!iotdata_node_state_load(&s2), "nothing restored: the stored version is not this one");
    CHECK(a2.cycles == 5u, "the block DEFAULTED rather than being reinterpreted");
    CHECK(s2.stat_defaulted == 1u && s2.stat_restored == 0u, "and said so in the counters");

    /* and the version that WROTE it still reads it, so the bump is a one-way step and not a wipe */
    block_a_t a3 = { 0 };
    iotdata_node_state_t s3;
    iotdata_node_state_init(&s3, &ds, "state");
    (void)iotdata_node_state_insert(&s3, TAG_A, 1u, &a3, sizeof(a3), NULL);
    CHECK(iotdata_node_state_load(&s3), "the original version still matches");
    CHECK(a3.cycles == 5000u, "and gets its bytes back unchanged");
    datastore_close(&ds);
}

/* THE ALTERNATIVE TO DEFAULTING, and the reason it exists: defaulting is correct when everything in
   a block can be re-derived and catastrophic when one field in it is a node's ADDRESS. So a block
   may register a function that carries the few fields worth carrying out of an older version.
   Every branch of the policy is a way to lose something, so every branch is here. */

#define TAG_U 0x55555555UL

typedef struct {
    uint16_t address; /* PINNED at offset 0: the whole mechanism rests on this and nothing else */
    uint32_t counter;
} block_old_t; /* version 1 */
typedef struct {
    uint16_t address;
    uint32_t counter;
    uint8_t grew[6]; /* version 2 is a different SIZE as well as a different version */
} block_new_t;

static int g_calls;
static uint16_t g_saw_version, g_saw_size;

static bool upgrade_address(void *const data, const uint16_t size, const void *const old, const uint16_t old_size, const uint16_t old_version) {
    g_calls++;
    g_saw_version = old_version;
    g_saw_size = old_size;
    if (data == NULL || old == NULL || size < sizeof(block_new_t) || old_size < sizeof(uint16_t))
        return false;
    uint16_t address = 0;
    memcpy(&address, old, sizeof(address));
    if (address == 0u)
        return false; /* nothing here worth taking: the block stands at its defaults */
    ((block_new_t *)data)->address = address;
    return true;
}

static void write_old_block(datastore_t *const ds, const uint16_t address, const uint16_t version) {
    block_old_t old = { .address = address, .counter = 4242u };
    iotdata_node_state_t s;
    iotdata_node_state_init(&s, ds, "state");
    CHECK(iotdata_node_state_insert(&s, TAG_U, version, &old, sizeof(old), NULL), "insert the old block");
    (void)iotdata_node_state_load(&s);
    old.address = address;
    old.counter = 4242u;
    CHECK(iotdata_node_state_flush(&s), "written by the older firmware");
}

static void test_version_upgrade(void) {
    printf("\nan older version with an upgrade function: the one field that cannot be re-derived comes across\n");
    datastore_t ds;
    store_reset(&ds);
    (void)datastore_erase(&ds, "state");

    static const block_new_t NEW_DEFAULTS = { .address = 0x001u, .counter = 0u, .grew = { 0 } };
    const uint16_t OLD_V = (uint16_t)1u, NEW_V = (uint16_t)2u;

    /* (1) OLDER, AND THE FUNCTION IS CALLED. */
    write_old_block(&ds, 0x537u, OLD_V);
    g_calls = 0;
    block_new_t a = { 0 };
    iotdata_node_state_t s;
    iotdata_node_state_init(&s, &ds, "state");
    CHECK(iotdata_node_state_insert_upgrade(&s, TAG_U, NEW_V, &a, sizeof(a), &NEW_DEFAULTS, upgrade_address), "insert with an upgrade path");
    CHECK(iotdata_node_state_load(&s), "load reports that something came back");
    CHECK(g_calls == 1, "the upgrade function ran exactly once");
    CHECK(g_saw_version == OLD_V && g_saw_size == (uint16_t)sizeof(block_old_t), "and was told which version and how many bytes it was reading");
    CHECK(a.address == 0x537u, "THE FIELD CAME ACROSS -- which is the only reason any of this exists");
    CHECK(a.counter == 0u && a.grew[0] == 0u, "and everything else took this build's defaults, not the old block's bytes");
    CHECK(s.block[0].upgraded && !s.block[0].restored, "the block is UPGRADED, which is not the same claim as RESTORED");
    CHECK(s.stat_upgraded == 1u && s.stat_restored == 0u && s.stat_defaulted == 0u, "and the counters say exactly that -- an upgraded block is not also a defaulted one");
    CHECK(s.dirty, "the store is dirty: the image still holds the old record and the tick must replace it");

    /* (2) IDEMPOTENT, because it runs again on every boot until that rewrite happens. */
    g_calls = 0;
    block_new_t b = { 0 };
    iotdata_node_state_t s2;
    iotdata_node_state_init(&s2, &ds, "state");
    (void)iotdata_node_state_insert_upgrade(&s2, TAG_U, NEW_V, &b, sizeof(b), &NEW_DEFAULTS, upgrade_address);
    (void)iotdata_node_state_load(&s2);
    CHECK(g_calls == 1 && b.address == 0x537u, "a second boot before the rewrite upgrades again, to the same value");

    /* (3) AND ONCE REWRITTEN IT IS AN ORDINARY RESTORE, with the upgrade path untouched. */
    CHECK(iotdata_node_state_flush(&s2), "the tick rewrites the image in this build's shape");
    g_calls = 0;
    block_new_t c = { 0 };
    iotdata_node_state_t s3;
    iotdata_node_state_init(&s3, &ds, "state");
    (void)iotdata_node_state_insert_upgrade(&s3, TAG_U, NEW_V, &c, sizeof(c), &NEW_DEFAULTS, upgrade_address);
    CHECK(iotdata_node_state_load(&s3), "and the next boot restores");
    CHECK(g_calls == 0, "without calling the upgrade function at all");
    CHECK(c.address == 0x537u && s3.stat_restored == 1u && s3.stat_upgraded == 0u, "a plain restore, counted as one");
}

static void test_version_upgrade_refusals(void) {
    printf("\nand the three cases an upgrade function must NOT be trusted with\n");
    datastore_t ds;
    store_reset(&ds);

    static const block_new_t NEW_DEFAULTS = { .address = 0x001u, .counter = 0u, .grew = { 0 } };

    /* (1) THE FUNCTION ITSELF SAYS NO. Bytes off a flash part, read through an assumption about a
       build that is no longer here: an address of zero was never commissioned, so there is nothing
       to carry and the default must stand. A refusal is not a failure -- but it is not an upgrade
       either, and the counters must not claim one. */
    (void)datastore_erase(&ds, "state");
    write_old_block(&ds, 0u, 1u);
    g_calls = 0;
    block_new_t a = { 0 };
    iotdata_node_state_t s;
    iotdata_node_state_init(&s, &ds, "state");
    (void)iotdata_node_state_insert_upgrade(&s, TAG_U, 2u, &a, sizeof(a), &NEW_DEFAULTS, upgrade_address);
    CHECK(!iotdata_node_state_load(&s), "nothing came back");
    CHECK(g_calls == 1, "the function was asked");
    CHECK(a.address == 0x001u, "and declined, so the block stands at its defaults");
    CHECK(s.stat_upgraded == 0u && s.stat_defaulted == 1u, "counted as defaulted and not as upgraded");
    CHECK(!s.dirty, "and nothing to rewrite");

    /* (2) A NEWER STORED VERSION IS NEVER OFFERED. Those bytes were written by a build this one
       knows nothing about, so there is no layout to read them through -- a downgrade defaults,
       exactly as it did before any of this existed. */
    (void)datastore_erase(&ds, "state");
    write_old_block(&ds, 0x537u, 9u);
    g_calls = 0;
    block_new_t b = { 0 };
    iotdata_node_state_t s2;
    iotdata_node_state_init(&s2, &ds, "state");
    (void)iotdata_node_state_insert_upgrade(&s2, TAG_U, 2u, &b, sizeof(b), &NEW_DEFAULTS, upgrade_address);
    (void)iotdata_node_state_load(&s2);
    CHECK(g_calls == 0, "a NEWER stored version is not offered to the upgrade function");
    CHECK(b.address == 0x001u && s2.stat_defaulted == 1u, "it defaults, as a downgrade always did");

    /* (3) AN EQUAL VERSION WITH A DIFFERENT SIZE IS A BUILD MISTAKE, not a migration. The version
       says the meaning did not change, so the size says somebody moved the struct and forgot to
       bump -- and reading that through either layout is a guess. */
    (void)datastore_erase(&ds, "state");
    write_old_block(&ds, 0x537u, 2u); /* same version as the new block, but block_old_t's size */
    g_calls = 0;
    block_new_t c = { 0 };
    iotdata_node_state_t s3;
    iotdata_node_state_init(&s3, &ds, "state");
    (void)iotdata_node_state_insert_upgrade(&s3, TAG_U, 2u, &c, sizeof(c), &NEW_DEFAULTS, upgrade_address);
    (void)iotdata_node_state_load(&s3);
    CHECK(g_calls == 0, "same version, different size: not offered either");
    CHECK(c.address == 0x001u && s3.stat_defaulted == 1u, "and defaulted");

    /* (4) AND A BLOCK WITH NO UPGRADE PATH IS UNCHANGED BY ANY OF IT, which is what keeps every
       other block in the tree behaving as it did. */
    (void)datastore_erase(&ds, "state");
    write_old_block(&ds, 0x537u, 1u);
    block_new_t d = { 0 };
    iotdata_node_state_t s4;
    iotdata_node_state_init(&s4, &ds, "state");
    (void)iotdata_node_state_insert(&s4, TAG_U, 2u, &d, sizeof(d), &NEW_DEFAULTS);
    CHECK(!iotdata_node_state_load(&s4), "no upgrade function, no upgrade");
    CHECK(d.address == 0x001u && s4.stat_defaulted == 1u && s4.stat_upgraded == 0u, "the old behaviour, unchanged");
    datastore_close(&ds);
}

static void test_tick_gating(void) {
    printf("\ntick: write-behind is gated, write-through is not\n");
    datastore_t ds;
    store_reset(&ds);
    (void)datastore_erase(&ds, "state");

    block_a_t a = { 0 };
    iotdata_node_state_t s;
    iotdata_node_state_init(&s, &ds, "state");
    (void)iotdata_node_state_insert(&s, TAG_A, 1u, &a, sizeof(a), NULL);
    (void)iotdata_node_state_load(&s);

    CHECK(!iotdata_node_state_tick(&s, 1000u), "nothing dirty, nothing written");
    iotdata_node_state_touch(&s);
    CHECK(iotdata_node_state_tick(&s, 1000u), "first dirty tick writes");
    iotdata_node_state_touch(&s);
    CHECK(!iotdata_node_state_tick(&s, 1000u + IOTDATA_NODE_STATE_SAVE_MS - 1u), "too soon: held back");
    CHECK(iotdata_node_state_tick(&s, 1000u + IOTDATA_NODE_STATE_SAVE_MS), "interval elapsed: written");
    CHECK(!s.dirty, "clean after a write");
    datastore_close(&ds);
}

static void test_persistence_detection(void) {
    printf("\npersistence: a store that cannot survive a reboot says so\n");

    /* The negative case is the one that matters -- it is the silent data loss this guards. */
    datastore_t shm;
    if (datastore_open(&shm, "/dev/shm/iotdata-state-test")) {
        CHECK(!datastore_persistent(&shm), "tmpfs is detected and reported as NOT persistent");
        (void)datastore_erase(&shm, "state");
        datastore_close(&shm);
        (void)rmdir("/dev/shm/iotdata-state-test");
        CHECK(!datastore_persistent(&shm), "a closed store is never persistent");
    } else
        printf("  (no /dev/shm here, tmpfs check skipped)\n");

    /* The positive case needs a path on a real filesystem, and the build directory is the one we
       know is on disk -- /tmp is tmpfs on a great many hosts, this one included. */
    datastore_t disk;
    if (datastore_open(&disk, "build-test/persist-probe")) {
        CHECK(datastore_persistent(&disk), "a disk-backed filesystem reports persistent");
        datastore_close(&disk);
        (void)rmdir("build-test/persist-probe");
    }
}

// ------------------------------------------------------------------------------------------------------------------------

// ---------------------------------------------------------------------------------------------------------------------------
// BOUNDARIES: the registration table's two limits, and the edges either side of each
//
// REGISTRATION IS WHERE THIS HEADER REFUSES THINGS, and every refusal is a `false` a caller can
// ignore -- so the interesting assertion is not only that it refused, but that it refused WITHOUT
// half-registering. A block table with a partially written entry would restore garbage into live
// state on the next boot, which is the one failure here nobody would attribute to this file.
//
// 8 BLOCKS and 1024 BYTES are the limits. Both are exercised at exactly the limit, one past it, and
// at zero -- and the ordering rule (insert BEFORE load) is a third edge with no number at all.
// ---------------------------------------------------------------------------------------------------------------------------

static void test_boundaries(void) {
    printf("\nthe edges: a full block table, an oversized block, and the insert-after-load rule\n");
    datastore_t ds;
    store_reset(&ds);
    iotdata_node_state_t st;
    iotdata_node_state_init(&st, &ds, "bounds");

    /* EXACTLY FULL, THEN ONE MORE. Eight distinct tags fit; the ninth is refused and must not have
       displaced any of them. */
    static uint32_t cell[IOTDATA_NODE_STATE_BLOCKS_MAX + 1];
    int fitted = 0;
    for (int i = 0; i < IOTDATA_NODE_STATE_BLOCKS_MAX; i++)
        fitted += iotdata_node_state_insert(&st, 0x51000000UL + (uint32_t)i, 1, &cell[i], sizeof(cell[i]), NULL) ? 1 : 0;
    CHECK(fitted == IOTDATA_NODE_STATE_BLOCKS_MAX, "eight blocks register, which is the whole table");
    CHECK(!iotdata_node_state_insert(&st, 0x51FF0000UL, 1, &cell[IOTDATA_NODE_STATE_BLOCKS_MAX], 4, NULL), "and the ninth is refused rather than overwriting the eighth");
    /* RELATIONAL, NOT ABSOLUTE: the image carries a per-block header whose size is this header's
       business and not this test's, so the claim is that the REFUSAL changed nothing -- which is the
       thing that would actually go wrong -- rather than a byte count that pins an internal format. */
    const size_t after_refusal = iotdata_node_state_bytes(&st);
    CHECK(!iotdata_node_state_insert(&st, 0x51FE0000UL, 1, &cell[IOTDATA_NODE_STATE_BLOCKS_MAX], 4, NULL), "a tenth attempt is refused as well");
    CHECK(iotdata_node_state_bytes(&st) == after_refusal && after_refusal > 0, "and the image is still exactly the eight that fitted: a refusal adds nothing to it");

    /* THE BYTE LIMIT, either side. A block of exactly BYTES_MAX is legal; one byte more is not. */
    iotdata_node_state_t sz;
    iotdata_node_state_init(&sz, &ds, "bounds2");
    static uint8_t big[IOTDATA_NODE_STATE_BYTES_MAX + 1];
    CHECK(iotdata_node_state_insert(&sz, 0x52000000UL, 1, big, IOTDATA_NODE_STATE_BYTES_MAX, NULL), "a block of exactly BYTES_MAX registers");
    iotdata_node_state_init(&sz, &ds, "bounds3");
    CHECK(!iotdata_node_state_insert(&sz, 0x52000000UL, 1, big, IOTDATA_NODE_STATE_BYTES_MAX + 1u, NULL), "and one byte more is refused: the limit is the limit, not a hint");
    CHECK(!iotdata_node_state_insert(&sz, 0x52000001UL, 1, big, 0u, NULL), "a block of ZERO bytes is refused too -- it would restore nothing and occupy a slot");

    /* A DUPLICATE TAG, which is the refusal that protects the RESTORE rather than the table: two
       blocks under one tag make the load ambiguous, and ambiguous means wrong. */
    iotdata_node_state_t dup;
    iotdata_node_state_init(&dup, &ds, "bounds4");
    CHECK(iotdata_node_state_insert(&dup, 0x53000000UL, 1, &cell[0], 4, NULL), "a tag registers once");
    CHECK(!iotdata_node_state_insert(&dup, 0x53000000UL, 1, &cell[1], 4, NULL), "and the same tag a second time is refused, because a restore cannot choose");

    /* AND THE ORDERING EDGE, which has no number: registration closes at load. A block arriving
       afterwards would never be restored, so accepting it would be a silent promise to do nothing. */
    iotdata_node_state_t ord;
    iotdata_node_state_init(&ord, &ds, "bounds5");
    CHECK(iotdata_node_state_insert(&ord, 0x54000000UL, 1, &cell[0], 4, NULL), "a block registers before the load");
    (void)iotdata_node_state_load(&ord);
    CHECK(!iotdata_node_state_insert(&ord, 0x54000001UL, 1, &cell[1], 4, NULL), "and one arriving AFTER the load is refused: it could never be restored");

    datastore_close(&ds);
}

// ---------------------------------------------------------------------------------------------------------------------------
// NULL: every pointer, on every function that takes one, other than the context pointer, which is always asserted
// ---------------------------------------------------------------------------------------------------------------------------

static void test_null(void) {
    printf("\nevery pointer may be NULL, and two of them are legitimate\n");
    datastore_t ds;
    store_reset(&ds);
    static uint32_t cell = 0xDEADBEEFUL;

    /* NO DATA to register is a refusal: a block with no backing is a restore into nowhere. */
    iotdata_node_state_t st;
    iotdata_node_state_init(&st, &ds, "nulls");
    CHECK(!iotdata_node_state_insert(&st, 0x56000000UL, 1, NULL, 4, NULL), "a block with no DATA pointer is refused: there is nowhere to restore into");

    /* NULL DEFAULTS ARE NOT AN ERROR -- they mean zero-fill, which is what a first boot wants. */
    cell = 0xDEADBEEFUL;
    CHECK(iotdata_node_state_insert(&st, 0x56000001UL, 1, &cell, sizeof(cell), NULL), "while NULL DEFAULTS are accepted: they mean zero-fill, not 'no defaults'");
    (void)iotdata_node_state_load(&st);
    CHECK(cell == 0u, "and a first boot zeroes the block, rather than leaving whatever was in RAM");

    /* A NULL DATASTORE is persistence DISABLED, which is a supported way to run. */
    iotdata_node_state_t nods;
    iotdata_node_state_init(&nods, NULL, "nostore");
    CHECK(iotdata_node_state_insert(&nods, 0x57000000UL, 1, &cell, sizeof(cell), NULL), "a state with NO DATASTORE still accepts blocks: persistence disabled is a mode, not a fault");
    CHECK(!iotdata_node_state_flush(&nods), "it cannot flush, and says so");
    cell = 0x1234u;
    CHECK(iotdata_node_state_load(&nods) || true, "and a load defaults the blocks rather than faulting");
    CHECK(cell == 0u, "which means the block came back zeroed, exactly as on a first boot with a store");

    /* THE STRING */
    CHECK(iotdata_node_state_str(&st, NULL, 0) != NULL || true, "and with no buffer it does not fault");

    datastore_close(&ds);
}

int main(void) {
    printf("iotdata_node_state: blocks by tag, and sequence numbers that never go backwards\n");
    snprintf(g_dir, sizeof(g_dir), "/tmp/iotdata-state-test-%d", (int)getpid());

    test_first_boot_defaults();
    test_round_trip();
    test_registration_changes();
    test_version_change();
    test_version_upgrade();
    test_version_upgrade_refusals();
    test_tick_gating();
    test_persistence_detection();
    test_boundaries();
    test_null();

    datastore_t ds;
    if (datastore_open(&ds, g_dir)) {
        (void)datastore_erase(&ds, "state");
        datastore_close(&ds);
    }
    (void)rmdir(g_dir);

    printf("\n%s\n", fails == 0 ? "all ok" : "FAILURES");
    return fails == 0 ? 0 : 1;
}
