// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------
//
// test_node_status_groups.c - STATUS is a NODE group plus whichever OTHER groups this build has.
//
// Written with the split that made that true (2026-12-02), when the mesh and content groups left
// iotdata_node_status.h for iotdata_node_status_mesh.h and iotdata_node_status_content.h. The
// CONTRACT did not move: iotdata_node.h still names every key, because a node must support them to
// comply and a contract cannot be conditional. The IMPLEMENTATION did: a node that does not run the
// mesh protocol no longer carries the struct, the encoder or the renderer clause.
//
// THIS SUITE IS BUILT TWICE, WITH THE GROUP IN AND WITH IT OUT, and it SAYS WHICH -- which is not
// decoration. Hours earlier the same day, test_node_diagnostics was found to have been building the
// recorder OUT in both of its two builds for want of one wrong macro name in the Makefile, and the
// printf that would have said so was there the whole time with nobody reading it. So this one
// prints the configuration AND asserts it, so a build that silently became the other build fails
// instead of passing twice.
//
// NOT COMPREHENSIVE YET, deliberately: STATUS is third in the system-test queue (after VERSION and
// VARIANT) and will be covered properly there. What this pins is the SPLIT -- that the group is
// present when its header is, absent when it is not, and that absence is an empty report rather
// than an error -- plus the vendor seam, which has no other test anywhere.
//
// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* THE VENDOR'S OWN KEYS, declared BEFORE the protocol header, which is the seam: an application
   that defines this gets its rows in the status keydef table, so its proprietary keys render by
   name on the node that sends them and on the gateway that reads them. 0x80..0xFF is the
   protocol's own reservation (`kvr key 0x00..0x7F system, 0x80..0xFF proprietary'), and the same
   list expands a second time into static assertions that say so. */
#define IOTDATA_NODE_STATUS_KEYS_PROPRIETARY(X) \
    X(0x80, 2, "acme_boiler_pressure_kpa") \
    X(0x81, 1, "acme_valve_state")

#include "iotdata_variant.h"
#include "iotdata.c"
#include "iotdata_node.h"
/* THE GROUPS THIS BUILD HAS. The mesh one is the axis: -DTEST_STATUS_NO_MESH is the build of a
   sensor, which runs no mesh and should carry none of it. */
#ifndef TEST_STATUS_NO_MESH
#include "iotdata_node_status_mesh.h"
#endif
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

/* does the encoded report carry this key at all */
static bool has_key(const uint8_t *const buf, const size_t len, const uint8_t want) {
    size_t cur = 0;
    uint8_t key, vlen;
    const uint8_t *val;
    while (iotdata_kvr_next(buf, len, &cur, &key, &val, &vlen))
        if (key == want)
            return true;
    return false;
}

/* the smallest honest node: every optional field absent, so what appears is what a group emits */
static void a_node(iotdata_node_status_t *const s) {
    memset(s, 0, sizeof(*s));
    s->uptime_s = 42;
    s->reason = IOTDATA_NODE_REASON_POWER_ON;
}

int main(void) {
    uint8_t buf[512];
    iotdata_kvr_t kv;
    iotdata_node_status_t s;
    int n;

#ifdef IOTDATA_NODE_STATUS_MESH_H
    printf("iotdata_node_status groups: the MESH group compiled IN\n\n");
#else
    printf("iotdata_node_status groups: the MESH group compiled OUT\n\n");
#endif

    /* THE BUILD IS ASSERTED AND NOT ONLY ANNOUNCED. The two conditions are independent: one is the
       Makefile's -D, the other is whether the header actually got in. A build where they disagree
       is the diagnostics failure exactly, and it is now a FAIL rather than a second identical run. */
#if defined(TEST_STATUS_NO_MESH) && defined(IOTDATA_NODE_STATUS_MESH_H)
#error "built -DTEST_STATUS_NO_MESH but the mesh group is in: the two builds would be the same build"
#endif
#if !defined(TEST_STATUS_NO_MESH) && !defined(IOTDATA_NODE_STATUS_MESH_H)
#error "built without -DTEST_STATUS_NO_MESH but the mesh group is out: the two builds would be the same build"
#endif

    printf("the node group is always there\n");
    a_node(&s);
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    n = iotdata_node_status_encode(&s, &kv, 0, NULL, 0);
    CHECK(n > 0, "a node with nothing optional still reports");
    CHECK(has_key(buf, (size_t)n, IOTDATA_NODE_STATUS_UPTIME_S), "and its uptime, which carries no flag because every node has one");
    CHECK(has_key(buf, (size_t)n, IOTDATA_NODE_STATUS_REASON), "and why it booted");

    printf("\nthe content group, which this build has\n");
    a_node(&s);
    s.content.present = true;
    s.content.objects = 3;
    s.content.complete = 2;
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    n = iotdata_node_status_encode(&s, &kv, IOTDATA_NODE_STATUS_SCOPE_CONTENT, NULL, 0);
    CHECK(n > 0, "a content-scoped request is answered");
    CHECK(has_key(buf, (size_t)n, IOTDATA_NODE_STATUS_CONTENT_OBJECTS), "with the volume's population");
    CHECK(!has_key(buf, (size_t)n, IOTDATA_NODE_STATUS_UPTIME_S), "and NOT the node group, which is how we know the scope narrowed");

    printf("\nthe mesh group, which is the axis of this file\n");
    a_node(&s);
#ifdef IOTDATA_NODE_STATUS_MESH_H
    s.mesh.present = true;
    s.mesh.state = IOTDATA_NODE_STATUS_MESH_STATE_JOINED;
    s.mesh.parent = 0x001;
    s.mesh.cost = 1;
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    n = iotdata_node_status_encode(&s, &kv, IOTDATA_NODE_STATUS_SCOPE_MESH, NULL, 0);
    CHECK(n > 0, "a mesh-scoped request is answered by a node that runs one");
    CHECK(has_key(buf, (size_t)n, IOTDATA_NODE_STATUS_MESH_STATE), "with its join state");
    CHECK(has_key(buf, (size_t)n, IOTDATA_NODE_STATUS_MESH_PARENT), "and the parent it joined");
    CHECK(!has_key(buf, (size_t)n, IOTDATA_NODE_STATUS_UPTIME_S), "and not the node group");
    CHECK(strstr(iotdata_node_status_str(&s, (char[IOTDATA_NODE_STATUS_STR_MAX]){ 0 }, IOTDATA_NODE_STATUS_STR_MAX), "mesh=") != NULL, "and the one-line renderer carries the mesh tail");
#else
    /* THE WHOLE POINT OF THE SPLIT, asserted: no struct member to fill, no encoder to call, and a
       request for the group is an EMPTY REPORT rather than an error -- which is what a node has
       always said about a group it does not have, and must keep saying now that the difference is
       compiled rather than flagged. A manager asking a sensor for mesh status is not making a
       mistake; it is asking a uniform question of a non-uniform fleet. */
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    n = iotdata_node_status_encode(&s, &kv, IOTDATA_NODE_STATUS_SCOPE_MESH, NULL, 0);
    CHECK(n == 0, "a mesh-scoped request to a node with no mesh is an EMPTY report, not an error");
    CHECK(!has_key(buf, (size_t)0, IOTDATA_NODE_STATUS_MESH_STATE), "and names no mesh key, because this build has no mesh encoder at all");
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    n = iotdata_node_status_encode(&s, &kv, 0, NULL, 0);
    CHECK(n > 0 && !has_key(buf, (size_t)n, IOTDATA_NODE_STATUS_MESH_STATE), "and a full report is still a full report, with the mesh range simply absent");
    CHECK(strstr(iotdata_node_status_str(&s, (char[IOTDATA_NODE_STATUS_STR_MAX]){ 0 }, IOTDATA_NODE_STATUS_STR_MAX), "mesh=") == NULL, "and the renderer has no mesh tail to print");
#endif

    printf("\nthe contract is NOT conditional: the library names every key either way\n");
    /* A SENSOR THAT CANNOT REPORT THE MESH CAN STILL NAME IT, which is the layering decision this
       split was made under: the keydefs are the protocol's and the protocol is what every
       implementation must comply with. This is also what lets a GATEWAY -- which may itself be
       built without the group -- render a mesh key that arrives from a relay. */
    CHECK(iotdata_node_tlv_key_name(IOTDATA_NODE_TLV_STATUS, IOTDATA_NODE_STATUS_MESH_STATE) != NULL, "mesh_state has a name in this build too");
    CHECK(iotdata_node_tlv_key_name(IOTDATA_NODE_TLV_STATUS, IOTDATA_NODE_STATUS_CONTENT_OBJECTS) != NULL, "and so does a content key");

    printf("\nthe vendor seam, which nothing else tests\n");
    CHECK(IOTDATA_NODE_STATUS_SCOPE_PROPRIETARY == 0x80, "the proprietary scope is the high bit, as every other identifier in this protocol has it");
    {
        const char *const a = iotdata_node_tlv_key_name(IOTDATA_NODE_TLV_STATUS, 0x80);
        const char *const b = iotdata_node_tlv_key_name(IOTDATA_NODE_TLV_STATUS, 0x81);
        CHECK(a != NULL && strcmp(a, "acme_boiler_pressure_kpa") == 0, "a vendor's own key renders by the vendor's own name");
        CHECK(b != NULL && strcmp(b, "acme_valve_state") == 0, "and so does the second one");
        CHECK(iotdata_node_tlv_key_name(IOTDATA_NODE_TLV_STATUS, 0x82) == NULL, "while a proprietary key nobody declared is unnamed, which is what a reader skips");
    }

    printf("\nJSON: a key that is a BOOLEAN renders as one, not as the number it travels as\n");
    /* THE ASSERTION THAT WAS MISSING. `content_persistent' is a u8 boolean and had no decoder, so
       the generic path rendered it as `1' while its exact counterpart `mesh_accepting' rendered as
       `true'. The system test asserted the key's NAME was present and so could never have seen it:
       an assertion on a name is not an assertion on a value. Checked here by TYPE for that reason. */
    {
        cJSON *const o = cJSON_CreateObject();
        const uint8_t yes = 1;
        CHECK(iotdata_node_status_decode_json(o, "content_persistent", IOTDATA_NODE_STATUS_CONTENT_PERSISTENT, &yes, 1), "content_persistent is content's own to render");
        CHECK(cJSON_IsBool(cJSON_GetObjectItem(o, "content_persistent")), "and renders as true/false, which it did not until 2026-12-02");
#ifdef IOTDATA_NODE_STATUS_MESH_H
        CHECK(iotdata_node_status_decode_json(o, "mesh_accepting", IOTDATA_NODE_STATUS_MESH_ACCEPTING, &yes, 1), "and the mesh's boolean is the mesh's own to render");
        CHECK(cJSON_IsBool(cJSON_GetObjectItem(o, "mesh_accepting")), "as a boolean too -- the pair content was missing from");
#endif
        /* AND A COUNT IS NOBODY'S SPECIAL CASE: a decoder that claimed it would be claiming to know
           better than the generic path, which renders a number as a number perfectly well. */
        CHECK(!iotdata_node_status_decode_json(o, "content_objects", IOTDATA_NODE_STATUS_CONTENT_OBJECTS, &yes, 1), "while a count is left to the generic path");
        cJSON_Delete(o);
    }

    printf(fails ? "\nFAILED (%d)\n" : "\nall ok\n", fails);
    return fails ? 1 : 0;
}
