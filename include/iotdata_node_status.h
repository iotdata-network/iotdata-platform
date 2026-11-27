#ifndef IOTDATA_NODE_STATUS_H
#define IOTDATA_NODE_STATUS_H

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------
//
// iotdata_node_status.h - how a node says it is DOING: the single source of truth for STATUS.
//
//   node   0x00..0x1F   uptime, restarts, why it last booted, supply, heap -- true of any node
//   mesh   0x20..0x3F   parent, cost, and the counters of taking part in a mesh
//
// STATUS_REQUEST carries which groups are wanted; absent means all of them, so the periodic
// report -- which asks for nothing -- carries everything. A node in no mesh omits the mesh group
// rather than reporting a zeroed one, which is what `present` is for: "no mesh" and "a mesh in
// which nothing has happened yet" are different answers, and a fleet view must be able to tell
// them apart.
//
// WHAT IS OPTIONAL IS DECLARED, NOT INFERRED. Every field but the uptime and the boot reason has
// a presence flag. A gateway on mains has no supply reading and a Linux box's "free heap" means
// something different from an MCU's, so both are omitted rather than sent as zero -- a zero here
// would read as a flat battery or an exhausted heap.
//
// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <assert.h>

// -----------------------------------------------------------------------------------------------------------------------------------------
// THE GROUPS
// -----------------------------------------------------------------------------------------------------------------------------------------

/*
 * The mesh group, as a struct.
 *
 * Every station that takes part in the mesh answers these -- a gateway (the root), a relay, and in
 * due course a combined relay/sensor. They differ in what they can say, not in how they say it: a
 * root has no parent and never reparents, a relay has both. So the shape is here, once, and each
 * implementation fills in what is true of it.
 *
 * Field names follow the relay's mesh engine, which is where the values originate.
 */
typedef struct {
    bool present;  /* false on a node with no mesh: omit the group entirely */
    uint8_t state; /* IOTDATA_NODE_STATUS_MESH_STATE_* */
    uint16_t parent;
    uint8_t cost;
    uint16_t generation;
    int8_t parent_rssi_dbm;
    uint8_t peers;
    bool accepting;
    uint32_t beacon_rx, beacon_tx;
    uint32_t peer_new, reparent, failover, orphan;
    uint32_t rerr_rx, rerr_tx;
    uint32_t forwards, duplicates;
} iotdata_node_status_mesh_t;

// -----------------------------------------------------------------------------------------------------------------------------------------

/*
 * THE CONTENT VOLUME, a group like the mesh's -- and that is what it became when the per-object
 * table went (NOTES_CONTENT §15). What a node is CARRYING, in a fixed handful of numbers, naming
 * no object: which objects is CONTENT's own TLV to answer, for whoever has decided they care.
 *
 * `present` is false on a node with no content module at all, and the group is then omitted
 * entirely -- the mesh's rule, for the mesh's reason. A node that HAS a store and is holding
 * nothing reports zeros, because zero objects is a fact and silence is not.
 *
 * ONE FLAG OF ITS OWN: `has_space`, because a store that cannot say how much room is left has not
 * got nought bytes left. Every other field is answerable by any store, empty or not.
 *
 * IT WILL GROW. The transfer half will want active transfers, retries, failures and bytes moved,
 * and each of those is one more field here and one more key on the wire -- which is the whole
 * reason this is a kvr group and not a packed record.
 */
typedef struct {
    bool present;
    uint8_t objects;  /* how many this node KNOWS of: the items scope's own population */
    uint8_t complete; /* of those, how many are whole. INCOMPLETE is the difference, not a field */
    uint8_t manifests;
    uint32_t bytes_held;
    uint32_t chunks_held, chunks_wanted; /* the progress pair, in the unit a transfer moves */
    uint32_t idle_avg_s;                 /* mean over the objects; 0 when there are none */
    uint32_t space_free_bytes;
    bool has_space;
    bool persistent;
} iotdata_node_status_content_t;

/* FILLED BY THE CONTENT MODULE, not by the application, and not through the table seam that used
   to carry the row count: the module is what can see both the store and the offers, and an app
   given this struct would only be copying a fact back out of it. Each of the three status builders
   takes one of these, which is what keeps them from disagreeing about the same numbers. */
typedef void (*iotdata_node_status_content_fn)(iotdata_node_status_content_t *out);

// -----------------------------------------------------------------------------------------------------------------------------------------

/*
 * The node group, plus the mesh group it may or may not have. One struct is the whole of what a
 * node reports about itself, so a device that grows a mesh -- or loses a battery -- changes a
 * field rather than a code path.
 *
 * The uptime and the reason carry no flag: every node has been up for some length of time and
 * every node booted for some cause, `unknown` included. The rest say whether they mean anything.
 */
typedef struct {
    uint32_t uptime_s;   /* this session */
    uint32_t lifetime_s; /* cumulative across boots -- needs somewhere to persist a counter */
    uint32_t active_s;   /* awake, as against asleep: the interesting one on a duty-cycled sensor */
    uint32_t heap_free_bytes, heap_min_bytes;
    uint16_t restarts;
    uint16_t supply_mv;
    int8_t temperature_c;
    uint8_t reason;            /* IOTDATA_NODE_REASON_* */
    uint8_t stations, filters; /* table sizes -- SCALARS, so they survive a lost tail */
    uint8_t image;             /* [slot:4][state:4] -- iotdata_node_firmware_image_status() */
    uint8_t persist;           /* IOTDATA_NODE_STATUS_PERSIST_* -- iotdata_node_state_persist_status() */
    bool has_stations, has_filters;
    bool has_lifetime, has_active, has_heap, has_restarts, has_supply, has_temperature, has_image, has_persist;
    iotdata_node_status_mesh_t mesh;
    iotdata_node_status_content_t content;
} iotdata_node_status_t;

// -----------------------------------------------------------------------------------------------------------------------------------------
// THE SCOPE
//
// Which groups a request is asking for. The bits are protocol (iotdata_node.h); the WORDS are
// here, because a scope is typed by a person -- into a console, or into the JSON a manager sends
// -- and both media must spell it the same way or an operator learns two vocabularies.
// -----------------------------------------------------------------------------------------------------------------------------------------

/* Absent (0) means the SCALAR groups, not every group. A table is unbounded and spans frames, so
   a periodic report -- which asks for nothing -- must not carry three of them, and a mistyped
   request must not cost twenty frames of airtime. A caller that wants a table says which. */
static inline bool iotdata_node_status_scope_wants(const uint8_t scope, const uint8_t group) {
    return ((scope ? scope : (uint8_t)IOTDATA_NODE_STATUS_SCOPE_DEFAULT) & group) != 0;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

#define IOTDATA_NODE_STATUS_SCOPE_ALL \
    ((uint8_t)(IOTDATA_NODE_STATUS_SCOPE_NODE | IOTDATA_NODE_STATUS_SCOPE_MESH | IOTDATA_NODE_STATUS_SCOPE_NODE_PEERS | IOTDATA_NODE_STATUS_SCOPE_FILTERS | IOTDATA_NODE_STATUS_SCOPE_MESH_PEERS | IOTDATA_NODE_STATUS_SCOPE_CONTENT))

/* "node", "mesh", "node-peers", "filters", "mesh-peers", "content", or any combination, comma or
   space separated; "all" is every group INCLUDING the tables, which is the one way to ask for
   everything now that absent does not.
 *
 * EXACT TOKENS, NOT SUBSTRINGS, and that stopped being a matter of taste when the two tables were
 * renamed: "node-peers" contains "node", "mesh-peers" contains "mesh", and both contain "peers", so
 * a strstr() walk would set three bits where one was asked for. The OLD words hid it, because
 * "stations" and "peers" share no substring -- which is exactly what the comment here used to warn
 * about ("stations must not be swallowed by a substring of another word"). A word list that cannot
 * be renamed without silently changing what it parses is the bug, not the rename.
 *
 * THE LEGACY WORDS ARE STILL ACCEPTED, because they are typed by people and by scripts: "stations"
 * is "node-peers", and a bare "peers" is "mesh-peers". They are not printed any more. */
static inline uint8_t iotdata_node_status_scope_from_name(const char *const s) {
    static const struct {
        const char *word;
        uint8_t bit;
    } words[] = {
        { "node-peers", IOTDATA_NODE_STATUS_SCOPE_NODE_PEERS },
        { "mesh-peers", IOTDATA_NODE_STATUS_SCOPE_MESH_PEERS },
        { "stations", IOTDATA_NODE_STATUS_SCOPE_NODE_PEERS }, /* legacy spelling, still typed */
        { "peers", IOTDATA_NODE_STATUS_SCOPE_MESH_PEERS },    /* legacy spelling, still typed */
        { "node", IOTDATA_NODE_STATUS_SCOPE_NODE },
        { "mesh", IOTDATA_NODE_STATUS_SCOPE_MESH },
        { "filters", IOTDATA_NODE_STATUS_SCOPE_FILTERS },
        { "content", IOTDATA_NODE_STATUS_SCOPE_CONTENT },
    };
    uint8_t bits = 0;
    if (s) {
        const char *p = s;
        while (*p != '\0') {
            while (*p == ',' || *p == ' ' || *p == '\t')
                p++;
            const char *const start = p;
            while (*p != '\0' && *p != ',' && *p != ' ' && *p != '\t')
                p++;
            const size_t len = (size_t)(p - start);
            if (len) {
                if (len == 3u && strncmp(start, "all", 3) == 0)
                    return IOTDATA_NODE_STATUS_SCOPE_ALL;
                for (size_t i = 0; i < sizeof(words) / sizeof(words[0]); i++)
                    if (strlen(words[i].word) == len && strncmp(start, words[i].word, len) == 0) {
                        bits |= words[i].bit;
                        break;
                    }
            }
        }
    }
    return bits;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

/* Is this word one of ours at all? The parser above is deliberately lenient -- an unrecognised
   scope means the default -- which is right where a member name already said what the word was
   for, and wrong on a console, where an unrecognised trailing word is far likelier a mistyped
   command than a scope. */
static inline bool iotdata_node_status_scope_is_name(const char *const s) {
    return s && iotdata_node_status_scope_from_name(s);
}

// -----------------------------------------------------------------------------------------------------------------------------------------

/* The longest rendering: all six words, comma-joined, which is what `all` comes out as. Stated
   because the function TRUNCATES SILENTLY otherwise -- it snprintfs into whatever it is given -- and
   a 16-byte buffer was enough right up until the default set gained a third word (§15 step 4) and
   began coming back as "node,mesh,conte". Excludes the NUL, as the other _MAX string bounds here
   do, so a caller declares `char b[..._MAX + 1]`. */
#define IOTDATA_NODE_STATUS_SCOPE_NAME_MAX 47 /* node,mesh,node-peers,filters,mesh-peers,content */

static inline const char *iotdata_node_status_scope_name(const uint8_t scope, char *const out, const size_t size) {
    static const struct {
        uint8_t bit;
        const char *name;
    } names[] = {
        { IOTDATA_NODE_STATUS_SCOPE_NODE, "node" },
        { IOTDATA_NODE_STATUS_SCOPE_MESH, "mesh" },
        { IOTDATA_NODE_STATUS_SCOPE_NODE_PEERS, "node-peers" },
        { IOTDATA_NODE_STATUS_SCOPE_FILTERS, "filters" },
        { IOTDATA_NODE_STATUS_SCOPE_MESH_PEERS, "mesh-peers" },
        { IOTDATA_NODE_STATUS_SCOPE_CONTENT, "content" },
    };
    if (out && size > 0) {
        out[0] = '\0';
        const uint8_t want = scope ? scope : (uint8_t)IOTDATA_NODE_STATUS_SCOPE_DEFAULT;
        size_t n = 0;
        for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
            if ((want & names[i].bit))
                n += (size_t)snprintf(out + n, n < size ? size - n : 0, "%s%s", n > 0 ? "," : "", names[i].name);
        if (n == 0)
            (void)snprintf(out, size, "none");
        return out;
    }
    return "";
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// PACKAGING
// -----------------------------------------------------------------------------------------------------------------------------------------

/* ONE GATE PER FIELD, as a macro rather than forty copies of the same `if' (2026-11-26). STATUS is
   the subject with BOTH a scope and keys -- its groups are coarser than its keys because forty keys
   need a coarser unit -- so a REQUEST reads `[scope][key]*' and these three encoders get the KEY
   half. `kv', `sel' and `sellen' are the same three names on every line below, and spelling them
   out per field would bury the field list that is the whole point of reading these functions.
   An EMPTY key selection admits everything, which is what iotdata_node_select_has_key() returns for
   one -- so a scope-only request, which is every rule the scheduler projects, behaves exactly as it
   did before any of this existed. */
#define _ADD(fn_, key_, ...) \
    do { \
        if (iotdata_node_select_has_key(sel, sellen, (key_))) \
            iotdata_kvr_add_##fn_(kv, (key_), __VA_ARGS__); \
    } while (0)

static inline void _iotdata_node_status_encode_node(iotdata_kvr_t *const kv, const iotdata_node_status_t *const s, const uint8_t *const sel, const size_t sellen) {
    _ADD(u32, IOTDATA_NODE_STATUS_UPTIME_S, s->uptime_s);
    if (s->has_lifetime)
        _ADD(u32, IOTDATA_NODE_STATUS_LIFETIME_S, s->lifetime_s);
    if (s->has_restarts)
        _ADD(u16, IOTDATA_NODE_STATUS_RESTARTS, s->restarts);
    _ADD(u8, IOTDATA_NODE_STATUS_REASON, s->reason);
    if (s->has_temperature)
        _ADD(i8, IOTDATA_NODE_STATUS_TEMPERATURE_C, s->temperature_c);
    if (s->has_supply)
        _ADD(u16, IOTDATA_NODE_STATUS_SUPPLY_MV, s->supply_mv);
    if (s->has_heap) {
        _ADD(u32, IOTDATA_NODE_STATUS_HEAP_FREE_BYTES, s->heap_free_bytes);
        _ADD(u32, IOTDATA_NODE_STATUS_HEAP_MIN_BYTES, s->heap_min_bytes);
    }
    if (s->has_active)
        _ADD(u32, IOTDATA_NODE_STATUS_ACTIVE_S, s->active_s);
    /* The table sizes are scalars and go out with the rest of them, BEFORE any row. A report whose
       tail is lost then still says how big each table was, which is the half worth keeping. */
    if (s->has_stations)
        _ADD(u8, IOTDATA_NODE_STATUS_NODE_PEERS_COUNT, s->stations);
    if (s->has_filters)
        _ADD(u8, IOTDATA_NODE_STATUS_FILTERS_COUNT, s->filters);
    if (s->has_image)
        _ADD(u8, IOTDATA_NODE_STATUS_IMAGE, s->image);
    if (s->has_persist)
        _ADD(u8, IOTDATA_NODE_STATUS_PERSIST, s->persist);
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline void _iotdata_node_status_encode_mesh(iotdata_kvr_t *const kv, const iotdata_node_status_mesh_t *const m, const uint8_t *const sel, const size_t sellen) {
    if (m->present) {
        _ADD(u8, IOTDATA_NODE_STATUS_MESH_STATE, m->state);
        _ADD(u16, IOTDATA_NODE_STATUS_MESH_PARENT, m->parent);
        _ADD(u8, IOTDATA_NODE_STATUS_MESH_COST, m->cost);
        _ADD(u16, IOTDATA_NODE_STATUS_MESH_GENERATION, m->generation);
        _ADD(i8, IOTDATA_NODE_STATUS_MESH_PARENT_RSSI_DBM, m->parent_rssi_dbm);
        _ADD(u8, IOTDATA_NODE_STATUS_MESH_ACCEPTING, m->accepting ? 1u : 0u);
        _ADD(u32, IOTDATA_NODE_STATUS_MESH_BEACON_RX, m->beacon_rx);
        _ADD(u32, IOTDATA_NODE_STATUS_MESH_BEACON_TX, m->beacon_tx);
        _ADD(u32, IOTDATA_NODE_STATUS_MESH_PEER_NEW, m->peer_new);
        _ADD(u32, IOTDATA_NODE_STATUS_MESH_REPARENT, m->reparent);
        _ADD(u32, IOTDATA_NODE_STATUS_MESH_FAILOVER, m->failover);
        _ADD(u32, IOTDATA_NODE_STATUS_MESH_ORPHAN, m->orphan);
        _ADD(u32, IOTDATA_NODE_STATUS_MESH_RERR_RX, m->rerr_rx);
        _ADD(u32, IOTDATA_NODE_STATUS_MESH_RERR_TX, m->rerr_tx);
        _ADD(u32, IOTDATA_NODE_STATUS_MESH_FORWARDS, m->forwards);
        _ADD(u32, IOTDATA_NODE_STATUS_MESH_DUPLICATES, m->duplicates);
        /* a scalar like the others, for the same reason the node's table sizes are */
        _ADD(u8, IOTDATA_NODE_STATUS_MESH_PEERS_COUNT, m->peers);
    }
}

// -----------------------------------------------------------------------------------------------------------------------------------------

/* THE VOLUME, and nothing per-object (§15). In key order, which is also the order they are worth
   reading in: how much is here, how much of it is whole, how much is moving, how stale it is, how
   much room is left. */
static inline void _iotdata_node_status_encode_content(iotdata_kvr_t *const kv, const iotdata_node_status_content_t *const c, const uint8_t *const sel, const size_t sellen) {
    if (c->present) {
        _ADD(u8, IOTDATA_NODE_STATUS_CONTENT_OBJECTS, c->objects);
        _ADD(u8, IOTDATA_NODE_STATUS_CONTENT_COMPLETE, c->complete);
        _ADD(u8, IOTDATA_NODE_STATUS_CONTENT_MANIFESTS, c->manifests);
        _ADD(u32, IOTDATA_NODE_STATUS_CONTENT_BYTES_HELD, c->bytes_held);
        _ADD(u32, IOTDATA_NODE_STATUS_CONTENT_CHUNKS_HELD, c->chunks_held);
        _ADD(u32, IOTDATA_NODE_STATUS_CONTENT_CHUNKS_WANTED, c->chunks_wanted);
        _ADD(u32, IOTDATA_NODE_STATUS_CONTENT_IDLE_AVG_S, c->idle_avg_s);
        /* A STORE THAT CANNOT SAY IS NOT A STORE WITH NOTHING LEFT, which is the one field here
           that has to be omittable rather than zero. */
        if (c->has_space)
            _ADD(u32, IOTDATA_NODE_STATUS_CONTENT_SPACE_FREE_BYTES, c->space_free_bytes);
        _ADD(u8, IOTDATA_NODE_STATUS_CONTENT_PERSISTENT, c->persistent ? 1u : 0u);
    }
}

/* TWO NARROWINGS, AND THEY COMPOSE: the SCOPE picks groups, the KEY LIST picks fields within them,
   and a request may give either, both or neither. `sel`/`sellen` here are the KEY half only -- the
   scope arrived as its own argument, because the builder above already split `[scope][key]*`. */
static inline int iotdata_node_status_encode(iotdata_kvr_t *const kv, const iotdata_node_status_t *const s, const uint8_t scope, const uint8_t *const sel, const size_t sellen) {
    if (kv && s) {
        if (iotdata_node_status_scope_wants(scope, IOTDATA_NODE_STATUS_SCOPE_NODE))
            _iotdata_node_status_encode_node(kv, s, sel, sellen);
        if (iotdata_node_status_scope_wants(scope, IOTDATA_NODE_STATUS_SCOPE_MESH))
            _iotdata_node_status_encode_mesh(kv, &s->mesh, sel, sellen);
        /* A GROUP RATHER THAN A TABLE, so it is packed here with the other groups and not by the
           row walk the three builders run after this returns (§15). */
        if (iotdata_node_status_scope_wants(scope, IOTDATA_NODE_STATUS_SCOPE_CONTENT))
            _iotdata_node_status_encode_content(kv, &s->content, sel, sellen);
    }
    return kv && s && !kv->overflow ? (int)kv->len : -1;
}

#undef _ADD

// -----------------------------------------------------------------------------------------------------------------------------------------
// RENDERING
// -----------------------------------------------------------------------------------------------------------------------------------------

#define IOTDATA_NODE_STATUS_STR_MAX 200

static inline const char *iotdata_node_status_str(const iotdata_node_status_t *const s, char *const out, const size_t size) {
    assert(s);
    if (out && size > 0) {
        out[0] = '\0';
        int n = snprintf(out, size, "up=%us reason=%s", (unsigned)s->uptime_s, iotdata_node_tlv_status_reason_str(s->reason));
        if (n < 0)
            n = 0;
        size_t at = ((size_t)n < size) ? (size_t)n : size;
#define _STATUS_APPEND(...) \
    do { \
        const int _w = snprintf(out + at, size - at, __VA_ARGS__); \
        if (_w > 0) \
            at += ((size_t)_w < size - at) ? (size_t)_w : size - at - 1u; \
    } while (0)
        if (s->has_restarts)
            _STATUS_APPEND(" restarts=%u", (unsigned)s->restarts);
        if (s->has_lifetime)
            _STATUS_APPEND(" lifetime=%us", (unsigned)s->lifetime_s);
        if (s->has_active)
            _STATUS_APPEND(" active=%us", (unsigned)s->active_s);
        if (s->has_supply)
            _STATUS_APPEND(" supply=%umV", (unsigned)s->supply_mv);
        if (s->has_temperature)
            _STATUS_APPEND(" temp=%dC", (int)s->temperature_c);
        if (s->has_heap)
            _STATUS_APPEND(" heap=%u/%u", (unsigned)s->heap_free_bytes, (unsigned)s->heap_min_bytes);
        if (s->has_image)
            _STATUS_APPEND(" image=%u/%s", (unsigned)IOTDATA_NODE_STATUS_IMAGE_SLOT_OF(s->image), iotdata_node_tlv_status_image_state_str(IOTDATA_NODE_STATUS_IMAGE_STATE_OF(s->image)));
        /* printed only when it is NOT ok: a healthy store is the expected case and says nothing
            a reader needs, where "oversize" is the whole message. */
        if (s->has_persist && s->persist != IOTDATA_NODE_STATUS_PERSIST_OK)
            _STATUS_APPEND(" persist=%s", iotdata_node_tlv_status_persist_str(s->persist));
        if (s->mesh.present) {
            _STATUS_APPEND(" mesh=%s", iotdata_node_tlv_status_mesh_state_str(s->mesh.state));
            if (s->mesh.state == IOTDATA_NODE_STATUS_MESH_STATE_JOINED)
                _STATUS_APPEND(" parent=%04X@%ddBm", (unsigned)s->mesh.parent, (int)s->mesh.parent_rssi_dbm);
            if (s->mesh.state == IOTDATA_NODE_STATUS_MESH_STATE_JOINED || s->mesh.state == IOTDATA_NODE_STATUS_MESH_STATE_GATEWAY)
                _STATUS_APPEND(" cost=%u", (unsigned)s->mesh.cost);
            _STATUS_APPEND(" peers=%u", (unsigned)s->mesh.peers);
        }
#undef _STATUS_APPEND
        return out;
    }
    return "";
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// MEDIA: JSON
// -----------------------------------------------------------------------------------------------------------------------------------------

#if !defined(IOTDATA_NO_JSON)

#include <cjson/cJSON.h>

static inline bool iotdata_node_status_decode_json(cJSON *const obj, const char *const name, const uint8_t key, const uint8_t *const val, const uint8_t vlen) {
    if (vlen == 1) { /* both are u8; anything else is malformed, and the generic path can say so */
        switch (key) {
        case IOTDATA_NODE_STATUS_REASON:
            cJSON_AddStringToObject(obj, name, iotdata_node_tlv_status_reason_str(val[0]));
            return true;
        case IOTDATA_NODE_STATUS_MESH_STATE:
            cJSON_AddStringToObject(obj, name, iotdata_node_tlv_status_mesh_state_str(val[0]));
            return true;
        case IOTDATA_NODE_STATUS_MESH_ACCEPTING:
            cJSON_AddBoolToObject(obj, name, val[0] != 0);
            return true;
        case IOTDATA_NODE_STATUS_PERSIST:
            cJSON_AddStringToObject(obj, name, iotdata_node_tlv_status_persist_str(val[0]));
            return true;
        case IOTDATA_NODE_STATUS_IMAGE: {
            cJSON *const o = cJSON_AddObjectToObject(obj, name);
            if (o) {
                const uint8_t slot = IOTDATA_NODE_STATUS_IMAGE_SLOT_OF(val[0]);
                if (slot == IOTDATA_NODE_STATUS_IMAGE_SLOT_FACTORY || slot == IOTDATA_NODE_STATUS_IMAGE_SLOT_UNKNOWN)
                    cJSON_AddStringToObject(o, "slot", slot == IOTDATA_NODE_STATUS_IMAGE_SLOT_FACTORY ? "factory" : "unknown");
                else
                    cJSON_AddNumberToObject(o, "slot", (double)slot);
                cJSON_AddStringToObject(o, "state", iotdata_node_tlv_status_image_state_str(IOTDATA_NODE_STATUS_IMAGE_STATE_OF(val[0])));
            }
            return true;
        }
        default:
            break;
        }
    }
    return false;
}

#endif /* !IOTDATA_NO_JSON */

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#endif /* IOTDATA_NODE_STATUS_H */
