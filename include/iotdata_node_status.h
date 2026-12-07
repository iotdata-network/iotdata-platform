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
    /* COMMANDS THIS NODE OWNED AND DECLINED (I.26). It goes out even when zero, which is why it is
       in the list of numbers rather than the list of readings: "I have refused nothing" is an
       answer an operator can act on, where a zeroed supply would read as a flat battery. The flag
       is for an application that does not track refusals at all. */
    uint32_t refused;
    uint16_t restarts;
    uint16_t supply_mv;
    int8_t temperature_c;
    uint8_t reason;            /* IOTDATA_NODE_REASON_* */
    uint8_t stations, filters; /* table sizes -- SCALARS, so they survive a lost tail */
    uint8_t image;             /* [slot:4][state:4] -- iotdata_node_firmware_image_status() */
    uint8_t persist;           /* IOTDATA_NODE_STATUS_PERSIST_* -- iotdata_node_state_persist_status() */
    bool has_stations, has_filters;
    bool has_lifetime, has_active, has_heap, has_restarts, has_supply, has_temperature, has_image, has_persist;
    bool has_refused;
#ifdef IOTDATA_NODE_STATUS_MESH_H
    iotdata_node_status_mesh_t mesh;
#endif
#ifdef IOTDATA_NODE_STATUS_CONTENT_H
    iotdata_node_status_content_t content;
#endif
} iotdata_node_status_t;

// -----------------------------------------------------------------------------------------------------------------------------------------
// THE SCOPE
// -----------------------------------------------------------------------------------------------------------------------------------------

/* Absent (0) means the SCALAR groups, not every group. A table is unbounded and spans frames, so
 * a periodic report -- which asks for nothing -- must not carry three of them, and a mistyped
 * request must not cost twenty frames of airtime. A caller that wants a table says which.
 */
static inline bool iotdata_node_status_scope_wants(const uint8_t scope, const uint8_t group) {
    return ((scope ? scope : (uint8_t)IOTDATA_NODE_STATUS_SCOPE_DEFAULT) & group) != 0;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

#define IOTDATA_NODE_STATUS_SCOPE_ALL \
    ((uint8_t)(IOTDATA_NODE_STATUS_SCOPE_NODE | IOTDATA_NODE_STATUS_SCOPE_MESH | IOTDATA_NODE_STATUS_SCOPE_NODE_PEERS | IOTDATA_NODE_STATUS_SCOPE_FILTERS | IOTDATA_NODE_STATUS_SCOPE_MESH_PEERS | IOTDATA_NODE_STATUS_SCOPE_CONTENT))

#define IOTDATA_NODE_STATUS_SCOPE_NAME_MAX 47 /* node,mesh,node-peers,filters,mesh-peers,content */

static const struct {
    const char *name;
    uint8_t bit;
    bool printed;
} iotdata_node_status_scope_names[] = {
    { "node", IOTDATA_NODE_STATUS_SCOPE_NODE, true },
    { "node-peers", IOTDATA_NODE_STATUS_SCOPE_NODE_PEERS, true },
    { "mesh", IOTDATA_NODE_STATUS_SCOPE_MESH, true },
    { "mesh-peers", IOTDATA_NODE_STATUS_SCOPE_MESH_PEERS, true },
    { "filters", IOTDATA_NODE_STATUS_SCOPE_FILTERS, true },
    { "content", IOTDATA_NODE_STATUS_SCOPE_CONTENT, true },
    { "stations", IOTDATA_NODE_STATUS_SCOPE_NODE_PEERS, false }, /* legacy */
    { "peers", IOTDATA_NODE_STATUS_SCOPE_MESH_PEERS, false },    /* legacy */
};

static inline uint8_t iotdata_node_status_scope_from_name(const char *const s) {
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
                bool matched = false;
                for (size_t i = 0; i < sizeof(iotdata_node_status_scope_names) / sizeof(iotdata_node_status_scope_names[0]); i++)
                    if (strlen(iotdata_node_status_scope_names[i].name) == len && strncmp(start, iotdata_node_status_scope_names[i].name, len) == 0) {
                        bits |= iotdata_node_status_scope_names[i].bit;
                        matched = true;
                        break;
                    }
                /* ONE UNKNOWN WORD REFUSES THE WHOLE LIST (Matt, 2026-12-03: "lets fail it rather
                   than silently skip. silent skip is a recipe for more problems than its worth").
                   It used to be dropped, so `node,sideways` resolved to `node` and
                   iotdata_node_status_scope_is_name said YES because some bits were set: a typo
                   validated and came back as a plausible NARROWER answer than was asked for. That
                   is finding 6's exact shape, and it is the same reason the KEY axis names the word
                   it could not resolve instead of dropping it -- see keys_unknown in
                   iotdata_node_control.h, whose own note says a selection missing a word "comes
                   back answered in full confidence".
                   RETURNING 0 IS NOT BY ITSELF THE REFUSAL, and that is the trap to remember here:
                   0 means NO SCOPE, which every encoder reads as SCOPE_DEFAULT, so on its own this
                   would answer a typo with the default three groups -- WIDER than asked. It works
                   because scope_is_name() is 0-is-false and every console path gates on it; the
                   JSON path cannot gate and so names the word in scope_unknown instead. */
                if (!matched)
                    return 0;
            }
        }
    }
    return bits;
}

static inline bool iotdata_node_status_scope_is_name(const char *const s) {
    return s && iotdata_node_status_scope_from_name(s);
}

static inline const char *iotdata_node_status_scope_name(const uint8_t scope, char *const out, const size_t size) {
    if (out && size > 0) {
        (void)snprintf(out, size, "none");
        const uint8_t want = scope ? scope : (uint8_t)IOTDATA_NODE_STATUS_SCOPE_DEFAULT;
        for (size_t i = 0, n = 0; i < sizeof(iotdata_node_status_scope_names) / sizeof(iotdata_node_status_scope_names[0]); i++)
            if (iotdata_node_status_scope_names[i].printed && (want & iotdata_node_status_scope_names[i].bit))
                n += (size_t)snprintf(out + n, n < size ? size - n : 0, "%s%s", n > 0 ? "," : "", iotdata_node_status_scope_names[i].name);
        return out;
    }
    return "";
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// PACKAGING
// -----------------------------------------------------------------------------------------------------------------------------------------

static inline void _iotdata_node_status_encode_node(iotdata_kvr_t *const kv, const iotdata_node_status_t *const s, const uint8_t *const sel, const size_t sellen) {
    IOTDATA_NODE_KVR_ADD_SELECTED(kv, sel, sellen, u32, IOTDATA_NODE_STATUS_UPTIME_S, s->uptime_s);
    if (s->has_lifetime)
        IOTDATA_NODE_KVR_ADD_SELECTED(kv, sel, sellen, u32, IOTDATA_NODE_STATUS_LIFETIME_S, s->lifetime_s);
    if (s->has_restarts)
        IOTDATA_NODE_KVR_ADD_SELECTED(kv, sel, sellen, u16, IOTDATA_NODE_STATUS_RESTARTS, s->restarts);
    IOTDATA_NODE_KVR_ADD_SELECTED(kv, sel, sellen, u8, IOTDATA_NODE_STATUS_REASON, s->reason);
    if (s->has_temperature)
        IOTDATA_NODE_KVR_ADD_SELECTED(kv, sel, sellen, i8, IOTDATA_NODE_STATUS_TEMPERATURE_C, s->temperature_c);
    if (s->has_supply)
        IOTDATA_NODE_KVR_ADD_SELECTED(kv, sel, sellen, u16, IOTDATA_NODE_STATUS_SUPPLY_MV, s->supply_mv);
    if (s->has_heap)
        IOTDATA_NODE_KVR_ADD_SELECTED(kv, sel, sellen, u32, IOTDATA_NODE_STATUS_HEAP_FREE_BYTES, s->heap_free_bytes);
    if (s->has_heap)
        IOTDATA_NODE_KVR_ADD_SELECTED(kv, sel, sellen, u32, IOTDATA_NODE_STATUS_HEAP_MIN_BYTES, s->heap_min_bytes);
    if (s->has_active)
        IOTDATA_NODE_KVR_ADD_SELECTED(kv, sel, sellen, u32, IOTDATA_NODE_STATUS_ACTIVE_S, s->active_s);
    /* The table sizes are scalars and go out with the rest of them, BEFORE any row. */
    if (s->has_stations)
        IOTDATA_NODE_KVR_ADD_SELECTED(kv, sel, sellen, u8, IOTDATA_NODE_STATUS_NODE_PEERS_COUNT, s->stations);
    if (s->has_filters)
        IOTDATA_NODE_KVR_ADD_SELECTED(kv, sel, sellen, u8, IOTDATA_NODE_STATUS_FILTERS_COUNT, s->filters);
    if (s->has_image)
        IOTDATA_NODE_KVR_ADD_SELECTED(kv, sel, sellen, u8, IOTDATA_NODE_STATUS_IMAGE, s->image);
    if (s->has_persist)
        IOTDATA_NODE_KVR_ADD_SELECTED(kv, sel, sellen, u8, IOTDATA_NODE_STATUS_PERSIST, s->persist);
    if (s->has_refused)
        IOTDATA_NODE_KVR_ADD_SELECTED(kv, sel, sellen, u32, IOTDATA_NODE_STATUS_REFUSED, s->refused);
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline int iotdata_node_status_encode(const iotdata_node_status_t *const s, iotdata_kvr_t *const kv, const uint8_t scope, const uint8_t *const sel, const size_t sellen) {
    assert(s);
    if (kv) {
        if (iotdata_node_status_scope_wants(scope, IOTDATA_NODE_STATUS_SCOPE_NODE))
            _iotdata_node_status_encode_node(kv, s, sel, sellen);
#ifdef IOTDATA_NODE_STATUS_MESH_H
        if (iotdata_node_status_scope_wants(scope, IOTDATA_NODE_STATUS_SCOPE_MESH))
            iotdata_node_status_mesh_encode(kv, &s->mesh, sel, sellen);
#endif
#ifdef IOTDATA_NODE_STATUS_CONTENT_H
        if (iotdata_node_status_scope_wants(scope, IOTDATA_NODE_STATUS_SCOPE_CONTENT))
            iotdata_node_status_content_encode(kv, &s->content, sel, sellen);
#endif
        if (!kv->overflow)
            return (int)kv->len;
    }
    return -1;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// RENDERING
// -----------------------------------------------------------------------------------------------------------------------------------------

#define IOTDATA_NODE_STATUS_STR_MAX 200

static inline size_t iotdata_node_status_node_str(const iotdata_node_status_t *const s, char *const out, const size_t size, size_t at) {
    IOTDATA_NODE_STR_APPEND(out, size, at, "up=%us reason=%s", (unsigned)s->uptime_s, iotdata_node_tlv_status_reason_str(s->reason));
    if (s->has_restarts)
        IOTDATA_NODE_STR_APPEND(out, size, at, " restarts=%u", (unsigned)s->restarts);
    if (s->has_lifetime)
        IOTDATA_NODE_STR_APPEND(out, size, at, " lifetime=%us", (unsigned)s->lifetime_s);
    if (s->has_active)
        IOTDATA_NODE_STR_APPEND(out, size, at, " active=%us", (unsigned)s->active_s);
    if (s->has_supply)
        IOTDATA_NODE_STR_APPEND(out, size, at, " supply=%umV", (unsigned)s->supply_mv);
    if (s->has_temperature)
        IOTDATA_NODE_STR_APPEND(out, size, at, " temp=%dC", (int)s->temperature_c);
    if (s->has_heap)
        IOTDATA_NODE_STR_APPEND(out, size, at, " heap=%u/%u", (unsigned)s->heap_free_bytes, (unsigned)s->heap_min_bytes);
    if (s->has_image)
        IOTDATA_NODE_STR_APPEND(out, size, at, " image=%u/%s", (unsigned)IOTDATA_NODE_STATUS_IMAGE_SLOT_OF(s->image), iotdata_node_tlv_status_image_state_str(IOTDATA_NODE_STATUS_IMAGE_STATE_OF(s->image)));
    if (s->has_persist && s->persist != IOTDATA_NODE_STATUS_PERSIST_OK)
        IOTDATA_NODE_STR_APPEND(out, size, at, " persist=%s", iotdata_node_tlv_status_persist_str(s->persist));
    /* PRINTED ONLY WHEN IT HAPPENED, which is the opposite of the encode above and deliberately so:
       the wire carries a denominator a reader needs either way, a one-line human summary carries
       what is worth a person's attention. A zero here would be noise on every healthy node. */
    if (s->has_refused && s->refused > 0u)
        IOTDATA_NODE_STR_APPEND(out, size, at, " refused=%u", (unsigned)s->refused);
    return at;
}

static inline const char *iotdata_node_status_str(const iotdata_node_status_t *const s, char *const out, const size_t size) {
    assert(s);
    if (out && size > 0) {
        out[0] = '\0';
        size_t at = iotdata_node_status_node_str(s, out, size, 0);
#ifdef IOTDATA_NODE_STATUS_MESH_H
        at = iotdata_node_status_mesh_str(&s->mesh, out, size, at);
#endif
#ifdef IOTDATA_NODE_STATUS_CONTENT_H
        at = iotdata_node_status_content_str(&s->content, out, size, at);
#endif
        return out;
    }
    return "";
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// MEDIA: JSON
// -----------------------------------------------------------------------------------------------------------------------------------------

#if !defined(IOTDATA_NO_JSON)

#include <cjson/cJSON.h>

static inline bool iotdata_node_status_node_decode_json(cJSON *const obj, const char *const name, const uint8_t key, const uint8_t *const val, const uint8_t vlen) {
    if (vlen == 1) {
        switch (key) {
        case IOTDATA_NODE_STATUS_TEMPERATURE_C:
            /* i8: a node below freezing is the whole point of reporting it */
            cJSON_AddNumberToObject(obj, name, (double)(int8_t)val[0]);
            return true;
        case IOTDATA_NODE_STATUS_REASON:
            cJSON_AddStringToObject(obj, name, iotdata_node_tlv_status_reason_str(val[0]));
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

/* THE ONE PLACE THE GROUPS' DECODERS ARE ENTERED, so the guards live here rather than three times.
 *
 * `obj` IS ASSERTED, NOT GUARDED: it is the first argument and the thing being written to, and the
 * project's context-pointer contract (2026-11-27) is that a NULL `this` is not a choosable state.
 *
 * `name` AND `val` ARE GUARDED, because they are later arguments and because of where they come
 * from: this function is what a gateway points at bytes that arrived OFF THE AIR. `name` is a
 * keydef lookup that returns NULL for any key this build does not know, and `val` is a decoder's
 * pointer into a frame. A NULL name reached cJSON_AddStringToObject and a NULL val was indexed as
 * `val[0]` -- a SEGFAULT, found by this header's first NULL test on 2026-12-03. The gateway happens
 * to substitute "0xNN" before calling, so nothing in the tree passed NULL today; that is a property
 * of one caller, not a guarantee, and the frame side is not under our control at all.
 *
 * A zero-length value with a NULL pointer is legitimate -- a flag says everything by being present
 * -- so the guard is on vlen > 0, not on val alone. */
static inline bool iotdata_node_status_decode_json(cJSON *const obj, const char *const name, const uint8_t key, const uint8_t *const val, const uint8_t vlen) {
    assert(obj);
    if (name && val && vlen > 0) {
        if (iotdata_node_status_node_decode_json(obj, name, key, val, vlen))
            return true;
#ifdef IOTDATA_NODE_STATUS_MESH_H
        if (iotdata_node_status_mesh_decode_json(obj, name, key, val, vlen))
            return true;
#endif
#ifdef IOTDATA_NODE_STATUS_CONTENT_H
        if (iotdata_node_status_content_decode_json(obj, name, key, val, vlen))
            return true;
#endif
    }
    return false;
}

#endif /* !IOTDATA_NO_JSON */

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#endif /* IOTDATA_NODE_STATUS_H */
