// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------
//
// test_node_variant.c - host tests for iotdata_node_variant.h and VARIANT's codec in iotdata_node.h.
//
// A VARIANT ID IS LOCAL, A FIELD ID IS GLOBAL. This TLV is the translation, and everything a
// decoder knows about a node's telemetry comes through it -- so the failures that matter are the
// quiet ones: a slot read one position out, a key that addresses a different variant than the
// caller asked about, a selection that answers more than it was asked for.
//
// RE-KEYED 2026-12-03 to [flavour:3][variant:4], which is why this suite exists at all. Before it,
// VARIANT had no suite of its own -- a block in test_complete.c for the codec and a block in
// test_node_runtime.c for the builder -- because there were two keys and nothing to get wrong about
// them. There are now 45, composed arithmetically, and every one of the old behaviours changed in a
// way that still DECODES: the variant byte left the value, labels reindexed by one, and an empty
// selection went from meaning "ids" to meaning "everything". Each of those is a wrong answer rather
// than an error, which is the shape this tree tests hardest.
//
// SEVEN GROUPS, one per surface, so a reader can tell what is covered from the list alone:
//
//   1  keys        compose, decompose, name, width, and the word grammar incl. `labels:3`
//   2  ids         the machine-readable flavour: slots, trimming, byte order, boundaries
//   3  labels      the per-slot text, its reindex, and its tail-drop
//   4  name        the variant's own, which became a key of its own
//   5  selection   what admits what, the wildcard, and that it does not cross flavours
//   6  builder     the kvr a node puts on the wire, and PAGING driven to completion
//   8  produced    what a node ORIGINATES, which is not what its build COMPILED
//   9  null        every pointer, NULL, on every function that takes one
//
// ON THE AXIS: encode moves TOWARD the wire, decode AWAY from it toward a reader.
//
// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "iotdata_variant.h"
#include "iotdata.h"
#include "iotdata_node.h"
#include "iotdata_node_partial.h"
#include "iotdata_node_variant.h"

static int fails = 0;
#define CHECK(c, m) \
    do { \
        if (!(c)) { \
            printf("  FAIL: %s (line %d)\n", m, __LINE__); \
            fails++; \
        } \
    } while (0)

/* Every name comparison goes through here, for the reason test_node_version.c gives: half of what
   this file asserts is that a lookup returns NULL, and a bare strcmp against the other half then
   FAULTS the moment a name goes missing -- reporting a regression as a crash with no line number
   instead of as the one assertion that failed. */
static bool streq(const char *const a, const char *const b) {
    return a != NULL && b != NULL && strcmp(a, b) == 0;
}

/* HOW MANY VARIANTS THIS BUILD PRODUCES, which the builder group needs and which is a property of
   the compiled suite rather than a constant: the weather_station suite is nine, a single-map build
   is one. Asserting against a literal would make this suite a test of the Makefile. */
/* EVERYTHING THIS BUILD COMPILED, as a produced mask. Computed rather than written down, because
   this suite is built TWICE (nine variants and one) and a literal would be wrong in one of them. */
static uint16_t produces_all(void) {
    uint16_t m = 0;
    for (uint8_t v = 0; v <= IOTDATA_VARIANT_MAX; v++)
        if (iotdata_get_variant(v))
            m = (uint16_t)(m | IOTDATA_NODE_VARIANT_BIT(v));
    return m;
}

static uint8_t produced(void) {
    uint8_t n = 0;
    for (uint8_t v = 0; v <= IOTDATA_VARIANT_MAX; v++)
        if (iotdata_get_variant(v))
            n++;
    return n;
}

// ------------------------------------------------------------------------------------------------------------------------
// 1  KEYS: the arithmetic, and the vocabulary that resolves to it
//
// THE KEY IS THE ADDRESS, so a wrong nibble is a different variant and not an error anybody sees.
// That makes this group the one whose failures would be silent in the field: a report about variant
// 3 rendered as variant 11 is plausible data.
// ------------------------------------------------------------------------------------------------------------------------

static void test_keys(void) {
    printf("\n1  keys: [flavour:3][variant:4], and the words that resolve to one\n");

    CHECK(IOTDATA_NODE_VARIANT_KEY(IOTDATA_NODE_VARIANT_IDS, 0) == 0x00, "ids of variant 0 is 0x00");
    CHECK(IOTDATA_NODE_VARIANT_KEY(IOTDATA_NODE_VARIANT_IDS, 14) == 0x0E, "ids of variant 14 is 0x0E");
    CHECK(IOTDATA_NODE_VARIANT_KEY(IOTDATA_NODE_VARIANT_LABELS, 3) == 0x13, "labels of variant 3 is 0x13");
    CHECK(IOTDATA_NODE_VARIANT_KEY(IOTDATA_NODE_VARIANT_NAME, 14) == 0x2E, "name of variant 14 is 0x2E");
    CHECK(IOTDATA_NODE_VARIANT_KEY(IOTDATA_NODE_VARIANT_NAME, IOTDATA_NODE_VARIANT_INDEX_ALL) == 0x2F, "and of every variant is 0x2F");

    /* AND BACK OUT AGAIN, which is the half that a renderer depends on */
    CHECK(iotdata_node_variant_key_flavour(0x13) == IOTDATA_NODE_VARIANT_LABELS, "the flavour comes back out");
    CHECK(iotdata_node_variant_key_index(0x13) == 3, "and so does the index");
    CHECK(iotdata_node_variant_key_flavour(0x00) == IOTDATA_NODE_VARIANT_IDS, "ids is flavour 0, which is a BASE and not a bit position");
    CHECK(iotdata_node_variant_key_index(0x2E) == 14, "index 14 survives the top bits");

    /* THE IMPLEMENTER'S HIGH BIT TRAVELS WITH THE FLAVOUR, not with the index: a vendor gets the
       same split again in 0x80..0xFF, so 0x93 is "vendor flavour 0x90, variant 3". If the mask
       dropped bit 7 the two halves would collide at 0x13. */
    CHECK(iotdata_node_variant_key_flavour(0x93) == 0x90, "a proprietary flavour keeps its high bit");
    CHECK(iotdata_node_variant_key_index(0x93) == 3, "and does not disturb the index");
    CHECK(iotdata_node_variant_key_flavour(0x93) != iotdata_node_variant_key_flavour(0x13), "so a vendor flavour never collides with a system one");

    /* THE WILDCARD, which is free because the protocol already excludes variant 15 */
    CHECK(IOTDATA_VARIANT_MAX == 14, "variants are 0..14, which is what makes index 15 available");
    CHECK(iotdata_node_variant_key_is_all(0x0F), "0x0F is every variant's ids");
    CHECK(iotdata_node_variant_key_is_all(0x1F), "0x1F every variant's labels");
    CHECK(iotdata_node_variant_key_is_all(0x8F), "and a vendor flavour gets a wildcard too");
    CHECK(!iotdata_node_variant_key_is_all(0x0E), "while 14 is a real variant and not one");
    CHECK(!iotdata_node_variant_key_is_all(0x00), "and 0 certainly is not");

    /* NAMES AND WIDTHS, which the table answers by FLAVOUR: the index is a number a renderer
       prints, so every variant of one flavour shares a name. */
    CHECK(streq(iotdata_node_tlv_key_name(IOTDATA_NODE_TLV_VARIANT, 0x00), "fields"), "key 0x00 is named for its flavour");
    CHECK(streq(iotdata_node_tlv_key_name(IOTDATA_NODE_TLV_VARIANT, 0x07), "fields"), "and so is 0x07: the index does not change the name");
    CHECK(streq(iotdata_node_tlv_key_name(IOTDATA_NODE_TLV_VARIANT, 0x0F), "fields"), "including the wildcard, which is the row's own key");
    CHECK(streq(iotdata_node_tlv_key_name(IOTDATA_NODE_TLV_VARIANT, 0x13), "labels"), "0x13 is labels");
    CHECK(streq(iotdata_node_tlv_key_name(IOTDATA_NODE_TLV_VARIANT, 0x2E), "name"), "0x2E is name");
    CHECK(iotdata_node_tlv_key_name(IOTDATA_NODE_TLV_VARIANT, 0x30) == NULL, "a flavour nothing defines has no name rather than a guess");
    CHECK(iotdata_node_tlv_key_name(IOTDATA_NODE_TLV_VARIANT, 0x93) == NULL, "and a proprietary one is the implementer's to name, not ours");
    CHECK(iotdata_node_tlv_key_width(IOTDATA_NODE_TLV_VARIANT, 0x13) == IOTDATA_NODE_WIDTH_VARIABLE, "every VARIANT value is variable-width");

    /* THE WORD GRAMMAR. A bare flavour word is the WILDCARD -- which is the useful meaning, and the
       reason the keydef rows are keyed at flavour|ALL. Keyed at the base, `labels` would have
       resolved to 0x10 and quietly asked about one variant out of nine. */
    CHECK(iotdata_node_tlv_key_from_name(IOTDATA_NODE_TLV_VARIANT, "fields") == 0x0F, "`fields` is every variant's ids");
    CHECK(iotdata_node_tlv_key_from_name(IOTDATA_NODE_TLV_VARIANT, "labels") == 0x1F, "`labels` every variant's labels");
    CHECK(iotdata_node_tlv_key_from_name(IOTDATA_NODE_TLV_VARIANT, "name") == 0x2F, "`name` every variant's name");
    CHECK(iotdata_node_tlv_key_from_name(IOTDATA_NODE_TLV_VARIANT, "fields:0") == 0x00, "and `fields:0` is variant 0 alone -- NOT the same question as `fields`");
    CHECK(iotdata_node_tlv_key_from_name(IOTDATA_NODE_TLV_VARIANT, "labels:3") == 0x13, "`labels:3` is one flavour of one variant");
    CHECK(iotdata_node_tlv_key_from_name(IOTDATA_NODE_TLV_VARIANT, "name:14") == 0x2E, "up to variant 14");
    /* THE REFUSALS, each for its own reason */
    CHECK(iotdata_node_tlv_key_from_name(IOTDATA_NODE_TLV_VARIANT, "fields:15") < 0, "15 is refused: it IS the wildcard, and the bare word already says it");
    CHECK(iotdata_node_tlv_key_from_name(IOTDATA_NODE_TLV_VARIANT, "fields:23") < 0, "23 is refused rather than masked down to variant 7");
    CHECK(iotdata_node_tlv_key_from_name(IOTDATA_NODE_TLV_VARIANT, "fields:255") < 0, "and 255 rather than wrapping to 15");
    CHECK(iotdata_node_tlv_key_from_name(IOTDATA_NODE_TLV_VARIANT, "fields:") < 0, "a colon with nothing after it is not a question");
    CHECK(iotdata_node_tlv_key_from_name(IOTDATA_NODE_TLV_VARIANT, "fields:x") < 0, "nor one with a non-digit");
    CHECK(iotdata_node_tlv_key_from_name(IOTDATA_NODE_TLV_VARIANT, "fields:3x") < 0, "nor one with a digit AND a non-digit");
    CHECK(iotdata_node_tlv_key_from_name(IOTDATA_NODE_TLV_VARIANT, ":3") < 0, "nor an index with no flavour");
    CHECK(iotdata_node_tlv_key_from_name(IOTDATA_NODE_TLV_VARIANT, "field") < 0, "a prefix of a word is not the word");
    CHECK(iotdata_node_tlv_key_from_name(IOTDATA_NODE_TLV_VARIANT, "fieldsx") < 0, "nor is the word with something appended");
    CHECK(iotdata_node_tlv_key_from_name(IOTDATA_NODE_TLV_VARIANT, "names") < 0, "the RETIRED `names` is refused rather than resolving to something else");
    CHECK(iotdata_node_tlv_key_from_name(IOTDATA_NODE_TLV_VARIANT, "variant") < 0, "and so is the retired `variant`");
    CHECK(iotdata_node_tlv_key_from_name(IOTDATA_NODE_TLV_VARIANT, "serial") < 0, "and another subject's word");
    CHECK(iotdata_node_tlv_key_from_name(IOTDATA_NODE_TLV_VARIANT, "") < 0, "and the empty word");
}

// ------------------------------------------------------------------------------------------------------------------------
// 2  IDS: the flavour a decoder cannot work without
//
// POSITIONAL, and that is the whole contract: index N is presence slot N. An id read one place out
// is a plausible field of the wrong quantity, which no downstream check would catch.
// ------------------------------------------------------------------------------------------------------------------------

static void test_ids(void) {
    printf("\n2  ids: positional, big-endian, and with no variant byte in front\n");

    const iotdata_variant_def_t *const def = iotdata_get_variant(0);
    CHECK(def != NULL, "variant 0 is defined in this build");
    if (def == NULL)
        return;
    const size_t slots = iotdata_node_variant_slots(def->num_pres_bytes);
    const size_t stated = iotdata_node_variant_stated_slots(def);
    CHECK(slots > 0 && slots <= IOTDATA_MAX_DATA_FIELDS, "the slot count comes off the presence geometry");
    CHECK(stated <= slots, "and trailing empty slots are trimmed out of it");

    uint8_t v[256];
    const size_t n = iotdata_node_variant_encode_ids(def, v, sizeof(v));
    CHECK(n == stated * 2u, "the length is exactly two bytes a stated slot -- no prefix, no padding");
    CHECK(iotdata_node_variant_ids_count(v, n) == stated, "and reads back as that many slots");

    for (size_t i = 0; i < slots; i++)
        CHECK(iotdata_node_variant_field_at(v, n, i) == iotdata_node_variant_field_id(def->fields[i].type), "every slot is the field the build put there");
    CHECK(iotdata_node_variant_field_at(v, n, slots) == IOTDATA_NODE_VARIANT_FIELD_NONE, "the slot after the last is NONE, which is what makes trimming safe");
    CHECK(iotdata_node_variant_field_at(v, n, slots + 99u) == IOTDATA_NODE_VARIANT_FIELD_NONE, "and so is one far past it");

    /* SLOT 0 AT BYTE 0, which is the one off-by-one this re-key could have introduced: the value
       used to begin with the variant number, so every slot sat two bytes later than it does now. */
    if (n >= 2) {
        const uint16_t first = iotdata_node_variant_field_at(v, n, 0);
        CHECK(v[0] == (uint8_t)(first >> 8), "slot 0's high byte is at byte 0");
        CHECK(v[1] == (uint8_t)first, "and its low byte at byte 1");
    }

    /* MALFORMED AND BOUNDARY */
    const uint8_t odd[] = { 0x00, 0x01, 0x02 };
    CHECK(iotdata_node_variant_ids_count(odd, sizeof(odd)) == 0, "an odd length cannot be an array of u16");
    CHECK(iotdata_node_variant_ids_count(v, 0) == 0, "and an empty value states no slots");
    CHECK(iotdata_node_variant_field_at(odd, sizeof(odd), 0) == IOTDATA_NODE_VARIANT_FIELD_NONE, "so nothing is read out of it");
    CHECK(iotdata_node_variant_encode_ids(def, v, 0) == 0, "no room at all is no value");
    if (stated > 1)
        CHECK(iotdata_node_variant_encode_ids(def, v, stated * 2u - 1u) == 0, "and one byte short is no value either: ids are NOT dropped from the tail");
    CHECK(iotdata_node_variant_encode_ids(def, v, stated * 2u) == stated * 2u, "exactly enough room is enough");

    /* THE IDS MUST BE GLOBAL IDENTIFIERS, not this build's dense enum: an enum ordinal is a handle
       inside one program and shifts the moment another field is enabled. */
    CHECK(iotdata_node_variant_field_id((iotdata_field_type_t)IOTDATA_NODE_VARIANT_FIELD_PROPRIETARY) == IOTDATA_NODE_VARIANT_FIELD_NONE, "the implementer's half is not an id this header mints");
    CHECK(iotdata_node_variant_field_id((iotdata_field_type_t)0xFFFF) == IOTDATA_NODE_VARIANT_FIELD_NONE, "nor is a type from nowhere");
}

// ------------------------------------------------------------------------------------------------------------------------
// 3  LABELS: advisory text, one per slot, and the only value that can overflow a frame alone
// ------------------------------------------------------------------------------------------------------------------------

static void test_labels(void) {
    printf("\n3  labels: one per slot, index 0 is SLOT 0, and the tail may be dropped\n");

    const iotdata_variant_def_t *const def = iotdata_get_variant(0);
    if (def == NULL)
        return;
    const size_t stated = iotdata_node_variant_stated_slots(def);
    uint8_t v[512];
    const size_t n = iotdata_node_variant_encode_labels(def, v, sizeof(v));
    CHECK(n > 0, "the labels encode");

    /* THE REINDEX. Index 0 used to be the VARIANT's name, with slot i at i+1; the variant's name
       moved to a key of its own, so index i is slot i. A caller still adding one would read slot
       1's label as slot 0's -- a wrong answer no compiler can catch, which is why this is asserted
       for every slot rather than spot-checked. */
    for (size_t i = 0; i < stated; i++) {
        const char *const got = iotdata_node_variant_name_at(v, n, i);
        const char *const want = (def->fields[i].label != NULL) ? def->fields[i].label : "";
        CHECK(streq(got, want), "index i is slot i's label, with no variant name in front of it");
    }
    CHECK(iotdata_node_variant_name_at(v, n, stated) == NULL, "and one past the last is not stated");
    CHECK(iotdata_node_variant_name_at(v, n, stated + 99u) == NULL, "nor is one far past it");
    CHECK(v[n - 1u] == '\0', "the value ends with a terminator, so the last label is a usable C string");

    /* THE TAIL-DROP, which is documented behaviour and not a bug: labels are advisory, so a reader
       takes an absent one as "not stated" rather than as a malformed value. */
    const size_t first = strlen((def->fields[0].label != NULL) ? def->fields[0].label : "") + 1u;
    CHECK(iotdata_node_variant_encode_labels(def, v, first) == first, "the first label alone still encodes");
    CHECK(iotdata_node_variant_name_at(v, first, 0) != NULL, "and reads back");
    CHECK(iotdata_node_variant_name_at(v, first, 1) == NULL, "while the rest are simply absent");
    CHECK(iotdata_node_variant_encode_labels(def, v, first - 1u) == 0, "a value with room for not even the first is no value");
    CHECK(iotdata_node_variant_encode_labels(def, v, 0) == 0, "and no room at all is no value");

    /* AN UNTERMINATED VALUE IS MALFORMED RATHER THAN READ PAST, which is the one way a crafted
       frame could have walked off the end of a buffer. */
    const uint8_t bad[] = { 'a', 'b', 'c' };
    CHECK(iotdata_node_variant_name_at(bad, sizeof(bad), 0) == NULL, "an unterminated string is not returned");
    const uint8_t half[] = { 'a', '\0', 'b' };
    CHECK(streq(iotdata_node_variant_name_at(half, sizeof(half), 0), "a"), "a terminated one before it still reads");
    CHECK(iotdata_node_variant_name_at(half, sizeof(half), 1) == NULL, "and the unterminated one after it does not");
}

// ------------------------------------------------------------------------------------------------------------------------
// 4  NAME: the variant's own, which is the cheapest useful question and used to be unaskable alone
// ------------------------------------------------------------------------------------------------------------------------

static void test_name(void) {
    printf("\n4  name: a key of its own, so it can be asked for without the text\n");

    const iotdata_variant_def_t *const def = iotdata_get_variant(0);
    if (def == NULL)
        return;
    uint8_t v[256];
    const char *const want = (def->name != NULL) ? def->name : "";
    const size_t n = iotdata_node_variant_encode_name(def, v, sizeof(v));
    CHECK(n == strlen(want) + 1u, "the length is the name and its terminator");
    CHECK(streq(iotdata_node_variant_name_at(v, n, 0), want), "and it reads back as itself");
    CHECK(iotdata_node_variant_name_at(v, n, 1) == NULL, "there is exactly one name in a NAME value");
    CHECK(v[n - 1u] == '\0', "NUL-terminated, so a decoder can use it in place");

    CHECK(iotdata_node_variant_encode_name(def, v, 0) == 0, "no room, no name");
    CHECK(iotdata_node_variant_encode_name(def, v, strlen(want)) == 0, "and room for the text but not the terminator is no name: it would not be a string");
    CHECK(iotdata_node_variant_encode_name(def, v, strlen(want) + 1u) == strlen(want) + 1u, "exactly enough is enough");

    /* A VARIANT IS SMALLER TO NAME THAN TO LABEL, which is the entire reason this flavour was
       split out: before it, "what do you call your variants" cost the whole label payload. */
    uint8_t l[512];
    const size_t ln = iotdata_node_variant_encode_labels(def, l, sizeof(l));
    CHECK(n < ln, "and a name costs a fraction of the labels, which is why it is worth its own key");
}

// ------------------------------------------------------------------------------------------------------------------------
// 5  SELECTION: what a request admits
//
// THE EMPTY SELECTION IS EVERYTHING, which it was NOT before 2026-12-03 -- VARIANT was this
// protocol's one documented exception and answered with ids alone. Both halves are asserted, since
// the old behaviour is a subset of the new one and so cannot be told apart by a test of the new.
// ------------------------------------------------------------------------------------------------------------------------

static void test_selection(void) {
    printf("\n5  selection: empty means everything, and a wildcard does not cross flavours\n");

    CHECK(iotdata_node_variant_selected(NULL, 0, IOTDATA_NODE_VARIANT_IDS, 0), "empty: ids");
    CHECK(iotdata_node_variant_selected(NULL, 0, IOTDATA_NODE_VARIANT_LABELS, 7), "empty: labels too, which it did NOT admit before");
    CHECK(iotdata_node_variant_selected(NULL, 0, IOTDATA_NODE_VARIANT_NAME, 14), "empty: and names");

    const uint8_t one[] = { 0x03 };
    CHECK(iotdata_node_variant_selected(one, 1, IOTDATA_NODE_VARIANT_IDS, 3), "0x03 wants variant 3's ids");
    CHECK(!iotdata_node_variant_selected(one, 1, IOTDATA_NODE_VARIANT_IDS, 4), "and not variant 4's");
    CHECK(!iotdata_node_variant_selected(one, 1, IOTDATA_NODE_VARIANT_IDS, 0), "nor variant 0's, which is the index a flavour base would have meant");
    CHECK(!iotdata_node_variant_selected(one, 1, IOTDATA_NODE_VARIANT_LABELS, 3), "nor the same variant's labels");

    const uint8_t all_labels[] = { 0x1F };
    CHECK(iotdata_node_variant_selected(all_labels, 1, IOTDATA_NODE_VARIANT_LABELS, 0), "0x1F wants variant 0's labels");
    CHECK(iotdata_node_variant_selected(all_labels, 1, IOTDATA_NODE_VARIANT_LABELS, 14), "and variant 14's: every means every");
    CHECK(!iotdata_node_variant_selected(all_labels, 1, IOTDATA_NODE_VARIANT_IDS, 0), "and NOT the ids: a wildcard spans variants, never flavours");
    CHECK(!iotdata_node_variant_selected(all_labels, 1, IOTDATA_NODE_VARIANT_NAME, 0), "nor the names");

    const uint8_t two[] = { 0x03, 0x13 };
    CHECK(iotdata_node_variant_selected(two, 2, IOTDATA_NODE_VARIANT_IDS, 3), "a list admits each of its keys");
    CHECK(iotdata_node_variant_selected(two, 2, IOTDATA_NODE_VARIANT_LABELS, 3), "both of them");
    CHECK(!iotdata_node_variant_selected(two, 2, IOTDATA_NODE_VARIANT_NAME, 3), "and nothing it does not name");

    const uint8_t vendor[] = { 0x93 };
    CHECK(iotdata_node_variant_selected(vendor, 1, 0x90, 3), "a proprietary flavour selects by the same rule");
    CHECK(!iotdata_node_variant_selected(vendor, 1, IOTDATA_NODE_VARIANT_LABELS, 3), "and does not collide with the system flavour at the same index");
}

// ------------------------------------------------------------------------------------------------------------------------
// 6  BUILDER: the kvr on the wire, and PAGING driven to completion
//
// THIS IS THE GROUP THAT EXISTS BECAUSE OF PARTIAL. VARIANT is the first subject whose default
// answer does not fit one frame, and until 2026-12-03 no report path on any node had ever sent a
// second chunk. The loop below is the one iotdata_node_partial.h prescribes, and the assertion is
// the one a receiver actually has to be able to make: nothing missing, nothing twice.
// ------------------------------------------------------------------------------------------------------------------------

static void test_builder(void) {
    printf("\n6  builder: the wire form, and a suite that pages\n");

    const uint8_t nvar = produced();
    CHECK(nvar > 0, "this build produces at least one variant");
    printf("     this build produces %u variant(s)\n", (unsigned)nvar);

    uint8_t buf[IOTDATA_TLV_VALUE_MAX];
    size_t cur;
    uint8_t key, vlen;
    const uint8_t *val;

    /* NARROWED: one flavour of every variant, which must be one frame and only that flavour */
    {
        const uint8_t sel[] = { IOTDATA_NODE_VARIANT_KEY(IOTDATA_NODE_VARIANT_IDS, IOTDATA_NODE_VARIANT_INDEX_ALL) };
        iotdata_node_partial_t p = { 0 };
        const int len = iotdata_node_variant_encode(buf, sizeof(buf), sel, 1, &p, produces_all());
        CHECK(len > 0, "0x0F is answered");
        CHECK(p.total == nvar, "its total is one pair per produced variant");
        CHECK(!p.more, "and the ids of every variant fit one frame");
        uint8_t seen = 0;
        bool strayed = false;
        cur = 0;
        while (iotdata_kvr_next(buf, (uint8_t)len, &cur, &key, &val, &vlen)) {
            seen++;
            if (iotdata_node_variant_key_flavour(key) != IOTDATA_NODE_VARIANT_IDS)
                strayed = true;
            if (iotdata_node_variant_key_is_all(key))
                strayed = true;
        }
        CHECK(seen == nvar, "with one pair per variant");
        CHECK(!strayed, "every one an IDS key naming a CONCRETE variant -- the wildcard is a question, never an answer");
    }

    /* ONE VARIANT, ONE FLAVOUR: the question the re-key was done for */
    {
        const uint8_t sel[] = { IOTDATA_NODE_VARIANT_KEY(IOTDATA_NODE_VARIANT_NAME, 0) };
        iotdata_node_partial_t p = { 0 };
        const int len = iotdata_node_variant_encode(buf, sizeof(buf), sel, 1, &p, produces_all());
        CHECK(len > 0 && p.total == 1u && !p.more, "0x20 is one pair and one frame");
        cur = 0;
        CHECK(iotdata_kvr_next(buf, (uint8_t)len, &cur, &key, &val, &vlen) && key == IOTDATA_NODE_VARIANT_KEY(IOTDATA_NODE_VARIANT_NAME, 0), "and it is variant 0's name");
        CHECK(!iotdata_kvr_next(buf, (uint8_t)len, &cur, &key, &val, &vlen), "and nothing else at all");
    }

    /* A SELECTION NOTHING MATCHES IS AN EMPTY REPORT, NOT A FAILURE: "I produce no such variant" is
       an answer, and a node must not refuse a question it understood. */
    {
        const uint8_t sel[] = { IOTDATA_NODE_VARIANT_KEY(IOTDATA_NODE_VARIANT_IDS, 14) };
        iotdata_node_partial_t p = { 0 };
        const int len = iotdata_node_variant_encode(buf, sizeof(buf), sel, 1, &p, produces_all());
        if (iotdata_get_variant(14) == NULL) {
            CHECK(len == 0, "a variant this node does not produce answers EMPTY rather than failing");
            CHECK(p.total == 0u && !p.more, "with nothing owed");
        }
    }

    /* AND THE WHOLE SUITE, PAGED TO COMPLETION. Every (variant, flavour) exactly once across the
       frames, which is the claim PARTIAL exists to let a receiver verify. */
    {
        uint8_t seen[256];
        memset(seen, 0, sizeof(seen));
        iotdata_node_partial_t p = { 0 };
        unsigned frames = 0, pairs = 0;
        uint8_t total_first = 0;
        bool total_steady = true, dupes = false, wildcard = false, index_walks = true;
        uint16_t id_first = 0;
        bool id_steady = true;
        uint8_t expect_index = 0;
        /* BEGIN BEFORE THE BUILD, NEVER AFTER, which is the order every real path uses and which
           this loop got wrong first time round -- worth recording, because the symptom was not a
           crash but a believable wrong answer. begin() CLEARS `more`, so calling it after the
           encoder has run destroys the builder's verdict: `sent()` then takes the final-chunk
           branch, resets the cursor, and the walk ends after one frame reporting 8 pairs of 27 as
           though the suite were that size. Four assertions failed and every one of them pointed at
           the builder. See the lifecycle group in test_node_partial.c, which now pins this. */
        do {
            iotdata_node_partial_begin(&p, 0x1234u);
            const int len = iotdata_node_variant_encode(buf, sizeof(buf), NULL, 0, &p, produces_all());
            CHECK(len > 0, "every chunk of the suite is a value");
            if (len <= 0)
                break;
            if (frames == 0) {
                total_first = p.total;
                id_first = p.id;
            } else {
                if (p.total != total_first)
                    total_steady = false;
                if (p.id != id_first)
                    id_steady = false;
            }
            if (p.index != expect_index)
                index_walks = false;
            expect_index = (uint8_t)(expect_index + p.chunk);
            frames++;
            cur = 0;
            while (iotdata_kvr_next(buf, (uint8_t)len, &cur, &key, &val, &vlen)) {
                pairs++;
                if (seen[key])
                    dupes = true;
                seen[key] = 1;
                if (iotdata_node_variant_key_is_all(key))
                    wildcard = true;
            }
            iotdata_node_partial_sent(&p);
        } while (p.more && frames < 32u);

        printf("     the suite paged in %u frame(s), %u pair(s)\n", frames, pairs);
        /* WHICH BUILD THIS IS, DECIDED FROM THE COUNT AND NOT FROM A LITERAL. The nine-variant
           weather_station suite is 27 pairs and cannot fit one 246-byte value; the library's single
           built-in map is 3 pairs and must not page at all. Asserting "frames > 1" unconditionally
           would fail the single-map build, and asserting nothing would make the two builds two runs
           of one test -- which is exactly the hole `-DIOTDATA_DIAGNOSTICS` left in another suite. */
        if (nvar >= 4u)
            CHECK(frames > 1u, "the default answer does NOT fit one frame -- which is what makes PARTIAL reachable at all");
        else
            CHECK(frames == 1u, "a small suite fits one frame, so nothing is marked partial -- the other half of the contract");
        CHECK(pairs == (unsigned)total_first, "and the pairs delivered are exactly the total the first chunk promised");
        CHECK(pairs == (unsigned)nvar * 3u, "which is three flavours per produced variant");
        CHECK(total_steady, "every chunk states the SAME total, so a receiver can tell when it has them all");
        CHECK(id_steady, "and the same id, so the chunks are one report rather than several attempts at one");
        CHECK(index_walks, "and each chunk's index is the running count of the ones before it");
        CHECK(!dupes, "no pair arrives twice");
        CHECK(!wildcard, "and index 15 appears in no chunk");
        CHECK(!p.more, "the walk ended because the suite ended, not because the loop gave up");
        CHECK(p.cursor == 0u, "and the cursor reset, so a later request starts the suite again");

        /* EVERY PAIR THE SELECTION OWED, by key */
        unsigned missing = 0;
        for (uint8_t v = 0; v <= IOTDATA_VARIANT_MAX; v++) {
            if (iotdata_get_variant(v) == NULL)
                continue;
            if (!seen[IOTDATA_NODE_VARIANT_KEY(IOTDATA_NODE_VARIANT_IDS, v)])
                missing++;
            if (!seen[IOTDATA_NODE_VARIANT_KEY(IOTDATA_NODE_VARIANT_LABELS, v)])
                missing++;
            if (!seen[IOTDATA_NODE_VARIANT_KEY(IOTDATA_NODE_VARIANT_NAME, v)])
                missing++;
        }
        CHECK(missing == 0u, "and the UNION of the chunks is the whole suite: every flavour of every produced variant");
    }

    /* A FRAME WITH NO ROOM OWES EVERYTHING AND DELIVERS NOTHING, rather than emitting a chunk that
       claims progress it did not make. */
    {
        iotdata_node_partial_t p = { 0 };
        uint8_t tiny[4];
        const int len = iotdata_node_variant_encode(tiny, sizeof(tiny), NULL, 0, &p, produces_all());
        CHECK(len == 0, "a buffer too small for one pair carries none");
        CHECK(p.more, "and says there is more");
        CHECK(p.chunk == 0u, "having packed nothing");
    }
}

// ------------------------------------------------------------------------------------------------------------------------
// 8  PRODUCED: what a node ORIGINATES, which is not what its build COMPILED
//
// ADDED 2026-12-03, AND IT IS A BUG FIX WITH A TEST, not a test of new code. The builder used to
// report every map the build held, so a sensor that compiles the nine-variant suite in order to
// DECODE its neighbours advertised NINE variants and produced ONE. A decoder is entitled to act on
// that -- it is a wrong answer, not a generous one -- and the relay had been given a one-map BUILD
// to work around it, narrowing what it could decode to fix what it reported.
//
// TWO NARROWINGS NOW COMPOSE, exactly as STATUS's scope and keys do: `produced` is the node's own
// and the SELECTION is the requester's, and a pair must pass both.
// ------------------------------------------------------------------------------------------------------------------------

static void test_produced(void) {
    printf("\n8  produced: holding a map is not originating its telemetry\n");
    uint8_t buf[IOTDATA_TLV_VALUE_MAX];
    size_t cur;
    uint8_t key, vlen;
    const uint8_t *val;

    /* NOTHING AT ALL. This is a gateway, and it is the case iotdata_node_variant_encode_none() used
       to be: an EMPTY value, which is an answer, not a refusal and not an error. */
    {
        iotdata_node_partial_t p = { 0 };
        CHECK(iotdata_node_variant_encode(buf, sizeof(buf), NULL, 0, &p, IOTDATA_NODE_VARIANT_PRODUCES_NONE) == 0, "a node that originates nothing answers EMPTY");
        CHECK(p.total == 0u && !p.more, "owing nothing, so nothing is marked partial");
    }

    /* ONE VARIANT, WHICH IS WHAT EVERY REAL SENSOR AND THE RELAY NOW DECLARE. The build still holds
       the whole suite; the report must name exactly the one bit. */
    {
        iotdata_node_partial_t p = { 0 };
        const int len = iotdata_node_variant_encode(buf, sizeof(buf), NULL, 0, &p, IOTDATA_NODE_VARIANT_BIT(0));
        CHECK(len > 0, "a node that originates variant 0 answers");
        CHECK(p.total == 3u, "with three pairs -- one variant, three flavours -- and NOT three per compiled map");
        CHECK(!p.more, "which fits one frame, so nothing pages");
        unsigned other = 0;
        cur = 0;
        while (iotdata_kvr_next(buf, (uint8_t)len, &cur, &key, &val, &vlen))
            if (iotdata_node_variant_key_index(key) != 0)
                other++;
        CHECK(other == 0, "and every pair is variant 0's: a map the build holds but does not originate is for DECODING, and is not reported");
    }

    /* A BIT FOR A VARIANT THIS BUILD DOES NOT COMPILE claims something it cannot describe, and the
       answer is EMPTY rather than invented -- `iotdata_get_variant()` still gates. A node whose
       declared mask and compiled suite disagree is misconfigured, and silence is the honest result. */
    {
        iotdata_node_partial_t p = { 0 };
        CHECK(iotdata_node_variant_encode(buf, sizeof(buf), NULL, 0, &p, IOTDATA_NODE_VARIANT_BIT(14)) == 0, "claiming a variant the build does not compile reports NOTHING rather than inventing it");
    }

    /* THE TWO NARROWINGS COMPOSE, and neither one alone decides. */
    if (produced() > 1u) {
        const uint8_t sel_v0[] = { IOTDATA_NODE_VARIANT_KEY(IOTDATA_NODE_VARIANT_IDS, 0) };
        iotdata_node_partial_t p = { 0 };
        /* asked for variant 0's ids, but this node originates variant 1 => nothing */
        CHECK(iotdata_node_variant_encode(buf, sizeof(buf), sel_v0, 1, &p, IOTDATA_NODE_VARIANT_BIT(1)) == 0, "a request for a variant this node does not originate is answered EMPTY, even though the build can decode it");
        /* asked for variant 0's ids, and this node originates variant 0 => exactly that pair */
        const int len = iotdata_node_variant_encode(buf, sizeof(buf), sel_v0, 1, &p, IOTDATA_NODE_VARIANT_BIT(0));
        CHECK(len > 0 && p.total == 1u, "while the same request to the node that DOES originate it is one pair");
        cur = 0;
        CHECK(iotdata_kvr_next(buf, (uint8_t)len, &cur, &key, &val, &vlen) && key == IOTDATA_NODE_VARIANT_KEY(IOTDATA_NODE_VARIANT_IDS, 0), "and it is the pair that was asked for");
    }

    /* THE MASK MACRO ITSELF, because an off-by-one here silently reports the wrong variant */
    CHECK(IOTDATA_NODE_VARIANT_BIT(0) == 0x0001u, "bit 0 is variant 0");
    CHECK(IOTDATA_NODE_VARIANT_BIT(14) == 0x4000u, "bit 14 is variant 14, the highest a node may produce");
    CHECK(IOTDATA_NODE_VARIANT_PRODUCES(IOTDATA_NODE_VARIANT_BIT(3), 3), "a mask contains the variant it was built from");
    CHECK(!IOTDATA_NODE_VARIANT_PRODUCES(IOTDATA_NODE_VARIANT_BIT(3), 4), "and not its neighbour");
    CHECK(!IOTDATA_NODE_VARIANT_PRODUCES(IOTDATA_NODE_VARIANT_PRODUCES_NONE, 0), "and NONE contains nothing at all");
}

// ------------------------------------------------------------------------------------------------------------------------
// 9  NULL: every pointer, on every function that takes one
//
// A guard that returns a plausible wrong answer ships; one that faults does not. So each case
// asserts the RETURN CONTRACT and not merely the absence of a crash.
// ------------------------------------------------------------------------------------------------------------------------

static void test_null(void) {
    printf("\n9  null: every pointer, and what the answer should be\n");

    uint8_t buf[64];
    const iotdata_variant_def_t *const def = iotdata_get_variant(0);

    CHECK(iotdata_node_variant_encode_ids(NULL, buf, sizeof(buf)) == 0, "encode_ids(def=NULL) is no value");
    CHECK(iotdata_node_variant_encode_ids(def, NULL, sizeof(buf)) == 0, "encode_ids(buf=NULL) is no value");
    CHECK(iotdata_node_variant_encode_labels(NULL, buf, sizeof(buf)) == 0, "encode_labels(def=NULL) is no value");
    CHECK(iotdata_node_variant_encode_labels(def, NULL, sizeof(buf)) == 0, "encode_labels(buf=NULL) is no value");
    CHECK(iotdata_node_variant_encode_name(NULL, buf, sizeof(buf)) == 0, "encode_name(def=NULL) is no value");
    CHECK(iotdata_node_variant_encode_name(def, NULL, sizeof(buf)) == 0, "encode_name(buf=NULL) is no value");

    CHECK(iotdata_node_variant_stated_slots(NULL) == 0, "stated_slots(NULL) is none");
    CHECK(iotdata_node_variant_slots(0) == 0, "and a definition with no presence bytes addresses no slots");

    CHECK(iotdata_node_variant_ids_count(NULL, 8) == 0, "ids_count(NULL) is none");
    CHECK(iotdata_node_variant_field_at(NULL, 8, 0) == IOTDATA_NODE_VARIANT_FIELD_NONE, "field_at(NULL) is NONE");
    CHECK(iotdata_node_variant_name_at(NULL, 8, 0) == NULL, "name_at(NULL) is not stated");

    /* THE SELECTION IS A POINTER AND A LENGTH, and NULL-with-a-length must not read it: a caller
       that computed a length from one place and a pointer from another is the realistic way here. */
    CHECK(iotdata_node_variant_selected(NULL, 4, IOTDATA_NODE_VARIANT_IDS, 0), "selected(NULL, len>0) treats it as no selection -- everything, not a read");

    /* THE BUILDER's own pointers. A NULL partial is legal and documented: it is how a caller says
       "one frame, do not tell me what is left". */
    iotdata_node_partial_t p = { 0 };
    CHECK(iotdata_node_variant_encode(NULL, sizeof(buf), NULL, 0, &p, produces_all()) == -1, "encode(buf=NULL) refuses");
    CHECK(iotdata_node_variant_encode(buf, 0, NULL, 0, &p, produces_all()) == -1, "encode(size=0) refuses");
    CHECK(iotdata_node_variant_encode(buf, sizeof(buf), NULL, 0, NULL, produces_all()) >= 0, "and a NULL partial is a legal caller: one frame, no bookkeeping");
    /* encode_none() IS GONE -- it was `produced = 0`, and a gateway now makes the same call every
       other node makes. The empty report is still a value of length 0, which is an ANSWER. */
    CHECK(iotdata_node_variant_encode(buf, sizeof(buf), NULL, 0, NULL, IOTDATA_NODE_VARIANT_PRODUCES_NONE) == 0, "a node that originates nothing answers with a value of length 0, which is an ANSWER and not a refusal");
    CHECK(iotdata_node_variant_encode(NULL, sizeof(buf), NULL, 0, NULL, IOTDATA_NODE_VARIANT_PRODUCES_NONE) == -1, "and a NULL buffer still refuses");
}

int main(void) {
    printf("iotdata_node_variant: what a node produces, and the first TLV that pages\n");
    test_keys();
    test_ids();
    test_labels();
    test_name();
    test_selection();
    test_builder();
    test_produced();
    test_null();
    printf(fails ? "\nFAILED (%d)\n" : "\nall ok\n", fails);
    return fails ? 1 : 0;
}
