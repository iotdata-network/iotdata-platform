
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
#include "iotdata_node_status.h"
#include "iotdata_node_control.h"
#include "iotdata_node_partial.h"
#include "iotdata_node_variant.h"
#include "device/d_module_datastore_linux.h"
#include "iotdata_node_state.h"
#include "iotdata_node_settings.h"
#include "iotdata_node_firmware.h" /* runtime.h resolves NODE_ROLLBACK through it */
#include "iotdata_node_runtime.h"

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
    *out = (iotdata_node_status_content_t){ .present = vol_present, .objects = 3u, .complete = 1u, .manifests = 2u, .bytes_held = 512u,
                                            .chunks_held = 16u, .chunks_wanted = 112u, .idle_avg_s = 7u, .space_free_bytes = 4096u, .has_space = true, .persistent = true };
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
static size_t diag_cb(size_t *cursor, char *out, size_t outsize) { /* two records, then done */
    if (*cursor >= 2)
        return 0;
    const int n = snprintf(out, outsize, "rec%u", (unsigned)(*cursor)++);
    return (n < 0) ? 0 : (size_t)n;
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
    const iotdata_node_params_t both = { .caps = &caps, .status = both_cb, .tx = tx_cb, .control = ctl_cb, .control_actions = keys, .control_actions_count = 1, .receive_always = true };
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
        const iotdata_node_params_t tabled = { .caps = &caps, .status = st_cb, .tx = tx_cb, .table_count = tbl_count_cb, .table_row = tbl_row_cb, .receive_always = true };
        iotdata_node_attach(&n, &tabled);
        tbl_rows = 3;
        len = iotdata_node_build(&n, IOTDATA_NODE_TLV_STATUS, buf, sizeof(buf), SCOPE_SEL(IOTDATA_NODE_STATUS_SCOPE_FILTERS), NULL);
        CHECK(len > 0 && count_key(buf, (uint8_t)len, IOTDATA_NODE_STATUS_FILTERS_ENTRY) == 3, "the filters scope answers with its rows");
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
        tbl_rows = 0;
    }

    /* a node with NO table seam says nothing at all about a table, rather than reporting zeroes
       for three it does not keep -- stations and filters belong to a node whose job is hearing
       other nodes. */
    {
        const iotdata_node_params_t untabled = { .caps = &caps, .status = st_cb, .tx = tx_cb, .receive_always = true };
        iotdata_node_attach(&n, &untabled);
        len = iotdata_node_build(&n, IOTDATA_NODE_TLV_STATUS, buf, sizeof(buf), SCOPE_SEL(IOTDATA_NODE_STATUS_SCOPE_FILTERS), NULL);
        CHECK(len == 0, "and a table scope it does not keep answers empty");
    }

    /* THE CONTENT VOLUME, which is a GROUP and not a table (§15 step 4): it comes from the content
       module's own callback, it rides in the DEFAULT report because the progress pair is only an
       instrument if it arrives unasked, and its scope bit still selects it alone. */
    {
        const iotdata_node_params_t volumed = { .caps = &caps, .status = st_cb, .tx = tx_cb, .status_content = vol_cb, .receive_always = true };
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
    const iotdata_node_params_t plain = { .caps = &caps, .status = st_cb, .tx = tx_cb, .receive_always = true };
    iotdata_node_attach(&n, &plain);
    len = iotdata_node_build(&n, IOTDATA_NODE_TLV_STATUS, buf, sizeof(buf), SCOPE_SEL(IOTDATA_NODE_STATUS_SCOPE_MESH), NULL);
    CHECK(len == 0, "a sensor asked for the mesh group answers empty, not the node group");

    /* CONTROL advertises what the app implements, and only that */
    iotdata_node_attach(&n, &both);
    len = iotdata_node_build(&n, IOTDATA_NODE_TLV_CONTROL, buf, sizeof(buf), SCOPE_SEL(0), NULL);
    bool adv = false, adv_plain = false;
    size_t cur = 0;
    uint8_t k, vl;
    const uint8_t *v;
    /* the inventory lists (subject, action) pairs, in the same encoding a command would take */
    while (iotdata_kvr_next(buf, (uint8_t)len, &cur, &k, &v, &vl))
        if (k == IOTDATA_NODE_CONTROL_CONTROL && vl == 2 && v[0] == IOTDATA_NODE_SUBJECT_MESH && v[1] == IOTDATA_NODE_ACTION_MESH_PEERS_CLEAR)
            adv = true;
    CHECK(adv, "CONTROL advertises the app's action");
    iotdata_node_attach(&n, &plain);
    len = iotdata_node_build(&n, IOTDATA_NODE_TLV_CONTROL, buf, sizeof(buf), SCOPE_SEL(0), NULL);
    cur = 0;
    while (iotdata_kvr_next(buf, (uint8_t)len, &cur, &k, &v, &vl))
        if (k == IOTDATA_NODE_CONTROL_CONTROL && vl == 2 && v[0] == IOTDATA_NODE_SUBJECT_MESH)
            adv_plain = true;
    CHECK(!adv_plain, "a node with no hook advertises no app actions");

    /* VARIANT: a node that produces telemetry says which fields sit in which presence slot. Two
       repeated keys, ENTRY and NAMES, each carrying the variant number in its value -- and the
       DEFAULT answer is entries alone, because the names cost several times as much. */
    iotdata_node_partial_t vp = { 0 };
    iotdata_node_attach(&n, &both);
    len = iotdata_node_build(&n, IOTDATA_NODE_TLV_VARIANT, buf, sizeof(buf), SCOPE_SEL(0), &vp);
    CHECK(len > 0, "a variant suite was reported");
    cur = 0;
    bool v0 = false, named = false, sane = true;
    while (iotdata_kvr_next(buf, (uint8_t)len, &cur, &k, &v, &vl)) {
        if (k == IOTDATA_NODE_VARIANT_NAMES)
            named = true;
        if (k != IOTDATA_NODE_VARIANT_ENTRY)
            continue;
        if (iotdata_node_variant_of(v, vl) == 0)
            v0 = true;
        if (((vl - 1u) % 2u) != 0u)
            sane = false;
    }
    CHECK(v0, "variant 0 is declared, and says so inside its value");
    CHECK(!named, "names are NOT in the default answer");
    CHECK(sane, "every entry is a variant byte then whole u16 slots");
    CHECK(vp.total > 0 && vp.chunk > 0, "the partial counts the suite, not the chunk");
    /* the first slot must be the field the compiled-in definition puts there */
    const iotdata_variant_def_t *const d0 = iotdata_get_variant(0);
    cur = 0;
    while (iotdata_kvr_next(buf, (uint8_t)len, &cur, &k, &v, &vl))
        if (k == IOTDATA_NODE_VARIANT_ENTRY && iotdata_node_variant_of(v, vl) == 0 && d0 != NULL && vl >= 3)
            CHECK(iotdata_node_variant_field_at(v, vl, 0) == iotdata_node_variant_field_id(d0->fields[0].type), "slot 0 is the field the build put there");

    /* ask for the names and they come, still keyed per variant */
    len = iotdata_node_build(&n, IOTDATA_NODE_TLV_VARIANT, buf, sizeof(buf), SCOPE_SEL(IOTDATA_NODE_VARIANT_WANT_NAMES), &vp);
    CHECK(len > 0, "names reported when asked for");
    cur = 0;
    bool got_name = false, got_entry = false;
    while (iotdata_kvr_next(buf, (uint8_t)len, &cur, &k, &v, &vl)) {
        if (k == IOTDATA_NODE_VARIANT_ENTRY)
            got_entry = true;
        if (k == IOTDATA_NODE_VARIANT_NAMES && iotdata_node_variant_of(v, vl) == 0 && iotdata_node_variant_name_at(v, vl, 0) != NULL)
            got_name = true;
    }
    CHECK(got_name, "variant 0's own name is index 0 of its NAMES value");
    CHECK(!got_entry, "and asking for names alone does not also send the entries");

    /* SETTINGS: the protocol's own values, read and written as one TLV. A node with no settings
       block answers empty; one with a block reports what it holds. */
    len = iotdata_node_build(&n, IOTDATA_NODE_TLV_SETTINGS, buf, sizeof(buf), SCOPE_SEL(0), NULL);
    CHECK(len == 0, "no settings block: an empty report, which is still a report");

    static iotdata_node_settings_t settings;
    iotdata_node_settings_defaults(&settings, 0x0111);
    const iotdata_node_params_t cfgset = { .caps = &caps, .status = st_cb, .tx = tx_cb, .settings = &settings, .receive_always = true };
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
    CHECK(iotdata_node_settings_period_s(NULL, IOTDATA_NODE_TLV_STATUS) == 0, "and a node with no block at all schedules nothing");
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
       them -- emptily where it has nothing, because an empty answer is an answer -- except RECEIVE.
       RECEIVE is the one deliberate hole: its rule is a WINDOW SPECIFICATION rather than a request
       to report (iotdata_node_settings.h), so a builder would turn every node's window into a
       six-hour periodic report. H1 decides that. If this test starts failing because a type stopped
       answering, that is a hole; if it fails because RECEIVE started answering, H1 landed and this
       assertion is what should change. */
    iotdata_node_attach(&n, &plain);
    for (uint8_t t = 0; t < (uint8_t)IOTDATA_NODE_TLV_SYSTEM_COUNT; t++) {
        if (!iotdata_node_tlv_is_reportable(t))
            continue;
        const int answered = iotdata_node_build(&n, t, buf, sizeof(buf), SCOPE_SEL(0), NULL);
        if (t == IOTDATA_NODE_TLV_RECEIVE)
            CHECK(answered < 0, "RECEIVE is the one type with no builder, and deliberately");
        else
            CHECK(answered >= 0, iotdata_node_tlv_name(t));
    }
    /* and a type the library does NOT call reportable is refused for the opposite reason */
    CHECK(iotdata_node_build(&n, IOTDATA_NODE_TLV_DISCRIMINATOR, buf, sizeof(buf), SCOPE_SEL(0), NULL) < 0, "an unreportable type is not answered either");

    /* DIAGNOSTICS is advertised by every node unconditionally, so every node must answer it. A
       device with no recorder answers EMPTY -- absent would look exactly like being ignored. */
    iotdata_node_attach(&n, &plain);
    len = iotdata_node_build(&n, IOTDATA_NODE_TLV_DIAGNOSTICS, buf, sizeof(buf), SCOPE_SEL(0), NULL);
    CHECK(len == 0, "no recorder: an empty report, which is still a report");
    const iotdata_node_params_t recorder = { .caps = &caps, .status = st_cb, .tx = tx_cb, .diag = diag_cb, .receive_always = true };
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

    /* the hook receives an unknown key; a key it refuses is counted unknown */
    iotdata_node_init(&n, 0x0537, NULL, 0u);
    uint8_t kv[8];
    iotdata_kvr_t b;
    iotdata_kvr_init(&b, kv, sizeof(kv));
    const uint8_t mine[2] = { IOTDATA_NODE_SUBJECT_MESH, IOTDATA_NODE_ACTION_MESH_PEERS_CLEAR };
    iotdata_kvr_add(&b, IOTDATA_NODE_CONTROL_CONTROL, mine, (uint8_t)sizeof(mine));
    /* a subject the app does not claim: the hook refuses it and it is counted unknown rather than
       being fatal, which is the rule that lets an older node meet a newer manager */
    const uint8_t theirs[2] = { IOTDATA_NODE_SUBJECT_MESH, 0x7F };
    iotdata_kvr_add(&b, IOTDATA_NODE_CONTROL_CONTROL, theirs, (uint8_t)sizeof(theirs));
    bool reboot = false;
    iotdata_node_attach(&n, &both);
    iotdata_node_process_control(&n, kv, b.len, 7000u, &reboot);
    CHECK(seen_key == IOTDATA_NODE_ACTION_MESH_PEERS_CLEAR, "the hook got the action it claims");
    CHECK(n.stat_commands == 1, "a claimed action is a command");
    CHECK(n.stat_unknown == 1, "an UNCLAIMED action is unknown");

    /* THE THIRD ANSWER, COUNTED APART FROM BOTH. The hook has this verb and declines it, and the
       counters have to be able to say so: as a bool it came back false, was added to stat_unknown,
       and the console then told the operator the node had been built without the feature. */
    iotdata_kvr_t b2;
    uint8_t kv2[64];
    iotdata_kvr_init(&b2, kv2, sizeof(kv2));
    const uint8_t declined[2] = { IOTDATA_NODE_SUBJECT_MESH, IOTDATA_NODE_ACTION_MESH_PEERS_DUMP };
    iotdata_kvr_add(&b2, IOTDATA_NODE_CONTROL_CONTROL, declined, (uint8_t)sizeof(declined));
    iotdata_node_process_control(&n, kv2, b2.len, 7000u, &reboot);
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
    const uint8_t roll[2] = { IOTDATA_NODE_SUBJECT_NODE, IOTDATA_NODE_ACTION_NODE_ROLLBACK };
    iotdata_kvr_add(&b2, IOTDATA_NODE_CONTROL_CONTROL, roll, (uint8_t)sizeof(roll));
    iotdata_node_process_control(&n, kv2, b2.len, 7000u, &reboot);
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
    const iotdata_node_params_t sleeper = { .caps = &caps, .status = st_cb, .tx = tx_cb, .receive_always = false, .receive_every_s = 60u, .receive_window_s = 30u };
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
        const iotdata_node_params_t absurd = { .caps = &caps, .status = st_cb, .tx = tx_cb, .receive_always = false, .receive_every_s = 0xFFFFFFFFu, .receive_window_s = 30u };
        iotdata_node_attach(&n, &absurd);
        CHECK(iotdata_node_window_every_ms(&n) == 0xFFFFFFFFu, "an absurd cadence saturates");
        CHECK(!iotdata_node_window_advance(&n, 3600u * 1000u), "and is still not due an hour later");
        const iotdata_node_params_t unreachable = { .caps = &caps, .status = st_cb, .tx = tx_cb, .receive_always = false, .receive_every_s = 0u, .receive_window_s = 30u };
        iotdata_node_attach(&n, &unreachable);
        CHECK(iotdata_node_window_every_ms(&n) == 0u, "while 0 stays 0, and still means never");
    }

    printf(fails ? "\nFAILED (%d)\n" : "\nall ok\n", fails);
    return fails ? 1 : 0;
}
