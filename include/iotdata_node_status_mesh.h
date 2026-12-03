#ifndef IOTDATA_NODE_STATUS_MESH_H
#define IOTDATA_NODE_STATUS_MESH_H

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------
//
// iotdata_node_status_mesh.h - STATUS's mesh group: keys 0x40..0x7F.
//
// Lifted out of iotdata_node_status.h on 2026-12-02, unchanged. The CONTRACT stays in the protocol
// library -- iotdata_node.h names every one of these keys, because a node implementation must
// support them to comply and the contract cannot be conditional. What is conditional is the
// IMPLEMENTATION: a node that does not run the mesh protocol should not carry the struct, the
// encoder or the renderer, and before this split every sensor did.
//
// INCLUDED, OR NOT, BY THE PLATFORM UMBRELLA -- behind the mesh feature condition. The presence of
// this file is the signal: include it and iotdata_node_status_t carries a `mesh' group and
// iotdata_node_status_encode() emits it; leave it out and neither exists. That is the policy this
// tree converged on -- a dependency is a file you include or do not, never an order you must know
// -- and the #error above is what makes it safe to read the include guard as the condition: status.h
// SEALS the set of groups, so a group arriving after it would be silently uncounted. Now it cannot.
// -----------------------------------------------------------------------------------------------------------------------------------------

#ifdef IOTDATA_NODE_STATUS_H
#error "include iotdata_node_status_mesh.h BEFORE iotdata_node_status.h -- status.h embeds this group and seals the set"
#endif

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

static inline void iotdata_node_status_mesh_encode(iotdata_kvr_t *const kv, const iotdata_node_status_mesh_t *const m, const uint8_t *const sel, const size_t sellen) {
    if (m->present) {
        IOTDATA_NODE_KVR_ADD_SELECTED(kv, sel, sellen, u8, IOTDATA_NODE_STATUS_MESH_STATE, m->state);
        IOTDATA_NODE_KVR_ADD_SELECTED(kv, sel, sellen, u16, IOTDATA_NODE_STATUS_MESH_PARENT, m->parent);
        IOTDATA_NODE_KVR_ADD_SELECTED(kv, sel, sellen, u8, IOTDATA_NODE_STATUS_MESH_COST, m->cost);
        IOTDATA_NODE_KVR_ADD_SELECTED(kv, sel, sellen, u16, IOTDATA_NODE_STATUS_MESH_GENERATION, m->generation);
        IOTDATA_NODE_KVR_ADD_SELECTED(kv, sel, sellen, i8, IOTDATA_NODE_STATUS_MESH_PARENT_RSSI_DBM, m->parent_rssi_dbm);
        IOTDATA_NODE_KVR_ADD_SELECTED(kv, sel, sellen, u8, IOTDATA_NODE_STATUS_MESH_ACCEPTING, m->accepting ? 1u : 0u);
        IOTDATA_NODE_KVR_ADD_SELECTED(kv, sel, sellen, u32, IOTDATA_NODE_STATUS_MESH_BEACON_RX, m->beacon_rx);
        IOTDATA_NODE_KVR_ADD_SELECTED(kv, sel, sellen, u32, IOTDATA_NODE_STATUS_MESH_BEACON_TX, m->beacon_tx);
        IOTDATA_NODE_KVR_ADD_SELECTED(kv, sel, sellen, u32, IOTDATA_NODE_STATUS_MESH_PEER_NEW, m->peer_new);
        IOTDATA_NODE_KVR_ADD_SELECTED(kv, sel, sellen, u32, IOTDATA_NODE_STATUS_MESH_REPARENT, m->reparent);
        IOTDATA_NODE_KVR_ADD_SELECTED(kv, sel, sellen, u32, IOTDATA_NODE_STATUS_MESH_FAILOVER, m->failover);
        IOTDATA_NODE_KVR_ADD_SELECTED(kv, sel, sellen, u32, IOTDATA_NODE_STATUS_MESH_ORPHAN, m->orphan);
        IOTDATA_NODE_KVR_ADD_SELECTED(kv, sel, sellen, u32, IOTDATA_NODE_STATUS_MESH_RERR_RX, m->rerr_rx);
        IOTDATA_NODE_KVR_ADD_SELECTED(kv, sel, sellen, u32, IOTDATA_NODE_STATUS_MESH_RERR_TX, m->rerr_tx);
        IOTDATA_NODE_KVR_ADD_SELECTED(kv, sel, sellen, u32, IOTDATA_NODE_STATUS_MESH_FORWARDS, m->forwards);
        IOTDATA_NODE_KVR_ADD_SELECTED(kv, sel, sellen, u32, IOTDATA_NODE_STATUS_MESH_DUPLICATES, m->duplicates);
        IOTDATA_NODE_KVR_ADD_SELECTED(kv, sel, sellen, u8, IOTDATA_NODE_STATUS_MESH_PEERS_COUNT, m->peers);
    }
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline size_t iotdata_node_status_mesh_str(const iotdata_node_status_mesh_t *const m, char *const out, const size_t size, size_t at) {
    if (m->present) {
        IOTDATA_NODE_STR_APPEND(out, size, at, " mesh=%s", iotdata_node_tlv_status_mesh_state_str(m->state));
        if (m->state == IOTDATA_NODE_STATUS_MESH_STATE_JOINED)
            IOTDATA_NODE_STR_APPEND(out, size, at, " parent=%04X@%ddBm", (unsigned)m->parent, (int)m->parent_rssi_dbm);
        if (m->state == IOTDATA_NODE_STATUS_MESH_STATE_JOINED || m->state == IOTDATA_NODE_STATUS_MESH_STATE_GATEWAY)
            IOTDATA_NODE_STR_APPEND(out, size, at, " cost=%u", (unsigned)m->cost);
        IOTDATA_NODE_STR_APPEND(out, size, at, " peers=%u", (unsigned)m->peers);
    }
    return at;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

#if !defined(IOTDATA_NO_JSON)

#include <cjson/cJSON.h>

static inline bool iotdata_node_status_mesh_decode_json(cJSON *const obj, const char *const name, const uint8_t key, const uint8_t *const val, const uint8_t vlen) {
    /* A SIGNED KEY MUST BE DECODED HERE OR IT RENDERS UNSIGNED -- see the note in
       iotdata_node_status.h's node clause. Measured: a parent at -41 dBm published as 215. */
    if (vlen == 1)
        switch (key) {
        case IOTDATA_NODE_STATUS_MESH_PARENT_RSSI_DBM:
            cJSON_AddNumberToObject(obj, name, (double)(int8_t)val[0]);
            return true;
        case IOTDATA_NODE_STATUS_MESH_STATE:
            cJSON_AddStringToObject(obj, name, iotdata_node_tlv_status_mesh_state_str(val[0]));
            return true;
        case IOTDATA_NODE_STATUS_MESH_ACCEPTING:
            cJSON_AddBoolToObject(obj, name, val[0] != 0);
            return true;
        default:
            break;
        }
    return false;
}

#endif /* !IOTDATA_NO_JSON */

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#endif /* IOTDATA_NODE_STATUS_MESH_H */
