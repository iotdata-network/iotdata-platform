// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------
//
// test_node_status.c - host tests for iotdata_node_status.h.
//
// STATUS is the report every node sends on a period whether or not anyone asked, and the one a
// fleet view is assembled from, so what these pin is SAMENESS: three very different devices --
// a relay, a mains gateway, a sleeping sensor -- filling in what is true of each and coming out
// with the same keys, in the same order, meaning the same thing.
//
// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "iotdata_variant.h"
#include "iotdata.c"
#include "iotdata_node.h"
/* the STATUS groups this build has, before status.h seals the set (see the umbrella) */
#include "iotdata_node_status_mesh.h"
#include "iotdata_node_status_content.h"
#include "iotdata_node_status.h"

static int fails = 0;
#define CHECK(c, m) \
    do { \
        if (!(c)) { \
            printf("  FAIL: %s (line %d)\n", m, __LINE__); \
            fails++; \
        } \
    } while (0)

/* the three devices, as each would fill the struct */
static void a_relay(iotdata_node_status_t *const s) {
    memset(s, 0, sizeof(*s));
    s->uptime_s = 4242;
    s->reason = IOTDATA_NODE_REASON_POWER_ON;
    s->has_heap = true;
    s->heap_free_bytes = 100000;
    s->heap_min_bytes = 90000;
    s->mesh.present = true;
    s->mesh.state = IOTDATA_NODE_STATUS_MESH_STATE_JOINED;
    s->mesh.parent = 0x0537;
    s->mesh.cost = 2;
    s->mesh.peers = 3;
    s->mesh.parent_rssi_dbm = -71;
}
static void a_gateway(iotdata_node_status_t *const s) {
    memset(s, 0, sizeof(*s));
    s->uptime_s = 86400;
    s->reason = IOTDATA_NODE_REASON_UNKNOWN; /* a process cannot know */
    s->mesh.present = true;
    s->mesh.state = IOTDATA_NODE_STATUS_MESH_STATE_GATEWAY;
    s->mesh.accepting = true;
}
static void a_sensor(iotdata_node_status_t *const s) {
    memset(s, 0, sizeof(*s));
    s->uptime_s = 12;
    s->reason = IOTDATA_NODE_REASON_DEEPSLEEP;
    s->has_restarts = true;
    s->restarts = 991;
    s->has_supply = true;
    s->supply_mv = 3742;
    /* no mesh: .present stays false */
}

static int count_keys(const uint8_t *const raw, const uint8_t len, const bool mesh_group) {
    size_t cur = 0;
    uint8_t key, vlen;
    const uint8_t *val;
    int n = 0;
    while (iotdata_kvr_next(raw, len, &cur, &key, &val, &vlen))
        /* the mesh half is 0x20..0x7F: its scalars AND its table. The node half is everything
           below, which is now its scalars AND its tables, since stations and filters are not
           mesh concepts. */
        if ((key >= 0x20 && key < 0x80) == mesh_group)
            n++;
    return n;
}

/* NULL-GUARDING, for the reason test_node_version.c gives: half of what the key group asserts is
   that a lookup returns NULL, and a bare strcmp then FAULTS the moment a name goes missing --
   reporting a regression as a crash with no line number instead of as one failed assertion. */
static bool streq(const char *const a, const char *const b) {
    return a != NULL && b != NULL && strcmp(a, b) == 0;
}

/* A SCALAR KEY'S VALUE AT ITS DECLARED WIDTH, or -1 if the report does not carry it. The bounds
   group needs the VALUE and not merely the presence: a ceiling that wrapped to 0 is still present. */
static long long val_at(const uint8_t *const raw, const uint8_t len, const uint8_t want, const uint8_t width) {
    size_t cur = 0;
    uint8_t key, vlen;
    const uint8_t *val;
    while (iotdata_kvr_next(raw, len, &cur, &key, &val, &vlen))
        if (key == want && vlen == width) {
            long long v = 0;
            for (uint8_t i = 0; i < vlen; i++)
                v = (v << 8) | (long long)val[i];
            return v;
        }
    return -1;
}
static long long u8_at(const uint8_t *const r, const uint8_t l, const uint8_t k) {
    return val_at(r, l, k, 1);
}
static long long u16_at(const uint8_t *const r, const uint8_t l, const uint8_t k) {
    return val_at(r, l, k, 2);
}
static long long u32_at(const uint8_t *const r, const uint8_t l, const uint8_t k) {
    return val_at(r, l, k, 4);
}

static bool has_key(const uint8_t *const raw, const uint8_t len, const uint8_t want) {
    size_t cur = 0;
    uint8_t key, vlen;
    const uint8_t *val;
    while (iotdata_kvr_next(raw, len, &cur, &key, &val, &vlen))
        if (key == want)
            return true;
    return false;
}

/* has_key's twin, for when the VALUE is the claim and not merely the key's presence. Same walk,
   because this file has one way of reading a kvr and a second one would be a second truth. */
static const uint8_t *key_value(const uint8_t *const raw, const uint8_t len, const uint8_t want, uint8_t *const vlen_out) {
    size_t cur = 0;
    uint8_t key, vlen;
    const uint8_t *val;
    while (iotdata_kvr_next(raw, len, &cur, &key, &val, &vlen))
        if (key == want) {
            if (vlen_out)
                *vlen_out = vlen;
            return val;
        }
    return NULL;
}

static void test_one_shape(void) {
    printf("three devices, one shape\n");
    uint8_t buf[256];
    iotdata_kvr_t kv;
    iotdata_node_status_t s;

    /* whatever the device, every key it emits is a declared STATUS key at its declared width, and
       they come out in key order -- which is what lets a reader parse one thing */
    void (*const devices[])(iotdata_node_status_t *) = { a_relay, a_gateway, a_sensor };
    const char *const names[] = { "relay", "gateway", "sensor" };
    for (size_t d = 0; d < sizeof(devices) / sizeof(devices[0]); d++) {
        devices[d](&s);
        iotdata_kvr_init(&kv, buf, sizeof(buf));
        CHECK(iotdata_node_status_encode(&s, &kv, 0, NULL, 0) > 0, "packed");
        size_t cur = 0;
        uint8_t key, vlen, last = 0;
        const uint8_t *val;
        bool ordered = true, declared = true, sized = true;
        while (iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen)) {
            if (key < last)
                ordered = false;
            if (iotdata_node_tlv_key_name(IOTDATA_NODE_TLV_STATUS, key) == NULL)
                declared = false;
            if (vlen != iotdata_node_tlv_key_width(IOTDATA_NODE_TLV_STATUS, key))
                sized = false;
            last = key;
        }
        if (!ordered || !declared || !sized)
            printf("  FAIL: %s emitted keys out of order/undeclared/mis-sized\n", names[d]), fails++;
    }

    /* the two every node owes, whoever it is */
    for (size_t d = 0; d < sizeof(devices) / sizeof(devices[0]); d++) {
        devices[d](&s);
        iotdata_kvr_init(&kv, buf, sizeof(buf));
        (void)iotdata_node_status_encode(&s, &kv, 0, NULL, 0);
        if (!has_key(buf, (uint8_t)kv.len, IOTDATA_NODE_STATUS_UPTIME_S) || !has_key(buf, (uint8_t)kv.len, IOTDATA_NODE_STATUS_REASON))
            printf("  FAIL: %s omitted uptime or reason\n", names[d]), fails++;
    }
}

static void test_presence(void) {
    printf("what is optional is declared, not inferred\n");
    uint8_t buf[256];
    iotdata_kvr_t kv;
    iotdata_node_status_t s;

    /* the gateway has no supply and no heap: those keys must be ABSENT, not zero. A zero here
       reads as a flat battery or an exhausted heap, which is a fault report, not a silence. */
    a_gateway(&s);
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    (void)iotdata_node_status_encode(&s, &kv, 0, NULL, 0);
    CHECK(!has_key(buf, (uint8_t)kv.len, IOTDATA_NODE_STATUS_SUPPLY_MV), "no supply reading, no supply key");
    CHECK(!has_key(buf, (uint8_t)kv.len, IOTDATA_NODE_STATUS_HEAP_FREE_BYTES), "no heap figure, no heap key");
    CHECK(!has_key(buf, (uint8_t)kv.len, IOTDATA_NODE_STATUS_RESTARTS), "and no restart count");

    /* the value being zero is not the same as having no value */
    a_sensor(&s);
    s.supply_mv = 0;
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    (void)iotdata_node_status_encode(&s, &kv, 0, NULL, 0);
    CHECK(has_key(buf, (uint8_t)kv.len, IOTDATA_NODE_STATUS_SUPPLY_MV), "a declared zero IS reported");

    /* THE IMAGE: slot 0x0 is a real slot and state 0x0 is "unknown", so 0x00 is a perfectly
       sayable value -- which is exactly why presence is carried by the flag and not by the byte.
       A host reports nothing here (no slots), so the key is fed by hand as a device would. */
    a_sensor(&s);
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    (void)iotdata_node_status_encode(&s, &kv, 0, NULL, 0);
    CHECK(!has_key(buf, (uint8_t)kv.len, IOTDATA_NODE_STATUS_IMAGE), "no slots, no image key");
    s.image = IOTDATA_NODE_STATUS_IMAGE_PACK(1, IOTDATA_NODE_STATUS_IMAGE_STATE_PENDING);
    s.has_image = true;
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    (void)iotdata_node_status_encode(&s, &kv, 0, NULL, 0);
    CHECK(has_key(buf, (uint8_t)kv.len, IOTDATA_NODE_STATUS_IMAGE), "and it is reported when there are");
    CHECK(s.image == 0x12, "one byte, slot in the high nibble: 0x12 reads as slot 1, pending");
    CHECK(IOTDATA_NODE_STATUS_IMAGE_SLOT_OF(s.image) == 1 && IOTDATA_NODE_STATUS_IMAGE_STATE_OF(s.image) == IOTDATA_NODE_STATUS_IMAGE_STATE_PENDING, "and comes apart again");
    CHECK(strcmp(iotdata_node_tlv_status_image_state_str(IOTDATA_NODE_STATUS_IMAGE_STATE_PENDING), "pending") == 0, "the state has a name");
    CHECK(strcmp(iotdata_node_tlv_status_image_state_str(0xE) /* unassigned */, "unknown") == 0, "and an unassigned one does not pretend to");
    /* a value that cannot be said is still a value: the factory slot has no OTA state at all */
    CHECK(IOTDATA_NODE_STATUS_IMAGE_SLOT_OF(IOTDATA_NODE_STATUS_IMAGE_PACK(IOTDATA_NODE_STATUS_IMAGE_SLOT_FACTORY, IOTDATA_NODE_STATUS_IMAGE_STATE_UNKNOWN)) == IOTDATA_NODE_STATUS_IMAGE_SLOT_FACTORY,
          "a factory image says so in the slot nibble");
}

static void test_scope(void) {
    printf("the scope: which groups were asked for\n");
    uint8_t buf[256];
    iotdata_kvr_t kv;
    iotdata_node_status_t s;
    a_relay(&s);

    iotdata_kvr_init(&kv, buf, sizeof(buf));
    (void)iotdata_node_status_encode(&s, &kv, 0, NULL, 0);
    CHECK(count_keys(buf, (uint8_t)kv.len, false) > 0 && count_keys(buf, (uint8_t)kv.len, true) > 0, "no scope = both groups");

    iotdata_kvr_init(&kv, buf, sizeof(buf));
    (void)iotdata_node_status_encode(&s, &kv, IOTDATA_NODE_STATUS_SCOPE_MESH, NULL, 0);
    CHECK(count_keys(buf, (uint8_t)kv.len, false) == 0 && count_keys(buf, (uint8_t)kv.len, true) > 0, "scope=mesh = mesh only");

    iotdata_kvr_init(&kv, buf, sizeof(buf));
    (void)iotdata_node_status_encode(&s, &kv, IOTDATA_NODE_STATUS_SCOPE_NODE, NULL, 0);
    CHECK(count_keys(buf, (uint8_t)kv.len, true) == 0, "scope=node = node only");

    /* a sensor asked for the mesh group answers EMPTY -- it is in no mesh -- rather than sending
       the node group it was not asked for. Empty is an answer; -1 would be a failure. */
    a_sensor(&s);
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    CHECK(iotdata_node_status_encode(&s, &kv, IOTDATA_NODE_STATUS_SCOPE_MESH, NULL, 0) == 0, "no mesh, mesh scope: empty, not an error");

    /* a buffer too small is an error, not a truncated report */
    uint8_t small[3];
    a_relay(&s);
    iotdata_kvr_init(&kv, small, sizeof(small));
    CHECK(iotdata_node_status_encode(&s, &kv, 0, NULL, 0) == -1, "a short buffer is an error");

    /* AND THE KEY HALF, which STATUS gained on 2026-11-26. The two narrowings COMPOSE: the scope
       picks groups and the key list picks fields within them, and either may be absent. */
    a_relay(&s);
#define ONE(k) (const uint8_t[]){ (uint8_t)(k) }, (size_t)1
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    CHECK(iotdata_node_status_encode(&s, &kv, 0, ONE(IOTDATA_NODE_STATUS_UPTIME_S)) > 0, "a key alone, with no scope, packs");
    {
        size_t cur = 0;
        uint8_t key, vlen, seen = 0, other = 0;
        const uint8_t *val;
        while (iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen))
            (key == IOTDATA_NODE_STATUS_UPTIME_S) ? seen++ : other++;
        CHECK(seen == 1 && other == 0, "and carries the uptime and NOTHING else -- out of forty fields in two groups");
    }
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    (void)iotdata_node_status_encode(&s, &kv, IOTDATA_NODE_STATUS_SCOPE_NODE, ONE(IOTDATA_NODE_STATUS_MESH_STATE));
    CHECK(kv.len == 0, "a key OUTSIDE the chosen scope yields nothing: the scope narrows first, and both must admit a field");
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    (void)iotdata_node_status_encode(&s, &kv, IOTDATA_NODE_STATUS_SCOPE_MESH, ONE(IOTDATA_NODE_STATUS_MESH_COST));
    CHECK(kv.len > 0 && buf[0] == IOTDATA_NODE_STATUS_MESH_COST, "while a key INSIDE it is the one pair that comes back");
    /* A KEY THIS NODE HAS NOTHING FOR IS AN EMPTY ANSWER, not a refusal -- the question was
       understood. TEMPERATURE_C is a real STATUS key that a node without a sensor omits. */
    a_sensor(&s);
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    CHECK(iotdata_node_status_encode(&s, &kv, 0, ONE(IOTDATA_NODE_STATUS_MESH_COST)) == 0, "a key the node has nothing for is an empty report, not an error");
#undef ONE
}

static void test_words(void) {
    printf("the scope words, and the values a decoder meets\n");
    char b[IOTDATA_NODE_STATUS_SCOPE_NAME_MAX + 1];
    CHECK(iotdata_node_status_scope_from_name("mesh") == IOTDATA_NODE_STATUS_SCOPE_MESH, "`mesh`");
    CHECK(iotdata_node_status_scope_from_name("node") == IOTDATA_NODE_STATUS_SCOPE_NODE, "`node`");
    CHECK(iotdata_node_status_scope_from_name("node,mesh") == (IOTDATA_NODE_STATUS_SCOPE_NODE | IOTDATA_NODE_STATUS_SCOPE_MESH), "both");
    CHECK(iotdata_node_status_scope_from_name("filters") == IOTDATA_NODE_STATUS_SCOPE_FILTERS, "`filters`");
    /* THE NEW SPELLINGS, AND THAT THEY DO NOT BLEED INTO EACH OTHER. "node-peers" contains "node",
       "mesh-peers" contains "mesh", and both contain "peers", so the substring walk this parser used
       to do set three bits where one was asked for -- invisibly, because the OLD words shared no
       substring and so never showed it. Exact tokens or nothing. These are the assertions that fail
       if anyone puts strstr() back. */
    CHECK(iotdata_node_status_scope_from_name("node-peers") == IOTDATA_NODE_STATUS_SCOPE_NODE_PEERS, "`node-peers` is the node table, and ONLY that");
    CHECK(iotdata_node_status_scope_from_name("mesh-peers") == IOTDATA_NODE_STATUS_SCOPE_MESH_PEERS, "`mesh-peers` is the mesh set, and ONLY that");
    CHECK(iotdata_node_status_scope_from_name("node-peers,mesh-peers") == (IOTDATA_NODE_STATUS_SCOPE_NODE_PEERS | IOTDATA_NODE_STATUS_SCOPE_MESH_PEERS), "both tables, and neither scalar group with them");
    CHECK(iotdata_node_status_scope_from_name("node mesh") == (IOTDATA_NODE_STATUS_SCOPE_NODE | IOTDATA_NODE_STATUS_SCOPE_MESH), "space separated, as a console hands it over");
    CHECK(iotdata_node_status_scope_from_name("node-peer") == 0, "a word that is NEARLY one of ours is not one of ours");
    /* and each table renders as the word that asks for it, which is the whole of the complaint:
       the constant called PEERS used to gate the table whose rows were stations */
    CHECK(strcmp(iotdata_node_status_scope_name(IOTDATA_NODE_STATUS_SCOPE_NODE_PEERS, b, sizeof(b)), "node-peers") == 0, "the node table renders as the word that asks for it");
    CHECK(strcmp(iotdata_node_status_scope_name(IOTDATA_NODE_STATUS_SCOPE_MESH_PEERS, b, sizeof(b)), "mesh-peers") == 0, "and so does the mesh set");
    /* `all` is a real value now, not 0: 0 means the scalars, so everything needs a word of its own */
    CHECK((iotdata_node_status_scope_from_name("all") & IOTDATA_NODE_STATUS_SCOPE_NODE_PEERS) != 0, "`all` includes the tables");
    /* AND THE DECLARED BOUND IS THE LONGEST RENDERING, which is what `all` renders as: the
       formatter truncates silently, and a buffer that was big enough until a word was added is how
       that gets noticed late. */
    CHECK(strlen(iotdata_node_status_scope_name(IOTDATA_NODE_STATUS_SCOPE_ALL, b, sizeof(b))) == (size_t)IOTDATA_NODE_STATUS_SCOPE_NAME_MAX, "every word fits the bound this header declares");
    CHECK(iotdata_node_status_scope_is_name("all") && !iotdata_node_status_scope_is_name("sideways"), "a word is ours, or it is not");
    /* round trip, so a console can echo back what it understood */
    CHECK(strcmp(iotdata_node_status_scope_name(IOTDATA_NODE_STATUS_SCOPE_MESH, b, sizeof(b)), "mesh") == 0, "renders back");
    /* AND 0 IS THE DEFAULT SET, which gained the content volume with §15 step 4: a fixed handful of
       numbers that has to arrive unasked, because aggregated progress is only an instrument if it
       does. The two TABLES are still asked for by name. */
    CHECK(strcmp(iotdata_node_status_scope_name(0, b, sizeof(b)), "node,mesh,content") == 0, "and 0 renders as the groups a report carries unasked");
    CHECK(strcmp(iotdata_node_status_scope_name(IOTDATA_NODE_STATUS_SCOPE_CONTENT, b, sizeof(b)), "content") == 0, "the content volume renders as the word that asks for it");

    CHECK(strcmp(iotdata_node_tlv_status_reason_str(IOTDATA_NODE_REASON_WATCHDOG), "watchdog") == 0, "a reason has a name");
    CHECK(strcmp(iotdata_node_tlv_status_reason_str(0xEE), "unknown") == 0, "an unassigned one is unknown");
    CHECK(strcmp(iotdata_node_tlv_status_mesh_state_str(IOTDATA_NODE_STATUS_MESH_STATE_GATEWAY), "gateway") == 0, "so has a mesh state");
    CHECK(strcmp(iotdata_node_tlv_status_mesh_state_str(0xEE), "unknown") == 0, "and an unassigned one");
}

static void test_render(void) {
    printf("one line, for a console\n");
    char line[IOTDATA_NODE_STATUS_STR_MAX];
    iotdata_node_status_t s;

    a_relay(&s);
    (void)iotdata_node_status_str(&s, line, sizeof(line));
    printf("    relay:   %s\n", line);
    CHECK(strstr(line, "up=4242s") != NULL && strstr(line, "reason=power_on") != NULL, "the two every node has");
    CHECK(strstr(line, "mesh=joined") != NULL && strstr(line, "parent=0537@-71dBm") != NULL, "the mesh it is in");
    CHECK(strstr(line, "supply=") == NULL, "and nothing it did not report");

    a_sensor(&s);
    (void)iotdata_node_status_str(&s, line, sizeof(line));
    printf("    sensor:  %s\n", line);
    CHECK(strstr(line, "supply=3742mV") != NULL && strstr(line, "restarts=991") != NULL, "what it did report");
    CHECK(strstr(line, "img=") == NULL, "and nothing about a slot it never claimed to have");
    CHECK(strstr(line, "mesh=") == NULL, "no mesh, nothing said about one");

    a_gateway(&s);
    (void)iotdata_node_status_str(&s, line, sizeof(line));
    printf("    gateway: %s\n", line);
    CHECK(strstr(line, "mesh=gateway") != NULL && strstr(line, "parent=") == NULL, "a root has no parent to name");
    CHECK(strstr(line, "cost=0") != NULL, "but it does have a distance to itself");

    /* a node still looking has neither: the sentinel cost must not read as a real one */
    a_relay(&s);
    s.mesh.state = IOTDATA_NODE_STATUS_MESH_STATE_SEARCHING;
    s.mesh.cost = 0xFF;
    (void)iotdata_node_status_str(&s, line, sizeof(line));
    printf("    orphan:  %s\n", line);
    CHECK(strstr(line, "cost=") == NULL && strstr(line, "parent=") == NULL, "searching: no place in the tree to report");
    CHECK(strstr(line, "peers=3") != NULL, "though it does have neighbours");

    /* a buffer far too small must still come back NUL-terminated and not run past its end */
    char tiny[12];
    memset(tiny, 'X', sizeof(tiny));
    a_relay(&s);
    (void)iotdata_node_status_str(&s, tiny, sizeof(tiny));
    CHECK(memchr(tiny, '\0', sizeof(tiny)) != NULL, "a tiny buffer is still terminated");
}

#if !defined(IOTDATA_NO_JSON)
static void test_json(void) {
    printf("JSON: the keys that mean something other than their value\n");
    cJSON *const o = cJSON_CreateObject();
    const uint8_t reason = IOTDATA_NODE_REASON_BROWNOUT, state = IOTDATA_NODE_STATUS_MESH_STATE_ORPHANED, yes = 1, uptime[4] = { 0, 0, 0, 9 };
    const uint8_t image = IOTDATA_NODE_STATUS_IMAGE_PACK(1, IOTDATA_NODE_STATUS_IMAGE_STATE_PENDING), factory = IOTDATA_NODE_STATUS_IMAGE_PACK(IOTDATA_NODE_STATUS_IMAGE_SLOT_FACTORY, IOTDATA_NODE_STATUS_IMAGE_STATE_UNKNOWN);

    CHECK(iotdata_node_status_decode_json(o, "reason", IOTDATA_NODE_STATUS_REASON, &reason, 1), "reason is ours");
    CHECK(iotdata_node_status_decode_json(o, "mesh-state", IOTDATA_NODE_STATUS_MESH_STATE, &state, 1), "mesh state is ours");
    CHECK(iotdata_node_status_decode_json(o, "accepting", IOTDATA_NODE_STATUS_MESH_ACCEPTING, &yes, 1), "accepting is ours");
    /* a counter is left to the generic renderer: it IS its value */
    CHECK(!iotdata_node_status_decode_json(o, "uptime", IOTDATA_NODE_STATUS_UPTIME_S, uptime, 4), "a counter is not ours");
    /* malformed: the wrong width is handed back rather than guessed at */
    CHECK(!iotdata_node_status_decode_json(o, "reason", IOTDATA_NODE_STATUS_REASON, uptime, 4), "a mis-sized enum is not ours either");
    /* two nibbles a reader should not have to know about: rendered as an object, not as 0x12 */
    CHECK(iotdata_node_status_decode_json(o, "image", IOTDATA_NODE_STATUS_IMAGE, &image, 1), "the image is ours");
    CHECK(iotdata_node_status_decode_json(o, "image-factory", IOTDATA_NODE_STATUS_IMAGE, &factory, 1), "and so is a factory one");

    /* THE SIGNED ONE-BYTE KEYS, which this group did NOT cover and which cost a live wrong number.
     * The generic renderer has only the keydef's WIDTH, no sign, so it renders `val[0]` unsigned --
     * and a key that is not claimed here goes there. Measured on hardware 2026-12-03: a parent at
     * -41 dBm published as 215, with the very same link reading -41 in the mesh-peers table beside
     * it, because that table's hand-written row decoder casts to int8_t and this path could not.
     * ASSERTED AS A CLAIM *AND* A VALUE: "is ours" alone would have passed the moment the case was
     * added even if the cast were wrong, and the rendered text is the only thing a reader sees. */
    const uint8_t freezing = (uint8_t)(int8_t)-5, weak = (uint8_t)(int8_t)-41;
    CHECK(iotdata_node_status_decode_json(o, "temperature", IOTDATA_NODE_STATUS_TEMPERATURE_C, &freezing, 1), "a signed temperature is ours, because the generic path would render it unsigned");
    CHECK(iotdata_node_status_decode_json(o, "parent-rssi", IOTDATA_NODE_STATUS_MESH_PARENT_RSSI_DBM, &weak, 1), "and so is a signed rssi");

    char *const out = cJSON_PrintUnformatted(o);
    printf("    %s\n", out);
    CHECK(strstr(out, "\"reason\":\"brownout\"") != NULL, "the reason reads as a word");
    CHECK(strstr(out, "\"mesh-state\":\"orphaned\"") != NULL, "so does the state");
    CHECK(strstr(out, "\"accepting\":true") != NULL, "and a flag as a bool");
    CHECK(strstr(out, "\"image\":{\"slot\":1,\"state\":\"pending\"}") != NULL, "the image comes apart into the slot and the verdict");
    CHECK(strstr(out, "\"image-factory\":{\"slot\":\"factory\"") != NULL, "and a factory image is named, not numbered");
    CHECK(strstr(out, "\"temperature\":-5") != NULL, "a sub-zero temperature reads as -5 and NOT as 251");
    CHECK(strstr(out, "\"parent-rssi\":-41") != NULL, "and an rssi as -41 and NOT as 215 -- the value a receiver was actually given");
    free(out);
    cJSON_Delete(o);
}
#endif

// ------------------------------------------------------------------------------------------------------------------------
// 7  THE KEY TABLE AS A CONTRACT
//
// The keydef table is not a convenience: it is the vocabulary BOTH ENDS resolve through, so a
// duplicate name silently makes two keys render into one JSON member, a duplicate key makes lookup
// order decide which wins, and a key outside its group's block breaks the scope that is supposed to
// select it. None of those is a crash and none shows up in a report that still parses.
// ------------------------------------------------------------------------------------------------------------------------

static void test_keys(void) {
    printf("\nthe key table: a contract both ends resolve through\n");
    size_t n = 0;
    const iotdata_node_keydef_t *const k = iotdata_node_tlv_keys(IOTDATA_NODE_TLV_STATUS, &n);
    CHECK(k != NULL && n > 0, "STATUS declares a key table");
    if (k == NULL)
        return;
    printf("    %zu keys declared\n", n);

    unsigned dup_key = 0, dup_name = 0, bad_width = 0, no_name = 0, out_of_block = 0, no_round = 0;
    for (size_t i = 0; i < n; i++) {
        if (k[i].name == NULL || k[i].name[0] == '\0')
            no_name++;
        /* 0 is VARIABLE; everything else is a scalar this protocol actually has */
        if (!(k[i].width == IOTDATA_NODE_WIDTH_VARIABLE || k[i].width == 1 || k[i].width == 2 || k[i].width == 3 || k[i].width == 4 || k[i].width > 4))
            bad_width++;
        for (size_t j = i + 1; j < n; j++) {
            if (k[i].key == k[j].key)
                dup_key++;
            if (k[i].name && k[j].name && strcmp(k[i].name, k[j].name) == 0)
                dup_name++;
        }
        /* THE DECLARED BLOCKS: node 0x00..0x10, content 0x11..0x3F, mesh 0x40..0x7F, vendor 0x80+.
           A key in the wrong block is selected by the wrong scope word, which is finding 6's shape. */
        const uint8_t key = k[i].key;
        const bool known_block = (key <= 0x10u) || (key >= 0x11u && key <= 0x3Fu) || (key >= 0x40u && key <= 0x7Fu) || (key >= 0x80u);
        if (!known_block)
            out_of_block++;
        /* AND THE NAME RESOLVES BACK TO THE KEY, which is what a manager's word has to do */
        if (k[i].name && iotdata_node_tlv_key_from_name(IOTDATA_NODE_TLV_STATUS, k[i].name) != (int)key)
            no_round++;
    }
    CHECK(no_name == 0, "every key has a name -- an unnamed one renders as 0xNN and no manager can ask for it");
    CHECK(bad_width == 0, "and a width this protocol has");
    CHECK(dup_key == 0, "no key is declared twice: a duplicate makes lookup ORDER decide which definition wins");
    CHECK(dup_name == 0, "and no NAME is declared twice: two keys sharing a member name collide silently in one JSON object");
    CHECK(out_of_block == 0, "and every key sits in a declared block, so the scope word that selects it is the intended one");
    CHECK(no_round == 0, "and every name resolves BACK to its own key -- the round trip a manager's word depends on");

    /* THE TWO HOLES. 0x0D/0x0E are the RETIRED per-object content table that old firmware still
       sends; they are holes rather than free, so a new key must not be assigned there. Asserted
       because reusing them would make an old node's rows decode as something else entirely. */
    CHECK(iotdata_node_tlv_key_name(IOTDATA_NODE_TLV_STATUS, 0x0D) == NULL, "0x0D is a HOLE, not a key: old firmware still sends the retired content table there");
    CHECK(iotdata_node_tlv_key_name(IOTDATA_NODE_TLV_STATUS, 0x0E) == NULL, "and so is 0x0E");

    /* and the table agrees with the accessors for every row, which is the thing that rots when a
       row is edited and a lookup is not */
    unsigned disagree = 0;
    for (size_t i = 0; i < n; i++) {
        const char *const nm = iotdata_node_tlv_key_name(IOTDATA_NODE_TLV_STATUS, k[i].key);
        if (!streq(nm, k[i].name) || iotdata_node_tlv_key_width(IOTDATA_NODE_TLV_STATUS, k[i].key) != k[i].width)
            disagree++;
    }
    CHECK(disagree == 0, "and the name/width accessors agree with the table for every row");
}

// ------------------------------------------------------------------------------------------------------------------------
// 8  BOUNDS: the values a real node actually reaches
//
// A health report's job is to be right about the bad cases, which are exactly the extremes: a
// freezing node, a flat battery, a counter at its ceiling. A signed key at -128 and an unsigned one
// at its maximum are where a width or a cast is wrong, and both render as plausible numbers.
// ------------------------------------------------------------------------------------------------------------------------

static void test_bounds(void) {
    printf("\nbounds: the extremes a health report exists to carry\n");
    uint8_t buf[256];
    iotdata_kvr_t kv;
    iotdata_node_status_t s;

    /* A ZEROED STRUCT IS STILL A VALID REPORT. Every `has_*` false, every value 0 -- which is what
       a node that has just booted and knows almost nothing about itself hands over. REASON is
       unconditional, so the report is never empty. */
    memset(&s, 0, sizeof(s));
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    CHECK(iotdata_node_status_encode(&s, &kv, 0, NULL, 0) > 0, "a node that knows nothing about itself still sends a report");
    CHECK(has_key(buf, (uint8_t)kv.len, IOTDATA_NODE_STATUS_REASON), "carrying the reason, which is unconditional");
    CHECK(!has_key(buf, (uint8_t)kv.len, IOTDATA_NODE_STATUS_TEMPERATURE_C), "and NOT a temperature it has no sensor for -- absent, rather than zero");

    /* THE SIGNED EXTREMES. -128 is the one that breaks a cast done with the wrong width. */
    a_relay(&s);
    s.has_temperature = true;
    s.temperature_c = -128;
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    CHECK(iotdata_node_status_encode(&s, &kv, IOTDATA_NODE_STATUS_SCOPE_NODE, NULL, 0) > 0, "a temperature of -128 encodes");
    {
        size_t cur = 0;
        uint8_t key, vlen;
        const uint8_t *val;
        int got = 0;
        bool found = false;
        while (iotdata_kvr_next(buf, (uint8_t)kv.len, &cur, &key, &val, &vlen))
            if (key == IOTDATA_NODE_STATUS_TEMPERATURE_C && vlen == 1) {
                got = (int)(int8_t)val[0];
                found = true;
            }
        CHECK(found && got == -128, "and survives the wire as -128, not as 128");
    }
    s.temperature_c = 127;
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    (void)iotdata_node_status_encode(&s, &kv, IOTDATA_NODE_STATUS_SCOPE_NODE, NULL, 0);
    CHECK(has_key(buf, (uint8_t)kv.len, IOTDATA_NODE_STATUS_TEMPERATURE_C), "and 127 the other way");

    /* THE UNSIGNED CEILINGS, each at the maximum its declared width holds */
    a_relay(&s);
    s.has_restarts = true;
    s.restarts = 65535;
    s.has_supply = true;
    s.supply_mv = 65535;
    s.uptime_s = 0xFFFFFFFFu;
    s.has_lifetime = true;
    s.lifetime_s = 0xFFFFFFFFu;
    s.heap_free_bytes = 0xFFFFFFFFu;
    s.has_stations = true;
    s.stations = 255;
    s.has_filters = true;
    s.filters = 255;
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    CHECK(iotdata_node_status_encode(&s, &kv, IOTDATA_NODE_STATUS_SCOPE_NODE, NULL, 0) > 0, "every unsigned field at its ceiling encodes");
    CHECK(u16_at(buf, (uint8_t)kv.len, IOTDATA_NODE_STATUS_RESTARTS) == 65535, "a u16 counter comes back at 65535, not 0");
    CHECK(u32_at(buf, (uint8_t)kv.len, IOTDATA_NODE_STATUS_UPTIME_S) == 0xFFFFFFFFLL, "and a u32 at its own ceiling");
    CHECK(u8_at(buf, (uint8_t)kv.len, IOTDATA_NODE_STATUS_FILTERS_COUNT) == 255, "and a table of 255 rows says 255 -- the most a u8 count can describe");

    /* AN EXACTLY-SIZED BUFFER IS ENOUGH, AND ONE BYTE LESS IS AN ERROR AND NOT A TRUNCATION. A
       health report cut in half is worse than none: the keys that survive look like the whole
       answer, and the node looks healthier than it is. */
    a_relay(&s);
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    (void)iotdata_node_status_encode(&s, &kv, IOTDATA_NODE_STATUS_SCOPE_NODE, NULL, 0);
    {
        const size_t exact = kv.len;
        uint8_t tight[256];
        iotdata_kvr_init(&kv, tight, exact);
        CHECK(iotdata_node_status_encode(&s, &kv, IOTDATA_NODE_STATUS_SCOPE_NODE, NULL, 0) > 0, "exactly enough room is enough");
        iotdata_kvr_init(&kv, tight, exact - 1u);
        CHECK(iotdata_node_status_encode(&s, &kv, IOTDATA_NODE_STATUS_SCOPE_NODE, NULL, 0) == -1, "and one byte less is an ERROR, not a report with the tail missing");
    }
}

// ------------------------------------------------------------------------------------------------------------------------
// 9  NULL: every pointer, on every function that takes one
//
// THIS GROUP DID NOT EXIST UNTIL 2026-12-03 and is the real gap this suite had: the others ask what
// the code does with good input. Every function below is reachable from a decoder handed a frame off
// the air, or from a console handed a word, so "what does it do with nothing" is a question an
// attacker asks for free.
// ------------------------------------------------------------------------------------------------------------------------

static void test_null(void) {
    printf("\nnull: every pointer, and what the answer should be\n");
    uint8_t buf[64];
    iotdata_kvr_t kv;
    iotdata_node_status_t s;
    a_relay(&s);

    /* THE STATUS STRUCT ITSELF IS *ASSERTED*, NOT GUARDED, AND THAT IS DELIBERATE -- the project's
     * context-pointer contract (reviewed 2026-11-27): the first argument of a node-module function
     * is the `this`, and a NULL `this` is not a choosable state, it is a caller that is already
     * broken. So `iotdata_node_status_encode(NULL, ...)` and `iotdata_node_status_str(NULL, ...)`
     * both `assert(s)` and are NOT tested here -- an assertion firing is the intended behaviour,
     * and a test that expected -1 would be arguing with the design. (It is written down because the
     * first draft of this group did exactly that and died on the assert.)
     * GUARDS STAY ON THE LATER ARGUMENTS, which is everything below: output buffers, selections and
     * words all come from somewhere else and may legitimately be absent. */
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    CHECK(iotdata_node_status_encode(&s, NULL, 0, NULL, 0) == -1, "encode(kv=NULL) refuses -- the DESTINATION is a later argument, so it is guarded");
    /* A NULL KEY LIST WITH A LENGTH must be read as NO selection and not dereferenced -- a caller
       that took the pointer from one place and the length from another is the realistic way here. */
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    CHECK(iotdata_node_status_encode(&s, &kv, IOTDATA_NODE_STATUS_SCOPE_NODE, NULL, 4) > 0, "encode(keys=NULL, keylen>0) treats it as no narrowing rather than reading it");

    /* THE WORDS, which arrive from a console or an MQTT payload and are the easiest thing to get
       NULL or empty. */
    CHECK(iotdata_node_status_scope_from_name(NULL) == 0, "scope_from_name(NULL) is no scope");
    CHECK(iotdata_node_status_scope_from_name("") == 0, "and the empty word is no scope");
    CHECK(!iotdata_node_status_scope_is_name(NULL), "scope_is_name(NULL) is false");
    CHECK(!iotdata_node_status_scope_is_name(""), "and so is the empty word");
    /* A WORD LIST THAT IS PART RUBBISH IS NOT PART ACCEPTED: one unknown token must not be ignored
       while its neighbours are honoured, or a manager's typo narrows the answer without saying so. */
    /* ONE UNKNOWN WORD REFUSES THE WHOLE LIST -- Matt's decision, 2026-12-03: "lets fail it rather
     * than silently skip. silent skip is a recipe for more problems than its worth."
     *
     * IT USED TO BE SKIPPED, so `node,sideways` resolved to `node` and the validator said YES
     * because some bits were set: a typo validated and came back as a plausible NARROWER answer.
     * That was finding 6's exact shape, and these two assertions are the inverted form of the two
     * that pinned it -- kept as a pair, because the parser and the VALIDATOR have to agree. A
     * strict parser whose validator still said yes would be worse than either.
     *
     * AND NOTE WHAT 0 MEANS, which is why the refusal could not stop at the parser: 0 is NO SCOPE,
     * and every encoder reads no scope as SCOPE_DEFAULT. So a dropped word does not narrow an
     * answer, it WIDENS it to the default three groups. The console gates on the validator; the
     * JSON path cannot, and names the word in args.scope_unknown instead. */
    CHECK(iotdata_node_status_scope_from_name("node,sideways") == 0, "one unknown word refuses the WHOLE list, rather than honouring its neighbours");
    CHECK(!iotdata_node_status_scope_is_name("node,sideways"), "and the validator agrees, which is what makes every console path refuse it");
    CHECK(iotdata_node_status_scope_from_name("node,mesh") == (IOTDATA_NODE_STATUS_SCOPE_NODE | IOTDATA_NODE_STATUS_SCOPE_MESH), "while a list of words we DO know still resolves to all of them");
    CHECK(iotdata_node_status_scope_from_name("sideways,node") == 0, "and the unknown word is refused wherever it sits in the list, not just last");
    CHECK(iotdata_node_status_scope_from_name(",") == 0, "a separator alone is not a scope");
    CHECK(iotdata_node_status_scope_from_name("NODE") == 0, "and the words are lower case: a near-miss is a miss, not a guess");

    /* THE FORMATTERS. Both are called from log lines, where a NULL buffer is a bug a crash would at
       least announce -- but a crash in a log line takes a running node down, so they must not. */
    /* BOTH RETURN A PRINTABLE STRING IN EVERY CASE, which is the contract that matters: they are
       called INLINE inside a log line -- `printf("%s", iotdata_node_status_str(...))` -- so a NULL
       return is a crash in the logging path, which takes a running node down for a diagnostic.
       Asserted as non-NULL rather than as "did not fault", because `|| true` asserts nothing. */
    char tiny[4];
    CHECK(iotdata_node_status_scope_name(IOTDATA_NODE_STATUS_SCOPE_ALL, NULL, sizeof(tiny)) != NULL, "scope_name(out=NULL) still returns something printable, because it is called inside a log line");
    CHECK(iotdata_node_status_scope_name(IOTDATA_NODE_STATUS_SCOPE_ALL, tiny, 0) != NULL, "and so does scope_name(size=0)");
    /* AND A SHORT BUFFER TRUNCATES RATHER THAN OVERRUNS -- the header says it truncates silently,
       so what is asserted is that it stays in bounds and stays a C string. */
    memset(tiny, 0x7F, sizeof(tiny));
    (void)iotdata_node_status_scope_name(IOTDATA_NODE_STATUS_SCOPE_ALL, tiny, sizeof(tiny));
    CHECK(tiny[sizeof(tiny) - 1u] == '\0', "a short buffer comes back NUL-terminated: truncated, in bounds, still a string");
    CHECK(iotdata_node_status_str(&s, NULL, 16) != NULL, "status_str(out=NULL) returns a printable string, not NULL");
    CHECK(iotdata_node_status_str(&s, (char *)buf, 0) != NULL, "and so does status_str(size=0) -- both return \"\", because the caller prints the result inline");

    /* THE ENUM NAMERS take a value, not a pointer, and must name every byte rather than return
       NULL for one -- a renderer puts the result straight into a string. */
    unsigned unnamed = 0;
    for (unsigned v = 0; v < 256u; v++) {
        if (iotdata_node_tlv_status_reason_str((uint8_t)v) == NULL)
            unnamed++;
        if (iotdata_node_tlv_status_mesh_state_str((uint8_t)v) == NULL)
            unnamed++;
        if (iotdata_node_tlv_status_persist_str((uint8_t)v) == NULL)
            unnamed++;
    }
    CHECK(unnamed == 0, "every one of the 256 byte values has a name in all three enums -- a renderer never gets a NULL to print");

#if !defined(IOTDATA_NO_JSON)
    /* THE JSON DECODER, which is the function a gateway points straight at bytes off the air. */
    cJSON *const o = cJSON_CreateObject();
    const uint8_t one = 1;
    /* `obj` is the first argument and is ASSERTED by contract, so it is not tested -- see the note
       at the top of this group. `name` and `val` are later arguments and ARE guarded, and both of
       those guards were added because this group found them missing: a NULL name reached
       cJSON_AddStringToObject, and a NULL val was indexed as val[0] and SEGFAULTED. */
    CHECK(!iotdata_node_status_decode_json(o, NULL, IOTDATA_NODE_STATUS_REASON, &one, 1), "decode_json(name=NULL) declines rather than handing cJSON a NULL member name");
    CHECK(!iotdata_node_status_decode_json(o, "x", IOTDATA_NODE_STATUS_REASON, NULL, 1), "decode_json(val=NULL, vlen>0) declines rather than reading val[0] -- this one segfaulted");
    CHECK(!iotdata_node_status_decode_json(o, "x", IOTDATA_NODE_STATUS_REASON, NULL, 0), "while a NULL value of length 0 is legitimate and simply unclaimed: a flag says everything by being present");
    CHECK(!iotdata_node_status_decode_json(o, "x", IOTDATA_NODE_STATUS_REASON, &one, 0), "and a zero-length value is not an enum");
    /* A KEY FROM NOWHERE IS NOT CLAIMED, so the generic path renders it and a reader sees the hex
       rather than a wrong name. */
    CHECK(!iotdata_node_status_decode_json(o, "x", 0x7E, &one, 1), "an unassigned key is not claimed by any group");
    cJSON_Delete(o);
#endif
}

/* ---- 10. THE SIGN SWEEP: a signed key must be CLAIMED, or a reader sees 215 for -41 ------------
 *
 * THIS TRAP HAS SHIPPED TWICE. The keydef carries a key's WIDTH and never its SIGN, so a one-byte
 * value that nobody claims falls through iotdata_node_status_decode_json() to the gateway's generic
 * path, which renders it as the unsigned integer it travelled as: a -41 dBm link reaches an
 * operator as 215. Two keys were fixed by hand on 2026-12-03 and the suite pinned those two BY
 * NAME, which leaves the next one unguarded -- a hand-written list cannot know about a key that
 * does not exist yet.
 *
 * SO THE GUARD IS NAME-BASED, and that is not a trick: this project's units discipline puts the
 * unit in the key's own suffix precisely so a change breaks loudly, and the suffixes that can carry
 * a negative are few. `_dbm` is a radio level, always negative in practice; `_c` is a temperature,
 * negative every winter. Any key spelled that way MUST be claimed by its group.
 *
 * MEASURED FIRST, then asserted: a sweep of all 42 STATUS keys on 2026-12-03 found exactly two
 * matching keys and both already claimed, so this holds today with no exemptions -- and the seven
 * UNCLAIMED one-byte keys are all `*_count`/`*_objects` unsigned tallies, which the generic path
 * renders correctly. That is why the guard is not simply "every one-byte key is claimed": that
 * version would fail on seven correct keys and teach everyone to ignore it.
 *
 * WHAT IT CATCHES: `ambient_temperature_c` or `rssi_last_dbm` added to the encoder without a line
 * in its group's decode_json. The failure is loud, names the key, and says what to do. A genuinely
 * new signed SUFFIX still slips past -- so the list is named in the output, where a reader adding
 * one can see it. */
static void test_sign_sweep(void) {
#if !defined(IOTDATA_NO_JSON)
    printf("\n10. a signed key is claimed, so it cannot read as unsigned\n");
    static const char *const signed_suffix[] = { "_dbm", "_c" };
    unsigned swept = 0, signedish = 0;
    for (unsigned k = 0; k < 256u; k++) {
        const char *const nm = iotdata_node_tlv_key_name(IOTDATA_NODE_TLV_STATUS, (uint8_t)k);
        if (!nm)
            continue;
        swept++;
        bool is_signed = false;
        for (size_t s = 0; s < sizeof(signed_suffix) / sizeof(signed_suffix[0]); s++) {
            const size_t ln = strlen(nm), ls = strlen(signed_suffix[s]);
            if (ln >= ls && strcmp(nm + (ln - ls), signed_suffix[s]) == 0)
                is_signed = true;
        }
        if (!is_signed)
            continue;
        signedish++;
        /* 0xD7 is -41: a plausible rssi, and the exact value that shipped as 215. */
        uint8_t v = 0xD7;
        cJSON *const o = cJSON_CreateObject();
        const bool claimed = iotdata_node_status_decode_json(o, nm, (uint8_t)k, &v, 1);
        CHECK(claimed, "a signed key is claimed by its group, so the generic unsigned path never sees it");
        if (!claimed)
            printf("     ^^ key 0x%02x '%s' is NOT claimed: add it to its group's decode_json, or a reader sees 215 for -41\n", k, nm);
        else {
            /* AND THE CLAIM IS NOT ENOUGH -- it has to render negative. A group could claim a key
               and still add it unsigned, which is the same bug with an extra step. */
            const cJSON *const member = cJSON_GetObjectItem(o, nm);
            CHECK(member && cJSON_IsNumber(member) && member->valuedouble < 0, "and renders NEGATIVE, because claiming a key and then adding it unsigned is the same bug");
            if (member && cJSON_IsNumber(member) && member->valuedouble >= 0)
                printf("     ^^ key '%s' rendered %g for the byte 0xD7, which should read -41\n", nm, member->valuedouble);
        }
        cJSON_Delete(o);
    }
    CHECK(swept > 20u, "the sweep saw the whole STATUS key space, so it is actually looking at something");
    CHECK(signedish > 0u, "and found at least one signed key -- a sweep that matches nothing passes for the wrong reason");
    /* THE LIST IS PRINTED FROM THE ARRAY, not written out again beside it. The first version said
       "(_dbm, _c)" in a literal while the array held the truth, and a negative test that added a
       third suffix printed the old two -- the same two-tables-of-one-thing drift this file exists
       to catch, in the file that catches it. */
    char suffixes[64];
    size_t sat = 0;
    for (size_t s = 0; s < sizeof(signed_suffix) / sizeof(signed_suffix[0]); s++) {
        const int r = snprintf(suffixes + sat, sizeof(suffixes) - sat, "%s%s", s ? ", " : "", signed_suffix[s]);
        if (r > 0)
            sat += (size_t)r;
        if (sat >= sizeof(suffixes))
            break;
    }
    printf("     %u key(s) swept, %u signed by suffix (%s) -- extend that list when a new signed unit appears\n", swept, signedish, suffixes);
#endif
}

/*
 * REFUSED IS SENT EVEN WHEN ZERO, which is the opposite of every other optional field here and is
 * the whole point of I.26: a test that wants to say "exactly one command was refused" needs a
 * DENOMINATOR, and a key that disappears when the count is zero cannot be one. Supply and heap are
 * omitted when absent because a zero there is a lie (a flat battery, an exhausted heap); a zero
 * here is the useful answer "I have refused nothing".
 */
static void test_refused_is_a_denominator(void) {
    printf("\n11. refused goes out even when it is zero, because a denominator that vanishes is not one\n");
    iotdata_node_status_t s = { .uptime_s = 1, .reason = IOTDATA_NODE_REASON_POWER_ON };

    /* (a) an application that does not track refusals at all says nothing, via the flag. */
    uint8_t buf[192];
    iotdata_kvr_t kv;
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    CHECK(iotdata_node_status_encode(&s, &kv, IOTDATA_NODE_STATUS_SCOPE_NODE, NULL, 0) >= 0, "a node with no refusal tracking still encodes");
    CHECK(!has_key(buf, (uint8_t)kv.len, IOTDATA_NODE_STATUS_REFUSED), "and carries no refused key: the FLAG is for an app that does not count, not for a count of zero");

    /* (b) one that does, and has refused nothing, says ZERO -- the case that matters. */
    s.has_refused = true;
    s.refused = 0;
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    CHECK(iotdata_node_status_encode(&s, &kv, IOTDATA_NODE_STATUS_SCOPE_NODE, NULL, 0) >= 0, "and a node that counts them encodes too");
    uint8_t vlen = 0;
    const uint8_t *v = key_value(buf, (uint8_t)kv.len, IOTDATA_NODE_STATUS_REFUSED, &vlen);
    CHECK(v != NULL, "A ZERO REFUSED COUNT IS ON THE WIRE -- this is the assertion I.26 exists for");
    if (v)
        CHECK(iotdata_kvr_u32(v, vlen, 1u) == 0u, "and reads back as zero rather than as absent (the default is 1, so an absent value cannot pass this)");

    /* (c) and a real count survives the round trip at full width. */
    s.refused = 70000u; /* past u16, so a narrowed key would be caught here and not in the field */
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    CHECK(iotdata_node_status_encode(&s, &kv, IOTDATA_NODE_STATUS_SCOPE_NODE, NULL, 0) >= 0, "a large count encodes");
    v = key_value(buf, (uint8_t)kv.len, IOTDATA_NODE_STATUS_REFUSED, &vlen);
    CHECK(v && iotdata_kvr_u32(v, vlen, 0) == 70000u, "and comes back 70000, so the key is u32 like its counter and not a truncating u16");

    /* (d) the key has a NAME, which is the trap the keydef table warns about in prose: PERSIST was
       defined without one and existed on the wire that nothing could render. */
    const char *const nm = iotdata_node_tlv_key_name(IOTDATA_NODE_TLV_STATUS, IOTDATA_NODE_STATUS_REFUSED);
    CHECK(nm != NULL && strcmp(nm, "refused") == 0, "and the key has a keydef row, so a reader can name it");

    /* (e) the one-line human render is the OTHER way round on purpose: a zero there is noise. */
    char line[IOTDATA_NODE_STATUS_STR_MAX];
    s.refused = 0;
    iotdata_node_status_str(&s, line, sizeof(line));
    CHECK(strstr(line, "refused=") == NULL, "the human line omits a zero, because a healthy node should not carry the word");
    s.refused = 3;
    iotdata_node_status_str(&s, line, sizeof(line));
    CHECK(strstr(line, "refused=3") != NULL, "and names it the moment it happened");
}

int main(void) {
    setbuf(stdout, NULL); /* so a crash in a NULL case still shows which assertion reached it */
    printf("iotdata_node_status: one report, however different the node\n\n");
    test_one_shape();
    test_presence();
    test_scope();
    test_words();
    test_render();
#if !defined(IOTDATA_NO_JSON)
    test_json();
#endif
    test_keys();
    test_bounds();
    test_null();
    test_sign_sweep();
    test_refused_is_a_denominator();
    printf(fails ? "\nFAILED (%d)\n" : "\nall ok\n", fails);
    return fails ? 1 : 0;
}
