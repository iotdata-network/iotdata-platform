#ifndef IOTDATA_NODE_STATUS_CONTENT_H
#define IOTDATA_NODE_STATUS_CONTENT_H

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------
//
// iotdata_node_status_content.h - STATUS's content VOLUME group: keys 0x11..0x3F.
//
// Lifted out of iotdata_node_status.h on 2026-12-02, unchanged, for the reason its mesh twin was:
// the contract is the protocol library's and is not conditional, the implementation is this layer's
// and is. A node with no content module carries none of this.
//
// See iotdata_node_status_mesh.h for the include policy and why the #error below makes it safe.
// -----------------------------------------------------------------------------------------------------------------------------------------

#ifdef IOTDATA_NODE_STATUS_H
#error "include iotdata_node_status_content.h BEFORE iotdata_node_status.h -- status.h embeds this group and seals the set"
#endif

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

typedef void (*iotdata_node_status_content_fn)(iotdata_node_status_content_t *out);

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline void iotdata_node_status_content_encode(iotdata_kvr_t *const kv, const iotdata_node_status_content_t *const c, const uint8_t *const sel, const size_t sellen) {
    if (c->present) {
        IOTDATA_NODE_KVR_ADD_SELECTED(kv, sel, sellen, u8, IOTDATA_NODE_STATUS_CONTENT_OBJECTS, c->objects);
        IOTDATA_NODE_KVR_ADD_SELECTED(kv, sel, sellen, u8, IOTDATA_NODE_STATUS_CONTENT_COMPLETE, c->complete);
        IOTDATA_NODE_KVR_ADD_SELECTED(kv, sel, sellen, u8, IOTDATA_NODE_STATUS_CONTENT_MANIFESTS, c->manifests);
        IOTDATA_NODE_KVR_ADD_SELECTED(kv, sel, sellen, u32, IOTDATA_NODE_STATUS_CONTENT_BYTES_HELD, c->bytes_held);
        IOTDATA_NODE_KVR_ADD_SELECTED(kv, sel, sellen, u32, IOTDATA_NODE_STATUS_CONTENT_CHUNKS_HELD, c->chunks_held);
        IOTDATA_NODE_KVR_ADD_SELECTED(kv, sel, sellen, u32, IOTDATA_NODE_STATUS_CONTENT_CHUNKS_WANTED, c->chunks_wanted);
        IOTDATA_NODE_KVR_ADD_SELECTED(kv, sel, sellen, u32, IOTDATA_NODE_STATUS_CONTENT_IDLE_AVG_S, c->idle_avg_s);
        if (c->has_space)
            IOTDATA_NODE_KVR_ADD_SELECTED(kv, sel, sellen, u32, IOTDATA_NODE_STATUS_CONTENT_SPACE_FREE_BYTES, c->space_free_bytes);
        IOTDATA_NODE_KVR_ADD_SELECTED(kv, sel, sellen, u8, IOTDATA_NODE_STATUS_CONTENT_PERSISTENT, c->persistent ? 1u : 0u);
    }
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline size_t iotdata_node_status_content_str(__attribute__((unused)) const iotdata_node_status_content_t *const c, __attribute__((unused)) char *const out, __attribute__((unused)) const size_t size, size_t at) {
    return at;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

#if !defined(IOTDATA_NO_JSON)

#include <cjson/cJSON.h>

static inline bool iotdata_node_status_content_decode_json(cJSON *const obj, const char *const name, const uint8_t key, const uint8_t *const val, const uint8_t vlen) {
    if (vlen == 1 && key == IOTDATA_NODE_STATUS_CONTENT_PERSISTENT) {
        cJSON_AddBoolToObject(obj, name, val[0] != 0);
        return true;
    }
    return false;
}

#endif /* !IOTDATA_NO_JSON */

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#endif /* IOTDATA_NODE_STATUS_CONTENT_H */
