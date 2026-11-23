#ifndef IOTDATA_NODE_VARIANT_H
#define IOTDATA_NODE_VARIANT_H

// -----------------------------------------------------------------------------------------------------------------------------------------
// iotdata_node_variant.h - building the VARIANT report from a node's compiled-in variant suite.
//
// A VARIANT ID IS LOCAL, A FIELD ID IS GLOBAL (iotdata_node.h). This builds the translation: one
// key-value pair per variant this node PRODUCES, the key being the variant number and the value a
// u16 field id per presence slot.
// -----------------------------------------------------------------------------------------------------------------------------------------

#define IOTDATA_NODE_VARIANT_WANT_ENTRY   (1u << IOTDATA_NODE_VARIANT_ENTRY)
#define IOTDATA_NODE_VARIANT_WANT_NAMES   (1u << IOTDATA_NODE_VARIANT_NAMES)
#define IOTDATA_NODE_VARIANT_WANT_DEFAULT IOTDATA_NODE_VARIANT_WANT_ENTRY

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

static inline int iotdata_node_variant_pack(uint8_t *const buf, const size_t size, const uint8_t want, iotdata_node_partial_t *const p) {
    iotdata_kvr_t kv;
    iotdata_kvr_init(&kv, buf, size);
    const uint8_t sel = want ? want : (uint8_t)IOTDATA_NODE_VARIANT_WANT_DEFAULT;
    uint8_t total = 0;
    for (uint8_t v = 0; v <= IOTDATA_VARIANT_MAX; v++)
        if (iotdata_get_variant(v))
            total = (uint8_t)(total + (sel & IOTDATA_NODE_VARIANT_WANT_ENTRY ? 1u : 0u) + (sel & IOTDATA_NODE_VARIANT_WANT_NAMES ? 1u : 0u));
    uint16_t cur = p ? (uint16_t)p->cursor : 0u;
    uint8_t packed = 0;
    bool more = false;
    for (; (cur >> 1) <= IOTDATA_VARIANT_MAX; cur++) {
        const uint8_t index = (uint8_t)(cur >> 1), phase = (uint8_t)(cur & 1u);
        const iotdata_variant_def_t *const d = iotdata_get_variant(index);
        if (d) {
            if (!((phase && !(sel & IOTDATA_NODE_VARIANT_WANT_NAMES)) || (!phase && !(sel & IOTDATA_NODE_VARIANT_WANT_ENTRY)))) {
                uint8_t val[IOTDATA_TLV_VALUE_MAX];
                const size_t room = (size > kv.len + 2u) ? size - kv.len - 2u : 0u;
                const size_t n = phase ? iotdata_node_variant_encode_names(d, index, val, room < sizeof(val) ? room : sizeof(val)) : iotdata_node_variant_encode(d, index, val, room < sizeof(val) ? room : sizeof(val));
                if (n == 0) {
                    more = true;
                    break; /* it did not fit what is left: leave it for the next frame */
                }
                iotdata_kvr_add(&kv, phase ? IOTDATA_NODE_VARIANT_NAMES : IOTDATA_NODE_VARIANT_ENTRY, val, (uint8_t)n);
                packed++;
            }
        }
    }
    if (p) {
        p->total = total;
        p->chunk = packed;
        p->more = more;
        p->cursor = more ? (uint32_t)cur : 0u; /* 0: the suite is done, a later request restarts it */
    }
    return kv.overflow ? -1 : (int)kv.len;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline int iotdata_node_variant_pack_none(uint8_t *const buf, const size_t size) {
    iotdata_kvr_t kv;
    iotdata_kvr_init(&kv, buf, size);
    return kv.overflow ? -1 : (int)kv.len;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#endif /* IOTDATA_NODE_VARIANT_H */
