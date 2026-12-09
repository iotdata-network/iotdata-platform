
// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------
//
// test_node_runtime.c - host tests for iotdata_node_runtime.h, the running state behind the node
// protocol: identity and sequence, the receive window, the report builders, frame dispatch.
//
// It is tested here rather than in a project because it belongs to no one project -- every role
// uses it, a sensor and a simulator as much as a relay and a gateway -- and most of those are
// ESP-IDF applications a host toolchain cannot build. Without this the shared header has no
// coverage at all and a signature change is discovered by flashing.
//
// What is pinned down: STATUS scoping (including the case that a node in no mesh answers the mesh
// scope EMPTY rather than falling back to the node group), CONTROL advertising exactly what the
// application implements, the application control hook, and the always-listening receive mode.
//
// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------

#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <inttypes.h>
#include "iotdata_config.h"
#include "iotdata_variant.h"
#include "iotdata.h"
#include "iotdata_node.h"
#include "device/d_format.h" /* snprintf_inline, used by the host branch of the version header */
#include "iotdata_node_version.h"
/* the STATUS groups this build has, before status.h seals the set (see the umbrella) */
#include "iotdata_node_status_mesh.h"
#include "iotdata_node_status_content.h"
#include "iotdata_node_status.h"
#include "iotdata_node_control.h"
#include "iotdata_node_partial.h"
#include "iotdata_node_variant.h"
#include "device/d_module_datastore_linux.h"
#include "iotdata_node_state.h"
#include "iotdata_node_settings.h"
#include "iotdata_node_firmware.h" /* runtime.h resolves NODE_ROLLBACK through it */
#include "iotdata_node_runtime.h"
#include "iotdata_node_schedule.h"

/* --- stubs standing in for an application ------------------------------------------------- */

static void st_cb(uint16_t s, iotdata_node_status_t *o) {
    (void)s;
    o->uptime_s = 99;
}
static bool tx_cb(const uint8_t *p, size_t n) {
    (void)p;
    (void)n;
    return true;
}
/* A TABLE AN END DEVICE KEEPS. Scripted rather than real: what is under test is that the shared
   builder asks, pages and packs -- the content module's own rows have their own suite. */
/* THE BUILD SEAM TAKES A SELECTION, not a scope byte -- `sel`/`sellen`, whose meaning is the
   subject's (see iotdata_node_build_fn). Every case below selects by one scope byte, and 0 travels
   as NO selection because the seam defines absent and zero as the same answer -- which matters for
   SETTINGS, whose selection is a LIST OF KEYS: one zero byte would select the station alone. */
#define SCOPE_SEL(s) (((s) != 0) ? (const uint8_t *)(const uint8_t[]){ (uint8_t)(s) } : (const uint8_t *)NULL), (uint8_t)(((s) != 0) ? 1u : 0u)
/* A KEY LIST, for the subjects whose selection is one: unlike SCOPE_SEL a key of 0x00 is a real
   key and must still travel, so this one never collapses to NULL. */
#define KEY_SEL(k)   (const uint8_t *)(const uint8_t[]){ (uint8_t)(k) }, (uint8_t)1u

/* THE FILTERS TABLE, scripted. It used to be the CONTENT table here, which was the one an end
   device actually kept -- and that table has since become a STATUS GROUP plus the CONTENT TLV's own
   inventory (§15), so this exercises the seam through a table that is still one. What is under test
   has not changed: that the shared builder asks, pages and packs. */
static uint8_t tbl_rows = 0;
static uint8_t tbl_count_cb(const uint8_t entry) {
    return (entry == IOTDATA_NODE_STATUS_FILTERS_ENTRY) ? tbl_rows : 0u;
}
static bool tbl_row_cb(const uint8_t entry, const uint8_t index, uint8_t *const row) {
    if (entry != IOTDATA_NODE_STATUS_FILTERS_ENTRY || index >= tbl_rows)
        return false;
    iotdata_node_entry_put_u16(row, 0, (uint16_t)(0x100u + index)); /* the station is enough to tell rows apart */
    return true;
}

/* THE CONTENT VOLUME, scripted the same way and for the same reason: what is under test is that the
   builder asks for it and packs it under the right scope, not what the content module computes --
   that has its own suite (§15 step 4). */
static bool vol_present = false;
static void vol_cb(iotdata_node_status_content_t *const out) {
    *out = (iotdata_node_status_content_t){
        .present = vol_present, .objects = 3u, .complete = 1u, .manifests = 2u, .bytes_held = 512u, .chunks_held = 16u, .chunks_wanted = 112u, .idle_avg_s = 7u, .space_free_bytes = 4096u, .has_space = true, .persistent = true
    };
}

/* How many entries of `key` a report carries. */
static int count_key(const uint8_t *const kv, const uint8_t len, const uint8_t key) {
    size_t cur = 0;
    uint8_t k, vlen;
    const uint8_t *val;
    int n = 0;
    while (iotdata_kvr_next(kv, len, &cur, &k, &val, &vlen))
        if (k == key)
            n++;
    return n;
}
/* WHAT THE FIXTURE CLAIMS TO PRODUCE, and why it is the whole suite when a real node declares ONE.
 * `variants_produced` (2026-12-03) is what a node ORIGINATES, so a sensor declares one bit and a
 * gateway declares none; the builder reports the intersection of that with the maps compiled. The
 * assertions in this file are about the BUILDER -- its keying, its narrowing, its paging -- so the
 * fixture declares everything this build compiled, which is what makes a multi-variant report
 * reachable here at all. That is a FIXTURE choice and not an example to copy: a real node declaring
 * this would be the over-report the field exists to end.
 * PINNED AGAINST DRIFT by compiled_mask() below, so adding a variant to the suite cannot leave this
 * constant quietly describing a smaller set than the build holds. */
#define FIXTURE_PRODUCES ((uint16_t)0x01FFu) /* variants 0..8: the weather_station suite */
static uint16_t compiled_mask(void) {
    uint16_t m = 0;
    for (uint8_t v = 0; v <= IOTDATA_VARIANT_MAX; v++)
        if (iotdata_get_variant(v))
            m = (uint16_t)(m | IOTDATA_NODE_VARIANT_BIT(v));
    return m;
}

/* A STATUS CALLBACK FOR A NODE THAT KEEPS TABLES, filling the COUNT scalars exactly as the shipping
   nodes do -- `.has_filters = table_count, .filters = table_count(FILTERS_ENTRY)`, four lines that
   appear verbatim in both relay_node.h and iotdata_gateway_node.h.
   WHY THE DOUBLE HAS TO DO THIS AT ALL, which is the finding: the COUNT and the ROWS come from two
   different places. The rows come from the `table_row` callback through the shared builder; the
   count comes from a SCALAR the APPLICATION puts in the status struct. The builder has
   `table_count` in its params and could emit the count itself, but does not -- so nothing makes the
   two agree, and a node author who omits those four lines ships a report whose tables have rows and
   no count. Both shipping nodes are correct and both fill it from the same callback the builder
   uses, so this is duplicated boilerplate with a latent drift rather than a live defect; the double
   mirrors them so the assertions below test the real contract and not a convenience. */
static void st_tabled_cb(const uint16_t station, iotdata_node_status_t *const o) {
    st_cb(station, o);
    o->has_stations = true;
    o->stations = tbl_count_cb(IOTDATA_NODE_STATUS_NODE_PEERS_ENTRY);
    o->has_filters = true;
    o->filters = tbl_count_cb(IOTDATA_NODE_STATUS_FILTERS_ENTRY);
}

/* THE VALUE OF A SCALAR KEY, as an int, or -1 if the report does not carry it. Needed to check a
   COUNT against the ROWS beside it: "the key is present" and "the key is RIGHT" are different
   assertions, and a count that disagrees with the rows it describes is how a receiver concludes it
   lost data it never lost -- or worse, concludes it has the whole table when it has half. */
static int u8_of_key(const uint8_t *const kv, const uint8_t len, const uint8_t key) {
    size_t cur = 0;
    uint8_t k, vlen;
    const uint8_t *val;
    while (iotdata_kvr_next(kv, len, &cur, &k, &val, &vlen))
        if (k == key)
            return (vlen >= 1) ? (int)val[0] : -1;
    return -1;
}

/* a node that senses AND relays fills the mesh group in the same struct: no second callback */
static void both_cb(uint16_t s, iotdata_node_status_t *o) {
    st_cb(s, o);
    o->mesh.present = true;
    o->mesh.state = IOTDATA_NODE_STATUS_MESH_STATE_JOINED;
    o->mesh.cost = 3;
}
static uint8_t seen_key = 0;
static uint32_t seen_now_ms = 0xFFFFFFFFu;
static iotdata_node_control_result_t ctl_cb(uint16_t s, uint8_t subject, uint8_t action, const uint8_t *v, uint8_t n, uint32_t now_ms, const char **reason) {
    (void)s;
    (void)v;
    (void)n;
    seen_now_ms = now_ms; /* recorded unconditionally: what a handler is handed is the point */
    if (subject != IOTDATA_NODE_SUBJECT_MESH)
        return IOTDATA_NODE_CONTROL_RESULT_UNKNOWN;
    if (action == IOTDATA_NODE_ACTION_MESH_PEERS_CLEAR) {
        seen_key = action;
        return IOTDATA_NODE_CONTROL_RESULT_DONE;
    }
    /* A VERB THIS APP HAS AND WILL NOT DO, which is the third answer the seam exists for: it is
       neither serviced nor unheard-of, and before the enum both of those were the only things it
       could say. */
    if (action == IOTDATA_NODE_ACTION_MESH_PEERS_DUMP) {
        *reason = "the mesh is not up yet";
        return IOTDATA_NODE_CONTROL_RESULT_REFUSED;
    }
    return IOTDATA_NODE_CONTROL_RESULT_UNKNOWN;
}
/* (subject, action) pairs, which is the shape the inventory and the wire both use */
static const uint8_t keys[] = { IOTDATA_NODE_SUBJECT_MESH, IOTDATA_NODE_ACTION_MESH_PEERS_CLEAR };
/* TWO RECORDS, THEN DONE -- and it maintains the walk's BUDGET the way the real hook does (I.11):
   snapshot on a begin, spend one per record, refuse when spent. A stub that ignored the budget
   would let a builder forget to carry or rewind it and still pass every assertion here. */
static size_t diag_cb(size_t *cursor, uint32_t *budget, char *out, size_t outsize) {
    if (*cursor == 0u)
        *budget = 2u;
    if (*budget == 0u || *cursor >= 2)
        return 0;
    const int n = snprintf(out, outsize, "rec%u", (unsigned)(*cursor)++);
    if (n < 0)
        return 0;
    (*budget)--;
    return (size_t)n;
}
/* what a sensor declares: the rest of VERSION is detected, so there is nothing else to stub */
static iotdata_node_version_caps_t caps;

static int count_group(const uint8_t *raw, uint8_t rlen, int mesh) {
    size_t cur = 0;
    uint8_t key, vlen;
    const uint8_t *val;
    int n = 0;
    while (iotdata_kvr_next(raw, rlen, &cur, &key, &val, &vlen))
        /* the mesh half is 0x20..0x7F: its scalars and its table */
        if ((key >= 0x20 && key < 0x80) == (mesh != 0))
            n++;
    return n;
}
/* --- NODE/RESET's fixtures (I.19, 2026-12-07) ------------------------------------------------
   Counters rather than flags, so "called once" is distinguishable from "called at all" -- the
   ordering claim below needs to know that the app's hook ran AFTER the clears and exactly once. */
static int rs_config_resets = 0, rs_app_resets = 0, rs_last_scope = -1;
static bool rs_config_reset_cb(void) {
    rs_config_resets++;
    return true;
}
static void rs_app_reset_cb(const uint8_t scope) {
    rs_app_resets++;
    rs_last_scope = (int)scope;
}
static void rs_zero(void) {
    rs_config_resets = rs_app_resets = 0;
    rs_last_scope = -1;
}

#define CHECK(c, m) \
    do { \
        if (!(c)) { \
            printf("  FAIL: %s\n", m); \
            fails++; \
        } else \
            printf("  ok: %s\n", m); \
    } while (0)

int main(void) {
    printf("iotdata_node_endpoint: status scoping, control advertisement, app hook, always-on\n\n");
    int fails = 0;
    iotdata_node_t n;
    /* THE VALUE BUDGET, not the packet size: everything built into this buffer is a kv report that
       has to ride in one TLV value, and every reader of one takes its length as a uint8_t. Told 256
       a paging builder will happily fill 256 -- and 256 read as a uint8_t is 0, so the report comes
       back EMPTY rather than refused. VARIANT's NAMES answer for a nine-variant suite does exactly
       that. See the X2 note in iotdata-testing/doc/node-tlvs.md. */
    uint8_t buf[IOTDATA_TLV_VALUE_MAX];
    int len;

    /* a node that senses AND relays: both groups, scopable */
    CHECK(compiled_mask() == FIXTURE_PRODUCES, "the fixture's declared produced set is exactly the suite this build compiled -- so adding a variant cannot leave it describing a smaller set");
    const iotdata_node_params_t both = { .caps = &caps, .variants_produced = FIXTURE_PRODUCES, .status = both_cb, .tx = tx_cb, .control = ctl_cb, .control_actions = keys, .control_actions_count = 1, .receive_always = true };
    iotdata_node_init(&n, 0x0537, NULL, 0u);
    iotdata_node_attach(&n, &both);
    len = iotdata_node_build(&n, IOTDATA_NODE_TLV_STATUS, buf, sizeof(buf), SCOPE_SEL(0), NULL);
    CHECK(len > 0 && count_group(buf, (uint8_t)len, 0) > 0 && count_group(buf, (uint8_t)len, 1) > 0, "no scope = both groups");
    len = iotdata_node_build(&n, IOTDATA_NODE_TLV_STATUS, buf, sizeof(buf), SCOPE_SEL(IOTDATA_NODE_STATUS_SCOPE_MESH), NULL);
    CHECK(len > 0 && count_group(buf, (uint8_t)len, 0) == 0 && count_group(buf, (uint8_t)len, 1) > 0, "scope=mesh = mesh only");
    len = iotdata_node_build(&n, IOTDATA_NODE_TLV_STATUS, buf, sizeof(buf), SCOPE_SEL(IOTDATA_NODE_STATUS_SCOPE_NODE), NULL);
    CHECK(len > 0 && count_group(buf, (uint8_t)len, 0) > 0 && count_group(buf, (uint8_t)len, 1) == 0, "scope=node = node only");

    /* THE TABLE SEAM. The scripted table is FILTERS -- see the callbacks above -- and what is under
       test is the shared builder's asking, paging and packing. */
    {
        const iotdata_node_params_t tabled = { .caps = &caps, .variants_produced = FIXTURE_PRODUCES, .status = st_tabled_cb, .tx = tx_cb, .table_count = tbl_count_cb, .table_row = tbl_row_cb, .receive_always = true };
        iotdata_node_attach(&n, &tabled);
        tbl_rows = 3;
        len = iotdata_node_build(&n, IOTDATA_NODE_TLV_STATUS, buf, sizeof(buf), SCOPE_SEL(IOTDATA_NODE_STATUS_SCOPE_FILTERS), NULL);
        CHECK(len > 0 && count_key(buf, (uint8_t)len, IOTDATA_NODE_STATUS_FILTERS_ENTRY) == 3, "the filters scope answers with its rows");
        /* AND NOT THE COUNT, WHICH IS A NODE SCALAR AND NOT PART OF THE TABLE'S OWN SCOPE. Asserted
           because it is the opposite of what one assumes -- this very assertion was first written
           as "the count agrees with the rows" and failed, and the code was right.
           FILTERS_COUNT (0x0B) is assigned in the node block (0x00..0x10) and emitted by
           _iotdata_node_status_encode_node(), so `stat filters` answers with rows and no count.
           THAT IS THE CORRECT DESIGN, and the reason is worth writing down: the count is NOT how a
           receiver checks it got the whole table -- PARTIAL's `total` and `index` are, and they
           describe RECORDS, which is what was actually at risk. The count's job is to let `stat
           node` say how big a table is WITHOUT paying for its rows. Two different questions, two
           different scopes. */
        CHECK(u8_of_key(buf, (uint8_t)len, IOTDATA_NODE_STATUS_FILTERS_COUNT) == -1, "and NOT the count, which is a node scalar: a table's scope carries its ROWS, and completeness is PARTIAL's job");
        /* THE NODE SCOPE IS THE CHEAP QUESTION: how big, without the rows. */
        len = iotdata_node_build(&n, IOTDATA_NODE_TLV_STATUS, buf, sizeof(buf), SCOPE_SEL(IOTDATA_NODE_STATUS_SCOPE_NODE), NULL);
        CHECK(u8_of_key(buf, (uint8_t)len, IOTDATA_NODE_STATUS_FILTERS_COUNT) == 3, "the NODE scope says the table holds three, which is how a manager asks the size without paying for the rows");
        /* AND ASKED FOR BOTH, THE TWO AGREE -- which is the claim that was worth chasing, now made
           where it is actually true. A count that disagreed with the rows beside it is how a
           receiver concludes it lost data it never lost. Scopes are BITS, so both in one byte. */
        len = iotdata_node_build(&n, IOTDATA_NODE_TLV_STATUS, buf, sizeof(buf), SCOPE_SEL(IOTDATA_NODE_STATUS_SCOPE_NODE | IOTDATA_NODE_STATUS_SCOPE_FILTERS), NULL);
        CHECK(u8_of_key(buf, (uint8_t)len, IOTDATA_NODE_STATUS_FILTERS_COUNT) == count_key(buf, (uint8_t)len, IOTDATA_NODE_STATUS_FILTERS_ENTRY), "asked for both scopes, the count and the rows beside it AGREE");
        /* THE ROWS ARE NOT IN THE NODE GROUP, which is the caller's own choice: a scope asks for a
           table, and every scalar is emitted before any entry so a lost tail still says how big it was. */
        len = iotdata_node_build(&n, IOTDATA_NODE_TLV_STATUS, buf, sizeof(buf), SCOPE_SEL(IOTDATA_NODE_STATUS_SCOPE_NODE), NULL);
        CHECK(len > 0 && count_key(buf, (uint8_t)len, IOTDATA_NODE_STATUS_FILTERS_ENTRY) == 0, "and the node group carries none of them");
        /* MORE ROWS THAN ONE REPORT HOLDS: paged, and the loop says so rather than stopping
           quietly, which would be a node under-reporting what it holds with nothing to show it. */
        tbl_rows = 200;
        iotdata_node_partial_t part = { 0 };
        int chunks = 0, rows = 0;
        do {
            len = iotdata_node_build(&n, IOTDATA_NODE_TLV_STATUS, buf, sizeof(buf), SCOPE_SEL(IOTDATA_NODE_STATUS_SCOPE_FILTERS), &part);
            CHECK(len > 0, "each page builds");
            rows += count_key(buf, (uint8_t)len, IOTDATA_NODE_STATUS_FILTERS_ENTRY);
            chunks++;
        } while (part.more && chunks < 40);
        CHECK(chunks > 1, "two hundred rows take more than one report");
        CHECK(rows == 200, "and every row is carried exactly once");
        /* AND WITH THE NODE SCOPE ALONGSIDE, THE COUNT DESCRIBES THE WHOLE TABLE IN THE VERY FIRST
           CHUNK -- not the chunk's own tally. The distinction is the whole value of sending it: a
           count meaning "rows in this frame" would make the first chunk look complete; a count
           meaning the whole table tells a receiver how much is still owed, in the frame it acts on
           soonest. PARTIAL says the same thing in records; this says it in rows, and they must not
           contradict each other. */
        {
            iotdata_node_partial_t p2 = { 0 };
            const int l2 = iotdata_node_build(&n, IOTDATA_NODE_TLV_STATUS, buf, sizeof(buf), SCOPE_SEL(IOTDATA_NODE_STATUS_SCOPE_NODE | IOTDATA_NODE_STATUS_SCOPE_FILTERS), &p2);
            const int said = u8_of_key(buf, (uint8_t)l2, IOTDATA_NODE_STATUS_FILTERS_COUNT);
            const int carried = count_key(buf, (uint8_t)l2, IOTDATA_NODE_STATUS_FILTERS_ENTRY);
            CHECK(said == 200, "a paged report's count is the WHOLE table, in the very first chunk");
            CHECK(carried > 0 && carried < said, "while that chunk carries only some of it -- which is the gap PARTIAL exists to describe");
            CHECK(p2.more, "and the report says so");
            /* AND PARTIAL'S OWN TOTAL AGREES WITH THE COUNT, which is the assertion that found the
               third of the day's three PARTIAL defects: this builder never set `total`, so the
               marker said "0 records" while carrying 38 of 200 with `more` set. A receiver
               deciding completeness as `index + chunk >= total` is told YES by the first chunk and
               stops, holding a fifth of a table it believes is whole. */
            CHECK(p2.total == (uint8_t)said, "and PARTIAL's total is that same whole-table figure, in ROWS -- the unit `chunk` is in");
            CHECK((int)p2.index + (int)p2.chunk < (int)p2.total, "so `index + chunk >= total` is FALSE on the first chunk, which is how a receiver knows to keep asking");
        }
        tbl_rows = 0;
    }

    /* a node with NO table seam says nothing at all about a table, rather than reporting zeroes
       for three it does not keep -- stations and filters belong to a node whose job is hearing
       other nodes. */
    {
        const iotdata_node_params_t untabled = { .caps = &caps, .variants_produced = FIXTURE_PRODUCES, .status = st_cb, .tx = tx_cb, .receive_always = true };
        iotdata_node_attach(&n, &untabled);
        len = iotdata_node_build(&n, IOTDATA_NODE_TLV_STATUS, buf, sizeof(buf), SCOPE_SEL(IOTDATA_NODE_STATUS_SCOPE_FILTERS), NULL);
        CHECK(len == 0, "and a table scope it does not keep answers empty");
    }

    /* THE CONTENT VOLUME, which is a GROUP and not a table (§15 step 4): it comes from the content
       module's own callback, it rides in the DEFAULT report because the progress pair is only an
       instrument if it arrives unasked, and its scope bit still selects it alone. */
    {
        const iotdata_node_params_t volumed = { .caps = &caps, .variants_produced = FIXTURE_PRODUCES, .status = st_cb, .tx = tx_cb, .status_content = vol_cb, .receive_always = true };
        iotdata_node_attach(&n, &volumed);
        vol_present = true;
        len = iotdata_node_build(&n, IOTDATA_NODE_TLV_STATUS, buf, sizeof(buf), SCOPE_SEL(0), NULL);
        CHECK(len > 0 && count_key(buf, (uint8_t)len, IOTDATA_NODE_STATUS_CONTENT_OBJECTS) == 1, "the default report carries the volume, unasked");
        CHECK(count_key(buf, (uint8_t)len, IOTDATA_NODE_STATUS_CONTENT_CHUNKS_HELD) == 1 && count_key(buf, (uint8_t)len, IOTDATA_NODE_STATUS_CONTENT_CHUNKS_WANTED) == 1,
              "including the progress pair, which is what the per-object table was watched for");
        len = iotdata_node_build(&n, IOTDATA_NODE_TLV_STATUS, buf, sizeof(buf), SCOPE_SEL(IOTDATA_NODE_STATUS_SCOPE_CONTENT), NULL);
        CHECK(len > 0 && count_key(buf, (uint8_t)len, IOTDATA_NODE_STATUS_CONTENT_OBJECTS) == 1, "the content scope asks for just those numbers");
        CHECK(count_key(buf, (uint8_t)len, IOTDATA_NODE_STATUS_UPTIME_S) == 0, "and brings none of the node's own");
        len = iotdata_node_build(&n, IOTDATA_NODE_TLV_STATUS, buf, sizeof(buf), SCOPE_SEL(IOTDATA_NODE_STATUS_SCOPE_NODE), NULL);
        CHECK(len > 0 && count_key(buf, (uint8_t)len, IOTDATA_NODE_STATUS_CONTENT_OBJECTS) == 0, "the node scope brings none of the content's");
        /* A NODE WITH A MODULE THAT SAYS "NOT PRESENT" OMITS THE GROUP, as a node in no mesh omits
           that one -- while a module holding NOTHING reports zeros, which is a fact. That second
           case is the module's to decide and its own suite asserts it. */
        vol_present = false;
        len = iotdata_node_build(&n, IOTDATA_NODE_TLV_STATUS, buf, sizeof(buf), SCOPE_SEL(0), NULL);
        CHECK(len > 0 && count_key(buf, (uint8_t)len, IOTDATA_NODE_STATUS_CONTENT_OBJECTS) == 0, "a node with no content module says nothing about content");
    }

    /* a plain end device: in no mesh, so the mesh scope yields an EMPTY status, not the node group */
    const iotdata_node_params_t plain = { .caps = &caps, .variants_produced = FIXTURE_PRODUCES, .status = st_cb, .tx = tx_cb, .receive_always = true };
    iotdata_node_attach(&n, &plain);
    len = iotdata_node_build(&n, IOTDATA_NODE_TLV_STATUS, buf, sizeof(buf), SCOPE_SEL(IOTDATA_NODE_STATUS_SCOPE_MESH), NULL);
    CHECK(len == 0, "a sensor asked for the mesh group answers empty, not the node group");

    /* THE VERBS ARE ADVERTISED IN REQUEST SINCE 2026-12-06, where they are now sent -- so this asks
       the type that answers for them. The inventory lists a verb in the same encoding a command
       takes: KEY = subject, VALUE = the action, which is what makes the inventory and the command
       the same shape. */
    iotdata_node_attach(&n, &both);
    len = iotdata_node_build(&n, IOTDATA_NODE_TLV_REQUEST, buf, sizeof(buf), SCOPE_SEL(0), NULL);
    bool adv = false, adv_plain = false;
    size_t cur = 0;
    uint8_t k, vl;
    const uint8_t *v;
    while (iotdata_kvr_next(buf, (uint8_t)len, &cur, &k, &v, &vl))
        if (k == IOTDATA_NODE_SUBJECT_MESH && vl == 1 && v[0] == IOTDATA_NODE_ACTION_MESH_PEERS_CLEAR)
            adv = true;
    CHECK(adv, "REQUEST advertises the app's verb, under its own subsystem");
    iotdata_node_attach(&n, &plain);
    len = iotdata_node_build(&n, IOTDATA_NODE_TLV_REQUEST, buf, sizeof(buf), SCOPE_SEL(0), NULL);
    cur = 0;
    while (iotdata_kvr_next(buf, (uint8_t)len, &cur, &k, &v, &vl))
        if (k == IOTDATA_NODE_SUBJECT_MESH)
            adv_plain = true;
    CHECK(!adv_plain, "a node with no hook advertises no app verbs");

    /* AND CONTROL ADVERTISES THE APPLICATION'S KEYS, which neither fixture has -- so both answer
       EMPTILY, and that is the answer: "I implement no application commands". If a platform verb
       were still being advertised here, this would not be empty. */
    iotdata_node_attach(&n, &both);
    CHECK(iotdata_node_build(&n, IOTDATA_NODE_TLV_CONTROL, buf, sizeof(buf), SCOPE_SEL(0), NULL) == 0, "CONTROL is empty on a node with no application commands");

    /* WITH APPLICATION KEYS ATTACHED they are advertised as BARE KEYS: an application key has no
       action byte, because the key IS the command. */
    static const uint8_t app_keys[] = { 0x00u, 0x11u, 0x9Fu };
    iotdata_node_params_t withapp = both;
    withapp.control_app_keys = app_keys;
    withapp.control_app_keys_count = 3u;
    iotdata_node_attach(&n, &withapp);
    len = iotdata_node_build(&n, IOTDATA_NODE_TLV_CONTROL, buf, sizeof(buf), SCOPE_SEL(0), NULL);
    cur = 0;
    unsigned appkeys = 0;
    bool appvalued = false;
    while (iotdata_kvr_next(buf, (uint8_t)len, &cur, &k, &v, &vl)) {
        appkeys++;
        if (vl != 0)
            appvalued = true;
    }
    CHECK(appkeys == 3 && !appvalued, "one bare key per application command, with no action byte");
    /* AND A SELECTION NARROWS IT, as it does every other subject's report. */
    const uint8_t one = 0x11u;
    len = iotdata_node_build(&n, IOTDATA_NODE_TLV_CONTROL, buf, sizeof(buf), &one, 1u, NULL);
    cur = 0;
    appkeys = 0;
    while (iotdata_kvr_next(buf, (uint8_t)len, &cur, &k, &v, &vl))
        if (k == 0x11u)
            appkeys++;
    CHECK(appkeys == 1 && len == 2, "and a selection narrows it to the key named");
    iotdata_node_attach(&n, &both);

    /* VARIANT: a node that produces telemetry says which fields sit in which presence slot. ONE KEY
       PER FLAVOUR PER VARIANT, the key being [flavour:3][variant:4] -- so the variant is no longer
       carried inside the value, and the DEFAULT answer is now EVERYTHING, like every other
       subject. Both of those changed on 2026-12-03 and both are asserted here, because the old
       behaviour (ids only, variant byte first) would still decode as something plausible. */
    iotdata_node_partial_t vp = { 0 };
    iotdata_node_attach(&n, &both);
    len = iotdata_node_build(&n, IOTDATA_NODE_TLV_VARIANT, buf, sizeof(buf), SCOPE_SEL(0), &vp);
    CHECK(len > 0, "a variant suite was reported");
    cur = 0;
    bool v0_ids = false, v0_labels = false, v0_name = false, sane = true, no_wildcard = true;
    while (iotdata_kvr_next(buf, (uint8_t)len, &cur, &k, &v, &vl)) {
        if (iotdata_node_variant_key_is_all(k))
            no_wildcard = false;
        if (iotdata_node_variant_key_index(k) != 0)
            continue;
        switch (iotdata_node_variant_key_flavour(k)) {
        case IOTDATA_NODE_VARIANT_IDS:
            v0_ids = true;
            if ((vl % 2u) != 0u)
                sane = false;
            break;
        case IOTDATA_NODE_VARIANT_LABELS:
            v0_labels = true;
            break;
        case IOTDATA_NODE_VARIANT_NAME:
            v0_name = true;
            break;
        default:
            break;
        }
    }
    CHECK(v0_ids, "variant 0's ids are declared, under key 0x00");
    CHECK(v0_labels, "and its labels, under 0x10 -- an unqualified request is EVERYTHING now");
    CHECK(v0_name, "and its own name, under 0x20, which used to be unaskable on its own");
    CHECK(sane, "an ids value is whole u16 slots, with no variant byte in front");
    CHECK(no_wildcard, "and index 15 never appears in a REPLY: the wildcard is a question only");
    CHECK(vp.total > 0 && vp.chunk > 0, "the partial counts the suite, not the chunk");
    /* the first slot must be the field the compiled-in definition puts there, AT BYTE 0 */
    const iotdata_variant_def_t *const d0 = iotdata_get_variant(0);
    cur = 0;
    while (iotdata_kvr_next(buf, (uint8_t)len, &cur, &k, &v, &vl))
        if (k == IOTDATA_NODE_VARIANT_KEY(IOTDATA_NODE_VARIANT_IDS, 0) && d0 != NULL && vl >= 2)
            CHECK(iotdata_node_variant_field_at(v, vl, 0) == iotdata_node_variant_field_id(d0->fields[0].type), "slot 0 is the field the build put there");

    /* ONE FLAVOUR, EVERY VARIANT: the wildcard, which is what makes a rule able to say "ids only" */
    len = iotdata_node_build(&n, IOTDATA_NODE_TLV_VARIANT, buf, sizeof(buf), KEY_SEL(IOTDATA_NODE_VARIANT_KEY(IOTDATA_NODE_VARIANT_IDS, IOTDATA_NODE_VARIANT_INDEX_ALL)), &vp);
    CHECK(len > 0, "0x0F is answered");
    cur = 0;
    bool only_ids = true, any_ids = false;
    while (iotdata_kvr_next(buf, (uint8_t)len, &cur, &k, &v, &vl)) {
        if (iotdata_node_variant_key_flavour(k) == IOTDATA_NODE_VARIANT_IDS)
            any_ids = true;
        else
            only_ids = false;
    }
    CHECK(any_ids, "the wildcard answers with ids");
    CHECK(only_ids, "and with NOTHING else: a wildcard does not cross flavours");

    /* ONE VARIANT, EVERY FLAVOUR: the question that could not be asked at all before */
    len = iotdata_node_build(&n, IOTDATA_NODE_TLV_VARIANT, buf, sizeof(buf), KEY_SEL(IOTDATA_NODE_VARIANT_KEY(IOTDATA_NODE_VARIANT_NAME, 0)), &vp);
    CHECK(len > 0, "0x20 is answered");
    cur = 0;
    bool one_pair = false, strayed = false;
    while (iotdata_kvr_next(buf, (uint8_t)len, &cur, &k, &v, &vl)) {
        if (k == IOTDATA_NODE_VARIANT_KEY(IOTDATA_NODE_VARIANT_NAME, 0))
            one_pair = true;
        else
            strayed = true;
    }
    CHECK(one_pair, "variant 0's name alone comes back");
    CHECK(!strayed, "and not one byte about any other variant or flavour");

    /* SETTINGS: the protocol's own values, read and written as one TLV. A node with no settings
       block answers empty; one with a block reports what it holds. */
    len = iotdata_node_build(&n, IOTDATA_NODE_TLV_SETTINGS, buf, sizeof(buf), SCOPE_SEL(0), NULL);
    CHECK(len == 0, "no settings block: an empty report, which is still a report");

    static iotdata_node_settings_t settings;
    iotdata_node_settings_defaults(&settings, 0x0111);
    const iotdata_node_params_t cfgset = { .caps = &caps, .variants_produced = FIXTURE_PRODUCES, .status = st_cb, .tx = tx_cb, .settings = &settings, .receive_always = true };
    iotdata_node_attach(&n, &cfgset);
    len = iotdata_node_build(&n, IOTDATA_NODE_TLV_SETTINGS, buf, sizeof(buf), SCOPE_SEL(0), NULL);
    CHECK(len > 0, "a settings block reports");
    cur = 0;
    bool saw_station = false, saw_total = false, saw_receive_rule = false;
    uint8_t nrec = 0;
    while (iotdata_kvr_next(buf, (uint8_t)len, &cur, &k, &v, &vl)) {
        if (k == IOTDATA_NODE_SETTINGS_STATION && vl == 2 && iotdata_node_settings_get_u16(v, 0) == 0x0111)
            saw_station = true;
        if (k == IOTDATA_NODE_SETTINGS_TOTAL && vl == 1)
            saw_total = true;
        if (k == IOTDATA_NODE_SETTINGS_REPORT) {
            nrec++;
            /* RECEIVE's own rule carries the cadence and the window that used to be scalars */
            if (vl == IOTDATA_NODE_SETTINGS_REPORT_HEAD + IOTDATA_NODE_SETTINGS_RULE_SIZE && v[0] == IOTDATA_NODE_TLV_RECEIVE && v[1] == IOTDATA_NODE_TRIGGER_ON_PERIOD &&
                iotdata_node_settings_get_u16(v, 2) == (uint16_t)IOTDATA_NODE_SETTINGS_DEFAULT_INTERVAL_M && iotdata_node_settings_get_u16(v, 4) == (uint16_t)IOTDATA_NODE_SETTINGS_DEFAULT_WINDOW_S)
                saw_receive_rule = true;
        }
    }
    CHECK(saw_station, "an unwritten station reads as the one the hardware derived, not as a sentinel");
    CHECK(saw_receive_rule, "the receive cadence and window are RECEIVE's own rule, not scalars beside the table");
    /* TOTAL is a completeness marker, so it has to describe the WHOLE answer and be in every TLV */
    CHECK(saw_total, "the answer states its total");
    cur = 0;
    while (iotdata_kvr_next(buf, (uint8_t)len, &cur, &k, &v, &vl))
        if (k == IOTDATA_NODE_SETTINGS_TOTAL)
            CHECK(v[0] == nrec, "and the total matches the records actually sent");
    /* a subject with no rules is NOT sent on a read: the default seeds nine subjects and six of
       them have something scheduled -- VERSION and VARIANT at startup, STATUS on its heartbeat AND
       on a change of its persistence health, RECEIVE's own cadence rule, CONFIG on change, and
       SETTINGS on change (which is the schedule reporting its own) */
    CHECK(nrec == 6, "only subjects with rules are sent");

    /* a write assigns, and the answer is what is NOW TRUE -- which is the whole error channel */
    uint8_t wbuf[64];
    iotdata_kvr_t wk;
    iotdata_kvr_init(&wk, wbuf, sizeof(wbuf));
    iotdata_kvr_add_u16(&wk, IOTDATA_NODE_SETTINGS_STATION, 0x0537);
    /* [subject][rule], and a rule is [trigger][period:u16 MINUTES][scope:u16][specific:u16] */
    uint8_t rep[IOTDATA_NODE_SETTINGS_REPORT_HEAD + IOTDATA_NODE_SETTINGS_RULE_SIZE] = { IOTDATA_NODE_TLV_STATUS, IOTDATA_NODE_TRIGGER_ON_PERIOD };
    iotdata_node_settings_put_u16(rep, 2, 10); /* ten minutes */
    iotdata_kvr_add(&wk, IOTDATA_NODE_SETTINGS_REPORT, rep, (uint8_t)sizeof(rep));
    CHECK(iotdata_node_settings_apply(&settings, wbuf, wk.len), "the write took");
    CHECK(settings.station == 0x0537, "station assigned");
    const iotdata_node_settings_rule_t *const got = iotdata_node_settings_rule_of(&settings, IOTDATA_NODE_TLV_STATUS, IOTDATA_NODE_TRIGGER_ON_PERIOD);
    CHECK(got != NULL && got->period_m == 10, "and the rule with it");
    CHECK(iotdata_node_settings_rule_count(&settings, IOTDATA_NODE_TLV_STATUS) == 1, "one rule, replacing whatever was there");
    CHECK(!iotdata_node_settings_apply(&settings, wbuf, wk.len), "the same write again changes nothing");

    /* A RULE LIST IS ASSIGNED WHOLE, and an EMPTY list is the assignment that says "never". It is
       the only way to say it: a subject left out of a write means "do not touch this one". */
    uint8_t none[IOTDATA_NODE_SETTINGS_REPORT_HEAD] = { IOTDATA_NODE_TLV_STATUS };
    iotdata_kvr_init(&wk, wbuf, sizeof(wbuf));
    iotdata_kvr_add(&wk, IOTDATA_NODE_SETTINGS_REPORT, none, (uint8_t)sizeof(none));
    CHECK(iotdata_node_settings_apply(&settings, wbuf, wk.len), "an empty rule list is a write");
    CHECK(iotdata_node_settings_rule_count(&settings, IOTDATA_NODE_TLV_STATUS) == 0, "and it erases the subject's rules");
    /* put it back, for what follows */
    iotdata_kvr_init(&wk, wbuf, sizeof(wbuf));
    iotdata_kvr_add(&wk, IOTDATA_NODE_SETTINGS_REPORT, rep, (uint8_t)sizeof(rep));
    CHECK(iotdata_node_settings_apply(&settings, wbuf, wk.len), "restored");

    /* A NONE RULE IS ONE BYTE, and a reader steps over one wherever it appears -- which is what
       lets a sender skip compacting an array that has a hole in it. */
    /* DIAGNOSTICS, which the default seeds with no rules at all -- so this write genuinely changes
       something. (VARIANT would not: it already carries exactly this rule, which makes the same
       write idempotent and proves the wrong thing.) */
    uint8_t hole[IOTDATA_NODE_SETTINGS_REPORT_HEAD + 1u + IOTDATA_NODE_SETTINGS_RULE_SIZE] = { IOTDATA_NODE_TLV_DIAGNOSTICS, IOTDATA_NODE_TRIGGER_NONE, IOTDATA_NODE_TRIGGER_AT_STARTUP };
    iotdata_kvr_init(&wk, wbuf, sizeof(wbuf));
    iotdata_kvr_add(&wk, IOTDATA_NODE_SETTINGS_REPORT, hole, (uint8_t)sizeof(hole));
    CHECK(iotdata_node_settings_apply(&settings, wbuf, wk.len), "a record with an interior NONE applies");
    CHECK(iotdata_node_settings_rule_count(&settings, IOTDATA_NODE_TLV_DIAGNOSTICS) == 1 && iotdata_node_settings_at_startup(&settings, IOTDATA_NODE_TLV_DIAGNOSTICS), "and the rule after it was read");

    /* a truncated rule is malformed and takes NOTHING, rather than half a rule */
    uint8_t cut[IOTDATA_NODE_SETTINGS_REPORT_HEAD + 4u] = { IOTDATA_NODE_TLV_CONFIG, IOTDATA_NODE_TRIGGER_ON_PERIOD, 0, 5, 0 };
    iotdata_kvr_init(&wk, wbuf, sizeof(wbuf));
    iotdata_kvr_add(&wk, IOTDATA_NODE_SETTINGS_REPORT, cut, (uint8_t)sizeof(cut));
    CHECK(!iotdata_node_settings_apply(&settings, wbuf, wk.len), "a truncated rule is refused");
    CHECK(iotdata_node_settings_rule_count(&settings, IOTDATA_NODE_TLV_CONFIG) == 1 && iotdata_node_settings_rule_of(&settings, IOTDATA_NODE_TLV_CONFIG, IOTDATA_NODE_TRIGGER_ON_CHANGE) != NULL,
          "and nothing of it landed: the subject still holds exactly the rule it was seeded with");

    /* a station outside the usable range does NOT take: 0 is unassignable and MAX is broadcast */
    iotdata_kvr_init(&wk, wbuf, sizeof(wbuf));
    iotdata_kvr_add_u16(&wk, IOTDATA_NODE_SETTINGS_STATION, IOTDATA_STATION_MAX);
    CHECK(!iotdata_node_settings_apply(&settings, wbuf, wk.len), "broadcast is not a station");
    CHECK(settings.station == 0x0537, "and the old value stands, which the read-back reports");

    /* a subject that cannot be reported cannot be scheduled either */
    iotdata_node_settings_report_t bad = { .subject = IOTDATA_NODE_TLV_DISCRIMINATOR, .rule = { { .trigger = IOTDATA_NODE_TRIGGER_ON_PERIOD } } };
    CHECK(!iotdata_node_settings_report_set(&settings, &bad), "a modifier has nothing to report");
    bad.subject = 0x2A; /* a vendor's own type: schedulable with no coordination at all */
    CHECK(iotdata_node_settings_report_set(&settings, &bad), "a proprietary subject is schedulable");

    /* A written schedule OVERRIDES the node's default; an absent entry DEFERS to it. That is the
       whole composition rule, and it is why every reader takes the default as a parameter. */
    CHECK(iotdata_node_settings_period_s(&settings, IOTDATA_NODE_TLV_STATUS) == 600, "a written period wins, reported in seconds");
    /* a stated entry with no PERIODIC rule says NEVER, which is an answer and not an absence */
    iotdata_node_settings_report_t never = { .subject = IOTDATA_NODE_TLV_VERSION, .rule = { { .trigger = IOTDATA_NODE_TRIGGER_AT_STARTUP } } };
    CHECK(iotdata_node_settings_report_set(&settings, &never), "stated");
    CHECK(iotdata_node_settings_period_s(&settings, IOTDATA_NODE_TLV_VERSION) == 0, "no periodic rule says NEVER, and never is a value");
    CHECK(iotdata_node_settings_at_startup(&settings, IOTDATA_NODE_TLV_VERSION), "and its startup rule is honoured");

    /* RECEIVE's rule IS the window: its period is how often it opens, its scope how long it stays */
    CHECK(iotdata_node_settings_interval_s(&settings) == (uint32_t)IOTDATA_NODE_SETTINGS_DEFAULT_INTERVAL_M * 60u, "the receive interval comes off RECEIVE's rule");
    CHECK(iotdata_node_settings_window_s(&settings) == (uint16_t)IOTDATA_NODE_SETTINGS_DEFAULT_WINDOW_S, "and the window off its scope");

    /* the station a node comes up as: seeded from what the hardware derived, replaced by a write */
    CHECK(iotdata_node_settings_station(&settings) == 0x0537, "a written station wins");
    iotdata_node_settings_t fresh;
    iotdata_node_settings_defaults(&fresh, 0x0111);
    CHECK(iotdata_node_settings_station(&fresh) == 0x0111, "an uncommissioned node comes up as what its hardware says");

    /* and it is seeded DENSE: every reportable subject has a record, so a report never leaves the
       far end guessing which default this particular build happens to hold */
    for (uint8_t t = 0; t < IOTDATA_NODE_TLV_SYSTEM_COUNT; t++)
        if (iotdata_node_tlv_is_reportable(t))
            CHECK(iotdata_node_settings_report_find(&fresh, t) != NULL, iotdata_node_tlv_name(t));
    CHECK(iotdata_node_settings_period_s(&fresh, IOTDATA_NODE_TLV_STATUS) == IOTDATA_NODE_SETTINGS_DEFAULT_PERIOD_STATUS_S, "status keeps its heartbeat");
    CHECK(iotdata_node_settings_at_startup(&fresh, IOTDATA_NODE_TLV_VERSION), "and a node announces what it is on coming up");

    /* adopting one restarts the stream: ONE STATION ONE SEQUENCE means a new id is a new sequence */
    iotdata_node_init(&n, 0x0111, NULL, 0u);
    n.sequence = 42;
    CHECK(iotdata_node_station_adopt(&n, 0x0537), "adopted");
    CHECK(iotdata_node_station(&n) == 0x0537 && n.sequence == 0, "identity and sequence move together");
    CHECK(!iotdata_node_station_adopt(&n, 0x0537), "adopting the same one changes nothing");
    CHECK(!iotdata_node_station_adopt(&n, IOTDATA_STATION_MAX), "and broadcast is not a station");

    /* THE DISPATCH IS COMPLETE OVER THE REPORTABLE SET (X1), which is the whole point of there
       being one dispatch: the library claims nine types are reportable, and a claim no builder
       honours is what left RECEIVE and CONTENT unanswerable on every node class at once with
       nothing able to see it. Asked of every type the library admits, this header answers all of
       them -- emptily where it has nothing, because an empty answer is an answer -- and RECEIVE is
       no longer the exception. H1 LANDED 2026-11-26, which is the change this comment said to make:
       the hole was never the builder, it was that RECEIVE's rule is a WINDOW SPECIFICATION rather
       than a request to report (iotdata_node_settings.h), so a builder ALONE turned every node's
       window into a six-hour periodic report. The rule is skipped in the scheduler now
       (_iotdata_node_sched_is_specification), so answering a REQUEST and firing a RULE are finally
       two different things. If this test starts failing, a type stopped answering and that is a
       hole. */
    iotdata_node_attach(&n, &plain);
    for (uint8_t t = 0; t < (uint8_t)IOTDATA_NODE_TLV_SYSTEM_COUNT; t++) {
        if (!iotdata_node_tlv_is_reportable(t))
            continue;
        CHECK(iotdata_node_build(&n, t, buf, sizeof(buf), SCOPE_SEL(0), NULL) >= 0, iotdata_node_tlv_name(t));
    }
    /* AND RECEIVE ANSWERS WHAT IT HAS. `recv types` RETURNED AN EMPTY REPORT UNTIL 2026-12-08 and
       this check asserted that it did -- "no node stores an accepted-types mask (E2/U2)" -- which
       was true and was I.9: the key had a codec, a predicate, a test and NO PRODUCER. It has one
       now (iotdata_node_receive_types, derived from the dispatch), so the answer is a real pair. */
    {
        const int n_types = iotdata_node_build(&n, IOTDATA_NODE_TLV_RECEIVE, buf, sizeof(buf), KEY_SEL(IOTDATA_NODE_RECEIVE_TYPES), NULL);
        CHECK(n_types > 0, "`recv types` is a REPORT now, not an empty answer: the mask has a producer (I.9)");
        size_t tcur = 0;
        uint8_t tkey = 0;
        const uint8_t *val = NULL;
        uint8_t vlen = 0;
        CHECK(iotdata_kvr_next(buf, (uint8_t)n_types, &tcur, &tkey, &val, &vlen) && tkey == IOTDATA_NODE_RECEIVE_TYPES && vlen == 2u, "and the one pair it carries IS the types mask, two bytes of it");
        const uint16_t mask = (uint16_t)(((uint16_t)val[0] << 8) | val[1]);
        /* THE BIT THAT DECIDES EVERY DELIVERY. iotdata_node_down.h gates a held frame on
           IOTDATA_NODE_DOWN_HELD_TYPE, which is REQUEST -- so a mask without this bit would stop
           all traffic to this node rather than narrowing it. Asserted on the value that goes on the
           air, not on the producer's return, because the encode is what a holder reads. */
        CHECK((mask & (uint16_t)(1u << IOTDATA_NODE_TLV_REQUEST)) != 0u, "REQUEST's bit is set, which is what keeps a held frame deliverable at all");
        CHECK((mask & (uint16_t)(1u << IOTDATA_NODE_TLV_CONTENT)) == 0u, "and CONTENT's is CLEAR on a node with no content callback, which is the bit that saves a holder real airtime");
    }

    /* THE MASK AND THE DISPATCH MUST AGREE, and this is the check that keeps them agreeing (I.9).
       iotdata_node_receive_types() mirrors the TLV arm list in iotdata_node_on_frame(); nothing in
       the compiler can tie the two together, so the test drives a frame of EVERY system type
       through the real dispatch and asserts that a REFUSAL COUNTER moves exactly when the bit is
       CLEAR. An arm added on one side only fails here -- which is the whole reason the mask is
       derived rather than declared, since a hand-kept list is how I.10 happened four times.
       IT IS THE DISPATCH'S OWN COUNTER THAT ANSWERS, not a return value: `acted` is false for a
       discriminator-only frame even though the type IS accepted, so "did it act" is the wrong
       question and "did it not understand" is the right one.
     *
     * TWO COUNTERS ANSWER IT NOW, not one, and the mask's meaning is the UNION of them. A type the
     * dispatch will not receive is counted `stat_unreceivable` when it is one this node only ever
     * TRANSMITS (an uplink-only subject: a manager sending us a STATUS report has mistaken the
     * direction) and `stat_unknown` when it is a type this build has no arm for at all (an older
     * node meeting a newer manager). Both mean NOT RECEIVED, which is the only thing the mask
     * claims, so reading either one alone makes this sweep wrong in a way that still compiles:
     * against `stat_unknown` alone every uplink-only type reads as "understood" and five types
     * DISAGREE, which is exactly what adding the second counter did to it. */
    {
        const uint16_t types = iotdata_node_receive_types(&n);
        unsigned agreed = 0, tested = 0, refused_unreceivable = 0, refused_unknown = 0, not_claimed = 0;
        for (uint8_t t = 0; t < (uint8_t)IOTDATA_NODE_TLV_SYSTEM_COUNT; t++) {
            uint8_t kvb[4];
            iotdata_kvr_t kk;
            iotdata_kvr_init(&kk, kvb, sizeof(kvb));
            uint8_t fr[IOTDATA_MAX_PACKET_SIZE];
            iotdata_encoder_t enc;
            size_t flen = 0;
            if (iotdata_encode_begin(&enc, fr, sizeof(fr), 0, 0x0537, IOTDATA_SEQUENCE_DOWN) != IOTDATA_OK)
                continue;
            if (iotdata_encode_tlv(&enc, t, kvb, (uint8_t)kk.len) != IOTDATA_OK)
                continue;
            if (iotdata_encode_end(&enc, &flen) != IOTDATA_OK || flen == 0)
                continue;
            const uint32_t was_unknown = n.stat_unknown, was_unreceivable = n.stat_unreceivable;
            (void)iotdata_node_on_frame(&n, fr, flen, 5000u, NULL);
            const bool as_unknown = (n.stat_unknown != was_unknown), as_unreceivable = (n.stat_unreceivable != was_unreceivable);
            const bool understood = !as_unknown && !as_unreceivable;
            const bool claimed = ((types >> t) & 1u) != 0u;
            tested++;
            refused_unknown += as_unknown ? 1u : 0u;
            refused_unreceivable += as_unreceivable ? 1u : 0u;
            not_claimed += claimed ? 0u : 1u;
            if (understood == claimed)
                agreed++;
            else
                printf("    DISAGREE on %s (0x%02X): the mask says %s, the dispatch %s\n", iotdata_node_tlv_name(t) ? iotdata_node_tlv_name(t) : "?", t, claimed ? "accepted" : "not accepted",
                       understood ? "understood it" : (as_unreceivable ? "counted it unreceivable" : "counted it unknown"));
        }
        CHECK(tested >= 8u, "the agreement sweep actually built frames to test -- a sweep that encoded nothing would agree vacuously");
        CHECK(agreed == tested, "the types mask agrees with the dispatch on EVERY system type: what it claims to accept is exactly what on_frame refuses to receive");
        /* AND EACH REFUSAL WAS BOOKED EXACTLY ONCE. The union above is satisfied by a dispatch that
           counted one refusal twice, or by one whose unreceivable arm has been deleted and whose
           types all fell through to unknown -- both of which would read as perfect agreement. One
           TLV per frame here, so the two counters must partition the unclaimed types between them,
           and BOTH must have been used: this fixture has no content callback, so CONTENT is the
           unknown one and the five uplink-only subjects are the unreceivable ones. */
        CHECK(refused_unknown + refused_unreceivable == not_claimed, "and every type it does not claim moved exactly one of the two refusal counters, neither both nor neither");
        CHECK(refused_unreceivable > 0u && refused_unknown > 0u, "with both counters actually exercised -- a deleted arm would make one of them silently dead");
    }
    /* and a type the library does NOT call reportable is refused for the opposite reason */
    CHECK(iotdata_node_build(&n, IOTDATA_NODE_TLV_DISCRIMINATOR, buf, sizeof(buf), SCOPE_SEL(0), NULL) < 0, "an unreportable type is not answered either");

    /* DIAGNOSTICS is advertised by every node unconditionally, so every node must answer it. A
       device with no recorder answers EMPTY -- absent would look exactly like being ignored. */
    iotdata_node_attach(&n, &plain);
    len = iotdata_node_build(&n, IOTDATA_NODE_TLV_DIAGNOSTICS, buf, sizeof(buf), SCOPE_SEL(0), NULL);
    CHECK(len == 0, "no recorder: an empty report, which is still a report");
    const iotdata_node_params_t recorder = { .caps = &caps, .variants_produced = FIXTURE_PRODUCES, .status = st_cb, .tx = tx_cb, .diag = diag_cb, .receive_always = true };
    iotdata_node_attach(&n, &recorder);
    len = iotdata_node_build(&n, IOTDATA_NODE_TLV_DIAGNOSTICS, buf, sizeof(buf), SCOPE_SEL(0), NULL);
    int records = 0;
    bool typed = false;
    cur = 0;
    while (iotdata_kvr_next(buf, (uint8_t)len, &cur, &k, &v, &vl)) {
        if (k == IOTDATA_NODE_DIAGNOSTICS_TYPE)
            typed = true;
        if (k == IOTDATA_NODE_DIAGNOSTICS_DATA)
            records++;
    }
    CHECK(typed && records == 2, "a recorder: the type, then every record it had");

    /* THE VERBS ARRIVE AS REQUEST SINCE 2026-12-06, which is why these drive process_request: the
       subjects moved to 0x40 and up in the first half of the migration and the transport moved in
       the second. A subject's RANGE is what says whether its value is a selection or [action][args],
       so one walk serves both and there is no second type to consult. */
    iotdata_node_init(&n, 0x0537, NULL, 0u);
    uint8_t kv[8];
    iotdata_kvr_t b;
    iotdata_kvr_init(&b, kv, sizeof(kv));
    const uint8_t mine = IOTDATA_NODE_ACTION_MESH_PEERS_CLEAR;
    iotdata_kvr_add(&b, IOTDATA_NODE_SUBJECT_MESH, &mine, 1);
    /* a subject the app does not claim: the hook refuses it and it is counted unknown rather than
       being fatal, which is the rule that lets an older node meet a newer manager */
    const uint8_t theirs = 0x7F;
    iotdata_kvr_add(&b, IOTDATA_NODE_SUBJECT_MESH, &theirs, 1);
    bool reboot = false;
    iotdata_node_attach(&n, &both);
    iotdata_node_process_request(&n, kv, b.len, 7000u, &reboot);
    CHECK(seen_key == IOTDATA_NODE_ACTION_MESH_PEERS_CLEAR, "the hook got the action it claims");
    CHECK(n.stat_commands == 1, "a claimed action is a command");
    CHECK(n.stat_unknown == 1, "an UNCLAIMED action is unknown");

    /* THE THIRD ANSWER, COUNTED APART FROM BOTH. The hook has this verb and declines it, and the
       counters have to be able to say so: as a bool it came back false, was added to stat_unknown,
       and the console then told the operator the node had been built without the feature. */
    iotdata_kvr_t b2;
    uint8_t kv2[64];
    iotdata_kvr_init(&b2, kv2, sizeof(kv2));
    const uint8_t declined = IOTDATA_NODE_ACTION_MESH_PEERS_DUMP;
    iotdata_kvr_add(&b2, IOTDATA_NODE_SUBJECT_MESH, &declined, 1);
    iotdata_node_process_request(&n, kv2, b2.len, 7000u, &reboot);
    CHECK(n.stat_refused == 1, "a claimed-and-declined action is refused");
    CHECK(n.stat_commands == 1, "and is NOT counted as serviced");
    CHECK(n.stat_unknown == 1, "nor as unknown -- that was the misreport");
    CHECK(n.refusal != NULL && strcmp(n.refusal, "the mesh is not up yet") == 0, "and it carries the condition that caused it");
    CHECK(strcmp(iotdata_node_control_result_name(IOTDATA_NODE_CONTROL_RESULT_REFUSED), "refused") == 0, "which an operator reads as refused, not failed");

    /* A ROLLBACK WITH NOWHERE TO GO IS A REFUSAL TOO. No host build has a fallback slot, so
       firmware_rollback_possible() is false here -- and this used to land in stat_unknown, which is
       how `node rollback` came to read as a firmware built without the verb. */
    const uint32_t was_refused = n.stat_refused, was_unknown = n.stat_unknown;
    iotdata_kvr_init(&b2, kv2, sizeof(kv2));
    const uint8_t roll = IOTDATA_NODE_ACTION_NODE_ROLLBACK;
    iotdata_kvr_add(&b2, IOTDATA_NODE_SUBJECT_NODE, &roll, 1);
    iotdata_node_process_request(&n, kv2, b2.len, 7000u, &reboot);
    CHECK(n.stat_refused == was_refused + 1, "rollback with no fallback slot is refused");
    CHECK(n.stat_unknown == was_unknown, "and not called unimplemented");

    /* always listening: nothing is ever scheduled or advertised (a DOWN frame is transmitted
       before it is held, so such a node hears the immediate copy), yet the receiver counts as
       open at every instant */
    iotdata_node_init(&n, 0x0537, NULL, 0u);
    iotdata_node_attach(&n, &both);
    CHECK(!iotdata_node_window_advance(&n, 10u * 60u * 1000u), "an always-on node never becomes due");
    CHECK(!iotdata_node_window_pending(&n), "and so never advertises");
    CHECK(iotdata_node_window_active(&n, 123456u), "but is always active");

    /* a sleeping node still schedules and advertises normally */
    const iotdata_node_params_t sleeper = { .caps = &caps, .variants_produced = FIXTURE_PRODUCES, .status = st_cb, .tx = tx_cb, .receive_always = false, .receive_every_s = 60u, .receive_window_s = 30u };
    iotdata_node_init(&n, 0x0538, NULL, 0u);
    iotdata_node_attach(&n, &sleeper);
    CHECK(!iotdata_node_window_advance(&n, 1000u), "not due yet");
    CHECK(iotdata_node_window_advance(&n, 60000u), "due after the cadence");
    CHECK(iotdata_node_window_pending(&n), "and pending an advertisement");
    CHECK(!iotdata_node_window_active(&n, 1000u), "not active until the window opens");
    iotdata_node_window_begin(&n, 1000u);
    CHECK(iotdata_node_window_active(&n, 2000u), "active inside the window");
    CHECK(!iotdata_node_window_active(&n, 1000u + 30000u), "and closed after it");

    /* STATED IN SECONDS, COMPUTED IN MILLISECONDS: the _s forms are what the wire and the operator
       see, the _ms forms are what the schedule runs on, and the conversion lives in one named place
       so that no caller is left multiplying. */
    CHECK(iotdata_node_window_s(&n) == 30u && iotdata_node_window_ms(&n) == 30000u, "the window, said one way and used the other");
    CHECK(iotdata_node_window_every_s(&n) == 60u && iotdata_node_window_every_ms(&n) == 60000u, "and the cadence with it");
    {
        /* The settings cap does not reach the fallback: an application can put any uint32 of seconds
           there, and a uint32 of milliseconds runs out at 49.7 days. So the multiply saturates --
           a near-century cadence must not wrap round into a frantic one. */
        const iotdata_node_params_t absurd = { .caps = &caps, .variants_produced = FIXTURE_PRODUCES, .status = st_cb, .tx = tx_cb, .receive_always = false, .receive_every_s = 0xFFFFFFFFu, .receive_window_s = 30u };
        iotdata_node_attach(&n, &absurd);
        CHECK(iotdata_node_window_every_ms(&n) == 0xFFFFFFFFu, "an absurd cadence saturates");
        CHECK(!iotdata_node_window_advance(&n, 3600u * 1000u), "and is still not due an hour later");
        const iotdata_node_params_t unreachable = { .caps = &caps, .variants_produced = FIXTURE_PRODUCES, .status = st_cb, .tx = tx_cb, .receive_always = false, .receive_every_s = 0u, .receive_window_s = 30u };
        iotdata_node_attach(&n, &unreachable);
        CHECK(iotdata_node_window_every_ms(&n) == 0u, "while 0 stays 0, and still means never");
    }

    /* WHEN CAN I REACH YOU -- the question a RECEIVE report exists to answer, and the reason H1 was
       worth closing rather than just naming. A manager probes RECEIVE and gets back "not now, in X".
     *
     * The node tracks this already: elapsed_ms since the last window closed, against the cadence.
       So the delay is a subtraction over state rather than a second opinion about the time, which
       is why iotdata_node_window_delay_s() takes no clock. */
    {
        uint32_t delay_s = 0;
        iotdata_node_init(&n, 0x0539, NULL, 0u);
        iotdata_node_attach(&n, &sleeper); /* 60s cadence, 30s window */
        CHECK(iotdata_node_window_delay_s(&n, &delay_s) && delay_s == 60u, "a fresh node is a full cadence away from its next window");
        (void)iotdata_node_window_advance(&n, 20u * 1000u);
        CHECK(iotdata_node_window_delay_s(&n, &delay_s) && delay_s == 40u, "and twenty seconds later, forty to go -- the delay COUNTS DOWN");
        (void)iotdata_node_window_advance(&n, 40u * 1000u);
        CHECK(iotdata_node_window_pending(&n) && !iotdata_node_window_delay_s(&n, &delay_s), "once it is due there is no delay to state: the next frame carries the advert");
        iotdata_node_window_begin(&n, 1000u);
        CHECK(!iotdata_node_window_delay_s(&n, &delay_s), "nor while the window is OPEN -- absent means now, which is the advert's own convention");
        /* AND THE REPORT CARRIES IT, which is the half a manager sees. */
        iotdata_node_init(&n, 0x053A, NULL, 0u);
        iotdata_node_attach(&n, &sleeper);
        (void)iotdata_node_window_advance(&n, 15u * 1000u);
        const int rl = iotdata_node_build(&n, IOTDATA_NODE_TLV_RECEIVE, buf, sizeof(buf), KEY_SEL(IOTDATA_NODE_RECEIVE_DELAY_S), NULL);
        size_t rcur = 0;
        uint8_t rkey, rvlen;
        const uint8_t *rval;
        CHECK(rl > 0 && iotdata_kvr_next(buf, (size_t)rl, &rcur, &rkey, &rval, &rvlen) && rkey == IOTDATA_NODE_RECEIVE_DELAY_S && rvlen == 4, "`recv delay-s` comes back as one u32 pair and nothing else");
        CHECK(((uint32_t)rval[0] << 24 | (uint32_t)rval[1] << 16 | (uint32_t)rval[2] << 8 | rval[3]) == 45u, "and it says 45 seconds, which is the cadence less the fifteen that passed");
        /* A NODE THAT NEVER OPENS A WINDOW states no delay either -- see the ambiguity named on
           iotdata_node_window_delay_s(): absent reads as "now", and DELAY_S_MAX would be a worse
           lie than silence. */
        iotdata_node_attach(&n, &(const iotdata_node_params_t){ .caps = &caps, .status = st_cb, .tx = tx_cb, .receive_always = false, .receive_every_s = 0u, .receive_window_s = 30u });
        CHECK(!iotdata_node_window_delay_s(&n, &delay_s), "a cadence of zero means never, and never is not a delay");
    }

    /* ------------------------------------------------------------------------------------- */

    printf("\nthe room in a report, and the limits of the numbers around it\n");
    {
        /* THE MEASURED CEILINGS, which the header states as 246 and 240 and which are the reason
           iotdata_node_value_room() exists at all (the X2 bug). Pinned so that a change to the
           header or presence overhead shows up here rather than as a report that silently comes
           back EMPTY -- a kv block of 256 reads as length 0 through a uint8_t. */
        CHECK(iotdata_node_value_room(IOTDATA_MAX_PACKET_SIZE, false) == 246u, "a lone report has 246 bytes of value room in a full packet");
        CHECK(iotdata_node_value_room(IOTDATA_MAX_PACKET_SIZE, true) == 240u, "and 240 with a PARTIAL riding along");
        CHECK(iotdata_node_value_room(IOTDATA_MAX_PACKET_SIZE, false) - iotdata_node_value_room(IOTDATA_MAX_PACKET_SIZE, true) == IOTDATA_NODE_PARTIAL_TLV_BYTES, "the difference between them IS the partial's own cost, not a guess");

        /* A PACKET TOO SMALL TO HOLD A HEADER HAS NO ROOM, and says 0 rather than underflowing --
           the subtraction is unsigned, so getting this wrong gives a room of about four billion. */
        CHECK(iotdata_node_value_room(0u, false) == 0u, "a packet of nothing has no room");
        CHECK(iotdata_node_value_room(1u, false) == 0u, "nor has one of a single byte");
        CHECK(iotdata_node_value_room(8u, true) == 0u, "nor a tiny one that must also carry a partial");
        {
            /* THE EXACT KNEE: the first packet size with any room at all, found rather than
               asserted, so the claim survives a change to the overhead. */
            size_t first = 0;
            for (size_t probe = 0; probe <= IOTDATA_MAX_PACKET_SIZE; probe++)
                if (iotdata_node_value_room(probe, false) > 0u) {
                    first = probe;
                    break;
                }
            CHECK(first > 0u, "there is a smallest packet that has room for something");
            CHECK(iotdata_node_value_room(first - 1u, false) == 0u, "one byte below it has none");
            CHECK(iotdata_node_value_room(first, false) == 1u, "and at it there is room for exactly one byte");
        }
        /* AND IT IS CAPPED BY WHAT A TLV LENGTH CAN SAY, however big the packet. */
        CHECK(iotdata_node_value_room(100000u, false) == (size_t)IOTDATA_TLV_LENGTH_MAX, "a huge packet is still capped at the widest length a TLV can state");

        /* THE PACKET BUDGET's own three cases. */
        iotdata_node_attach(&n, &(const iotdata_node_params_t){ .packet_max = 0u });
        CHECK(iotdata_node_packet_budget(&n) == (size_t)IOTDATA_MAX_PACKET_SIZE, "packet_max 0 means the protocol's own maximum");
        iotdata_node_attach(&n, &(const iotdata_node_params_t){ .packet_max = 1u });
        CHECK(iotdata_node_packet_budget(&n) == 1u, "a one-byte limit is honoured, absurd though it is");
        iotdata_node_attach(&n, &(const iotdata_node_params_t){ .packet_max = 65535u });
        CHECK(iotdata_node_packet_budget(&n) == (size_t)IOTDATA_MAX_PACKET_SIZE, "and one larger than the protocol allows is clamped down, not trusted");

        /* THE CADENCE SATURATES rather than wrapping. A uint32 of milliseconds runs out at 49.7
           days, and an absurd cadence must not wrap round into a frantic one -- which is the
           difference between a node that never listens and one that never stops. */
        const uint32_t knee = 0xFFFFFFFFu / 1000u;
        iotdata_node_attach(&n, &(const iotdata_node_params_t){ .receive_every_s = knee });
        CHECK(iotdata_node_window_every_ms(&n) == knee * 1000u, "the largest cadence that fits in milliseconds converts exactly");
        iotdata_node_attach(&n, &(const iotdata_node_params_t){ .receive_every_s = knee + 1u });
        CHECK(iotdata_node_window_every_ms(&n) == 0xFFFFFFFFu, "ONE SECOND MORE saturates, rather than wrapping to something frantic");
        iotdata_node_attach(&n, &(const iotdata_node_params_t){ .receive_every_s = 0xFFFFFFFFu });
        CHECK(iotdata_node_window_every_ms(&n) == 0xFFFFFFFFu, "and so does the largest cadence expressible");
        iotdata_node_attach(&n, &(const iotdata_node_params_t){ .receive_every_s = 0u });
        CHECK(iotdata_node_window_every_ms(&n) == 0u, "while zero stays zero, because zero already means never");

        /* THE WINDOW cannot overflow at all -- u16 seconds is 18.2 hours -- and the top of it is
           still exact rather than clipped. */
        iotdata_node_attach(&n, &(const iotdata_node_params_t){ .receive_window_s = 65535u });
        CHECK(iotdata_node_window_s(&n) == 65535u, "the widest window a u16 can hold survives");
        CHECK(iotdata_node_window_ms(&n) == 65535u * 1000u, "and converts to milliseconds without wrapping");

        /* THE STATION's own range, at both ends and one inside each. */
        iotdata_node_init(&n, 1u, NULL, 0u);
        CHECK(!iotdata_node_station_adopt(&n, 0u), "station 0 is not a station and is refused");
        CHECK(!iotdata_node_station_adopt(&n, IOTDATA_STATION_MAX), "nor is the one past the top of the range");
        CHECK(iotdata_node_station_adopt(&n, IOTDATA_STATION_MAX - 1u), "the highest real station is adopted");
        CHECK(iotdata_node_station(&n) == IOTDATA_STATION_MAX - 1u, "and is what the node then reports");
        CHECK(!iotdata_node_station_adopt(&n, IOTDATA_STATION_MAX - 1u), "adopting the station we already are changes nothing");

        /* THE SEQUENCE WRAPS through the library's own successor, and adopting resets it -- which
           matters because a receiver dedupes on (station, sequence). */
        iotdata_node_init(&n, 1u, NULL, 0u);
        CHECK(iotdata_node_sequence(&n) == 0u, "a fresh node starts at sequence 0");
        iotdata_node_sequence_used(&n);
        CHECK(iotdata_node_sequence(&n) == iotdata_sequence_next(0u), "and advances by the library's own rule, not by ++");
        (void)iotdata_node_station_adopt(&n, 42u);
        CHECK(iotdata_node_sequence(&n) == 0u, "adopting a new station restarts the sequence: it is that pair a receiver dedupes on");

        /* A FRAME SHORTER THAN THE SMALLEST PACKET is refused on its length alone, before anything
           reads a byte of it. */
        {
            uint8_t tiny[IOTDATA_MIN_PACKET_SIZE];
            memset(tiny, 0, sizeof(tiny));
            bool rb = false;
            CHECK(!iotdata_node_on_frame(&n, tiny, 0u, 0u, &rb), "a frame of no bytes is refused");
            CHECK(!iotdata_node_on_frame(&n, tiny, IOTDATA_MIN_PACKET_SIZE - 1u, 0u, &rb), "and one a single byte short of the minimum");
        }
    }

    /* ------------------------------------------------------------------------------------- */

    /* AN UNATTACHED NODE IS A REAL CONFIGURATION. The gateway's and the relay's own node layers
     * keep their state in their own structs and never call iotdata_node_attach(), which is exactly
     * why iotdata_node_value_room() takes a packet size rather than a node -- the header says so in
     * as many words. So `n->cfg == NULL` is a supported state and not a programming error, and
     * every accessor must answer rather than fault.
     *
     * UNTIL 2026-11-26 ALMOST ALL OF THEM FAULTED. One -- window_delay_s -- was guarded, with a
     * note that the relay's suite caught it "the moment this function was first written without
     * it"; the hazard was understood and then not generalised. */
    printf("\na node whose parameters were never attached answers, rather than faulting\n");
    {
        iotdata_node_t u;
        iotdata_node_init(&u, 0x111u, NULL, 0u); /* no attach, deliberately */
        CHECK(iotdata_node_params(&u) == NULL, "it has no parameters, and says so");
        CHECK(iotdata_node_window_s(&u) == 0u, "no window");
        CHECK(iotdata_node_window_every_s(&u) == 0u, "no cadence");
        CHECK(iotdata_node_window_ms(&u) == 0u, "and neither in milliseconds");
        CHECK(iotdata_node_window_every_ms(&u) == 0u, "nor the saturating one");
        CHECK(iotdata_node_packet_budget(&u) == (size_t)IOTDATA_MAX_PACKET_SIZE, "its packet budget is the protocol's maximum: the same answer as an attached node that named no limit");
        CHECK(!iotdata_node_window_pending(&u), "no window is pending");
        CHECK(!iotdata_node_window_active(&u, 1000u), "and none is active -- NOT always-on: a node nobody configured is unconfigured, not listening");
        CHECK(!iotdata_node_window_advance(&u, 60000u), "time passing brings no window due");
        {
            uint32_t d;
            CHECK(!iotdata_node_window_delay_s(&u, &d), "and there is no delay to state");
        }
        CHECK(iotdata_node_station(&u) == 0x111u, "its station still works, because that is its own and not the parameters'");
        CHECK(iotdata_node_build_version(&u, buf, sizeof(buf), NULL, 0u) == -1, "VERSION cannot be built");
        CHECK(iotdata_node_build_status(&u, buf, sizeof(buf), NULL, 0u, NULL) == -1, "nor STATUS");
        CHECK(iotdata_node_build_control(&u, buf, sizeof(buf), NULL, 0u) == -1, "nor CONTROL");
        CHECK(iotdata_node_build_settings(&u, buf, sizeof(buf), NULL, 0u) == -1, "nor SETTINGS");
        CHECK(iotdata_node_build_receive(&u, buf, sizeof(buf), NULL, 0u) == -1, "nor RECEIVE");
        CHECK(iotdata_node_build_config(&u, buf, sizeof(buf), NULL, 0u, NULL) == -1, "nor CONFIG");
        CHECK(iotdata_node_build_content(&u, buf, sizeof(buf), NULL, 0u, NULL) == -1, "nor CONTENT");
        CHECK(iotdata_node_build_diagnostics(&u, buf, sizeof(buf), NULL) == -1, "nor DIAGNOSTICS");
        CHECK(!iotdata_node_report(&u, IOTDATA_NODE_TLV_VERSION), "and nothing can be reported, because there is no transmit function to report with");
        CHECK(!iotdata_node_receive_announce(&u), "nor a window advertised");
        {
            bool rb = false;
            iotdata_node_process_config(&u, buf, 4u, &rb);
            CHECK(!rb, "a CONFIG block reaches nobody and demands no reboot");
        }
        {
            bool rb = false;
            iotdata_node_process_control(&u, buf, 4u, 0u, &rb);
            CHECK(!rb, "and so does a CONTROL block");
        }
        {
            bool rb = false;
            iotdata_node_process_settings(&u, buf, 4u, &rb);
            CHECK(!rb, "and a SETTINGS block");
        }
    }

    /* ------------------------------------------------------------------------------------- */
    /* NULL: every pointer, on every function that takes one, other than the context pointer, which is always asserted
     */
    printf("\nevery pointer may be NULL, and each answers with its own neutral value\n");
    {
        {
            static iotdata_node_settings_t se;
            iotdata_node_settings_defaults(&se, 0x537u);
            CHECK(!iotdata_node_bind(&n, NULL, 1u), "bind: refused");
        }
        CHECK(!iotdata_node_station_restore(&n, NULL), "station_restore with no settings: refused");
        CHECK(!iotdata_node_window_delay_s(&n, NULL), "window_delay_s with nowhere to report: false");
        CHECK(iotdata_node_build_version(&n, NULL, sizeof(buf), NULL, 0u) == -1, "build_version with no buffer: -1");
        CHECK(iotdata_node_build_variant(&n, NULL, sizeof(buf), NULL, 0u, NULL) == -1, "build_variant with no buffer: -1");
        CHECK(iotdata_node_build_status(&n, buf, sizeof(buf), NULL, 0u, NULL) == -1, "build_status: -1");
        CHECK(iotdata_node_build_config(&n, buf, sizeof(buf), NULL, 0u, NULL) == -1, "build_config: -1");
        CHECK(iotdata_node_build_control(&n, buf, sizeof(buf), NULL, 0u) == -1, "build_control: -1");
        CHECK(iotdata_node_build_diagnostics(&n, buf, sizeof(buf), NULL) == -1, "build_diagnostics: -1");
        CHECK(iotdata_node_build_settings(&n, buf, sizeof(buf), NULL, 0u) == -1, "build_settings: -1");
        CHECK(iotdata_node_build_receive(&n, buf, sizeof(buf), NULL, 0u) == -1, "build_receive: -1");
        CHECK(iotdata_node_build_content(&n, buf, sizeof(buf), NULL, 0u, NULL) == -1, "build_content: -1");
        CHECK(iotdata_node_build(&n, IOTDATA_NODE_TLV_VERSION, buf, sizeof(buf), NULL, 0u, NULL) == -1, "build: -1");
        CHECK(!iotdata_node_report_paged(&n, IOTDATA_NODE_TLV_VERSION, NULL, 0u, NULL), "report_paged: false");
        CHECK(!iotdata_node_report_select(&n, IOTDATA_NODE_TLV_VERSION, NULL, 0u), "report_select: false");
        /* THE VOID ONES: nothing to return, so what is asserted is that the call is survivable and
           that it did not quietly touch the node beside it. */
        iotdata_node_attach(&n, NULL);
        iotdata_node_init(&n, 1u, NULL, 0u);
        iotdata_node_build_attach(&n, NULL, NULL);
        /* AND THE KV BLOCK, which is the one pointer here that comes off the air. */
        iotdata_node_attach(&n, &(const iotdata_node_params_t){ .tx = tx_cb });
        {
            bool rb = false;
            iotdata_node_process_config(&n, NULL, 4u, &rb);
            iotdata_node_process_control(&n, NULL, 4u, 0u, &rb);
            iotdata_node_process_settings(&n, NULL, 4u, &rb);
            CHECK(!rb, "and with no kv block -- a length but no bytes -- they do nothing rather than read through it");
        }
        iotdata_node_process_config(&n, buf, 4u, NULL);
        iotdata_node_process_control(&n, buf, 4u, 0u, NULL);
        CHECK(true, "a caller that cannot reboot may pass no flag: that one IS optional");
        CHECK(true, "every void call above returned");
    }

    /* --- NODE/RESET: THE TOKEN, THE SCOPE, AND WHAT SURVIVES (I.19, built 2026-12-07) --------
       The action was declared, advertised and implemented NOWHERE for as long as the NODE
       subsystem existed, so there was nothing to assert; these are the three decisions it was
       waiting on, each pinned where a later reading of "wipe everything" would change it back. */
    printf("\nNODE/RESET: an identity token, two scopes, and a station that survives both\n");
    {
        /* [action][token:u16][scope] -- the value a REQUEST carries under key = SUBJECT_NODE. */
#define RESET_VAL(tok, scope) \
    (const uint8_t[]) { \
        IOTDATA_NODE_ACTION_NODE_RESET, (uint8_t)((tok) >> 8), (uint8_t)(tok), (scope) \
    }
        const uint16_t rs_mine = 0x0537u;
        iotdata_node_settings_t sett;
        iotdata_node_state_t state;
        iotdata_node_state_init(&state, NULL, "state"); /* no datastore: the commit cannot persist,
                                                           which is irrelevant to every claim here */
        const iotdata_node_params_t resettable = {
            .caps = &caps, .variants_produced = FIXTURE_PRODUCES, .tx = tx_cb, .settings = &sett, .state = &state, .config_reset = rs_config_reset_cb, .reset = rs_app_reset_cb, .receive_always = true
        };
        uint8_t rs_kv[8];
        iotdata_kvr_t w;

        /* THE HAPPY PATH FIRST, so every refusal below is measured against a known-reachable one. */
        iotdata_node_init(&n, rs_mine, NULL, 0u);
        iotdata_node_attach(&n, &resettable);
        iotdata_node_settings_defaults(&sett, rs_mine);
        rs_zero();
        bool rb = false;
        iotdata_kvr_init(&w, rs_kv, sizeof(rs_kv));
        iotdata_kvr_add(&w, IOTDATA_NODE_SUBJECT_NODE, RESET_VAL(rs_mine, IOTDATA_NODE_RESET_DEFAULTS), 4u);
        iotdata_node_process_request(&n, rs_kv, w.len, 0u, &rb);
        CHECK(rs_config_resets == 1 && rs_app_resets == 1, "a reset naming this node's own station runs both halves, once each");
        CHECK(rs_last_scope == (int)IOTDATA_NODE_RESET_DEFAULTS, "and the app's hook is told WHICH scope, because only it knows what FACTORY means here");
        CHECK(rb, "and it always reboots: every subsystem was initialised from values that have just gone");
        /* THE STATION SURVIVES, which is the narrowing of "wipe everything" and the one claim that
           costs a site visit if it is ever quietly widened. */
        CHECK(iotdata_node_settings_station(&sett) == rs_mine, "the station id SURVIVES a reset -- losing it would turn one frame into a van journey");

        /* A BROADCAST ASKS EVERY NODE TO CHECK A NUMBER THAT MATCHES AT MOST ONE, which is the
           entire purpose of the token: addressed_to() admits a broadcast as readily as a directed
           frame, so without this one frame would factory-reset a site. */
        rs_zero();
        rb = false;
        iotdata_kvr_init(&w, rs_kv, sizeof(rs_kv));
        iotdata_kvr_add(&w, IOTDATA_NODE_SUBJECT_NODE, RESET_VAL(IOTDATA_STATION_BROADCAST, IOTDATA_NODE_RESET_FACTORY), 4u);
        iotdata_node_process_request(&n, rs_kv, w.len, 0u, &rb);
        CHECK(rs_config_resets == 0 && rs_app_resets == 0 && !rb, "a reset whose token is the BROADCAST id clears nothing and does not reboot");
        CHECK(n.stat_refused > 0, "and is REFUSED, not counted unknown: the verb exists, it ran, and it declined");

        /* ANOTHER NODE'S ID IS THE SAME REFUSAL, said separately because the broadcast case could
           pass on a bounds check alone and this one cannot. */
        rs_zero();
        rb = false;
        iotdata_kvr_init(&w, rs_kv, sizeof(rs_kv));
        iotdata_kvr_add(&w, IOTDATA_NODE_SUBJECT_NODE, RESET_VAL(rs_mine + 1u, IOTDATA_NODE_RESET_DEFAULTS), 4u);
        iotdata_node_process_request(&n, rs_kv, w.len, 0u, &rb);
        CHECK(rs_config_resets == 0 && rs_app_resets == 0 && !rb, "a reset naming a DIFFERENT station clears nothing");

        /* AN UNKNOWN SCOPE IS REFUSED RATHER THAN TREATED AS ONE OF THE TWO, because guessing
           between "defaults" and "wipe everything" is the one guess with a wrong answer. */
        rs_zero();
        rb = false;
        iotdata_kvr_init(&w, rs_kv, sizeof(rs_kv));
        iotdata_kvr_add(&w, IOTDATA_NODE_SUBJECT_NODE, RESET_VAL(rs_mine, 0x7Fu), 4u);
        iotdata_node_process_request(&n, rs_kv, w.len, 0u, &rb);
        CHECK(rs_config_resets == 0 && rs_app_resets == 0 && !rb, "a scope that is neither factory nor defaults is refused, not rounded to one of them");

        /* A TRUNCATED ARGUMENT IS REFUSED, which matters because a 1-byte value would otherwise read
           a token out of whatever followed it in the frame. */
        rs_zero();
        rb = false;
        iotdata_kvr_init(&w, rs_kv, sizeof(rs_kv));
        iotdata_kvr_add(&w, IOTDATA_NODE_SUBJECT_NODE, RESET_VAL(rs_mine, IOTDATA_NODE_RESET_DEFAULTS), 2u);
        iotdata_node_process_request(&n, rs_kv, w.len, 0u, &rb);
        CHECK(rs_config_resets == 0 && rs_app_resets == 0 && !rb, "a value too short to hold [token:u16][scope:u8] is refused rather than read past");

        /* FACTORY REACHES THE APP AS FACTORY. The platform's own two clears are identical for both
           scopes -- the difference IS what the app does with the word. */
        rs_zero();
        rb = false;
        iotdata_kvr_init(&w, rs_kv, sizeof(rs_kv));
        iotdata_kvr_add(&w, IOTDATA_NODE_SUBJECT_NODE, RESET_VAL(rs_mine, IOTDATA_NODE_RESET_FACTORY), 4u);
        iotdata_node_process_request(&n, rs_kv, w.len, 0u, &rb);
        CHECK(rs_last_scope == (int)IOTDATA_NODE_RESET_FACTORY && rb, "FACTORY reaches the app's hook as FACTORY, and reboots like the other one");
        CHECK(iotdata_node_settings_station(&sett) == rs_mine, "and the station survives FACTORY too -- 'wipe everything' stops short of the one thing that cannot be restored remotely");

        /* A NODE WITH NO STATION CANNOT BE RESET, because there is no token it could check against
           -- and nothing a freshly-commissioned node holds is worth clearing anyway. */
        rs_zero();
        rb = false;
        iotdata_node_init(&n, 0u, NULL, 0u);
        iotdata_node_attach(&n, &resettable);
        iotdata_kvr_init(&w, rs_kv, sizeof(rs_kv));
        iotdata_kvr_add(&w, IOTDATA_NODE_SUBJECT_NODE, RESET_VAL(0u, IOTDATA_NODE_RESET_DEFAULTS), 4u);
        iotdata_node_process_request(&n, rs_kv, w.len, 0u, &rb);
        CHECK(rs_config_resets == 0 && rs_app_resets == 0 && !rb, "a node with no station of its own refuses: a token it cannot check is not a guard");

        /* AND A NODE THAT WIRED NEITHER HOOK STILL RESETS AND STILL REBOOTS, rather than refusing.
           Each piece is optional and absent means "this node has none" -- a sensor with no config
           table must not have its reset fail on the strength of not having one. */
        rs_zero();
        rb = false;
        const iotdata_node_params_t bare = { .caps = &caps, .variants_produced = FIXTURE_PRODUCES, .tx = tx_cb, .receive_always = true };
        iotdata_node_init(&n, rs_mine, NULL, 0u);
        iotdata_node_attach(&n, &bare);
        iotdata_kvr_init(&w, rs_kv, sizeof(rs_kv));
        iotdata_kvr_add(&w, IOTDATA_NODE_SUBJECT_NODE, RESET_VAL(rs_mine, IOTDATA_NODE_RESET_DEFAULTS), 4u);
        iotdata_node_process_request(&n, rs_kv, w.len, 0u, &rb);
        CHECK(rb, "a node with no settings, no config and no hooks accepts a reset and reboots -- absent is not refused");
#undef RESET_VAL
    }

    /* ------------------------------------------------------------------------------------------
     * THE COUNTERS ARE READABLE AT ALL -- I.28. Every one of these was maintained and unreadable:
     * a grep for any of their names returned a declaration and an increment and nothing else, on
     * every application but the relay, which kept a parallel set. The assertion is therefore not
     * "the arithmetic is right" (the runtime's own increments are covered where they happen) but
     * "a caller OUTSIDE the struct can obtain them", which is the whole of the complaint.
     * ------------------------------------------------------------------------------------------ */
    {
        printf("\nthe node's own account of itself is obtainable (I.28)\n");
        iotdata_node_t cn;
        iotdata_node_init(&cn, 0x028, NULL, 0u);
        iotdata_node_attach(&cn, &both);

        iotdata_node_counters_t c;
        memset(&c, 0xA5, sizeof(c)); /* poisoned, so a field the accessor forgets is loud */
        iotdata_node_counters(&cn, &c);
        CHECK(c.rx == 0 && c.requests == 0 && c.reports == 0 && c.commands == 0 && c.refused == 0 && c.unreceivable == 0 && c.unknown == 0 && c.windows == 0 && c.reports_failed == 0,
              "a fresh node reports nine zeros, and the poison is gone from every one of them -- a field the accessor does not copy fails here");
        CHECK(c.refusal == NULL, "and no last refusal, which is absence and not an empty string");

        /* EVERY FIELD SEPARATELY, because a copy that assigns the same member twice passes any
           test that sets them all to one value. Primes, so a swapped pair cannot cancel out. */
        cn.stat_rx = 2;
        cn.stat_requests = 3;
        cn.stat_reports = 5;
        cn.stat_commands = 7;
        cn.stat_refused = 11;
        cn.stat_unreceivable = 23; /* out of sequence on purpose: a prime no other field here uses */
        cn.stat_unknown = 13;
        cn.stat_windows = 17;
        cn.stat_reports_failed = 19;
        cn.refusal = "the window was shut";
        iotdata_node_counters(&cn, &c);
        CHECK(c.rx == 2 && c.requests == 3 && c.reports == 5 && c.commands == 7, "rx, requests, reports and commands each come back as themselves");
        CHECK(c.refused == 11 && c.unreceivable == 23 && c.unknown == 13 && c.windows == 17 && c.reports_failed == 19, "and so do refused, unreceivable, unknown, windows and reports_failed -- distinct primes, so a crossed pair shows");

        /* THE LINE IS THE RELAY'S LINE. A test greps one pattern for a sensor and a relay, which
           is the only reason to have copied the spelling rather than improved it. */
        char line[256];
        const int at = iotdata_node_counters_str(&c, line, sizeof(line));
        CHECK(at > 0 && (size_t)at == strlen(line), "the formatter returns the length it wrote");
        CHECK(strstr(line, "rx=2") && strstr(line, "requests=3") && strstr(line, "reports=5") && strstr(line, "reports_failed=19") && strstr(line, "commands=7") && strstr(line, "refused=11") && strstr(line, "unknown=13") &&
                  strstr(line, "windows=17"),
              "and names all eight in the relay's own spelling, so one grep reads both");
        CHECK(strstr(line, "last_refusal=\"the window was shut\"") != NULL, "with the last refusal's words LAST, so a grep for refused= need not care whether a reason followed");

        /* ... and nothing but the words when there are none. */
        c.refusal = NULL;
        CHECK(iotdata_node_counters_str(&c, line, sizeof(line)) > 0 && strstr(line, "last_refusal") == NULL, "and no last_refusal= at all when there has been none, rather than an empty one");

        /* A BUFFER TOO SMALL TRUNCATES AND DOES NOT OVERRUN, which is snprintf's contract and is
           asserted because this formatter is called from a console with a stack buffer. */
        char tiny[8];
        memset(tiny, 'Z', sizeof(tiny));
        CHECK(iotdata_node_counters_str(&c, tiny, sizeof(tiny)) != 0 && tiny[sizeof(tiny) - 1] == '\0', "a buffer too small still comes back NUL-terminated");
        CHECK(iotdata_node_counters_str(&c, NULL, 16) == -1 && iotdata_node_counters_str(NULL, line, sizeof(line)) == -1 && iotdata_node_counters_str(&c, line, 0) == -1, "and a bad argument is -1 rather than a guess");
        /* The accessor's own guard: a NULL destination returns rather than writing through it. The
           NODE is asserted and not guarded, per the context pointer contract, so it is not tested. */
        iotdata_node_counters(&cn, NULL);
        CHECK(true, "a NULL destination is survived, because a caller's mistake is not a node state");
    }

    printf(fails ? "\nFAILED (%d)\n" : "\nall ok\n", fails);
    return fails ? 1 : 0;
}
