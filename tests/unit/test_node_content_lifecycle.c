//
// test_node_content_lifecycle.c - a manifest's whole life, across four nodes, over a fake air.
//
// WHAT THIS IS AND WHY IT IS NOT MORE UNIT TESTS. test_node_content_manifest.c drives one table
// directly and pins the rules. This one builds REAL FRAMES -- iotdata_encode_begin, a CONTENT TLV,
// iotdata_encode_end -- puts them on a bus with a reachability matrix and per-node station filters,
// and decodes them at the far end exactly as an application's receive branch will. So the receive
// branch below is not a stand-in for the one the apps will get: it IS that code, written once here
// where it can be driven, and the apps will call the same two functions in the same order.
//
// The topology is the bench: a gateway, a relay, and two sensors.
//
//     gateway(001) <-> relay(68E) <-> sensor1(57D)
//                                 <-> sensor2(153)
//
// and `hears[][]` is what each can hear, so "the gateway cannot reach that sensor directly" is a
// line of code rather than a box moved across a room.
//
// WHAT IS NOT HERE, DELIBERATELY: the down path's flood, hold and dedup. A frame on this bus
// arrives once, at everyone who can hear it. That is iotdata_node_down.h's job, it has its own
// suite in the relay, and modelling it twice would mean two models to keep honest. What this bus
// is for is who ACCEPTS a frame and what they do with it.
//
// THE TRANSFER IS REAL NOW (2026-12-10), and that changes what this suite is for. It used to write
// the bytes straight through the console's insert, because RANGES and CHUNKS did not exist -- which
// proved everything either side of the bytes moving and nothing about the bytes. A pull here is now
// an actual exchange: a RANGES TLV on an uplink, snooped by whoever can hear it, answered by
// whoever holds the object, carried back as an ordinary down frame and fed to the requester's
// transfer. The size and the CRC still come from the MANIFEST, which was always the point.
//
// SO THERE ARE TWO RECEIVE PATHS BELOW, not one, and the split is forced rather than stylistic. A
// request travels under the SENDER'S OWN SEQUENCE (NOTES_CONTENT §10) -- it is an uplink, not a
// down frame -- so node_on_down() refuses it before any content code sees it, and node_on_up()
// exists to snoop it. For an uplink the station field is the SENDER rather than the target, which
// is the whole mechanism by which a request is self-addressing: the answer goes back to whoever
// was overheard asking, with no addressing, no discovery, and no table of who holds what.
//
// WHAT THAT BUYS, measured here rather than assumed: when sensor1 asks, the gateway answers and
// THE RELAY AND SENSOR2 STAY SILENT, because they hold none of the object and the store says so.
// That is the "relay with an empty cache" rung of the ladder, and it needs no relay code at all.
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
#include "iotdata_node_stations.h"
#include "iotdata_node_content.h"
#include "d_module_filestore_ram.h"
#include "iotdata_node_partial.h"        /* the inventory builder pages, so it names iotdata_node_partial_t */
#include "iotdata_node_status_content.h" /* the group this suite fills, before status.h seals the set */
#include "iotdata_node_status.h"         /* before the offers table, which fills a STATUS group (§15 step 4),
                                      and before control.h, which resolves status scopes */
#include "iotdata_node_content_manifest.h"
#include "iotdata_node_content_transfer.h" /* the RANGES/CHUNKS half: this suite drives it over the bus below */
#include "iotdata_node_control.h"          /* the resolver: what a control result IS */
#include "d_module_otaslot.h"              /* content_control.h speaks OTA too, so its types have to be here */
#include "iotdata_node_content_ota.h"
#include "iotdata_node_content_control.h" /* a MANIFEST_SET that arrived over the air lands here */

static int fails = 0;
#define CHECK(c, m) \
    do { \
        if (!(c)) { \
            printf("  FAIL: %s (line %d)\n", m, __LINE__); \
            fails++; \
        } \
    } while (0)

/* ------------------------------------------------------------------------------------------- */

#define GW       0x001u /* the gateway's configured station, as the box on the bench has it */
#define RLY      0x68Eu
#define SEN1     0x57Du
#define SEN2     0x153u

/* §4's recommended allocation, (station << 12) | counter, so every node mints its own ids. */
#define GW_IMAGE 0x001003u /* the gateway's offer: a sensor image */
#define GW_DELTA 0x001004u /* and a patch flavour of the same thing */
#define GW_SIG   0x001005u
#define RLY_BLOB 0x68E001u /* the relay's own: a calibration blob loaded by cable */

#define NODES    4

typedef struct {
    const char *name;
    uint16_t station;
    filestore_ram_t fs;
    const d_filestore_t *be;
    iotdata_node_content_t content;
    iotdata_node_content_manifests_t offers;
    filter_t filter;
    /* what the bus did to it, which is the half a unit test cannot see */
    uint32_t heard;      /* frames that reached this node at all */
    uint32_t dropped;    /* ... and were refused before the module saw them */
    uint32_t taken;      /* MANIFEST TLVs applied */
    uint32_t refused;    /* ... and applied unsuccessfully */
    uint32_t commanded;  /* CONTROL TLVs carried out */
    uint32_t declined;   /* ... and refused */
    const char *refusal; /* the last reason given, which is what an operator is shown */
    /* THE TRANSFER HALF. `seq` is this station's own advancing sequence, because a RANGES request
       is an ordinary UPLINK and travels under it (§10) -- it is not a down frame, and nothing here
       may pretend it is. */
    iotdata_node_content_transfer_t tx;
    uint16_t seq;
    uint32_t asked;    /* RANGES values this node put on the air */
    uint32_t answered; /* CHUNKS values it built in reply to somebody */
    uint32_t fed;      /* CHUNKS values it accepted into its own transfer */
    /* AN ANSWER IS HELD, NOT SENT FROM INSIDE THE RECEIVE PATH, and that is faithful rather than
       convenient: §10 has the responder build the answer and keep it as an ordinary down, to go
       out when the requester's window opens -- possibly a cycle later. It also keeps this bus
       honest, since air_send() owns a static encoder and answering mid-delivery would re-enter it.
       A TABLE AND NOT A SLOT, keyed by the station asking, because the real down path holds per
       station and a holder serving two requesters at once is the ordinary case rather than an
       edge one -- a single slot would have made one of the two silently lose its answer and the
       concurrency below would have proved the harness, not the protocol. ONE PER STATION is the
       right depth: §10 allows each requester one outstanding request, so a second answer for the
       same station REPLACES the first rather than queueing behind it. */
    struct {
        uint16_t station; /* 0 = free */
        size_t len;       /* the ONE frame built and waiting to go out */
        uint32_t served;  /* chunks in that frame, so the resume point can advance with it */
        uint32_t skip;    /* the resume point: chunks of this answer already sent */
        uint8_t left;     /* frames still allowed by the requester's maxframes */
        uint8_t reqlen;   /* THE REQUEST IS KEPT, not just the answer: a holder with
                             frames left to send must build the next one from the
                             request, because §10 forbids it any other memory */
        uint8_t req[IOTDATA_TLV_VALUE_MAX];
        uint8_t val[IOTDATA_TLV_VALUE_MAX];
    } hold[NODES];
} node_t;

static node_t node[NODES];
static bool hears[NODES][NODES];
static uint32_t now_ms = 1000u;

/* HOW THIS SUITE READS A TRANSFER NOW. The per-object observability it watches used to be a 13-byte
   STATUS row; §15 moved it to CONTENT's own items scope and left STATUS the volume of it. So these
   two helpers are what a manager has: build the inventory and parse an entry, or take the summary.
   Both are exercised at every step the row used to be, because the one thing the move had to not
   break is that `held` climbing is still visible -- per object to whoever asked, and in aggregate
   to whoever is only watching the cadence. */
static bool item_of(node_t *const nd, const uint32_t id, iotdata_content_inventory_item_t *const out) {
    uint8_t buf[IOTDATA_TLV_VALUE_MAX];
    const uint8_t sel[4] = { (uint8_t)IOTDATA_NODE_CONTENT_SCOPE_ITEMS, (uint8_t)(id >> 16), (uint8_t)(id >> 8), (uint8_t)id };
    const int len = iotdata_node_content_inventory_build(&nd->content, &nd->offers, buf, sizeof(buf), sel, (uint8_t)sizeof(sel), NULL, now_ms);
    return len > 0 && iotdata_content_inventory_item_decode(buf, (size_t)len, 0, out);
}
static void volume_of(node_t *const nd, iotdata_node_status_content_t *const out) {
    iotdata_node_content_summary(&nd->content, &nd->offers, out, now_ms);
}

/* ------------------------------------------------------------------------------------------- */

static uint8_t fixture[2048];

/* Plant a file as a cable or a factory image would, and hand back what it sums to -- which is what
   an operator reads off the build host and what a manifest will have to agree with. */
static uint64_t plant(node_t *const n, const uint32_t id, const uint32_t size, const uint8_t seed) {
    if (size > sizeof(fixture))
        return 0u;
    for (uint32_t i = 0; i < size; i++)
        fixture[i] = (uint8_t)(seed + i * 7u);
    if (!filestore_ram_plant(&n->fs, id, fixture, size))
        return 0u;
    return _iotdata_crc64(fixture, size, _IOTDATA_CRC64_INIT);
}

static bool holds(node_t *const n, const uint32_t id, uint32_t *const held) {
    uint32_t total = 0u, h = 0u;
    const bool ok = iotdata_node_content_stat(&n->content, id, &total, &h);
    if (held != NULL)
        *held = ok ? h : 0u;
    return ok;
}

/* THE CONTENT MODULE IS A SINGLETON, because a node is one node: content_control.h holds its store
   and its offers table in file statics, set once at boot. Four nodes in one process therefore have
   to say which of them is being spoken to before anything is dispatched, which is not a workaround
   -- it is the same call each app makes in its own startup, made here per frame instead. */
static void control_at(node_t *const n) {
    iotdata_node_content_control_init(&n->content, NULL);
    iotdata_node_content_control_offers_init(&n->offers, NULL, NULL); /* no originate: nothing here asks it to transmit */
}

/* AND THE SAME SINGLETON WITH A RADIO ON IT, which is what iotdata_node_content_control_readvertise()
   needs and what nothing above gives it: every test here advertises by calling
   iotdata_node_content_manifest_advertise() and then air_send() by hand, so the GLUE that the relay
   and the gateway actually run on their ticks -- due() -> advertise() -> originate() -- has never
   been driven. These two statics are the radio: `air_verdict` is what it answers, `air_calls`
   counts what it was handed. A refusing radio is not hypothetical -- the relay's own originate is
   node_downstream_originate(), which returns false the moment buffer_acquire() yields BUFFER_NONE,
   and a paged diagnostics dump is exactly what exhausts that pool (I.30). */
static bool air_verdict = true;
static unsigned air_calls = 0u;
static uint16_t air_audience = 0u;
static uint8_t air_last[128];
static size_t air_last_len = 0u;

static bool air_originate(__attribute__((unused)) void *const ctx, const uint16_t audience, const uint8_t *const tlv, const size_t len) {
    air_calls++;
    air_audience = audience;
    air_last_len = (len <= sizeof(air_last)) ? len : sizeof(air_last);
    memcpy(air_last, tlv, air_last_len);
    return air_verdict;
}

static void control_at_with_radio(node_t *const n, const bool verdict) {
    iotdata_node_content_control_init(&n->content, NULL);
    iotdata_node_content_control_offers_init(&n->offers, air_originate, NULL);
    air_verdict = verdict;
    air_calls = 0u;
    air_audience = 0u;
    air_last_len = 0u;
}

/* ------------------------------------------------------------------------------------------- */
// THE RECEIVE BRANCH -- the code an application will call, written once, here
/* ------------------------------------------------------------------------------------------- */

/*
 * A down frame arrived. The three gates in front of the module are the ones the apps already apply
 * to every other TLV, in the order they already apply them:
 *
 *   is it a DOWN frame at all           an upstream frame is somebody's reading, not an offer
 *   is it addressed to us               our station, or broadcast
 *   does our filter allow that target   policy, and for a down frame the target IS the station field
 *
 * Only then does the CONTENT TLV reach the offers table. Several MANIFEST TLVs in one frame are
 * taken one at a time, because §3 puts one manifest in each and a frame offering several flavours
 * carries several.
 */
static int node_on_down(node_t *const n, const uint8_t *const buf, const size_t len) {
    uint8_t variant = 0;
    uint16_t station = 0, sequence = 0;
    if (iotdata_peek(buf, len, &variant, &station, &sequence) != IOTDATA_OK)
        return -1;
    n->heard++;
    if (!iotdata_node_is_down(sequence) || !iotdata_node_addressed_to(station, n->station)) {
        n->dropped++;
        return 0; /* not ours: on real hardware it would be flooded on instead */
    }
    if (!filter_allows(&n->filter, station)) {
        n->filter.stat_blocked++;
        n->dropped++;
        return 0;
    }
    static iotdata_decoder_t dec;
    if (iotdata_decode(buf, len, &dec) != IOTDATA_OK)
        return -1;
    int applied = 0;
    for (uint8_t i = 0; i < dec.tlv_count; i++) {
        const iotdata_decoder_tlv_t *const t = &dec.tlv[i];
        /* A COMMAND, which is a different thing arriving by the same door. A CONTENT TLV is a
           STATEMENT -- somebody telling us what they have -- and is applied to the offers table.
           A CONTROL TLV is an INSTRUCTION to this node about its own content, and the node carries
           it out on itself: §3's "set a manifest" is how a node with local files is told to start
           offering one of them, over the air, having never been near a console. The two are kept
           apart here exactly as the apps keep them apart, in one loop over one frame's TLVs. */
        if (t->format == IOTDATA_TLV_FMT_RAW && t->type == IOTDATA_NODE_TLV_CONTROL) {
            size_t cur = 0;
            uint8_t key, vlen;
            const uint8_t *val;
            while (iotdata_kvr_next(t->raw, t->length, &cur, &key, &val, &vlen)) {
                /* KEY = subject, VALUE = [action][args...] since 2026-11-27 */
                if (vlen < 1u || !iotdata_node_subject_has_action(key))
                    continue;
                const char *reason = NULL;
                control_at(n);
                const iotdata_node_control_result_t r = iotdata_node_content_control(key, val[0], (vlen > 1u) ? val + 1 : NULL, (uint8_t)(vlen - 1u), now_ms, &reason);
                if (r == IOTDATA_NODE_CONTROL_RESULT_DONE)
                    n->commanded++;
                else {
                    n->declined++;
                    n->refusal = reason;
                }
            }
            continue;
        }
        if (t->format != IOTDATA_TLV_FMT_RAW || t->type != IOTDATA_NODE_TLV_CONTENT)
            continue;
        uint8_t kind = 0;
        if (!iotdata_content_header_decode(t->raw, t->length, &kind, NULL, NULL))
            continue;
        /* A RANGES REQUEST CANNOT ARRIVE HERE AT ALL, and that is worth saying rather than
           leaving to be noticed: this function has already refused everything that is not a DOWN
           frame, and a request is an ordinary UPLINK (§10). Requests are snooped by
           node_on_up() below. A node that tried to answer requests from its down path would
           answer none, because none would ever reach it.
           CHUNKS: AN ANSWER ARRIVED, for us or for somebody else -- every node hears every frame
           it is in range of, and the module is what decides which. */
        if (kind == IOTDATA_CONTENT_CHUNKS) {
            if (iotdata_node_content_transfer_on_chunks(&n->tx, &n->content, t->raw, t->length, now_ms) == IOTDATA_NODE_CONTENT_OK) {
                n->fed++;
                applied++;
            }
            continue;
        }
        if (kind != IOTDATA_CONTENT_MANIFEST)
            continue; /* INVENTORY is a reply to a request, and nothing here asks for one */
        uint32_t id = 0u;
        const iotdata_node_content_status_t rc = iotdata_node_content_manifest_on_wire(&n->offers, &n->content, t->raw, t->length, now_ms, &id);
        if (rc == IOTDATA_NODE_CONTENT_OK) {
            n->taken++;
            applied++;
        } else
            n->refused++;
    }
    return applied;
}

/* THE NEXT FRAME OF A BURST, built on demand. Frees the slot when the requester's frame budget is
   spent or the store has nothing further to say -- which is how a burst ends without anyone
   counting frames twice. */
static bool hold_build(node_t *const n, const int slot) {
    if (n->hold[slot].left == 0u) {
        n->hold[slot].station = 0u;
        n->hold[slot].len = 0u;
        return false;
    }
    uint32_t served = 0u;
    const size_t built = iotdata_node_content_transfer_answer_from(&n->content, n->hold[slot].req, n->hold[slot].reqlen, n->hold[slot].val, sizeof(n->hold[slot].val), &served, n->hold[slot].skip);
    if (built == 0u) {
        n->hold[slot].station = 0u;
        n->hold[slot].len = 0u;
        return false;
    }
    n->hold[slot].len = built;
    n->hold[slot].served = served;
    return true;
}

/* ONE FRAME OF THE BURST HAS GONE -- delivered or lost, which to the HOLDER is the same event. It
   advances its resume point either way, because a radio that took a frame tells it nothing about
   whether anybody heard it. That asymmetry is the whole of why loss costs what it costs: the rest
   of the burst arrives past the requester's high-water mark and is skipped. */
static void hold_advance(node_t *const n, const int slot) {
    n->hold[slot].skip += n->hold[slot].served;
    if (n->hold[slot].left > 0u)
        n->hold[slot].left--;
    (void)hold_build(n, slot);
}

/* AN UPLINK WAS OVERHEARD, which is the other half of the receive branch and exists only because
 * of the transfer. A RANGES request travels under the sender's own advancing sequence (§10), so it
 * is NOT a down frame and node_on_down() above correctly refuses it -- and for an uplink the
 * station field is the SENDER rather than the target, which is what makes an answer addressable.
 *
 * ANSWERED PROMISCUOUSLY. Whoever hears it and holds the bytes may answer: gateway, relay or
 * endpoint alike, with no addressing, no discovery and no knowledge anywhere of who holds what.
 * A node holding none of the object builds nothing and stays silent -- which is the whole of why
 * the "relay with an empty cache" rung of the ladder needs no relay code at all, and it is
 * asserted below rather than assumed.
 *
 * THE ANSWER IS HELD, NOT SENT FROM IN HERE. §10's own sequence has the responder build the reply
 * and keep it as an ordinary down, delivered when the requester's window opens, possibly a cycle
 * later -- so holding it is the faithful model, not a shortcut around this bus.
 */
static int node_on_up(node_t *const n, const uint8_t *const buf, const size_t len) {
    uint8_t variant = 0;
    uint16_t sender = 0, sequence = 0;
    if (iotdata_peek(buf, len, &variant, &sender, &sequence) != IOTDATA_OK)
        return -1;
    n->heard++;
    if (iotdata_node_is_down(sequence)) {
        n->dropped++;
        return 0; /* a down frame is not somebody asking */
    }
    static iotdata_decoder_t dec;
    if (iotdata_decode(buf, len, &dec) != IOTDATA_OK)
        return -1;
    int answered = 0;
    for (uint8_t i = 0; i < dec.tlv_count; i++) {
        const iotdata_decoder_tlv_t *const t = &dec.tlv[i];
        uint8_t kind = 0;
        if (t->format != IOTDATA_TLV_FMT_RAW || t->type != IOTDATA_NODE_TLV_CONTENT)
            continue;
        if (!iotdata_content_header_decode(t->raw, t->length, &kind, NULL, NULL) || kind != IOTDATA_CONTENT_RANGES)
            continue;
        /* THIS STATION'S SLOT, or a free one. Replacing an answer we were already holding for the
           same station is correct: it asked again, so the older answer is for an attempt it has
           moved on from and would be refused on arrival anyway. */
        int slot = -1;
        for (int k = 0; k < NODES && slot < 0; k++)
            if (n->hold[k].station == sender)
                slot = k;
        for (int k = 0; k < NODES && slot < 0; k++)
            if (n->hold[k].station == 0u)
                slot = k;
        if (slot < 0)
            continue; /* no room to hold another: the requester re-asks, which costs it a cycle */
        n->hold[slot].station = sender;
        n->hold[slot].reqlen = t->length;
        memcpy(n->hold[slot].req, t->raw, t->length);
        n->hold[slot].skip = 0u;
        n->hold[slot].served = 0u;
        /* THE REQUESTER'S CEILING, taken from the request itself rather than chosen here: a holder
           does not decide how much a requester can take. */
        n->hold[slot].left = iotdata_content_ranges_maxframes(t->raw, t->length);
        if (!hold_build(n, slot))
            continue; /* we hold none of what was asked: say nothing, somebody else may */
        n->answered++;
        answered++;
    }
    return answered;
}

/* ------------------------------------------------------------------------------------------- */
// THE AIR
/* ------------------------------------------------------------------------------------------- */

/* One frame, built as a gateway builds one and put in front of everybody who can hear it. `tlvs`
   is an array of TLV values so a frame offering several flavours is one transmission, which is
   what §3 says it is. Returns how many nodes applied something. */
static int air_send(node_t *const from, const uint16_t target, const uint8_t *const *const tlvs, const size_t *const tlvlens, const size_t count) {
    static iotdata_encoder_t enc;
    static uint8_t frame[IOTDATA_MAX_PACKET_SIZE];
    size_t len = 0u;
    if (iotdata_encode_begin(&enc, frame, sizeof(frame), 0, target, IOTDATA_SEQUENCE_DOWN) != IOTDATA_OK)
        return -1;
    for (size_t k = 0; k < count; k++)
        if (iotdata_encode_tlv(&enc, IOTDATA_NODE_TLV_CONTENT, tlvs[k], (uint8_t)tlvlens[k]) != IOTDATA_OK)
            return -1;
    if (iotdata_encode_end(&enc, &len) != IOTDATA_OK)
        return -1;

    const int src = (int)(from - &node[0]);
    int applied = 0;
    for (int d = 0; d < NODES; d++)
        if (d != src && hears[src][d]) {
            const int n = node_on_down(&node[d], frame, len);
            if (n > 0)
                applied += n;
        }
    return applied;
}

/* A COMMAND PUT ON THE AIR, which is the gateway's job and the only way to reach a node that has
   no console: a down frame carrying a CONTROL TLV whose record is [subject][action][args...]. */
static int air_command(node_t *const from, const uint16_t target, const uint8_t subject, const uint8_t action, const uint8_t *const args, const uint8_t arglen) {
    static iotdata_encoder_t enc;
    static uint8_t frame[IOTDATA_MAX_PACKET_SIZE];
    uint8_t kvbuf[IOTDATA_MAX_PACKET_SIZE / 2], cmd[2 + 255];
    iotdata_kvr_t kv;
    size_t len = 0u;
    if ((size_t)arglen + 1u > sizeof(cmd))
        return -1;
    cmd[0] = action;
    if (args != NULL && arglen > 0u)
        memcpy(cmd + 1, args, arglen);
    iotdata_kvr_init(&kv, kvbuf, sizeof(kvbuf));
    /* the SUBJECT is the key; the value is the action and whatever it takes */
    if (!iotdata_kvr_add(&kv, subject, cmd, (uint8_t)(1u + arglen)))
        return -1;
    if (iotdata_encode_begin(&enc, frame, sizeof(frame), 0, target, IOTDATA_SEQUENCE_DOWN) != IOTDATA_OK || iotdata_encode_tlv(&enc, IOTDATA_NODE_TLV_CONTROL, kvbuf, (uint8_t)kv.len) != IOTDATA_OK ||
        iotdata_encode_end(&enc, &len) != IOTDATA_OK)
        return -1;
    const int src = (int)(from - &node[0]);
    int reached = 0;
    for (int d = 0; d < NODES; d++)
        if (d != src && hears[src][d])
            if (node_on_down(&node[d], frame, len) >= 0)
                reached++;
    return reached;
}

/* The arguments a MANIFEST_SET carries: an id, an encoding, an expiry, a signature id, and a name
   whose terminator has to fall inside the argument -- §3's rule, because there is no length to
   consult for a second opinion. */
static uint8_t set_args[3 + 1 + 2 + 3 + IOTDATA_NODE_CONTENT_NAME_MAX + 1];
static uint8_t build_set(const uint32_t id, const uint16_t expiry_m, const char *const name) {
    set_args[0] = (uint8_t)(id >> 16);
    set_args[1] = (uint8_t)(id >> 8);
    set_args[2] = (uint8_t)id;
    set_args[3] = 0u; /* encoding: the bytes as they are */
    set_args[4] = (uint8_t)(expiry_m >> 8);
    set_args[5] = (uint8_t)expiry_m;
    set_args[6] = set_args[7] = set_args[8] = 0u; /* no signature */
    const size_t n = strlen(name);
    memcpy(set_args + 9, name, n);
    set_args[9 + n] = '\0';
    return (uint8_t)(10u + n);
}

/* A REQUEST PUT ON THE AIR: a RANGES TLV on an uplink under this station's own advancing sequence,
   which is what §10 means by "not a frame of its own" -- on real hardware it rides a cycle the
   station was sending anyway. Returns how many nodes built an answer for it. */
static int air_request(node_t *const from, const uint8_t maxframes) {
    static iotdata_encoder_t enc;
    static uint8_t frame[IOTDATA_MAX_PACKET_SIZE];
    uint8_t val[64];
    size_t len = 0u;
    const size_t n = iotdata_node_content_transfer_ask(&from->tx, &from->content, val, sizeof(val), maxframes, now_ms);
    if (n == 0u)
        return -1;
    from->asked++;
    from->seq = (uint16_t)((from->seq + 1u) & (uint16_t)IOTDATA_SEQUENCE_ASSIGNABLE_MAX);
    if (iotdata_encode_begin(&enc, frame, sizeof(frame), 0, from->station, from->seq) != IOTDATA_OK || iotdata_encode_tlv(&enc, IOTDATA_NODE_TLV_CONTENT, val, (uint8_t)n) != IOTDATA_OK || iotdata_encode_end(&enc, &len) != IOTDATA_OK)
        return -1;
    const int src = (int)(from - &node[0]);
    int answered = 0;
    for (int d = 0; d < NODES; d++)
        if (d != src && hears[src][d])
            if (node_on_up(&node[d], frame, len) > 0)
                answered++;
    return answered;
}

/* THE HELD ANSWER GOES OUT, as the ordinary down frame it is -- addressed to the station whose
   request we heard. Returns how many nodes took bytes from it. */
static int air_answer_to(node_t *const from, const uint16_t station) {
    for (int k = 0; k < NODES; k++)
        if (from->hold[k].station == station && from->hold[k].len != 0u) {
            const uint8_t *const tlvs[1] = { from->hold[k].val };
            const size_t lens[1] = { from->hold[k].len };
            const int took = air_send(from, station, tlvs, lens, 1u);
            hold_advance(from, k); /* the next frame of the burst, or the slot frees itself */
            return took;
        }
    return -1;
}

/* THE ANSWER THIS NODE IS HOLDING, when there is only one and the test does not care who for. */
static int air_answer(node_t *const from) {
    for (int k = 0; k < NODES; k++)
        if (from->hold[k].station != 0u && from->hold[k].len != 0u)
            return air_answer_to(from, from->hold[k].station);
    return -1;
}

/* DELIVERED AND KEPT, so the same frame can go out again on a later tick. A relay re-flooding a
   down frame it still holds is ordinary, and promiscuous answering (§10) means two holders may
   answer one request -- so a requester sees bytes it already has, and must skip them rather than
   feed them to a store whose insert is strictly sequential. */
static int air_answer_again(node_t *const from, const uint16_t station) {
    for (int k = 0; k < NODES; k++)
        if (from->hold[k].station == station && from->hold[k].len != 0u) {
            const uint8_t *const tlvs[1] = { from->hold[k].val };
            const size_t lens[1] = { from->hold[k].len };
            return air_send(from, station, tlvs, lens, 1u);
        }
    return -1;
}

/* THE ANSWER IS LOST. Not delivered, not kept: what a radio does to a frame now and then, and the
   one event the requester's whole re-ask mechanism exists for. */
static bool air_drop(node_t *const from, const uint16_t station) {
    for (int k = 0; k < NODES; k++)
        if (from->hold[k].station == station && from->hold[k].len != 0u) {
            /* ONE FRAME, NOT THE WHOLE BURST, and the holder advances as if it had gone -- which is
               what actually happens: it handed the frame to a radio and heard no more about it. The
               requester therefore loses this frame AND skips every later one of the burst, because
               they land past a high-water mark that never moved. That is loss amplification, and
               modelling it is the point of making this drop a frame rather than a slot. */
            hold_advance(from, k);
            return true;
        }
    return false;
}

/* What this node is holding for `station`, or NULL -- how a test reads the hold table. */
static const uint8_t *held_for(node_t *const n, const uint16_t station, size_t *const len) {
    for (int k = 0; k < NODES; k++)
        if (n->hold[k].station == station && n->hold[k].len != 0u) {
            if (len != NULL)
                *len = n->hold[k].len;
            return n->hold[k].val;
        }
    return NULL;
}

static unsigned held_count(node_t *const n) {
    unsigned c = 0u;
    for (int k = 0; k < NODES; k++)
        if (n->hold[k].station != 0u && n->hold[k].len != 0u)
            c++;
    return c;
}

/* One of our own offers, re-originated: the generation advances and the frame differs. */
static int advertise(node_t *const from, const uint32_t id, const uint16_t target) {
    uint8_t val[128];
    const size_t n = iotdata_node_content_manifest_advertise(&from->offers, &from->content, id, val, sizeof(val), now_ms);
    if (n == 0u)
        return -1;
    const uint8_t *const tlvs[1] = { val };
    const size_t lens[1] = { n };
    return air_send(from, target, tlvs, lens, 1u);
}

/* ------------------------------------------------------------------------------------------- */

static void setup(void) {
    static const char *const names[NODES] = { "gateway", "relay", "sensor1", "sensor2" };
    static const uint16_t stations[NODES] = { GW, RLY, SEN1, SEN2 };
    memset(node, 0, sizeof(node));
    for (int i = 0; i < NODES; i++) {
        node[i].name = names[i];
        node[i].station = stations[i];
        node[i].be = filestore_ram_init(&node[i].fs);
        iotdata_node_content_init(&node[i].content, node[i].be);
        (void)iotdata_node_content_begin(&node[i].content, now_ms);
        /* The gateway's store is a directory and the two ESP32s' are SPIFFS, so all three are
           durable; a node staging into RAM would say false and its rows would say so. */
        iotdata_node_content_manifests_init(&node[i].offers, true, node[i].station);
        filter_init(&node[i].filter);
    }
    /* EVERYTHING HEARS EVERYTHING, which is the bench as it actually is -- the four boards are on
       one desk. Isolating a path is then a filter or a line of this matrix, and the tests below do
       both, because on the bench only one of the two is available. */
    for (int a = 0; a < NODES; a++)
        for (int b = 0; b < NODES; b++)
            hears[a][b] = (a != b);
}

/* ------------------------------------------------------------------------------------------- */

static void test_an_offer_reaches_everyone_who_can_hear_it(void) {
    printf("\nan advertisement is a broadcast down frame, and everybody who hears it keeps the offer\n");
    setup();
    node_t *const gw = &node[0];
    const uint64_t crc = plant(gw, GW_IMAGE, 448u, 0x11u);
    CHECK(crc != 0u, "the gateway was handed an image");
    CHECK(iotdata_node_content_manifest_author(&gw->offers, &gw->content, GW_IMAGE, "sensor-esp32c3-0.9.11", IOTDATA_CONTENT_ENCODING(IOTDATA_CONTENT_TYPE_BINARY, IOTDATA_CONTENT_COMPRESS_NONE), 1440u, GW_SIG, now_ms) ==
              IOTDATA_NODE_CONTENT_OK,
          "and authored an offer over it");

    CHECK(advertise(gw, GW_IMAGE, IOTDATA_STATION_BROADCAST) == 3, "all three other nodes took it");
    for (int i = 1; i < NODES; i++) {
        const iotdata_node_content_manifest_t *const m = iotdata_node_content_manifest_find(&node[i].offers, GW_IMAGE);
        CHECK(m != NULL, "the offer is in the table");
        if (m != NULL) {
            CHECK(m->size == 448u && m->hash == crc, "with the size and the hash the gateway stated");
            CHECK(!m->local, "and it is heard, not theirs to re-originate");
            CHECK(strcmp(m->name, "sensor-esp32c3-0.9.11") == 0, "name and all");
        }
        /* NOTHING IS HELD, and that is the state the whole bring-up turns on: a node that knows
           about an object and has none of it is exactly what an arriving advertisement looks like. */
        CHECK(!holds(&node[i], GW_IMAGE, NULL), "and nothing of it is held yet");
    }

    /* THE ADVERTISER DOES NOT TAKE ITS OWN OFFER BACK. On real hardware the flood returns it off a
       relay; here it never left, but the rule is the same one. */
    const iotdata_node_content_manifest_t *const mine = iotdata_node_content_manifest_find(&gw->offers, GW_IMAGE);
    CHECK(mine != NULL && mine->local, "the gateway's row is still its own");
    CHECK(mine != NULL && mine->generation == 1u, "and one origination has been spent");
}

static void test_several_flavours_in_one_frame(void) {
    printf("\na frame offering several flavours carries several MANIFEST TLVs, and all of them land\n");
    setup();
    node_t *const gw = &node[0];
    const uint64_t cfull = plant(gw, GW_IMAGE, 448u, 0x11u);
    const uint64_t cdelta = plant(gw, GW_DELTA, 96u, 0x22u);
    CHECK(iotdata_node_content_manifest_author(&gw->offers, &gw->content, GW_IMAGE, "sensor-esp32c3-0.9.11", IOTDATA_CONTENT_ENCODING(IOTDATA_CONTENT_TYPE_BINARY, IOTDATA_CONTENT_COMPRESS_NONE), 1440u, GW_SIG, now_ms) ==
              IOTDATA_NODE_CONTENT_OK,
          "the whole image");
    CHECK(iotdata_node_content_manifest_author(&gw->offers, &gw->content, GW_DELTA, "sensor-esp32c3-0.9.10-to-0.9.11", IOTDATA_CONTENT_ENCODING(IOTDATA_CONTENT_TYPE_BSDIFF, IOTDATA_CONTENT_COMPRESS_HEATSHRINK), 1440u, GW_SIG, now_ms) ==
              IOTDATA_NODE_CONTENT_OK,
          "and a patch against it");

    uint8_t a[128], b[128];
    const size_t na = iotdata_node_content_manifest_advertise(&gw->offers, &gw->content, GW_IMAGE, a, sizeof(a), now_ms);
    const size_t nb = iotdata_node_content_manifest_advertise(&gw->offers, &gw->content, GW_DELTA, b, sizeof(b), now_ms);
    CHECK(na > 0u && nb > 0u, "both packed");
    const uint8_t *const tlvs[2] = { a, b };
    const size_t lens[2] = { na, nb };
    CHECK(air_send(gw, IOTDATA_STATION_BROADCAST, tlvs, lens, 2u) == 6, "two offers times three listeners");

    for (int i = 1; i < NODES; i++) {
        const iotdata_node_content_manifest_t *const f = iotdata_node_content_manifest_find(&node[i].offers, GW_IMAGE);
        const iotdata_node_content_manifest_t *const d = iotdata_node_content_manifest_find(&node[i].offers, GW_DELTA);
        CHECK(f != NULL && d != NULL, "both flavours are known");
        if (f != NULL && d != NULL) {
            CHECK(f->hash == cfull && d->hash == cdelta, "each with its own hash");
            /* THE ENDPOINT PICKS, and these two nibbles are what it picks on -- a node that cannot
               inflate heatshrink can see so without parsing a single string. */
            CHECK(iotdata_content_encoding_compression(d->encoding) == IOTDATA_CONTENT_COMPRESS_HEATSHRINK, "the patch says how it is wrapped");
            CHECK(iotdata_content_encoding_compression(f->encoding) == IOTDATA_CONTENT_COMPRESS_NONE, "and the whole image says it is not");
            CHECK(d->size < f->size, "and the patch is the smaller airtime, which is the whole reason for offering both");
        }
    }
}

static void test_offers_from_several_places_coexist(void) {
    printf("\noffers come from wherever content does: a gateway's image and a relay's blob, side by side\n");
    setup();
    node_t *const gw = &node[0];
    node_t *const rly = &node[1];

    (void)plant(gw, GW_IMAGE, 448u, 0x11u);
    CHECK(iotdata_node_content_manifest_author(&gw->offers, &gw->content, GW_IMAGE, "image", 0u, 1440u, GW_SIG, now_ms) == IOTDATA_NODE_CONTENT_OK, "the gateway offers an image");

    /* THE RELAY MINTS ITS OWN IDS, out of its own station's 4096, which is what lets the upward
       and sideways cases work with no second mechanism. The blob got there by cable. */
    const uint64_t blob = plant(rly, RLY_BLOB, 64u, 0x33u);
    CHECK(iotdata_node_content_manifest_author(&rly->offers, &rly->content, RLY_BLOB, "calibration", 0u, IOTDATA_CONTENT_EXPIRY_INDEFINITE, 0u, now_ms) == IOTDATA_NODE_CONTENT_OK, "and the relay offers a blob of its own");
    /* ITS SIG-ID IS 0, which is the overloaded value: §3 spends it on "this IS a signature stream",
       and until signature streams exist it is also what a manifest with no stream behind it
       carries. See the note by IOTDATA_CONTENT_SIG_NONE -- the integrity of a 64-byte blob is its
       manifest's gross hash either way, so nothing here turns on it yet. */
    const iotdata_node_content_manifest_t *const own = iotdata_node_content_manifest_find(&rly->offers, RLY_BLOB);
    CHECK(own != NULL && own->hash == blob && own->sig_id == IOTDATA_CONTENT_SIG_NONE, "summed off its own store, and naming no signature stream");

    CHECK(advertise(gw, GW_IMAGE, IOTDATA_STATION_BROADCAST) == 3, "the image reaches everyone");
    CHECK(advertise(rly, RLY_BLOB, IOTDATA_STATION_BROADCAST) == 3, "and so does the blob");

    for (int i = 2; i < NODES; i++) {
        CHECK(iotdata_node_content_manifests_count(&node[i].offers) == 2u, "a sensor knows about both");
        const iotdata_node_content_manifest_t *const g = iotdata_node_content_manifest_find(&node[i].offers, GW_IMAGE);
        const iotdata_node_content_manifest_t *const r = iotdata_node_content_manifest_find(&node[i].offers, RLY_BLOB);
        CHECK(g != NULL && r != NULL, "under the two ids their originators minted");
        CHECK(g != NULL && (g->id >> 12) == GW, "and the top twelve bits say who minted each");
        CHECK(r != NULL && (r->id >> 12) == RLY, "which is the free validity check the allocation buys");
    }
    /* The gateway heard the relay's offer too: a gateway is a node like any other and may well
       want the blob. */
    CHECK(iotdata_node_content_manifest_find(&gw->offers, RLY_BLOB) != NULL, "the gateway heard the relay's offer");
    /* NEITHER MAY RE-ORIGINATE THE OTHER'S. That is what stops an offer's life being extended by
       whoever happens to be holding it. */
    uint8_t val[128];
    CHECK(iotdata_node_content_manifest_advertise(&gw->offers, &gw->content, RLY_BLOB, val, sizeof(val), now_ms) == 0u, "and must not re-advertise it");
    CHECK(iotdata_node_content_manifest_advertise(&rly->offers, &rly->content, GW_IMAGE, val, sizeof(val), now_ms) == 0u, "in either direction");
}

static void test_who_ignores_an_offer_and_why(void) {
    printf("\nthe four ways an offer is ignored, each for its own reason\n");
    setup();
    node_t *const gw = &node[0];
    (void)plant(gw, GW_IMAGE, 448u, 0x11u);
    CHECK(iotdata_node_content_manifest_author(&gw->offers, &gw->content, GW_IMAGE, "image", 0u, 1440u, GW_SIG, now_ms) == IOTDATA_NODE_CONTENT_OK, "an offer exists");

    /* 1. ADDRESSED TO SOMEBODY ELSE. A unicast advertisement is how a path is isolated on a bench:
          broadcast cannot be, because a relay's repeat of a broadcast is indistinguishable from the
          original. */
    CHECK(advertise(gw, GW_IMAGE, SEN1) == 1, "a unicast offer reaches the one it names");
    CHECK(iotdata_node_content_manifest_find(&node[2].offers, GW_IMAGE) != NULL, "sensor1 has it");
    CHECK(iotdata_node_content_manifest_find(&node[3].offers, GW_IMAGE) == NULL, "and sensor2, which heard the frame, does not");
    CHECK(node[3].heard == 1u && node[3].dropped == 1u, "it heard it and dropped it, which is different from never hearing it");

    /* 2. OUT OF RANGE. Nothing to decide: the frame never arrives. */
    setup();
    (void)plant(gw, GW_IMAGE, 448u, 0x11u);
    CHECK(iotdata_node_content_manifest_author(&gw->offers, &gw->content, GW_IMAGE, "image", 0u, 1440u, GW_SIG, now_ms) == IOTDATA_NODE_CONTENT_OK, "an offer exists");
    hears[0][2] = false; /* the gateway cannot reach sensor1 directly */
    CHECK(advertise(gw, GW_IMAGE, IOTDATA_STATION_BROADCAST) == 2, "the relay and sensor2 take it");
    CHECK(node[2].heard == 0u, "sensor1 heard nothing at all");
    CHECK(iotdata_node_content_manifest_find(&node[2].offers, GW_IMAGE) == NULL, "so it knows nothing -- which is what a relay's flood is for");

    /* 3. FILTERED. The node could hear it and chose not to carry it. For a down frame the filter's
          subject is the TARGET, so this is "I have nothing to do with that station" said by a node
          about an offer aimed at it. */
    setup();
    (void)plant(gw, GW_IMAGE, 448u, 0x11u);
    CHECK(iotdata_node_content_manifest_author(&gw->offers, &gw->content, GW_IMAGE, "image", 0u, 1440u, GW_SIG, now_ms) == IOTDATA_NODE_CONTENT_OK, "an offer exists");
    CHECK(filter_insert(&node[2].filter, 0u, SEN1, FILTER_BLOCK), "sensor1 blocks its own id, as a test rig would");
    CHECK(advertise(gw, GW_IMAGE, SEN1) == 0, "the unicast offer is refused");
    CHECK(node[2].filter.stat_blocked == 1u, "and counted as blocked, so it is visible rather than silent");

    /* AND A WHITELIST DOES NOT SILENCE BROADCAST, which is the default the build define picks: a
       node narrowed to one station still hears what is addressed to everybody. */
    setup();
    (void)plant(gw, GW_IMAGE, 448u, 0x11u);
    CHECK(iotdata_node_content_manifest_author(&gw->offers, &gw->content, GW_IMAGE, "image", 0u, 1440u, GW_SIG, now_ms) == IOTDATA_NODE_CONTENT_OK, "an offer exists");
    CHECK(filter_insert(&node[2].filter, 0u, RLY, FILTER_ALLOW), "sensor1 whitelists the relay alone");
    CHECK(advertise(gw, GW_IMAGE, IOTDATA_STATION_BROADCAST) == 3, "and still takes a broadcast offer");

    /* 4. NONSENSE. A value that is not a manifest makes no row and is counted: a node being told
          rubbish is a fact worth having, and it is the only one of the four that is a fault. */
    setup();
    uint8_t junk[IOTDATA_CONTENT_MANIFEST_SIZE];
    memset(junk, 0xA5, sizeof(junk)); /* sub-kind 0xA: not one of the three */
    const uint8_t *const tlvs[1] = { junk };
    const size_t lens[1] = { sizeof(junk) };
    CHECK(air_send(&node[0], IOTDATA_STATION_BROADCAST, tlvs, lens, 1u) == 0, "nobody applies it");
    CHECK(node[2].heard == 1u, "it was heard");
    CHECK(node[2].taken == 0u && node[2].refused == 0u, "and discarded on the sub-kind, before the table was troubled");

    junk[0] = (uint8_t)(IOTDATA_CONTENT_MANIFEST << 4); /* now it claims to be a manifest */
    iotdata_node_entry_put_u24(junk, 1, 0x000001u);     /* ... for a scratch id, which is unassignable */
    junk[21] = '\0';
    CHECK(air_send(&node[0], IOTDATA_STATION_BROADCAST, tlvs, lens, 1u) == 0, "an offer for an unassignable id is refused");
    CHECK(node[2].refused == 1u, "and that refusal is counted, because the table did have to judge it");
}

/* THE WHOLE POINT OF THE OFFER, simulated end to end: a sensor hears about an object, decides it
   wants it, pulls it, and then uses the manifest it was given to check what it got. */
static void test_hear_decide_pull_check(void) {
    printf("\nhear an offer, decide to pull, pull it, then check it against the manifest that offered it\n");
    setup();
    node_t *const gw = &node[0];
    node_t *const s1 = &node[2];
    const uint64_t crc = plant(gw, GW_IMAGE, 448u, 0x11u);
    CHECK(iotdata_node_content_manifest_author(&gw->offers, &gw->content, GW_IMAGE, "sensor-esp32c3-0.9.11", 0u, 1440u, GW_SIG, now_ms) == IOTDATA_NODE_CONTENT_OK, "the gateway offers an image");
    CHECK(advertise(gw, GW_IMAGE, SEN1) == 1, "and sensor1 is told about it");

    const iotdata_node_content_manifest_t *const m = iotdata_node_content_manifest_find(&s1->offers, GW_IMAGE);
    CHECK(m != NULL, "sensor1 has the offer");
    if (m == NULL)
        return;

    /* DECIDING IS THE APPLICATION'S, and what the module gives it to decide ON is this: can I
       decode this encoding, is there room, and how much of it have I already got. */
    CHECK(iotdata_content_encoding_compression(m->encoding) == IOTDATA_CONTENT_COMPRESS_NONE, "it is a plain image, so no codec is needed");
    CHECK(iotdata_node_content_space(&s1->content) >= m->size, "and there is room for it");
    uint32_t held = 0u;
    CHECK(!holds(s1, GW_IMAGE, &held) && held == 0u, "with none of it here yet");

    /* NOTHING TO VERIFY AGAINST YET, which is a distinct answer from a bad one: a node that
       verified an absent file against a manifest and said "checksum" would be condemning bytes
       that were never there. */
    CHECK(iotdata_node_content_manifest_verify(&s1->offers, &s1->content, GW_IMAGE) == IOTDATA_NODE_CONTENT_ERR_ABSENT, "verify says the bytes are absent");

    /* THE PULL, OVER THE AIR. The size and the CRC come FROM THE MANIFEST -- that is the whole of
       what an offer is for, and it is what the requester passes now that RANGES and CHUNKS exist. */
    CHECK(iotdata_node_content_transfer_begin(&s1->tx, &s1->content, GW_IMAGE, m->size, m->hash, now_ms) == IOTDATA_NODE_CONTENT_OK, "the transfer is declared from the offer");

    /* ONE EXCHANGE: a RANGES uplink, and whoever holds the bytes builds an answer. 448 bytes is 14
       chunks and a frame carries seven, so this is deliberately HALF the object -- which is what
       makes the mid-transfer state below observable. */
    CHECK(air_request(s1, 1u) == 1, "sensor1 asks, and exactly one node has the bytes to answer");
    CHECK(gw->answered == 1u, "the gateway is the one that built it");
    CHECK(node[1].answered == 0u && node[3].answered == 0u, "and the relay and sensor2 stayed silent, holding none of it -- NO CODE of their own required");
    CHECK(held_for(gw, SEN1, NULL) != NULL, "the answer is held for the station whose uplink was heard, which is what makes a request self-addressing");
    CHECK(air_answer(gw) == 1, "the gateway sends it and sensor1 takes it");
    CHECK(s1->fed == 1u, "one CHUNKS value accepted");
    CHECK(s1->tx.stat_chunks == 7u, "carrying seven chunks: one frame's worth, as §4's budget says");
    const uint32_t per_frame = 7u * IOTDATA_CONTENT_CHUNK_BYTES;
    uint32_t off = per_frame;
    CHECK(iotdata_node_content_insert_active(&s1->content), "the transfer is still running");
    CHECK(iotdata_node_content_tick(&s1->content, now_ms) == IOTDATA_NODE_CONTENT_EVENT_NONE, "and the tick leaves it alone");

    /* MID-TRANSFER OBSERVABILITY, which is the whole reason this step went last (§15). Per object,
       from the inventory: FETCHING, with part of it here. */
    iotdata_content_inventory_item_t it;
    CHECK(item_of(s1, GW_IMAGE, &it), "the inventory answers about the id being fetched");
    CHECK(it.id == GW_IMAGE, "it is that id");
    CHECK(it.state == IOTDATA_CONTENT_STATE_FETCHING, "and says FETCHING");
    CHECK(it.held == 224u, "with 224 bytes in -- BYTES, where the row could only say seven chunks");
    CHECK(it.size == 448u, "of the 448 the transfer declared");
    CHECK((it.flags & IOTDATA_CONTENT_INVENTORY_FLAG_DESCRIBED) != 0u, "and a manifest describes it");
    /* THE EXPIRY IS NOT IN THAT RECORD, by design: an expiry is a property of an OFFER, so it is
       the manifests scope's to report and the offers table's to hold. */
    CHECK(iotdata_node_content_manifest_remaining_m(iotdata_node_content_manifest_find(&s1->offers, GW_IMAGE), now_ms) == 1440u, "with the offer still standing");
    /* AND IN AGGREGATE, which is what STATUS carries now: the pair a manager watches climb without
       naming an object at all. */
    iotdata_node_status_content_t vol;
    volume_of(s1, &vol);
    CHECK(vol.present && vol.objects == 1u && vol.complete == 0u, "the volume says one object and none of it finished");
    CHECK(vol.chunks_held == 7u && vol.chunks_wanted == 14u, "seven chunks of fourteen, which is the transfer MOVING");

    /* AND VERIFY STILL SAYS ABSENT, because mid-transfer the bytes are in a SCRATCH file and
       nothing is under the real id yet -- an insert stages and renames on proof, so a file at a
       real id is always one that passed its checksum. That is why the row above reads its progress
       from the insert and not from the store. ERR_SIZE is the answer for a partial file that is
       NOT an active transfer: a fragment planted by cable, or one a store was left holding. */
    CHECK(iotdata_node_content_manifest_verify(&s1->offers, &s1->content, GW_IMAGE) == IOTDATA_NODE_CONTENT_ERR_ABSENT, "verify says there is still nothing under that id");

    /* THE REST OF IT, the same way: ask from where we got to, take what comes back. Nothing here
       tracks the offset -- the request is built from the store's high-water mark, so the second
       exchange asks for chunk 7 onward without anybody having said so. */
    unsigned exchanges = 1u;
    while (off < m->size && exchanges < 8u) {
        CHECK(air_request(s1, 1u) == 1, "sensor1 asks for what it has not got");
        CHECK(air_answer(gw) == 1, "and the rest arrives");
        uint32_t have = 0u;
        iotdata_node_content_insert_progress(&s1->content, NULL, &have, NULL);
        CHECK(have > off, "with the high-water mark advancing every time");
        off = have;
        exchanges++;
    }
    CHECK(exchanges == 2u, "TWO exchanges for 448 bytes: 14 chunks at seven a frame, and no third round wasted");
    CHECK(s1->tx.stat_chunks == 14u, "fourteen chunks in total");
    CHECK(s1->tx.stat_skipped == 0u && s1->tx.stat_stale == 0u && s1->tx.stat_broken == 0u, "and not one frame thrown away");
    CHECK(iotdata_node_content_tick(&s1->content, now_ms) == IOTDATA_NODE_CONTENT_EVENT_ARRIVED, "and the tick lands it: checksum, rename, announce");
    CHECK(!iotdata_node_content_transfer_tick(&s1->tx, &s1->content), "the transfer is over");
    CHECK(holds(s1, GW_IMAGE, &held) && held == 448u, "sensor1 now holds the whole object");

    /* THE CHECK THE MANIFEST EXISTS FOR. The insert verified the TRANSFER against the CRC it was
       given; this verifies the STORE against the OFFER, which is a different claim and the one
       that still holds after a reboot. */
    CHECK(iotdata_node_content_manifest_verify(&s1->offers, &s1->content, GW_IMAGE) == IOTDATA_NODE_CONTENT_OK, "and it is what the gateway offered");

    uint64_t got = 0u;
    uint32_t len = 0u;
    CHECK(iotdata_node_content_checksum(&s1->content, GW_IMAGE, &got, &len) == IOTDATA_NODE_CONTENT_OK && got == crc, "byte for byte, by its own reading");

    /* AND IT NOW SAYS HOLDING, which is what "this node can serve it" looks like. */
    CHECK(item_of(s1, GW_IMAGE, &it) && it.state == IOTDATA_CONTENT_STATE_HOLDING, "the inventory says HOLDING");
    CHECK(it.held == 448u && it.size == 448u, "448 of 448 bytes");
    CHECK(it.since_s == 0u, "with nothing stale about it");
    volume_of(s1, &vol);
    CHECK(vol.chunks_held == 14u && vol.chunks_wanted == 14u, "and the aggregate pair has met");
    CHECK(vol.complete == 1u && vol.objects == 1u, "one object, and it is whole");
    CHECK(vol.bytes_held == 448u, "with its bytes on the disk");
}

/* A RELAY AS THE HOLDER, AND AN OBJECT THAT IS NOT A WHOLE NUMBER OF CHUNKS. Two things the pull
   above cannot reach: every holder so far has been the gateway, and 448 bytes is exactly fourteen
   chunks, so no frame ever carried the SENDER'S PADDING and the receiver never had to clamp it off.
   That pair is where a subtle error hides -- the padding is only on the wire, so a reader comparing
   two stores would never see it, and a checksum would fail one frame after the mistake was made.
   Here the object is 100 bytes: three whole chunks and a four-byte tail, padded to 128 on the air
   and clamped back to 100 by whoever takes it. */
static void test_an_odd_sized_object_from_a_relay(void) {
    printf("\na relay serves an object that is not a whole number of chunks, over real frames\n");
    setup();
    node_t *const rly = &node[1];
    node_t *const s2 = &node[3];
    const uint32_t size = 100u;
    const uint64_t crc = plant(rly, RLY_BLOB, size, 0x44u);
    CHECK(crc != 0u, "the relay holds 100 bytes of its own");
    CHECK(iotdata_content_chunks_for(size) == 4u, "which is four chunks, the last of them short");
    CHECK(iotdata_node_content_manifest_author(&rly->offers, &rly->content, RLY_BLOB, "calibration", 0u, IOTDATA_CONTENT_EXPIRY_INDEFINITE, 0u, now_ms) == IOTDATA_NODE_CONTENT_OK, "and offers it");
    CHECK(advertise(rly, RLY_BLOB, IOTDATA_STATION_BROADCAST) == 3, "everybody hears about it");

    const iotdata_node_content_manifest_t *const m = iotdata_node_content_manifest_find(&s2->offers, RLY_BLOB);
    CHECK(m != NULL && m->size == size, "sensor2 has the offer, and it states the odd size");
    if (m == NULL)
        return;
    CHECK(iotdata_node_content_transfer_begin(&s2->tx, &s2->content, RLY_BLOB, m->size, m->hash, now_ms) == IOTDATA_NODE_CONTENT_OK, "sensor2 declares the transfer from it");

    /* ONE EXCHANGE, because four chunks fit a frame with room to spare -- and THE RELAY is the one
       that answers, which is the first time anything but the gateway has served bytes here. */
    CHECK(air_request(s2, 1u) == 1, "sensor2 asks and exactly one node answers");
    CHECK(rly->answered == 1u, "and it is the RELAY: a holder is a holder, whatever kind of node it is");
    CHECK(node[0].answered == 0u, "the gateway holds none of it and said nothing");
    size_t heldlen = 0u;
    CHECK(held_for(rly, SEN2, &heldlen) != NULL && heldlen == IOTDATA_CONTENT_CHUNKS_SIZE + IOTDATA_CONTENT_RANGE_SIZE + 128u, "the answer is 135 bytes: FOUR WHOLE CHUNKS on the air, so 28 bytes of it are padding the object does not have");
    CHECK(air_answer(rly) == 1, "it goes out and sensor2 takes it");
    CHECK(s2->tx.stat_chunks == 4u, "four chunks accepted");

    uint32_t have = 0u;
    iotdata_node_content_insert_progress(&s2->content, NULL, &have, NULL);
    CHECK(have == size, "but only 100 BYTES were written: the receiver clamped the padding off, from the size the manifest stated");
    CHECK(iotdata_node_content_tick(&s2->content, now_ms) == IOTDATA_NODE_CONTENT_EVENT_ARRIVED, "so the checksum -- over 100 bytes, which it could not be had the padding been kept -- agrees");
    uint32_t held = 0u;
    CHECK(holds(s2, RLY_BLOB, &held) && held == size, "and sensor2 holds exactly 100 bytes");
    CHECK(iotdata_node_content_manifest_verify(&s2->offers, &s2->content, RLY_BLOB) == IOTDATA_NODE_CONTENT_OK, "which is what the relay offered");

    /* A REQUEST THAT ARRIVES AS A DOWN FRAME IS NOT A REQUEST, and the relay must not answer it.
       §10 is explicit about why: a request wrapped in a mesh FORWARD proves nothing, because its
       sender is not our neighbour -- hearing an uplink DIRECTLY is the whole evidence that we can
       deliver to that station. So the uplink snoop refuses anything carrying the down sequence,
       and this feeds it exactly that: the same RANGES value, in a down frame. */
    uint8_t req[64];
    const iotdata_content_range_t whole = { .start = 0u, .count = 4u };
    const size_t reqlen = iotdata_content_ranges_encode(req, sizeof(req), 1u, RLY_BLOB, 1u, &whole, 1u);
    CHECK(reqlen > 0u, "a request, built by hand");
    static iotdata_encoder_t denc;
    static uint8_t dframe[IOTDATA_MAX_PACKET_SIZE];
    size_t dlen = 0u;
    CHECK(iotdata_encode_begin(&denc, dframe, sizeof(dframe), 0, RLY, IOTDATA_SEQUENCE_DOWN) == IOTDATA_OK && iotdata_encode_tlv(&denc, IOTDATA_NODE_TLV_CONTENT, req, (uint8_t)reqlen) == IOTDATA_OK &&
              iotdata_encode_end(&denc, &dlen) == IOTDATA_OK,
          "and wrapped in a DOWN frame rather than an uplink");
    const uint32_t was = rly->answered;
    CHECK(node_on_up(rly, dframe, dlen) == 0, "the relay's uplink snoop refuses it");
    CHECK(rly->answered == was, "and builds no answer: a down frame is not somebody asking");
    CHECK(held_count(rly) == 0u, "with nothing held to send");

    /* AND NOW SENSOR2 CAN SERVE IT TOO, which is the point of the whole design: a holder is
       whoever has the bytes, so the fleet gains a second source without being told to. */
    CHECK(iotdata_node_content_transfer_begin(&node[2].tx, &node[2].content, RLY_BLOB, m->size, m->hash, now_ms) == IOTDATA_NODE_CONTENT_OK, "sensor1 now wants it as well");
    CHECK(air_request(&node[2], 1u) == 2, "and TWO nodes answer: the relay that had it, and the sensor that just finished fetching it");
    CHECK(s2->answered == 1u, "sensor2 among them -- promiscuous answering, with nobody told who holds what");
}

/* ------------------------------------------------------------------------------------------- */
// AN INITIAL STRESS TEST: two sensors, several objects each, over a period, with loss
/* ------------------------------------------------------------------------------------------- */

/* WHY THIS IS NOT MORE OF THE ABOVE. Every transfer test so far is a CHOREOGRAPHY -- ask, answer,
 * take, in that order, one object, one requester. What that cannot show is whether the pieces hold
 * up when the order is not chosen: two stations fetching at once from one holder, several objects
 * each, answers arriving late or not at all, and a requester deciding for itself when to ask again.
 *
 * WHAT IS ACTUALLY BEING STRESSED, since "stress test" on its own means little:
 *
 *   TWO REQUESTERS AT ONE HOLDER. The responder keeps no state, so in principle it cannot confuse
 *   them -- this is the test that would notice if it did. Both sensors deliberately start on the
 *   SAME object, so the gateway's first two answers are for the same bytes at the same offset with
 *   the same attempt tag, differing only in who they are addressed to.
 *
 *   ONE TRANSFER PER NODE, which the store's single insert slot enforces. So each sensor works its
 *   list in order, and the concurrency is BETWEEN the sensors rather than within one.
 *
 *   LOSS, and therefore the re-ask. An answer is sometimes dropped and sometimes held back for a
 *   later tick, which is §10's ask-now-collect-later made ordinary rather than special. A transfer
 *   that cannot survive this has nothing to offer a radio link.
 *
 *   SEVERAL SEEDS, because one interleaving that works is an anecdote. The schedule is a fixed
 *   LCG, so any failure is replayable from the seed the output names.
 *
 * WHAT IS DELIBERATELY NOT STRESSED HERE. The insert timeout: the clock advances a fifth of a
 * second per tick, so a transfer finishes well inside the 30 s the store allows, and a timeout
 * would be testing the store's patience rather than the transfer. It has its own test in
 * test_node_content_transfer.c. Nor is the offers table pushed to its bound, which
 * test_node_content_manifest.c does directly.
 */

#define STRESS_OBJECTS 4u
/* OVERRIDABLE so the schedule space can be swept wider than a routine run should pay for: this was
   run at 200 seeds before being left at 6, which is enough to keep the conditions above occurring
   on every build without making the suite slow. */
#ifndef STRESS_SEEDS
#define STRESS_SEEDS 6u
#endif
/* THE BURST SIZE THE STRESS TEST ASKS WITH. Three rather than one, because a single-frame ask
   never exercises the resume point, the holder's frame budget, or the loss amplification a burst
   brings with it -- and those are exactly the things concurrency can break. Three rather than the
   relay's four so that the number here is not quietly taken for the product's: this is a stress
   knob, and the deployed ceiling lives in relay_node_content.h. */
#ifndef STRESS_MAXFRAMES
#define STRESS_MAXFRAMES 3u
#endif
#define STRESS_TICKS 900u

static uint32_t stress_rnd_state;
static uint32_t stress_rnd(void) {
    stress_rnd_state = stress_rnd_state * 1103515245u + 12345u;
    return (stress_rnd_state >> 16) & 0x7FFFu;
}

typedef struct {
    node_t *nd;
    const uint32_t *want;
    unsigned wants, at, done, retries;
} fetcher_t;

/* One sensor's turn: start the next object if idle, or ask again if nothing is coming. */
static void stress_turn(fetcher_t *const f) {
    if (f->at >= f->wants)
        return;
    if (!iotdata_node_content_transfer_active(&f->nd->tx)) {
        const iotdata_node_content_manifest_t *const m = iotdata_node_content_manifest_find(&f->nd->offers, f->want[f->at]);
        if (m == NULL || m->size == 0u)
            return;
        if (iotdata_node_content_transfer_begin(&f->nd->tx, &f->nd->content, m->id, m->size, m->hash, now_ms) != IOTDATA_NODE_CONTENT_OK)
            return;
        (void)air_request(f->nd, (uint8_t)STRESS_MAXFRAMES);
        return;
    }
    /* ACTIVE. Ask again when nothing is on its way to us, and then not every tick: a requester
       that re-asked constantly would spend the airtime it is trying to save. */
    if (held_for(&node[0], f->nd->station, NULL) == NULL && held_for(&node[1], f->nd->station, NULL) == NULL) {
        if ((stress_rnd() % 4u) == 0u)
            (void)air_request(f->nd, (uint8_t)STRESS_MAXFRAMES);
        return;
    }
    /* AND OCCASIONALLY ASK AGAIN ANYWAY, WITH AN ANSWER ALREADY WAITING -- which is the impatient
       requester, and the only way this run produces a STALE answer. Moving the tag on invalidates
       what the holder built for the previous attempt, so when that frame is eventually delivered it
       must be recognised as answering a question we no longer have outstanding and thrown away.
       §10 permits exactly this ordering, so it is a case to prove rather than to avoid. */
    if ((stress_rnd() % 12u) == 0u)
        (void)air_request(f->nd, (uint8_t)STRESS_MAXFRAMES);
}

static void test_two_sensors_several_objects_over_a_period(void) {
    printf("\nstress: two sensors, three objects each, over a period, with loss\n");

    /* FOUR OBJECTS AND NOT MORE, because they all come from one station and a node gives any one
       originator only HALF its offers table -- IOTDATA_NODE_CONTENT_PER_ORIGIN_MAX, so that one
       broken node cannot fill the table and lock every other station out. Five was tried first and
       the fifth advertisement was refused by all three listeners with stat_crowded, which is that
       rule working exactly as written (it has its own test in test_node_content_manifest.c). Worth
       recording here because it is a REAL CEILING on how much one gateway can offer one sensor at
       a time, and a plan that assumed otherwise would fail quietly in the field. */
    static const uint32_t ids[STRESS_OBJECTS] = { 0x001010u, 0x001011u, 0x001012u, 0x001013u };
    /* A MIX THAT IS NOT ALL WHOLE CHUNKS: 224 is exactly one frame, 448 exactly two, and the other
       three end mid-chunk so the sender's padding and the receiver's clamp are in play throughout
       rather than in one special case. 700 is four frames, the longest interleaving here. */
    static const uint32_t sizes[STRESS_OBJECTS] = { 300u, 224u, 100u, 700u };
    /* BOTH SENSORS START ON ids[0] AND END ON ids[3], on purpose: the first makes their opening
       requests collide on the same bytes at the same offset with the same attempt tag, and the
       last is the object with the most frames in it, so they are still interleaving when the run
       is at its busiest. */
    static const uint32_t want1[3] = { 0x001010u, 0x001012u, 0x001013u };
    static const uint32_t want2[3] = { 0x001010u, 0x001011u, 0x001013u };

    unsigned tot_dropped = 0u, tot_deferred = 0u, tot_dup = 0u, tot_skipped = 0u, tot_stale = 0u;
    for (unsigned seed = 1u; seed <= (unsigned)STRESS_SEEDS; seed++) {
        setup();
        stress_rnd_state = seed;
        node_t *const gw = &node[0];
        uint64_t crc[STRESS_OBJECTS];
        bool armed = true;
        for (unsigned i = 0; i < STRESS_OBJECTS; i++) {
            crc[i] = plant(gw, ids[i], sizes[i], (uint8_t)(0x50u + i));
            CHECK(crc[i] != 0u, "the gateway's copy is planted");
            const iotdata_node_content_status_t ar = iotdata_node_content_manifest_author(&gw->offers, &gw->content, ids[i], "stress", 0u, IOTDATA_CONTENT_EXPIRY_INDEFINITE, 0u, now_ms);
            CHECK(ar == IOTDATA_NODE_CONTENT_OK, "and offered");
            const int reach = advertise(gw, ids[i], IOTDATA_STATION_BROADCAST);
            CHECK(reach == 3, "and all three other nodes heard about it -- which is also the per-origin share holding, since four is exactly what it allows");
            /* AND THE RELAY HOLDS THEM TOO, as a warm cache would. That makes TWO holders for every
               request, which is the whole premise of §10's promiscuous answering and the only way
               this run can produce a STALE answer at all: with one holder, a re-ask replaces the
               answer that holder was keeping, so a frame for a superseded attempt never flies. With
               two, one holder can still be sitting on an answer for attempt N when the other has
               already served attempt N+1. Nothing told the relay to cache these -- which is the
               point: a holder is whoever has the bytes. */
            if (plant(&node[1], ids[i], sizes[i], (uint8_t)(0x50u + i)) != crc[i])
                armed = false;
            if (crc[i] == 0u || ar != IOTDATA_NODE_CONTENT_OK || reach != 3)
                armed = false;
        }
        if (!armed)
            return;

        fetcher_t f[2] = { { .nd = &node[2], .want = want1, .wants = 3u }, { .nd = &node[3], .want = want2, .wants = 3u } };
        unsigned ticks = 0u, delivered = 0u, dropped = 0u, deferred = 0u, duplicated = 0u;
        while (ticks < STRESS_TICKS && (f[0].at < f[0].wants || f[1].at < f[1].wants)) {
            ticks++;
            now_ms += 200u;

            /* WHO ASKS FIRST ALTERNATES, so neither sensor is always the one that gets in before
               the other -- an ordering that held only because sensor1 moved first would be a
               property of this loop rather than of the protocol. */
            if ((stress_rnd() & 1u) == 0u) {
                stress_turn(&f[0]);
                stress_turn(&f[1]);
            } else {
                stress_turn(&f[1]);
                stress_turn(&f[0]);
            }

            /* WHAT THE AIR DOES WITH WHAT EACH HOLDER IS HOLDING. Per holder AND per requester,
               because the hold table is per station and every one of these is an independent
               frame -- and the ORDER between the two holders is itself part of the schedule, since
               which of them gets in first is what decides whether the other's answer is still
               wanted by the time it arrives. */
            for (unsigned h = 0; h < 2u; h++) {
                node_t *const holder = (((stress_rnd() & 1u) == 0u) == (h == 0u)) ? gw : &node[1];
                for (unsigned w = 0; w < 2u; w++) {
                    const uint16_t st = f[w].nd->station;
                    if (held_for(holder, st, NULL) == NULL)
                        continue;
                    const uint32_t roll = stress_rnd() % 12u;
                    if (roll < 7u) {
                        if (air_answer_to(holder, st) >= 0)
                            delivered++;
                    } else if (roll == 7u) {
                        /* DELIVERED TWICE: the second copy is bytes the requester already has. */
                        if (air_answer_again(holder, st) >= 0)
                            duplicated++;
                        if (air_answer_to(holder, st) >= 0)
                            delivered++;
                    } else if (roll == 8u) {
                        if (air_drop(holder, st))
                            dropped++; /* the frame was lost */
                    } else
                        deferred++; /* held for a later tick: §10's window has not opened */
                }
            }

            /* AND THE TICKS, which is where an insert is verified, renamed and announced. */
            for (unsigned w = 0; w < 2u; w++) {
                const iotdata_node_content_event_t ev = iotdata_node_content_tick(&f[w].nd->content, now_ms);
                if (ev == IOTDATA_NODE_CONTENT_EVENT_ARRIVED) {
                    f[w].done++;
                    f[w].at++;
                } else if (ev == IOTDATA_NODE_CONTENT_EVENT_INSERT_FAILED) {
                    /* RETRIED RATHER THAN SKIPPED, and counted: an abandoned transfer is a thing
                       that happens, and the next move is to ask for the same object again. */
                    f[w].retries++;
                    if (f[w].retries > 12u)
                        f[w].at++; /* give up on this one rather than spin for ever */
                }
                (void)iotdata_node_content_transfer_tick(&f[w].nd->tx, &f[w].nd->content);
            }
        }

        /* THE RUN ITSELF FINISHED. A loop that ran out of ticks has livelocked, which is the one
           outcome no amount of per-object checking below would reveal. */
        CHECK(ticks < STRESS_TICKS, "the run completed rather than running out of ticks");
        CHECK(f[0].done == 3u && f[1].done == 3u, "all six transfers completed -- three objects to each sensor");
        CHECK(delivered >= 14u, "at least the fourteen frames the six objects need were delivered; anything beyond that is a second holder answering too");
        CHECK(f[0].retries == 0u && f[1].retries == 0u, "and not one of them had to be abandoned and retried");

        /* AND EVERY OBJECT IS INTACT, checked against the sum the GATEWAY took of its own bytes --
           not against anything the transfer computed, which could only agree with itself. */
        for (unsigned w = 0; w < 2u; w++)
            for (unsigned k = 0; k < 3u; k++) {
                const uint32_t id = f[w].want[k];
                unsigned which = 0u;
                for (unsigned i = 0; i < STRESS_OBJECTS; i++)
                    if (ids[i] == id)
                        which = i;
                uint32_t held = 0u;
                uint64_t got = 0u;
                uint32_t len = 0u;
                CHECK(holds(f[w].nd, id, &held) && held == sizes[which], "the object is held, every byte of it");
                CHECK(iotdata_node_content_checksum(&f[w].nd->content, id, &got, &len) == IOTDATA_NODE_CONTENT_OK && got == crc[which] && len == sizes[which], "and sums to exactly what the holder's own copy sums to");
                CHECK(iotdata_node_content_manifest_verify(&f[w].nd->offers, &f[w].nd->content, id) == IOTDATA_NODE_CONTENT_OK, "and verifies against the offer that described it");
            }

        /* NOTHING WAS CORRUPT ON THE WAY IN, which is a different claim from the above: a transfer
           could in principle arrive correct having thrown away frames it should have taken. */
        for (unsigned w = 0; w < 2u; w++) {
            CHECK(f[w].nd->tx.stat_broken == 0u, "no frame arrived malformed");
            CHECK(f[w].nd->fed > 0u, "and the sensor took chunks over the air rather than by some other route");
        }
        tot_dropped += dropped;
        tot_deferred += deferred;
        tot_dup += duplicated;
        tot_skipped += f[0].nd->tx.stat_skipped + f[1].nd->tx.stat_skipped;
        tot_stale += f[0].nd->tx.stat_stale + f[1].nd->tx.stat_stale;
        printf("  seed %u: %u ticks, %u delivered, %u duplicated, %u lost, %u deferred, skipped/stale %u/%u and %u/%u\n", seed, ticks, delivered, duplicated, dropped, deferred, f[0].nd->tx.stat_skipped, f[0].nd->tx.stat_stale,
               f[1].nd->tx.stat_skipped, f[1].nd->tx.stat_stale);
    }

    /* THE RUN ACTUALLY PRODUCED EVERY CONDITION IT CLAIMS TO TEST, asserted on the TOTAL over all
       six seeds rather than per seed -- a single interleaving may legitimately never lose a frame,
       and a per-seed assertion would then be testing the dice. Without these, a change that made
       the generator too well behaved would quietly turn this into six runs of the happy path, which
       is how a stress test stops being one. The first version of this test did exactly that: it
       reported skipped/stale 0/0 for all six seeds, because the air never duplicated a frame and
       the requester never re-asked while an answer was waiting. */
    CHECK(tot_dropped > 0u, "the air lost answers, so the re-ask was exercised rather than merely present");
    CHECK(tot_deferred > 0u, "and held some back for a later tick, which is what ask-now-collect-later means");
    CHECK(tot_dup > 0u, "and delivered some twice");
    CHECK(tot_skipped > 0u, "so a requester DID receive chunks it already had, and skipped them instead of poisoning its insert");

    /* AND A STALE ANSWER IS *NOT* REACHABLE HERE, which took some finding and is worth writing down
     * rather than asserting away. Two properties of this harness make it impossible together:
     *
     *   DELIVERY IS INSTANTANEOUS. air_send() hands the frame over inside the same tick, so there
     *   is no interval during which a frame is committed to the air but not yet arrived -- and that
     *   interval is the only place an attempt tag can move out from under a frame.
     *
     *   A HOLDER REPLACES RATHER THAN QUEUES. When a requester asks again, each holder overwrites
     *   the answer it was keeping for that station with one carrying the new tag, so the old one
     *   never flies. That is the correct behaviour, and it means a well-behaved holder essentially
     *   never produces a stale answer.
     *
     * Adding a second holder was tried first, on the theory that one could still be sitting on
     * attempt N while the other served N+1 -- it raised `skipped` substantially (both answer, so
     * the requester routinely sees bytes twice) and left `stale` at zero across all six seeds,
     * because the re-ask reaches both holders and both replace.
     *
     * SO IT IS TESTED DIRECTLY INSTEAD, in test_node_content_transfer.c, where a frame can simply
     * be built with the wrong tag. ON REAL HARDWARE IT WILL HAPPEN, because a frame does take
     * ~0.8 s to arrive and the down path holds more than one frame per station -- which is why the
     * counter exists and is published. A few are normal; a lot means the requester is re-asking
     * too eagerly and throwing away answers that were already on their way. */
    CHECK(tot_stale == 0u, "and no answer went stale, which this harness cannot produce -- see the note here before adding an assertion that it does");
}

static void test_a_pull_that_goes_wrong(void) {
    printf("\nthe three ways a pull fails, and what each leaves behind\n");
    setup();
    node_t *const gw = &node[0];
    node_t *const s1 = &node[2];
    (void)plant(gw, GW_IMAGE, 448u, 0x11u);
    CHECK(iotdata_node_content_manifest_author(&gw->offers, &gw->content, GW_IMAGE, "image", 0u, 1440u, GW_SIG, now_ms) == IOTDATA_NODE_CONTENT_OK, "an offer exists");
    CHECK(advertise(gw, GW_IMAGE, SEN1) == 1, "sensor1 knows about it");
    const iotdata_node_content_manifest_t *const m = iotdata_node_content_manifest_find(&s1->offers, GW_IMAGE);
    CHECK(m != NULL, "with the offer in hand");
    if (m == NULL)
        return;

    /* 1. THE RIGHT NUMBER OF THE WRONG BYTES. The insert's own sum catches it, the scratch is
          destroyed, and NOTHING lands under the real id -- which is the whole reason an insert
          stages to a scratch and renames on proof. */
    CHECK(iotdata_node_content_insert_begin(&s1->content, GW_IMAGE, m->size, m->hash, 0u, now_ms) == IOTDATA_NODE_CONTENT_OK, "a transfer begins");
    for (uint32_t off = 0; off < m->size; off += 32u) {
        uint8_t bad[32];
        memset(bad, 0x5A, sizeof(bad));
        CHECK(iotdata_node_content_insert_write(&s1->content, off, bad, sizeof(bad), now_ms) == IOTDATA_NODE_CONTENT_OK, "the wrong bytes are taken without complaint");
    }
    CHECK(iotdata_node_content_tick(&s1->content, now_ms) == IOTDATA_NODE_CONTENT_EVENT_INSERT_FAILED, "and the tick refuses them");
    CHECK(iotdata_node_content_insert_why(&s1->content) == IOTDATA_NODE_CONTENT_ERR_CHECKSUM, "naming the checksum");
    CHECK(!holds(s1, GW_IMAGE, NULL), "nothing landed under the id");
    CHECK(iotdata_node_content_count(&s1->content) == 0u, "and no scratch was left behind either");
    /* THE OFFER SURVIVES A FAILED PULL, which is what makes retrying possible at all. */
    CHECK(iotdata_node_content_manifest_find(&s1->offers, GW_IMAGE) != NULL, "and the offer is still there to try again from");

    /* 2. A TRANSFER THAT STOPS. Nothing arrives, the insert times out, and again nothing lands.
          On the air this is the far end going quiet mid-object. */
    CHECK(iotdata_node_content_insert_begin(&s1->content, GW_IMAGE, m->size, m->hash, 0u, now_ms) == IOTDATA_NODE_CONTENT_OK, "another begins");
    CHECK(iotdata_node_content_insert_write(&s1->content, 0u, fixture, 32u, now_ms) == IOTDATA_NODE_CONTENT_OK, "one chunk arrives");
    const uint32_t later = now_ms + (uint32_t)IOTDATA_NODE_CONTENT_INSERT_TIMEOUT_S * 1000u;
    CHECK(iotdata_node_content_tick(&s1->content, later) == IOTDATA_NODE_CONTENT_EVENT_INSERT_FAILED, "and then silence");
    CHECK(iotdata_node_content_insert_why(&s1->content) == IOTDATA_NODE_CONTENT_ERR_TIMEOUT, "named as a timeout");
    CHECK(!holds(s1, GW_IMAGE, NULL), "nothing landed");

    /* 3. BYTES THAT PASS THEIR OWN SUM AND ARE STILL NOT THE OFFER'S. This is the case the insert
          cannot catch, because it was told the wrong CRC in the first place -- a stale manifest, a
          wrong id, an operator's typo. verify() against the OFFER is what catches it, and it is
          why the manifest's hash is kept rather than consumed. */
    uint64_t wrong_crc = 0u;
    for (uint32_t i = 0; i < m->size; i++)
        fixture[i] = (uint8_t)(0x77u + i);
    wrong_crc = _iotdata_crc64(fixture, m->size, _IOTDATA_CRC64_INIT);
    CHECK(wrong_crc != m->hash, "a different object of the same length");
    CHECK(iotdata_node_content_insert_begin(&s1->content, GW_IMAGE, m->size, wrong_crc, 0u, now_ms) == IOTDATA_NODE_CONTENT_OK, "pulled against the wrong sum");
    for (uint32_t off = 0; off < m->size; off += 32u)
        CHECK(iotdata_node_content_insert_write(&s1->content, off, &fixture[off], 32u, now_ms) == IOTDATA_NODE_CONTENT_OK, "and it all arrives");
    CHECK(iotdata_node_content_tick(&s1->content, now_ms) == IOTDATA_NODE_CONTENT_EVENT_ARRIVED, "the transfer is self-consistent and lands");
    CHECK(holds(s1, GW_IMAGE, NULL), "so the bytes are in the store");
    CHECK(iotdata_node_content_manifest_verify(&s1->offers, &s1->content, GW_IMAGE) == IOTDATA_NODE_CONTENT_ERR_CHECKSUM, "AND THE OFFER CONDEMNS THEM");

    /* The inventory still reports HOLDING, and that is correct rather than a gap: the store holds a
       complete object. Whether it is the RIGHT object is the manifest's verdict, not the store's,
       and a node that conflated the two would have no way to say "complete but wrong". The volume
       says the same thing one level up -- held has met wanted, and nothing there claims the bytes
       are the offered ones. */
    iotdata_content_inventory_item_t it;
    CHECK(item_of(s1, GW_IMAGE, &it) && it.state == IOTDATA_CONTENT_STATE_HOLDING, "the store's answer says complete");
    iotdata_node_status_content_t vol;
    volume_of(s1, &vol);
    CHECK(vol.complete == 1u && vol.chunks_held == vol.chunks_wanted, "and so does the volume, which is not a verdict on the bytes either");
}

static void test_a_replaced_offer_destroys_what_was_pulled(void) {
    printf("\nreplacing content in place: the new offer destroys the old bytes wherever they got to\n");
    setup();
    node_t *const gw = &node[0];
    node_t *const s1 = &node[2];
    const uint64_t first = plant(gw, GW_IMAGE, 448u, 0x11u);
    CHECK(iotdata_node_content_manifest_author(&gw->offers, &gw->content, GW_IMAGE, "0.9.11", 0u, 1440u, GW_SIG, now_ms) == IOTDATA_NODE_CONTENT_OK, "offered");
    CHECK(advertise(gw, GW_IMAGE, SEN1) == 1, "and told to sensor1");

    /* sensor1 pulls it */
    CHECK(iotdata_node_content_insert_begin(&s1->content, GW_IMAGE, 448u, first, 0u, now_ms) == IOTDATA_NODE_CONTENT_OK, "pulled");
    for (uint32_t off = 0; off < 448u; off += 32u)
        (void)iotdata_node_content_insert_write(&s1->content, off, &fixture[off], 32u, now_ms);
    CHECK(iotdata_node_content_tick(&s1->content, now_ms) == IOTDATA_NODE_CONTENT_EVENT_ARRIVED, "and holds it");
    CHECK(iotdata_node_content_manifest_verify(&s1->offers, &s1->content, GW_IMAGE) == IOTDATA_NODE_CONTENT_OK, "and it checks out");

    /* THE SAME ID, NEW BYTES. §3 makes this safe deliberately -- the recommended allocation wraps
       after 4096 ids -- and it gives "content replaced in place" for nothing. */
    const uint64_t second = plant(gw, GW_IMAGE, 960u, 0x44u);
    CHECK(second != first, "the gateway now has something else under that id");
    CHECK(iotdata_node_content_manifest_author(&gw->offers, &gw->content, GW_IMAGE, "0.9.12", 0u, 1440u, GW_SIG, now_ms) == IOTDATA_NODE_CONTENT_OK, "and re-authors the offer");
    CHECK(advertise(gw, GW_IMAGE, SEN1) == 1, "and says so");

    CHECK(!holds(s1, GW_IMAGE, NULL), "sensor1's copy is GONE, rather than failing verification forever");
    const iotdata_node_content_manifest_t *const m = iotdata_node_content_manifest_find(&s1->offers, GW_IMAGE);
    CHECK(m != NULL && m->size == 960u && m->hash == second, "and the offer it now has is the new one");
    CHECK(s1->offers.stat_superseded == 1u, "counted as superseded, which is what makes this visible");
    CHECK(iotdata_node_content_manifest_verify(&s1->offers, &s1->content, GW_IMAGE) == IOTDATA_NODE_CONTENT_ERR_ABSENT, "so it is back to having nothing of it");
}

static void test_revocation_reaches_a_fleet(void) {
    printf("\na revocation travels the same way an offer does, and evicts every copy it reaches\n");
    setup();
    node_t *const gw = &node[0];
    const uint64_t crc = plant(gw, GW_IMAGE, 448u, 0x11u);
    CHECK(iotdata_node_content_manifest_author(&gw->offers, &gw->content, GW_IMAGE, "bad build", 0u, 1440u, GW_SIG, now_ms) == IOTDATA_NODE_CONTENT_OK, "offered");
    CHECK(advertise(gw, GW_IMAGE, IOTDATA_STATION_BROADCAST) == 3, "and everyone hears");

    /* both sensors pull it, and the relay caches it as a passing transfer would */
    for (int i = 1; i < NODES; i++) {
        CHECK(iotdata_node_content_insert_begin(&node[i].content, GW_IMAGE, 448u, crc, 0u, now_ms) == IOTDATA_NODE_CONTENT_OK, "a node pulls it");
        for (uint32_t off = 0; off < 448u; off += 32u)
            (void)iotdata_node_content_insert_write(&node[i].content, off, &fixture[off], 32u, now_ms);
        CHECK(iotdata_node_content_tick(&node[i].content, now_ms) == IOTDATA_NODE_CONTENT_EVENT_ARRIVED, "and holds it");
    }

    /* THE BAD BUILD IS WITHDRAWN. One frame, and it must DESTROY rather than mark: a cache that
       survives a reboot having kept the revocation as a live flag comes back serving it. */
    uint8_t val[64];
    const size_t n = iotdata_node_content_manifest_advertise_revoke(GW_IMAGE, val, sizeof(val));
    const uint8_t *const tlvs[1] = { val };
    const size_t lens[1] = { n };
    CHECK(air_send(gw, IOTDATA_STATION_BROADCAST, tlvs, lens, 1u) == 3, "all three take the revocation");
    CHECK(iotdata_node_content_manifest_revoke(&gw->offers, &gw->content, GW_IMAGE, now_ms) == IOTDATA_NODE_CONTENT_OK, "and the gateway withdraws its own");

    for (int i = 0; i < NODES; i++) {
        CHECK(!holds(&node[i], GW_IMAGE, NULL), "the bytes are gone");
        CHECK(iotdata_node_content_manifest_find(&node[i].offers, GW_IMAGE) == NULL, "and so is the offer");
        iotdata_node_status_content_t vol;
        volume_of(&node[i], &vol);
        CHECK(vol.objects == 0u && vol.manifests == 0u && vol.bytes_held == 0u, "with nothing left for the volume to report");
    }

    /* A NODE THAT WAS ASLEEP FOR THE REVOCATION STILL HAS IT, and that is the accepted cost of a
       flood: what saves it is that nothing re-advertises the offer, so the entry ages out on its
       own expiry. An INDEFINITE one would not, which is why eviction is its only backstop. */
    setup();
    (void)plant(gw, GW_IMAGE, 448u, 0x11u);
    CHECK(iotdata_node_content_manifest_author(&gw->offers, &gw->content, GW_IMAGE, "short-lived", 0u, 30u, GW_SIG, now_ms) == IOTDATA_NODE_CONTENT_OK, "offered for thirty minutes");
    CHECK(advertise(gw, GW_IMAGE, IOTDATA_STATION_BROADCAST) == 3, "everyone hears");
    hears[0][2] = hears[1][2] = hears[3][2] = false; /* sensor1 goes dark */
    CHECK(air_send(gw, IOTDATA_STATION_BROADCAST, tlvs, lens, 1u) == 2, "the revocation reaches only two of them");
    CHECK(iotdata_node_content_manifest_find(&node[2].offers, GW_IMAGE) != NULL, "sensor1 still believes the offer");
    CHECK(iotdata_node_content_manifests_tick(&node[2].offers, &node[2].content, now_ms + 30u * 60u * 1000u) == 1, "until it runs out on its own");
    CHECK(iotdata_node_content_manifest_find(&node[2].offers, GW_IMAGE) == NULL, "and then it does not");
}

static void test_re_origination_is_what_keeps_an_offer_discoverable(void) {
    printf("\nan offer has to be re-originated, and each origination differs -- or nothing new ever hears it\n");
    setup();
    node_t *const gw = &node[0];
    (void)plant(gw, GW_IMAGE, 448u, 0x11u);
    CHECK(iotdata_node_content_manifest_author(&gw->offers, &gw->content, GW_IMAGE, "image", 0u, IOTDATA_CONTENT_EXPIRY_INDEFINITE, GW_SIG, now_ms) == IOTDATA_NODE_CONTENT_OK, "an indefinite offer");

    /* sensor2 is not there yet -- it has not been commissioned, or it is out of range */
    hears[0][3] = false;
    CHECK(advertise(gw, GW_IMAGE, IOTDATA_STATION_BROADCAST) == 2, "two of the three hear the first origination");
    CHECK(iotdata_node_content_manifest_find(&node[3].offers, GW_IMAGE) == NULL, "sensor2 knows nothing");

    /* AN ADVERTISEMENT IS NOT REQUESTABLE. There is no "send me your manifest", so a node that
       joins late has no way to ask -- which is exactly why re-origination is a requirement and not
       an optimisation. sensor2 arrives, and the next refresh is what reaches it. */
    hears[0][3] = true;
    CHECK(advertise(gw, GW_IMAGE, IOTDATA_STATION_BROADCAST) == 3, "and the refresh reaches all three");
    const iotdata_node_content_manifest_t *const late = iotdata_node_content_manifest_find(&node[3].offers, GW_IMAGE);
    CHECK(late != NULL, "sensor2 now knows about an object nobody could have told it to ask for");
    CHECK(late != NULL && late->generation == 2u, "and the generation says which origination it heard");

    /* THE FRAMES DIFFER, which is the only reason the refresh is not deduped away by every relay
       that remembers the last one. Byte-compare two consecutive originations. */
    uint8_t a[128], b[128];
    const size_t na = iotdata_node_content_manifest_advertise(&gw->offers, &gw->content, GW_IMAGE, a, sizeof(a), now_ms);
    const size_t nb = iotdata_node_content_manifest_advertise(&gw->offers, &gw->content, GW_IMAGE, b, sizeof(b), now_ms);
    CHECK(na == nb && na > 0u, "same offer, same size");
    CHECK(memcmp(a, b, na) != 0, "and never the same bytes twice running");
}

/* The observability the bring-up is read through: a node's whole content picture as 13-byte rows,
   with every combination of held and offered present at once. */
static void test_the_fleet_as_status_rows(void) {
    printf("\nwhat a manager sees: held with an offer, held without one, offered and not held\n");
    setup();
    node_t *const gw = &node[0];
    node_t *const rly = &node[1];

    /* the relay: a blob of its own by cable (held, and offered by itself), the gateway's image
       half-pulled (offered, partly held), and a stray file nobody has described (held, no offer) */
    (void)plant(rly, RLY_BLOB, 64u, 0x33u);
    CHECK(iotdata_node_content_manifest_author(&rly->offers, &rly->content, RLY_BLOB, "calibration", 0u, IOTDATA_CONTENT_EXPIRY_INDEFINITE, 0u, now_ms) == IOTDATA_NODE_CONTENT_OK, "the relay offers its blob");
    (void)plant(rly, 0x68E009u, 96u, 0x55u); /* a stray: on the store, described by nothing */

    const uint64_t crc = plant(gw, GW_IMAGE, 448u, 0x11u);
    CHECK(iotdata_node_content_manifest_author(&gw->offers, &gw->content, GW_IMAGE, "image", 0u, 600u, GW_SIG, now_ms) == IOTDATA_NODE_CONTENT_OK, "the gateway offers an image");
    CHECK(advertise(gw, GW_IMAGE, IOTDATA_STATION_BROADCAST) == 3, "everyone hears it");

    /* the relay starts pulling and stops halfway -- a cache mid-fill, which is the state a relay
       spends most of its life in */
    CHECK(iotdata_node_content_insert_begin(&rly->content, GW_IMAGE, 448u, crc, 0u, now_ms) == IOTDATA_NODE_CONTENT_OK, "it starts");
    (void)iotdata_node_content_insert_write(&rly->content, 0u, fixture, 224u, now_ms);

    /* THREE IDS: 001003 (offered, partly held), 68E001 (held and offered), 68E009 (held,
       undescribed). The scratch the insert is writing to does not appear -- a half-built file is
       nobody's business. The VOLUME is the one-glance version of all three. */
    iotdata_node_status_content_t vol;
    volume_of(rly, &vol);
    CHECK(vol.objects == 3u, "three objects");
    CHECK(vol.complete == 2u, "two of them whole, the third mid-pull");
    CHECK(vol.manifests == 2u, "two of the three described");
    CHECK(vol.chunks_held == 7u + 2u + 3u && vol.chunks_wanted == 14u + 2u + 3u, "and the aggregate pair says seven of the fourteen are still to come");
    CHECK(vol.bytes_held == 224u + 64u + 96u, "with the bytes of all three on the disk");
    /* WHAT IT WAS TOLD, not a guess: only the application knows whether its directory survives a
       power cycle, and this harness declares that it does (setup() passes true). */
    CHECK(vol.persistent, "and says what it was told about surviving a power cycle");

    /* AND EACH OBJECT, FROM THE INVENTORY, which is where a per-object question goes now. */
    iotdata_content_inventory_item_t it;
    CHECK(item_of(rly, GW_IMAGE, &it), "the gateway's image");
    CHECK(it.state == IOTDATA_CONTENT_STATE_FETCHING && it.held == 224u && it.size == 448u, "being fetched, 224 of 448 bytes");
    CHECK(iotdata_node_content_manifest_remaining_m(iotdata_node_content_manifest_find(&rly->offers, GW_IMAGE), now_ms) == 600u, "against an offer with ten hours on it");

    CHECK(item_of(rly, RLY_BLOB, &it), "its own blob");
    CHECK(it.state == IOTDATA_CONTENT_STATE_HOLDING && it.held == 64u && it.size == 64u, "held whole");
    CHECK(iotdata_node_content_manifest_find(&rly->offers, RLY_BLOB)->expiry_m == IOTDATA_CONTENT_EXPIRY_INDEFINITE, "offered indefinitely");

    CHECK(item_of(rly, 0x68E009u, &it), "and the stray");
    CHECK(it.held == 96u, "96 bytes of it held");
    CHECK((it.flags & IOTDATA_CONTENT_INVENTORY_FLAG_DESCRIBED) == 0u, "described by nothing, which is one bit rather than a zero that means two things");
    CHECK(iotdata_node_content_manifest_find(&rly->offers, 0x68E009u) == NULL, "and so there is no expiry anywhere to report");

    /* A SENSOR THAT HAS ONLY BEEN TOLD. One object, nothing held -- and this is what proves an
       advertisement arrived, which is the whole of the first bring-up step. */
    volume_of(&node[2], &vol);
    CHECK(vol.objects == 1u && vol.complete == 0u && vol.manifests == 1u, "sensor1 knows of one object, has none of it, and was told about it");
    CHECK(vol.chunks_held == 0u && vol.chunks_wanted == 14u, "fourteen chunks wanted and none held, which is an advertisement that landed");
    CHECK(item_of(&node[2], GW_IMAGE, &it), "and the inventory names it");
    CHECK(it.held == 0u && it.size == 14u * 32u, "an object it knows the size of and has none of");

    /* THE SAME PICTURE IN WORDS, so an operator at a console and a manager over MQTT are looking
       at one thing described one way. */
    char line[IOTDATA_NODE_CONTENT_MANIFEST_STR_MAX + 1];
    uint8_t cursor = 0;
    const iotdata_node_content_manifest_t *m = NULL;
    int printed = 0;
    while (iotdata_node_content_manifest_iterate(&rly->offers, &cursor, &m)) {
        printf("  %s: %s\n", rly->name, iotdata_node_content_manifest_str(line, sizeof(line), m, now_ms));
        printed++;
    }
    CHECK(printed == 2, "the relay lists the two offers it knows, and not the stray it merely holds");
}

/* ------------------------------------------------------------------------------------------- */

/*
 * A NODE IS TOLD, OVER THE AIR, TO OFFER A FILE IT ALREADY HAS.
 *
 * The case this is for: a node holds local files for its own reasons -- planted at the factory,
 * written by a cable, produced by the thing it does -- and somebody decides the fleet should be
 * able to fetch one of them. There is no console to type at; a sensor built from the simple app
 * template has none at all. So the instruction goes over the air as a CONTROL frame, and what
 * comes out the other side is the node ADVERTISING its own content, as the originator, because
 * that is what it is.
 *
 * This is the one path into the offers table that nothing else here covered: the console has its
 * own suite, MQTT reaches a gateway that executes locally, and every other test in this file puts
 * a MANIFEST on the air -- a STATEMENT about somebody else's content. A command is the other
 * direction entirely, and the two arrive through the same door.
 */
/* A REVOCATION ARRIVING WHILE THE BYTES ARE STILL COMING -- the one crossing of these two features
 * that nothing tested, on a host or a bench.
 *
 * WHY IT IS WORTH A TEST OF ITS OWN. Revocation is proved above against a node that HOLDS the
 * object: bytes complete, offer live, one frame destroys both. A node mid-transfer is a different
 * state entirely -- an insert is OPEN, the bytes are in a scratch file under no id, and the
 * transfer is keeping its own copy of the size and hash it was promised. Three pieces of state
 * instead of one, and the revoke path knows about exactly one of them.
 *
 * AND THE CONSEQUENCE IS BOUNDED, WHICH IS WORTH STATING PRECISELY because the first draft of this
 * comment said "for ever, until rebooted" and the test below disproves it. The store has ONE insert
 * slot (test_32's invariant, which the whole "one transfer at a time" design rests on), and a revoke
 * mid-transfer does leave that slot held -- but the insert carries its own timeout, so a later tick
 * reclaims it. The cost is one stall tolerance of not being able to fetch, plus partial bytes of a
 * REVOKED object surviving that long, which is the part §3 would object to: a revocation is defined
 * as stopping the offer AND destroying the bytes, and mid-transfer it manages only the first.
 */
static void test_a_revoke_lands_while_the_bytes_are_still_coming(void) {
    printf("\na revocation mid-transfer: the offer goes, the partial bytes go, and the slot comes back\n");
    setup();
    node_t *const gw = &node[0];
    node_t *const s1 = &node[2];

    const uint64_t crc = plant(gw, GW_IMAGE, 448u, 0x11u);
    CHECK(iotdata_node_content_manifest_author(&gw->offers, &gw->content, GW_IMAGE, "0.9.12", 0u, 1440u, GW_SIG, now_ms) == IOTDATA_NODE_CONTENT_OK, "the gateway offers an image");
    CHECK(advertise(gw, GW_IMAGE, SEN1) == 1, "and sensor1 hears it");

    /* PART WAY THROUGH, DELIBERATELY: enough chunks in to have a scratch file with real bytes in
       it, and not enough to have finished -- which is the state the whole item is about. */
    CHECK(iotdata_node_content_transfer_begin(&s1->tx, &s1->content, GW_IMAGE, 448u, crc, now_ms) == IOTDATA_NODE_CONTENT_OK, "sensor1 declares the transfer from what it was promised");
    for (uint32_t off = 0; off < 192u; off += 32u)
        (void)iotdata_node_content_insert_write(&s1->content, off, &fixture[off], 32u, now_ms);
    uint32_t have = 0u, want = 0u;
    iotdata_node_content_insert_progress(&s1->content, NULL, &have, &want);
    CHECK(have == 192u && want == 448u, "192 of 448 bytes are in the scratch");
    CHECK(iotdata_node_content_transfer_active(&s1->tx), "and the transfer is running");
    CHECK(!holds(s1, GW_IMAGE, NULL), "while nothing is held under the id yet, because a scratch is not the object");

    /* THE REVOCATION. One frame, off the air, exactly as the completed case above sends it. */
    uint8_t val[64];
    const size_t n = iotdata_node_content_manifest_advertise_revoke(GW_IMAGE, val, sizeof(val));
    const uint8_t *const tlvs[1] = { val };
    const size_t lens[1] = { n };
    CHECK(air_send(gw, SEN1, tlvs, lens, 1u) == 1, "sensor1 takes the revocation");

    /* WHAT MUST BE TRUE AFTERWARDS. The offer is the easy half and the only half the revoke path
       was written for. */
    CHECK(iotdata_node_content_manifest_find(&s1->offers, GW_IMAGE) == NULL, "the offer is gone");
    CHECK(!holds(s1, GW_IMAGE, NULL), "and nothing is held under the id");

    /* AND THE SLOT IS THE CLAIM THAT MATTERS. Asked by USING it rather than by reading a flag:
       whether some field says "free" is a fact about the implementation, whereas whether another
       object can be fetched is the thing the node is for. (P.12: prove the operation, not the
       mechanism.) */
    const uint64_t other = plant(gw, RLY_BLOB, 128u, 0x77u);
    const iotdata_node_content_status_t rc = iotdata_node_content_insert_begin(&s1->content, RLY_BLOB, 128u, other, 0u, now_ms);

    /* AND HERE IS WHAT ACTUALLY HAPPENS, which is neither harmless nor the catastrophe it first
     * looks like. `iotdata_node_content_delete()` REFUSES while an insert for that id is open --
     *
     *     if (c->rx.active && c->rx.id == id) return ERR_STATE;
     *
     * which is a correct guard on its own terms: bytes being written must not be destroyed under
     * the writer. But the revoke path drops the offer regardless, so the outcome is a revocation
     * that took the offer and LEFT THE BYTES -- the one thing §3 says a revocation does not do --
     * and an insert still holding the store's single slot.
     *
     * THE SLOT IS NOT HELD FOR EVER, and measuring that is the point of the two halves below: the
     * insert carries its own timeout, so the store reclaims it on a later tick. The cost is
     * therefore BOUNDED by the transfer's stall tolerance rather than unbounded -- which is the
     * difference between a nuisance and a one-frame denial of service, and not something to
     * report without checking. */
    CHECK(rc != IOTDATA_NODE_CONTENT_OK, "IMMEDIATELY after the revoke the slot is still held, because delete() refused to destroy bytes mid-write");
    CHECK(iotdata_node_content_stat(&s1->content, GW_IMAGE, NULL, NULL) == false, "and the id itself holds nothing");

    /* AND THE NEXT TICK FREES IT -- WITH NO TIME PASSING, which is the whole of the fix (I.48). The
     * revoke ABANDONS an insert for the id it is revoking, so the store's ordinary teardown runs at
     * the next opportunity instead of after the stall tolerance. Before the fix this same tick
     * returned NONE and the slot stayed held for ninety seconds.
     *
     * NO `now_ms` ADVANCE IS DELIBERATE AND IS THE ASSERTION: if this needed time to pass it would
     * be measuring the timeout again, which is the behaviour being replaced. */
    CHECK(iotdata_node_content_tick(&s1->content, now_ms) == IOTDATA_NODE_CONTENT_EVENT_INSERT_FAILED, "the very next tick gives the abandoned insert up, with no time having passed");
    const iotdata_node_content_status_t rc2 = iotdata_node_content_insert_begin(&s1->content, RLY_BLOB, 128u, other, 0u, now_ms);
    CHECK(rc2 == IOTDATA_NODE_CONTENT_OK, "and another object can be fetched at once, so a revocation costs one tick and not a stall tolerance");
    for (uint32_t off = 0; off < 128u; off += 32u)
        (void)iotdata_node_content_insert_write(&s1->content, off, &fixture[off], 32u, now_ms);
    CHECK(iotdata_node_content_tick(&s1->content, now_ms) == IOTDATA_NODE_CONTENT_EVENT_ARRIVED, "and completes normally");
    CHECK(holds(s1, RLY_BLOB, NULL), "and is held");

    /* THE COUNTER SAYS THE BYTES WENT, and it is entitled to: the id holds nothing, which is the
       question `stat_revoked` is answering. It asks about the OBJECT and not about delete()'s return
       value -- the partial bytes were in a scratch under no id, so there was never anything held
       under this id to fail to delete. (I.34's lesson: a counter must not claim what did not
       happen, and the way to honour that is to ask the store rather than the call.) */
    CHECK(s1->offers.stat_revoked >= 1u, "the revocation is counted as one");

    /* THE TRANSFER OBJECT ITSELF MUST NOT STILL BE ASKING for something nobody offers any more.
       Its own tick is what notices, exactly as it does for a store that timed the insert out. */
    CHECK(!iotdata_node_content_transfer_tick(&s1->tx, &s1->content) || !iotdata_node_content_transfer_active(&s1->tx),
          "and the revoked transfer is not left asking the air for an object that has been withdrawn");
}

static void test_a_node_is_told_over_the_air_to_offer_what_it_holds(void) {
    printf("a node is told over the air to offer a file it already holds\n");
    setup();
    node_t *const gw = &node[0], *const sen = &node[2];

    /* the local file, there for its own reasons and described by nobody */
    const uint32_t LOCAL = 0x57D00Au;
    const uint64_t sum = plant(sen, LOCAL, 320u, 0x31u);
    CHECK(sum != 0u, "the sensor holds a file of its own, by cable or by factory");
    CHECK(iotdata_node_content_manifest_find(&sen->offers, LOCAL) == NULL, "and nothing offers it: holding is not offering");

    /* the gateway tells it to start offering that file */
    uint8_t n = build_set(LOCAL, 5u, "logs-0.1");
    CHECK(air_command(gw, SEN1, IOTDATA_NODE_SUBJECT_STORE, IOTDATA_NODE_ACTION_CONTENT_MANIFEST_SET, set_args, n) > 0, "a MANIFEST_SET goes out addressed to the sensor");
    CHECK(sen->commanded == 1u && sen->declined == 0u, "the sensor carries it out");

    const iotdata_node_content_manifest_t *row = iotdata_node_content_manifest_find(&sen->offers, LOCAL);
    CHECK(row != NULL, "and now there is an offer for it");
    if (row != NULL) {
        CHECK(row->local, "WHICH IS OURS TO ADVERTISE -- the node is the originator, not a node repeating what it heard");
        CHECK(row->size == 320u && row->hash == sum, "describing the bytes that are actually there, read off the store");
        CHECK(row->expiry_m == 5u, "with the life the command gave it");
        CHECK(strcmp(row->name, "logs-0.1") == 0, "and the name, which only the command carried");
    }

    /* AND THE POINT OF ALL THAT: it can now be fetched by somebody who was never told anything. */
    now_ms += 1000u;
    CHECK(advertise(sen, LOCAL, (uint16_t)IOTDATA_STATION_BROADCAST) > 0, "the sensor advertises it, unprompted, as its own");
    const iotdata_node_content_manifest_t *far = iotdata_node_content_manifest_find(&node[3].offers, LOCAL);
    CHECK(far != NULL && !far->local, "and the far sensor hears it as somebody else's offer");
    CHECK(iotdata_node_content_manifest_find(&gw->offers, LOCAL) != NULL, "including the gateway that asked for it, which learns of it the same way as anyone");
}

/*
 * THE SAME COMMAND, REFUSED, AND FOR THE RIGHT REASONS.
 *
 * Two of them, and both are about the node protecting what it says about itself. A manifest is a
 * claim with no authenticity behind it (§8), so the only thing keeping the claims honest is each
 * node refusing to make one it cannot stand behind.
 */
static void test_a_manifest_set_over_the_air_is_refused_for_the_right_reasons(void) {
    printf("\na manifest set over the air is refused for the right reasons\n");
    setup();
    node_t *const gw = &node[0], *const sen = &node[2];

    /* ONE: AN ID THAT IS NOT OURS TO MINT. §4 puts the originating station in the top twelve bits,
       so an id is a statement about who authored the content. A node asked to author one of
       somebody else's refuses -- and this is the check at the point the command is processed,
       which is the only place it can be made: the command is legitimate, the id is not. */
    uint8_t n = build_set(0x001ABCu, 5u, "not-ours");
    CHECK(air_command(gw, SEN1, IOTDATA_NODE_SUBJECT_STORE, IOTDATA_NODE_ACTION_CONTENT_MANIFEST_SET, set_args, n) > 0, "the gateway names an id out of its OWN range");
    CHECK(sen->commanded == 0u && sen->declined == 1u, "the sensor refuses it");
    CHECK(sen->refusal != NULL && strstr(sen->refusal, "another station") != NULL, "saying that the id belongs to another station, which is the useful answer");
    CHECK(iotdata_node_content_manifest_find(&sen->offers, 0x001ABCu) == NULL, "and no offer is made");

    /* TWO: NOTHING TO DESCRIBE. An offer whose bytes are absent is an invitation to fetch nothing,
       and the requester would find out only after asking. The store is consulted first. */
    sen->declined = 0u;
    sen->refusal = NULL;
    n = build_set(0x57D0FFu, 5u, "nothing-here");
    CHECK(air_command(gw, SEN1, IOTDATA_NODE_SUBJECT_STORE, IOTDATA_NODE_ACTION_CONTENT_MANIFEST_SET, set_args, n) > 0, "an id in the sensor's own range, but holding nothing");
    CHECK(sen->commanded == 0u && sen->declined == 1u, "refused as well");
    CHECK(iotdata_node_content_manifest_find(&sen->offers, 0x57D0FFu) == NULL, "with nothing left behind");

    /* THREE: AND A REVOKE IS THE SAME COMMAND WITH NOTHING LEFT TO LIVE. §3 makes expiry 0 the
       withdrawal, so the verb an operator needs over the air is one they already have. */
    const uint32_t LOCAL = 0x57D00Bu;
    CHECK(plant(sen, LOCAL, 96u, 0x44u) != 0u, "a file the sensor holds");
    n = build_set(LOCAL, 5u, "briefly-0.1");
    (void)air_command(gw, SEN1, IOTDATA_NODE_SUBJECT_STORE, IOTDATA_NODE_ACTION_CONTENT_MANIFEST_SET, set_args, n);
    CHECK(iotdata_node_content_manifest_find(&sen->offers, LOCAL) != NULL, "offered, when told to be");
    n = build_set(LOCAL, 0u, "briefly-0.1");
    (void)air_command(gw, SEN1, IOTDATA_NODE_SUBJECT_STORE, IOTDATA_NODE_ACTION_CONTENT_MANIFEST_SET, set_args, n);
    const iotdata_node_content_manifest_t *const row = iotdata_node_content_manifest_find(&sen->offers, LOCAL);
    CHECK(row == NULL || row->expiry_m == 0u, "and withdrawn by an expiry of zero, told the same way");
}

/* ------------------------------------------------------------------------------------------- */

/* ------------------------------------------------------------------------------------------- */
// THE CADENCE GLUE -- iotdata_node_content_control_readvertise(), which both apps run on a tick
/* ------------------------------------------------------------------------------------------- */

/*
 * WHAT THIS FUNCTION IS. The relay and the gateway each call it once per content tick
 * (relay_node_content.h:146, iotdata_gateway_node_content.h:163) and log only its non-zero return:
 *
 *     const uint32_t said = iotdata_node_content_control_readvertise(now_ms);
 *     if (said != 0u) ESP_LOGI(..., "content: %06x re-advertised", said);
 *
 * It is thirteen lines and it is the whole automatic half of content's reach: nothing else decides
 * that an offer is stale and puts it back on the air. It had no unit test of any kind, which is how
 * the finding below survived -- every test in this file advertises by hand and so never runs it.
 */
static void test_the_readvertise_cadence_glue(void) {
    printf("\nthe cadence glue: due -> advertise -> originate, which is what the apps run on a tick\n");
    setup();
    node_t *const gw = &node[0];
    (void)plant(gw, GW_IMAGE, 448u, 0x11u);
    CHECK(iotdata_node_content_manifest_author(&gw->offers, &gw->content, GW_IMAGE, "image", 0u, IOTDATA_CONTENT_EXPIRY_INDEFINITE, GW_SIG, now_ms) == IOTDATA_NODE_CONTENT_OK, "an indefinite offer, authored");

    /* NO RADIO BOUND AT ALL is the first of the two guards, and it is not a theoretical state: an
       app that mounted its store but has not finished binding its transport is in it, and so is a
       build with content enabled and no radio. It must not be an assert. */
    control_at(gw);
    CHECK(iotdata_node_content_control_readvertise(now_ms) == 0u, "with no originate bound it says nothing, rather than asserting");

    /* THE HAPPY PATH. A freshly authored offer has advertised_ms == 0, which due() reads as "never
       originated: due now, and ahead of anything merely overdue" -- so the first tick after an
       author always airs, with no wait. */
    control_at_with_radio(gw, true);
    const uint32_t said = iotdata_node_content_control_readvertise(now_ms);
    CHECK(said == GW_IMAGE, "a never-originated offer is due at once, and the return names what went");
    CHECK(air_calls == 1u, "the radio was handed exactly one frame");
    CHECK(air_audience == (uint16_t)IOTDATA_STATION_BROADCAST, "addressed to the whole fleet: an advertisement names no one");
    iotdata_content_manifest_t heard = { 0 };
    CHECK(air_last_len > 0u && iotdata_content_manifest_decode(air_last, air_last_len, &heard) && heard.id == GW_IMAGE, "and what it was handed is a decodable manifest for that id");

    /* AND NOT AGAIN ON THE NEXT TICK. A tick runs every few seconds; the cadence is twelve hours.
       The return is 0 for the overwhelming majority of calls, which is why the callers log only
       the other case. */
    CHECK(iotdata_node_content_control_readvertise(now_ms) == 0u, "the very next tick says nothing: the cadence is 12h, the tick is seconds");
    CHECK(air_calls == 1u, "and the radio was not troubled a second time");

    /* THE BYTES WENT AWAY UNDER IT. advertise() verifies against the store before building, drops
       the row and returns 0 -- so the glue returns 0 having aired nothing, and the offer is gone
       rather than wrong. This is the third of readvertise()'s four ways to return 0. */
    now_ms += (uint32_t)IOTDATA_NODE_CONTENT_READVERTISE_S * 1000u + 1000u;
    CHECK(filestore_ram_plant(&gw->fs, GW_IMAGE, (const uint8_t *)"different", 9u), "the bytes are replaced underneath the offer");
    CHECK(iotdata_node_content_control_readvertise(now_ms) == 0u, "the glue airs nothing for an offer whose bytes changed");
    CHECK(air_calls == 1u, "nothing reached the radio");
    CHECK(iotdata_node_content_manifest_find(&gw->offers, GW_IMAGE) == NULL, "and the row is dropped, not left describing bytes we no longer hold");
}

/*
 * A FRAME THE RADIO REFUSED COSTS A GENERATION AND NOTHING ELSE -- I.34, and this is the test that
 * found it and now holds the fix down.
 *
 * WHAT THE DEFECT WAS. iotdata_node_content_manifest_advertise() commits the whole state change
 * the moment the frame is BUILT -- generation++, advertised_ms = now, told++, stat_advertised++ and
 * a sidecar write -- and only then does readvertise() hand the bytes to originate(). It has to
 * commit at build time: the bump and the bytes must agree. But when originate() returned false the
 * commit stood, so `told` advanced toward READVERTISE_MAX -- EIGHT, the cap after which due() skips
 * the row for good ("a cap on SAYING is not a revocation"). Eight refusals twelve hours apart and
 * the node stopped volunteering an object it was still holding and would still serve to anyone who
 * asked -- except that nothing can ask, because an advertisement is not requestable
 * (test_re_origination_is_what_keeps_an_offer_discoverable says why at length). Four days of
 * calendar time, and the only trace was a counter saying all eight went out.
 *
 * THE FIX IS iotdata_node_content_manifest_untell(), called from the glue on a refusal. It takes
 * back exactly the two things that claim an audience heard something -- `told` and stat_advertised
 * -- and leaves the generation and the floor spent, because those bytes may already be half out of
 * a buffer and re-using that value is the one outcome worth avoiding. The bump site reasoned about
 * the same hazard one step in, which is what made this an oversight rather than a decision:
 *
 *     "Only once the frame is actually built: a bump spent on a manifest that would not fit the
 *      buffer would make the next one look like a refresh of something nobody ever heard."
 *
 * The buffer case was carried through. The transmit case is the same sentence one layer out.
 *
 * SO THE SHAPE OF THE ASSERTIONS IS: the radio is asked EVERY turn (MAX+2 of them, the cap never
 * reached), nothing is recorded as said, and the offer is still due -- a starved radio delays an
 * advertisement, it cannot retire one.
 */
static void test_a_refused_transmission_does_not_spend_a_statement(void) {
    printf("\na frame the radio refused: a generation spent, a statement not, and the offer still due\n");
    setup();
    node_t *const gw = &node[0];
    (void)plant(gw, GW_IMAGE, 448u, 0x11u);
    CHECK(iotdata_node_content_manifest_author(&gw->offers, &gw->content, GW_IMAGE, "image", 0u, IOTDATA_CONTENT_EXPIRY_INDEFINITE, GW_SIG, now_ms) == IOTDATA_NODE_CONTENT_OK, "an indefinite offer, authored");

    /* A RADIO THAT REFUSES EVERYTHING, which is a buffer-starved relay mid-dump and nothing more
       exotic than that. */
    control_at_with_radio(gw, false);

    const unsigned turns = (unsigned)IOTDATA_NODE_CONTENT_READVERTISE_MAX + 2u;
    unsigned aired = 0u;
    for (unsigned turn = 0; turn < turns; turn++) {
        if (iotdata_node_content_control_readvertise(now_ms) != 0u)
            aired++;
        now_ms += (uint32_t)IOTDATA_NODE_CONTENT_READVERTISE_S * 1000u + 1000u; /* a whole cadence later */
    }
    CHECK(aired == 0u, "nothing ever went on the air, which the glue reported honestly every time");
    CHECK(air_calls == turns, "and the radio was asked on EVERY one of MAX+2 turns: refusals do not accumulate toward the cap");

    const iotdata_node_content_manifest_t *const row = iotdata_node_content_manifest_find(&gw->offers, GW_IMAGE);
    CHECK(row != NULL, "the offer still stands: it is held, it is ours, and it has not expired");
    CHECK(row != NULL && row->told == 0u, "and it is recorded as having been SAID no times at all, because it has not been");
    CHECK(gw->offers.stat_advertised == 0u, "the counter an operator reads agrees: nothing was advertised");
    CHECK(gw->offers.stat_toldEnough == 0u, "and nothing crossed the cap, so no fleet is reported as having stopped listening");
    CHECK(row != NULL && row->generation == (uint8_t)(turns & 0x0Fu), "a generation per attempt IS spent -- those values went into bytes, and may not be re-used");

    /* THE CONSEQUENCE, AND IT IS THE WHOLE POINT OF THE TEST. */
    CHECK(iotdata_node_content_manifest_due(&gw->offers, now_ms) != 0u, "so the offer is still due: a starved radio delays an advertisement, it cannot retire one");

    /* AND THE CORRECTION DOES NOT OVERSHOOT, which is the other half of a counter that goes both
       ways: once the radio takes a frame, that one counts, exactly once. */
    air_verdict = true;
    CHECK(iotdata_node_content_control_readvertise(now_ms) == GW_IMAGE, "the first turn with a working radio airs it");
    CHECK(row != NULL && row->told == 1u, "and NOW it has been said once -- not twice, and not eleven times");
    CHECK(gw->offers.stat_advertised == 1u, "with one advertisement counted, the one that happened");
}

int main(void) {
    printf("test_node_content_lifecycle\n");
    test_an_offer_reaches_everyone_who_can_hear_it();
    test_several_flavours_in_one_frame();
    test_offers_from_several_places_coexist();
    test_who_ignores_an_offer_and_why();
    test_hear_decide_pull_check();
    test_an_odd_sized_object_from_a_relay();
    test_two_sensors_several_objects_over_a_period();
    test_a_pull_that_goes_wrong();
    test_a_replaced_offer_destroys_what_was_pulled();
    test_a_revoke_lands_while_the_bytes_are_still_coming();
    test_revocation_reaches_a_fleet();
    test_re_origination_is_what_keeps_an_offer_discoverable();
    test_the_fleet_as_status_rows();
    test_a_node_is_told_over_the_air_to_offer_what_it_holds();
    test_a_manifest_set_over_the_air_is_refused_for_the_right_reasons();
    test_the_readvertise_cadence_glue();
    test_a_refused_transmission_does_not_spend_a_statement();
    printf(fails ? "\nFAILED (%d)\n" : "\nall ok\n", fails);
    return fails ? 1 : 0;
}
