#ifndef IOTDATA_NODE_VARIANT_H
#define IOTDATA_NODE_VARIANT_H

// -----------------------------------------------------------------------------------------------------------------------------------------
// iotdata_node_variant.h - building the VARIANT report from a node's compiled-in variant suite.
//
// A VARIANT ID IS LOCAL, A FIELD ID IS GLOBAL (iotdata_node.h). This builds the translation: one
// key-value pair per variant this node PRODUCES, the key being the variant number and the value a
// u16 field id per presence slot.
// -----------------------------------------------------------------------------------------------------------------------------------------

/* WHAT A RULE'S SCOPE MAY SAY, which is a KEY WINDOW like any other kvr subject's (iotdata_node.h,
   "A SELECTION IS A LIST OF KEYS"). These are unchanged values and they still read as `1u << KEY`,
   because a window is [base:u8][mask:u8] and a base of 0 makes bit N key N -- so a rule written
   before VARIANT was normalised means exactly what it meant. They are NOT a wire selection: a
   REQUEST carries a key LIST, so `[VARIANT][NAMES]` is the byte 0x01 and not the mask 0x02.
   WANT_DEFAULT is retired -- the default is now "no selection at all", which this encoder reads as
   ENTRY for the reason stated below, and a macro that named one bit could not say that. */
#define IOTDATA_NODE_VARIANT_WANT_ENTRY (1u << IOTDATA_NODE_VARIANT_ENTRY)
#define IOTDATA_NODE_VARIANT_WANT_NAMES (1u << IOTDATA_NODE_VARIANT_NAMES)

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

/* THE ONE SUBJECT WHERE AN UNQUALIFIED REQUEST IS NOT "EVERYTHING", and it is deliberate rather
   than an oversight in the general rule. NAMES is a string per presence slot per variant and ENTRY
   is three bytes per slot: a node asked for "your variant suite" with no further qualification
   wants the machine-readable half, and sending the human-readable half unasked is how a startup
   burst becomes several frames on a 2.4kbps channel for text nobody is reading. So ENTRY is what
   silence means, and NAMES has to be ASKED for by name.
   That is why this cannot simply call iotdata_node_select_has_key() twice: that function answers
   YES for an empty selection, which is right everywhere else and wrong here, so the QUALIFIED test
   comes first and the asymmetry is visible in one place. */
static inline int iotdata_node_variant_encode(uint8_t *const buf, const size_t size, const uint8_t *const sel, const size_t sellen, iotdata_node_partial_t *const p) {
    if (buf && size > 0) {
        iotdata_kvr_t kv;
        iotdata_kvr_init(&kv, buf, size);
        const bool qualified = iotdata_node_select_is_qualified(sel, sellen);
        const bool want_entry = !qualified || iotdata_node_select_has_key(sel, sellen, IOTDATA_NODE_VARIANT_ENTRY);
        const bool want_names = qualified && iotdata_node_select_has_key(sel, sellen, IOTDATA_NODE_VARIANT_NAMES);
        uint8_t total = 0;
        for (uint8_t v = 0; v <= IOTDATA_VARIANT_MAX; v++)
            if (iotdata_get_variant(v))
                total = (uint8_t)(total + (want_entry ? 1u : 0u) + (want_names ? 1u : 0u));
        uint16_t cur = p ? (uint16_t)p->cursor : 0u;
        uint8_t packed = 0;
        bool more = false;
        for (; (cur >> 1) <= IOTDATA_VARIANT_MAX; cur++) {
            const uint8_t index = (uint8_t)(cur >> 1), phase = (uint8_t)(cur & 1u);
            const iotdata_variant_def_t *const d = iotdata_get_variant(index);
            if (d) {
                if (phase ? want_names : want_entry) { /* was a double negative over the same two facts */
                    uint8_t val[IOTDATA_TLV_VALUE_MAX];
                    const size_t room = (size > kv.len + 2u) ? size - kv.len - 2u : 0u;
                    const size_t n = phase ? iotdata_node_variant_encode_names(d, index, val, room < sizeof(val) ? room : sizeof(val)) : iotdata_node_variant_encode_entry(d, index, val, room < sizeof(val) ? room : sizeof(val));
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
        if (!kv.overflow)
            return (int)kv.len;
    }
    return -1;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline int iotdata_node_variant_encode_none(uint8_t *const buf, const size_t size) {
    if (buf && size > 0) {
        iotdata_kvr_t kv;
        iotdata_kvr_init(&kv, buf, size);
        if (!kv.overflow)
            return (int)kv.len;
    }
    return -1;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#endif /* IOTDATA_NODE_VARIANT_H */
