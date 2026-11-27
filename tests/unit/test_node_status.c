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

static bool has_key(const uint8_t *const raw, const uint8_t len, const uint8_t want) {
    size_t cur = 0;
    uint8_t key, vlen;
    const uint8_t *val;
    while (iotdata_kvr_next(raw, len, &cur, &key, &val, &vlen))
        if (key == want)
            return true;
    return false;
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
        CHECK(iotdata_node_status_encode(&kv, &s, 0, NULL, 0) > 0, "packed");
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
        (void)iotdata_node_status_encode(&kv, &s, 0, NULL, 0);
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
    (void)iotdata_node_status_encode(&kv, &s, 0, NULL, 0);
    CHECK(!has_key(buf, (uint8_t)kv.len, IOTDATA_NODE_STATUS_SUPPLY_MV), "no supply reading, no supply key");
    CHECK(!has_key(buf, (uint8_t)kv.len, IOTDATA_NODE_STATUS_HEAP_FREE_BYTES), "no heap figure, no heap key");
    CHECK(!has_key(buf, (uint8_t)kv.len, IOTDATA_NODE_STATUS_RESTARTS), "and no restart count");

    /* the value being zero is not the same as having no value */
    a_sensor(&s);
    s.supply_mv = 0;
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    (void)iotdata_node_status_encode(&kv, &s, 0, NULL, 0);
    CHECK(has_key(buf, (uint8_t)kv.len, IOTDATA_NODE_STATUS_SUPPLY_MV), "a declared zero IS reported");

    /* THE IMAGE: slot 0x0 is a real slot and state 0x0 is "unknown", so 0x00 is a perfectly
       sayable value -- which is exactly why presence is carried by the flag and not by the byte.
       A host reports nothing here (no slots), so the key is fed by hand as a device would. */
    a_sensor(&s);
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    (void)iotdata_node_status_encode(&kv, &s, 0, NULL, 0);
    CHECK(!has_key(buf, (uint8_t)kv.len, IOTDATA_NODE_STATUS_IMAGE), "no slots, no image key");
    s.image = IOTDATA_NODE_STATUS_IMAGE_PACK(1, IOTDATA_NODE_STATUS_IMAGE_STATE_PENDING);
    s.has_image = true;
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    (void)iotdata_node_status_encode(&kv, &s, 0, NULL, 0);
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
    (void)iotdata_node_status_encode(&kv, &s, 0, NULL, 0);
    CHECK(count_keys(buf, (uint8_t)kv.len, false) > 0 && count_keys(buf, (uint8_t)kv.len, true) > 0, "no scope = both groups");

    iotdata_kvr_init(&kv, buf, sizeof(buf));
    (void)iotdata_node_status_encode(&kv, &s, IOTDATA_NODE_STATUS_SCOPE_MESH, NULL, 0);
    CHECK(count_keys(buf, (uint8_t)kv.len, false) == 0 && count_keys(buf, (uint8_t)kv.len, true) > 0, "scope=mesh = mesh only");

    iotdata_kvr_init(&kv, buf, sizeof(buf));
    (void)iotdata_node_status_encode(&kv, &s, IOTDATA_NODE_STATUS_SCOPE_NODE, NULL, 0);
    CHECK(count_keys(buf, (uint8_t)kv.len, true) == 0, "scope=node = node only");

    /* a sensor asked for the mesh group answers EMPTY -- it is in no mesh -- rather than sending
       the node group it was not asked for. Empty is an answer; -1 would be a failure. */
    a_sensor(&s);
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    CHECK(iotdata_node_status_encode(&kv, &s, IOTDATA_NODE_STATUS_SCOPE_MESH, NULL, 0) == 0, "no mesh, mesh scope: empty, not an error");

    /* a buffer too small is an error, not a truncated report */
    uint8_t small[3];
    a_relay(&s);
    iotdata_kvr_init(&kv, small, sizeof(small));
    CHECK(iotdata_node_status_encode(&kv, &s, 0, NULL, 0) == -1, "a short buffer is an error");

    /* AND THE KEY HALF, which STATUS gained on 2026-11-26. The two narrowings COMPOSE: the scope
       picks groups and the key list picks fields within them, and either may be absent. */
    a_relay(&s);
#define ONE(k) (const uint8_t[]){ (uint8_t)(k) }, (size_t)1
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    CHECK(iotdata_node_status_encode(&kv, &s, 0, ONE(IOTDATA_NODE_STATUS_UPTIME_S)) > 0, "a key alone, with no scope, packs");
    {
        size_t cur = 0;
        uint8_t key, vlen, seen = 0, other = 0;
        const uint8_t *val;
        while (iotdata_kvr_next(buf, kv.len, &cur, &key, &val, &vlen))
            (key == IOTDATA_NODE_STATUS_UPTIME_S) ? seen++ : other++;
        CHECK(seen == 1 && other == 0, "and carries the uptime and NOTHING else -- out of forty fields in two groups");
    }
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    (void)iotdata_node_status_encode(&kv, &s, IOTDATA_NODE_STATUS_SCOPE_NODE, ONE(IOTDATA_NODE_STATUS_MESH_STATE));
    CHECK(kv.len == 0, "a key OUTSIDE the chosen scope yields nothing: the scope narrows first, and both must admit a field");
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    (void)iotdata_node_status_encode(&kv, &s, IOTDATA_NODE_STATUS_SCOPE_MESH, ONE(IOTDATA_NODE_STATUS_MESH_COST));
    CHECK(kv.len > 0 && buf[0] == IOTDATA_NODE_STATUS_MESH_COST, "while a key INSIDE it is the one pair that comes back");
    /* A KEY THIS NODE HAS NOTHING FOR IS AN EMPTY ANSWER, not a refusal -- the question was
       understood. TEMPERATURE_C is a real STATUS key that a node without a sensor omits. */
    a_sensor(&s);
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    CHECK(iotdata_node_status_encode(&kv, &s, 0, ONE(IOTDATA_NODE_STATUS_MESH_COST)) == 0, "a key the node has nothing for is an empty report, not an error");
#undef ONE
}

static void test_words(void) {
    printf("the scope words, and the values a decoder meets\n");
    char b[IOTDATA_NODE_STATUS_SCOPE_NAME_MAX + 1];
    CHECK(iotdata_node_status_scope_from_name("mesh") == IOTDATA_NODE_STATUS_SCOPE_MESH, "`mesh`");
    CHECK(iotdata_node_status_scope_from_name("node") == IOTDATA_NODE_STATUS_SCOPE_NODE, "`node`");
    CHECK(iotdata_node_status_scope_from_name("node,mesh") == (IOTDATA_NODE_STATUS_SCOPE_NODE | IOTDATA_NODE_STATUS_SCOPE_MESH), "both");
    CHECK(iotdata_node_status_scope_from_name("stations") == IOTDATA_NODE_STATUS_SCOPE_NODE_PEERS, "`stations`");
    CHECK(iotdata_node_status_scope_from_name("filters") == IOTDATA_NODE_STATUS_SCOPE_FILTERS, "`filters`");
    CHECK(iotdata_node_status_scope_from_name("peers") == IOTDATA_NODE_STATUS_SCOPE_MESH_PEERS, "`peers`");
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

    char *const out = cJSON_PrintUnformatted(o);
    printf("    %s\n", out);
    CHECK(strstr(out, "\"reason\":\"brownout\"") != NULL, "the reason reads as a word");
    CHECK(strstr(out, "\"mesh-state\":\"orphaned\"") != NULL, "so does the state");
    CHECK(strstr(out, "\"accepting\":true") != NULL, "and a flag as a bool");
    CHECK(strstr(out, "\"image\":{\"slot\":1,\"state\":\"pending\"}") != NULL, "the image comes apart into the slot and the verdict");
    CHECK(strstr(out, "\"image-factory\":{\"slot\":\"factory\"") != NULL, "and a factory image is named, not numbered");
    free(out);
    cJSON_Delete(o);
}
#endif

int main(void) {
    printf("iotdata_node_status: one report, however different the node\n\n");
    test_one_shape();
    test_presence();
    test_scope();
    test_words();
    test_render();
#if !defined(IOTDATA_NO_JSON)
    test_json();
#endif
    printf(fails ? "\nFAILED (%d)\n" : "\nall ok\n", fails);
    return fails ? 1 : 0;
}
