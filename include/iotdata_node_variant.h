#ifndef IOTDATA_NODE_VARIANT_H
#define IOTDATA_NODE_VARIANT_H

// -----------------------------------------------------------------------------------------------------------------------------------------
// iotdata_node_variant.h - building the VARIANT report from a node's compiled-in variant suite.
//
// A VARIANT ID IS LOCAL, A FIELD ID IS GLOBAL (iotdata_node.h). This builds the translation: one
// key-value pair per FLAVOUR per variant this node PRODUCES, the key being [flavour:3][variant:4]
// -- ids, labels or the variant's own name -- so a request can name one variant, or one flavour of
// it, or index 15 for all of them. The paging below is the only consumer PARTIAL has ever had.
// -----------------------------------------------------------------------------------------------------------------------------------------

/* THE THREE FLAVOURS ARE THE KEY'S TOP BITS AND THE VARIANT IS ITS LOW NIBBLE (iotdata_node.h),
   so there is no WANT mask here any more and there cannot be one. IOTDATA_NODE_VARIANT_WANT_ENTRY
   and _WANT_NAMES were `1u << KEY` over a two-key space, which worked only while the keys were 0
   and 1; a key is now [flavour:3][variant:4] and 45 of them do not fit in a byte. A rule narrows
   with a KEY WINDOW ([base:u8][mask:u8]) and a request with a key LIST, both of which address
   flavours and variants directly -- so the mask macros are gone rather than redefined, because a
   name that still compiled would have meant something different.

   WHAT TO WRITE INSTEAD:
     ids for every variant      base IOTDATA_NODE_VARIANT_IDS    | INDEX_ALL, mask 0x01
     labels for variant 3       base IOTDATA_NODE_VARIANT_LABELS | 3,         mask 0x01
     everything                 mask 0  (every key)
*/

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

/* The flavours in emission order, which is also cursor order: a receiver that merges by the
   variant in the key does not care, but a HUMAN reading a capture does, and ids-then-labels-then-
   name puts the machine-readable half first where a truncated capture still has it. */
static const uint8_t _iotdata_node_variant_flavours[] = {
    IOTDATA_NODE_VARIANT_IDS,
    IOTDATA_NODE_VARIANT_LABELS,
    IOTDATA_NODE_VARIANT_NAME,
};
#define _IOTDATA_NODE_VARIANT_FLAVOURS ((uint8_t)(sizeof(_iotdata_node_variant_flavours) / sizeof(_iotdata_node_variant_flavours[0])))

/* Encode one flavour of one variant into `val`. Dispatch in one place so the cursor walk below
   stays about paging and the three encoders stay about bytes. */
static inline size_t _iotdata_node_variant_encode_one(const uint8_t flavour, const iotdata_variant_def_t *const d, uint8_t *const val, const size_t room) {
    switch (flavour) {
    case IOTDATA_NODE_VARIANT_IDS:
        return iotdata_node_variant_encode_ids(d, val, room);
    case IOTDATA_NODE_VARIANT_LABELS:
        return iotdata_node_variant_encode_labels(d, val, room);
    case IOTDATA_NODE_VARIANT_NAME:
        return iotdata_node_variant_encode_name(d, val, room);
    default:
        return 0; /* a flavour this build does not know: nothing to say about it */
    }
}

/* Build the VARIANT value: one kvr pair per (variant, flavour) the selection admits, as many as
   fit, resuming where the last frame stopped.
 *
 * AN EMPTY SELECTION IS EVERYTHING, as it is for every other subject -- VARIANT's old exception
 * (ENTRY alone) went when the key gained an index to narrow by. See iotdata_node_variant_selected.
 *
 * THE CURSOR IS (variant << 2) | flavour_ordinal, which is the builder's own and never on the
 * wire. It walks flavours INSIDE variants so that one variant's three keys stay together in a
 * frame where they fit: a reader of a single captured frame then has a whole variant rather than
 * three thirds of three. `total` counts pairs the selection admits, which is what PARTIAL's
 * `total` means and what makes "did I get them all" answerable.
 *
 * A LABELS VALUE THAT DOES NOT FIT THE REMAINING ROOM IS DEFERRED, NOT TRUNCATED HERE. The encoder
 * itself drops labels from the tail when its own buffer is short, which is the documented and
 * lossy behaviour for a variant too wide to describe in 246 bytes; this loop must not add a second
 * kind of loss on top by handing it a nearly-full frame. So a value that comes back 0 ends the
 * frame and is retried whole in the next one, where the room is the full value budget. */
static inline int iotdata_node_variant_encode(uint8_t *const buf, const size_t size, const uint8_t *const sel, const size_t sellen, iotdata_node_partial_t *const p, const uint16_t produced) {
    if (buf && size > 0) {
        iotdata_kvr_t kv;
        iotdata_kvr_init(&kv, buf, size);
        uint8_t total = 0;
        for (uint8_t v = 0; v <= IOTDATA_VARIANT_MAX; v++)
            if (iotdata_get_variant(v) && IOTDATA_NODE_VARIANT_PRODUCES(produced, v))
                for (uint8_t f = 0; f < _IOTDATA_NODE_VARIANT_FLAVOURS; f++)
                    if (iotdata_node_variant_selected(sel, sellen, _iotdata_node_variant_flavours[f], v))
                        total = (uint8_t)(total + 1u);
        uint32_t cur = p ? p->cursor : 0u;
        uint8_t packed = 0;
        bool more = false;
        for (; (cur >> 2) <= (uint32_t)IOTDATA_VARIANT_MAX; cur++) {
            const uint8_t index = (uint8_t)(cur >> 2), ord = (uint8_t)(cur & 0x3u);
            if (ord < _IOTDATA_NODE_VARIANT_FLAVOURS) {
                const iotdata_variant_def_t *const d = iotdata_get_variant(index);
                /* COMPILED *AND* PRODUCED. A map this build holds but does not originate telemetry for
                   is for DECODING someone else's frames, and saying otherwise is a wrong answer a
                   decoder acts on -- see IOTDATA_NODE_VARIANT_BIT in iotdata_node.h. */
                if (d && IOTDATA_NODE_VARIANT_PRODUCES(produced, index)) {
                    const uint8_t flavour = _iotdata_node_variant_flavours[ord];
                    if (iotdata_node_variant_selected(sel, sellen, flavour, index)) {
                        uint8_t val[IOTDATA_TLV_VALUE_MAX];
                        const size_t room = (size > kv.len + 2u) ? size - kv.len - 2u : 0u;
                        const size_t n = _iotdata_node_variant_encode_one(flavour, d, val, room < sizeof(val) ? room : sizeof(val));
                        if (n == 0) {
                            more = true;
                            break; /* it did not fit what is left: leave it whole for the next frame */
                        }
                        iotdata_kvr_add(&kv, IOTDATA_NODE_VARIANT_KEY(flavour, index), val, (uint8_t)n);
                        packed++;
                    }
                }
            }
        }
        if (p) {
            p->total = total;
            p->chunk = packed;
            p->more = more;
            p->cursor = more ? cur : 0u; /* 0: the suite is done, a later request restarts it */
        }
        if (!kv.overflow)
            return (int)kv.len;
    }
    return -1;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#endif /* IOTDATA_NODE_VARIANT_H */
