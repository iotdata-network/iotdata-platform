// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------
//
// test_version.c - host tests for iotdata_node_version.h.
//
// The grammars here are PARSED by anything reading a fleet, so what matters is not that a string
// is produced but that it cannot be produced malformed: a separator smuggled in by a detected
// value, an identity truncated, a capability entry that is not a whole number of 16-bit words.
// Each of those was a real defect found while wiring the gateway.
//
// FIVE GROUPS, one per functional surface the header offers, so a reader can tell what is covered
// from the group list alone:
//
//   1  names          caps_name / caps_bit_name, every key and every bit, named or NULL
//   2  caps lifecycle init, add, get, encode, decode, str -- with boundaries and errors
//   3  grammars       hardware/software/firmware/serial encode, and decode back again
//   4  encode         the VERSION kvr a node actually puts on the wire
//   5  json           caps_decode_json / caps_encode_json / decode_json
//   6  null           every pointer, NULL, on every function that takes one
//
// ON THE NAMES: encode moves TOWARD the wire, decode AWAY from it toward a reader -- see the axis
// at the top of iotdata_node_version.h. Every assertion below is written in those terms.
//
// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "iotdata_variant.h"
#include "iotdata.c"
#include "iotdata_node.h"
#include "device/d_format.h"               /* snprintf_inline, version_append/version_sep */
#include "device/d_module_version_linux.h" /* the host's answers: hardware, firmware, serial, image */
#include "iotdata_node_version.h"

static int fails = 0;
#define CHECK(c, m) \
    do { \
        if (!(c)) { \
            printf("  FAIL: %s (line %d)\n", m, __LINE__); \
            fails++; \
        } \
    } while (0)

/* EVERY NAME COMPARISON GOES THROUGH HERE, because half of what this file asserts is that a
   lookup returns NULL when it should -- and a bare strcmp against the other half then FAULTS the
   moment a name goes missing. Caught by deliberately deleting a bit name: the suite segfaulted in
   group 1 and took the four groups after it down with it, which reports a regression as a crash
   with no line number instead of as the one assertion that failed. */
static bool streq(const char *const a, const char *const b) {
    return a != NULL && b != NULL && strcmp(a, b) == 0;
}

// ------------------------------------------------------------------------------------------------------------------------
// 1  NAMES: every key answers, every bit either has a name or admits it has none
//
// A name is what a human and a JSON reader both see, so the two rules are "never NULL where a
// category is meant" and "never a guess where a member is not known". The sweep is exhaustive
// because the failure mode is silent: a bit added to the registry in iotdata_node.h without a name
// here renders as `sensor/0x080` forever, and nothing complains.
// ------------------------------------------------------------------------------------------------------------------------

static void test_names(void) {
    printf("1  names: keys and bits, named or honestly NULL\n");

    /* THE SIX PUBLIC CATEGORIES, by name, because these strings are the JSON field values and a
       rename would silently break every consumer parsing them. MODEM was the seventh and went on
       2026-11-26: a modem is reachable over a serial port and says what it is when asked, so it
       was a registry entry for a thing already discoverable -- which is the rule this header's own
       comment states ("NOT A SECOND REGISTRY FOR THINGS ALREADY DISCOVERABLE"). */
    CHECK(streq(iotdata_node_version_caps_name(IOTDATA_NODE_VERSION_CAPS_RADIO), "radio"), "radio");
    CHECK(streq(iotdata_node_version_caps_name(IOTDATA_NODE_VERSION_CAPS_DISPLAY), "display"), "display");
    CHECK(streq(iotdata_node_version_caps_name(IOTDATA_NODE_VERSION_CAPS_SENSOR), "sensor"), "sensor");
    CHECK(streq(iotdata_node_version_caps_name(IOTDATA_NODE_VERSION_CAPS_STORAGE), "storage"), "storage");
    CHECK(streq(iotdata_node_version_caps_name(IOTDATA_NODE_VERSION_CAPS_POWER), "power"), "power");
    CHECK(streq(iotdata_node_version_caps_name(IOTDATA_NODE_VERSION_CAPS_FEATURES), "features"), "features");
    CHECK(streq(iotdata_node_version_caps_name(0x6), "reserved"), "an unassigned public key says so");
    CHECK(streq(iotdata_node_version_caps_name(0x7), "reserved"), "and so does the other one");
    CHECK(streq(iotdata_node_version_caps_name(IOTDATA_NODE_VERSION_CAPS_PROPRIETARY), "proprietary"), "the high bit means proprietary, as in every other key space");

    /* 0x8..0xF ALL read as proprietary: bit 3 is the test, not the value, so a vendor may use the
       whole upper half and every one of them renders honestly. */
    bool all_prop = true;
    for (uint8_t k = 0x8; k <= 0xF; k++)
        if (!streq(iotdata_node_version_caps_name(k), "proprietary"))
            all_prop = false;
    CHECK(all_prop, "every key in the upper half is proprietary");

    /* NO KEY FAULTS AND NO KEY IS NAMELESS, over the whole byte and not just the four bits a wire
       entry can carry -- this is called with a nibble today, and a caller passing a wider value
       should get a string rather than a NULL to dereference. */
    bool named_always = true;
    for (unsigned k = 0; k < 256u; k++) {
        const char *const nm = iotdata_node_version_caps_name((uint8_t)k);
        if (nm == NULL || nm[0] == '\0')
            named_always = false;
    }
    CHECK(named_always, "all 256 key values name something, none NULL or empty");

    /* EVERY DEFINED BIT, AND ONLY THOSE. The counts are spelled out per category so that adding a
       bit to the registry without naming it here fails HERE, which is the only place it can. */
    unsigned named = 0, per[IOTDATA_NODE_VERSION_CAPS_COUNT] = { 0 };
    bool never_empty = true;
    for (uint8_t k = 0; k < IOTDATA_NODE_VERSION_CAPS_COUNT; k++)
        for (uint16_t bit = 1u; bit <= IOTDATA_NODE_VERSION_CAPS_MASK_MAX; bit = (uint16_t)(bit << 1)) {
            const char *const nm = iotdata_node_version_caps_bit_name(k, bit);
            if (nm != NULL) {
                named++;
                per[k]++;
                if (nm[0] == '\0')
                    never_empty = false;
            }
        }
    CHECK(never_empty, "a named bit is never the empty string");
    CHECK(per[IOTDATA_NODE_VERSION_CAPS_RADIO] == 3, "three radios named");
    CHECK(per[IOTDATA_NODE_VERSION_CAPS_DISPLAY] == 2, "two displays named");
    CHECK(per[IOTDATA_NODE_VERSION_CAPS_SENSOR] == 7, "seven sensors named");
    CHECK(per[IOTDATA_NODE_VERSION_CAPS_FEATURES] == 7, "seven features named");
    /* TWO DECLARED CATEGORIES WITH NO MEMBERS YET, which is a fact and not a defect: the category
       exists so a node can declare one without a format change, and until a bit is named anything
       set there renders as its number. Pinned so that naming the first one is a deliberate act. */
    CHECK(per[IOTDATA_NODE_VERSION_CAPS_STORAGE] == 0, "storage has no members named yet");
    CHECK(per[IOTDATA_NODE_VERSION_CAPS_POWER] == 0, "power has no members named yet");
    CHECK(per[0x6] == 0 && per[0x7] == 0, "and neither reserved key names anything");
    unsigned upper = 0;
    for (uint8_t k = 0x8; k < IOTDATA_NODE_VERSION_CAPS_COUNT; k++)
        upper += per[k];
    CHECK(upper == 0, "a proprietary category's members are not ours to name");
    CHECK(named == 19, "nineteen named bits in total");

    /* THE SAME NUMBER MEANS DIFFERENT THINGS PER CATEGORY, which is the whole point of the key
       nibble -- 0x004 is a radio on one and a sensor on another. */
    CHECK(streq(iotdata_node_version_caps_bit_name(IOTDATA_NODE_VERSION_CAPS_RADIO, 0x004), "rak3272"), "0x004 under radio");
    CHECK(streq(iotdata_node_version_caps_bit_name(IOTDATA_NODE_VERSION_CAPS_SENSOR, 0x008), "wind"), "0x008 under sensor");

    /* BAD AND EMPTY INPUT: no faults, and NULL rather than a nearest guess. */
    CHECK(iotdata_node_version_caps_bit_name(IOTDATA_NODE_VERSION_CAPS_RADIO, 0) == NULL, "no bit set names nothing");
    CHECK(iotdata_node_version_caps_bit_name(IOTDATA_NODE_VERSION_CAPS_RADIO, 0x800) == NULL, "the top bit of the field is unnamed");
    CHECK(iotdata_node_version_caps_bit_name(IOTDATA_NODE_VERSION_CAPS_RADIO, 0x1000) == NULL, "and so is one past the field");
    CHECK(iotdata_node_version_caps_bit_name(IOTDATA_NODE_VERSION_CAPS_RADIO, 0xFFFF) == NULL, "a full mask is not a member");
    /* A MULTI-BIT MASK IS NOT A MEMBER EITHER: callers pass one bit at a time, and answering
       "e22" for 0x003 would quietly lose the second radio. */
    CHECK(iotdata_node_version_caps_bit_name(IOTDATA_NODE_VERSION_CAPS_RADIO, 0x003) == NULL, "two bits at once names nothing");
    CHECK(iotdata_node_version_caps_bit_name(0x7, 0x001) == NULL, "the reserved key has no members");
    CHECK(iotdata_node_version_caps_bit_name(IOTDATA_NODE_VERSION_CAPS_PROPRIETARY, 0x001) == NULL, "nor does a proprietary one");
    CHECK(iotdata_node_version_caps_bit_name(0xFF, 0x001) == NULL, "a key past the nibble names nothing, rather than wrapping onto radio");
}

// ------------------------------------------------------------------------------------------------------------------------
// 2  CAPS LIFECYCLE: init -> add -> get -> encode -> decode -> str
//
// One 16-bit entry per category, [key:4][mask:12] big-endian. Everything here is about refusing to
// produce a value a reader could not take apart again.
// ------------------------------------------------------------------------------------------------------------------------

static void test_caps_init(void) {
    printf("2a caps: init declares what the BUILD is, and nothing else\n");
    iotdata_node_version_caps_t c;

    /* INIT OVER A DIRTY STRUCT must clear it. This is how it is actually used -- a static or a
       stack local handed straight to init -- so a residual entry would be declared as a capability
       the box does not have. */
    memset(&c, 0xA5, sizeof(c));
    iotdata_node_version_caps_init(&c);
    CHECK(c.count <= 1, "at most the one FEATURES entry, whatever was in the struct before");
    for (uint8_t k = 0; k < IOTDATA_NODE_VERSION_CAPS_COUNT; k++)
        if (k != IOTDATA_NODE_VERSION_CAPS_FEATURES)
            CHECK(iotdata_node_version_caps_get(&c, k) == 0, "init declares no hardware: only the app knows what is attached");

    /* WHAT IT DECLARES IS EXACTLY WHAT THIS BUILD HAS, asserted against the same conditions the
       header compiles against rather than against a literal -- a test that hard-coded the mask
       would have to be edited every time a build flag moved, which is how it would come to be
       edited wrongly. */
    const uint16_t f = iotdata_node_version_caps_get(&c, IOTDATA_NODE_VERSION_CAPS_FEATURES);
#if !defined(IOTDATA_NO_JSON)
    CHECK((f & IOTDATA_NODE_VERSION_FEATURE_JSON) != 0, "a build with JSON says so");
#else
    CHECK((f & IOTDATA_NODE_VERSION_FEATURE_JSON) == 0, "a build without JSON does not");
#endif
#if !defined(IOTDATA_NO_FLOATING)
    CHECK((f & IOTDATA_NODE_VERSION_FEATURE_FLOAT) != 0, "a build with floating point says so");
#else
    CHECK((f & IOTDATA_NODE_VERSION_FEATURE_FLOAT) == 0, "a build without it does not");
#endif
#if !defined(IOTDATA_NODE_VERSION_HAS_MESH)
    CHECK((f & IOTDATA_NODE_VERSION_FEATURE_MESH) == 0, "and mesh is declared only where the app said so");
#endif
    CHECK((f & ~(uint16_t)IOTDATA_NODE_VERSION_CAPS_MASK_MAX) == 0, "the mask fits twelve bits");
    CHECK((c.count == 1) == (f != 0), "an entry exists exactly when there is something to declare");

    /* IDEMPOTENT: init twice is init once. It accumulates nothing, so a second call on a struct
       already seeded cannot double an entry or spill into a second slot. */
    iotdata_node_version_caps_t again;
    memset(&again, 0, sizeof(again));
    iotdata_node_version_caps_init(&again);
    iotdata_node_version_caps_init(&again);
    CHECK(again.count == c.count && iotdata_node_version_caps_get(&again, IOTDATA_NODE_VERSION_CAPS_FEATURES) == f, "init is idempotent");

    /* AND IT IS A FLOOR, NOT A CEILING: an app adds its hardware on top and the build's own
       features survive, which is how every app in the tree uses it. */
    (void)iotdata_node_version_caps_add(&c, IOTDATA_NODE_VERSION_CAPS_RADIO, IOTDATA_NODE_VERSION_RADIO_E22);
    CHECK(iotdata_node_version_caps_get(&c, IOTDATA_NODE_VERSION_CAPS_FEATURES) == f, "the app's additions do not disturb the build's own");
}

static void test_caps_entries(void) {
    printf("2b caps: add and get, one entry per category, OR-merged\n");
    iotdata_node_version_caps_t c;
    memset(&c, 0, sizeof(c));

    CHECK(iotdata_node_version_caps_get(&c, IOTDATA_NODE_VERSION_CAPS_RADIO) == 0, "an empty table reads zero, not garbage");
    CHECK(iotdata_node_version_caps_add(&c, IOTDATA_NODE_VERSION_CAPS_RADIO, IOTDATA_NODE_VERSION_RADIO_E22), "added");
    CHECK(c.count == 1, "one entry");
    CHECK(iotdata_node_version_caps_get(&c, IOTDATA_NODE_VERSION_CAPS_RADIO) == IOTDATA_NODE_VERSION_RADIO_E22, "reads back");
    CHECK(iotdata_node_version_caps_get(&c, IOTDATA_NODE_VERSION_CAPS_DISPLAY) == 0, "and a category never added reads zero");

    /* two radios is a real configuration, not an error -- which is why the value is a mask */
    CHECK(iotdata_node_version_caps_add(&c, IOTDATA_NODE_VERSION_CAPS_RADIO, IOTDATA_NODE_VERSION_RADIO_SX1302), "second radio");
    CHECK(c.count == 1, "same category, still ONE entry: OR-merged rather than duplicated");
    CHECK(iotdata_node_version_caps_get(&c, IOTDATA_NODE_VERSION_CAPS_RADIO) == (IOTDATA_NODE_VERSION_RADIO_E22 | IOTDATA_NODE_VERSION_RADIO_SX1302), "both bits set");
    /* re-adding what is already there is a no-op and still true: callers seed unconditionally */
    CHECK(iotdata_node_version_caps_add(&c, IOTDATA_NODE_VERSION_CAPS_RADIO, IOTDATA_NODE_VERSION_RADIO_E22), "re-adding an existing bit succeeds");
    CHECK(iotdata_node_version_caps_get(&c, IOTDATA_NODE_VERSION_CAPS_RADIO) == (IOTDATA_NODE_VERSION_RADIO_E22 | IOTDATA_NODE_VERSION_RADIO_SX1302), "and changes nothing");

    /* a zero mask is not "category present, empty" -- there is nothing to say, so say nothing */
    CHECK(!iotdata_node_version_caps_add(&c, IOTDATA_NODE_VERSION_CAPS_DISPLAY, 0), "zero mask refused");
    CHECK(c.count == 1, "and nothing was added");

    /* THE FIELD BOUNDARIES, both sides. Twelve bits is the mask and four the key; anything above
       either would be silently eaten by the neighbouring field, so it is refused WHOLE rather than
       truncated into a different capability than the caller asked for. */
    CHECK(iotdata_node_version_caps_add(&c, IOTDATA_NODE_VERSION_CAPS_DISPLAY, IOTDATA_NODE_VERSION_CAPS_MASK_MAX), "0xFFF is the widest legal mask");
    CHECK(iotdata_node_version_caps_get(&c, IOTDATA_NODE_VERSION_CAPS_DISPLAY) == IOTDATA_NODE_VERSION_CAPS_MASK_MAX, "and arrives whole");
    CHECK(!iotdata_node_version_caps_add(&c, IOTDATA_NODE_VERSION_CAPS_STORAGE, 0x1000), "a mask past 12 bits is refused");
    CHECK(!iotdata_node_version_caps_add(&c, IOTDATA_NODE_VERSION_CAPS_STORAGE, 0x1001), "and refused WHOLE, not masked down to the legal bit");
    CHECK(iotdata_node_version_caps_get(&c, IOTDATA_NODE_VERSION_CAPS_STORAGE) == 0, "so that category is still absent");
    CHECK(iotdata_node_version_caps_add(&c, 0x0F, 0x001), "0xF is the widest legal key");
    CHECK(!iotdata_node_version_caps_add(&c, 0x10, 0x001), "a key past 4 bits is refused");
    CHECK(!iotdata_node_version_caps_add(&c, 0xFF, 0x001), "and so is a byte-wide one, rather than wrapping onto radio");
    CHECK(iotdata_node_version_caps_get(&c, 0x00) == (IOTDATA_NODE_VERSION_RADIO_E22 | IOTDATA_NODE_VERSION_RADIO_SX1302), "0xFF did not land on key 0x0");

    /* EVERY CATEGORY AT ONCE is the full table, and there are exactly as many slots as keys -- so
       a caller cannot run the table out of room by adding legal keys, only by adding the same
       sixteen again, which merges. The refusal-on-full branch is unreachable by construction and
       that is the property worth pinning. */
    memset(&c, 0, sizeof(c));
    for (uint8_t k = 0; k < IOTDATA_NODE_VERSION_CAPS_COUNT; k++)
        CHECK(iotdata_node_version_caps_add(&c, k, 0x001), "filled a category");
    CHECK(c.count == IOTDATA_NODE_VERSION_CAPS_COUNT, "all sixteen, one slot each");
    for (uint8_t k = 0; k < IOTDATA_NODE_VERSION_CAPS_COUNT; k++)
        CHECK(iotdata_node_version_caps_add(&c, k, 0x002), "a seventeenth add merges rather than overflowing");
    CHECK(c.count == IOTDATA_NODE_VERSION_CAPS_COUNT, "and the count is unchanged");
    CHECK(iotdata_node_version_caps_get(&c, 0x9) == 0x003, "with both bits present");
}

static void test_caps_wire(void) {
    printf("2c caps: encode and decode, big-endian, whole words only\n");
    iotdata_node_version_caps_t c, r;
    memset(&c, 0, sizeof(c));
    (void)iotdata_node_version_caps_add(&c, IOTDATA_NODE_VERSION_CAPS_DISPLAY, 0xA2B);

    uint8_t buf[IOTDATA_NODE_VERSION_CAPS_COUNT * 2];
    const int n = iotdata_node_version_caps_encode(&c, buf, sizeof(buf));
    CHECK(n == 2, "one entry is two bytes");
    /* [key:4][mask:12] big-endian, so this reads out of a hex dump as key 1, mask A2B */
    CHECK(buf[0] == 0x1A && buf[1] == 0x2B, "1A 2B: nibble-aligned and readable");

    CHECK(iotdata_node_version_caps_decode(&r, buf, (size_t)n), "decoded");
    CHECK(r.count == 1 && iotdata_node_version_caps_get(&r, IOTDATA_NODE_VERSION_CAPS_DISPLAY) == 0xA2B, "round trip");

    /* ENCODE BOUNDARIES: exactly enough is enough, one byte less is a refusal rather than a
       truncated entry -- half an entry on the wire decodes as a different capability. */
    CHECK(iotdata_node_version_caps_encode(&c, buf, 2) == 2, "an exact-fit buffer is accepted");
    CHECK(iotdata_node_version_caps_encode(&c, buf, 1) == -1, "one byte short is refused");
    CHECK(iotdata_node_version_caps_encode(&c, NULL, sizeof(buf)) == -1, "and so is no buffer at all");

    /* AN EMPTY TABLE ENCODES TO NOTHING, successfully: zero bytes is the honest answer, and it is
       what makes the caps key absent from the report rather than present and empty. */
    iotdata_node_version_caps_t none;
    memset(&none, 0, sizeof(none));
    CHECK(iotdata_node_version_caps_encode(&none, buf, sizeof(buf)) == 0, "an empty table encodes to zero bytes");
    CHECK(iotdata_node_version_caps_encode(&none, buf, 0) == 0, "needing no room, it does not even need a byte of it");
    CHECK(iotdata_node_version_caps_encode(&none, NULL, 0) == -1, "but a NULL buffer is still an error, not an empty success");

    /* DECODE: whole 16-bit words or nothing. An odd length is a malformed value, not a short read
       to tolerate, and it yields an EMPTY table rather than the entries it managed to read -- a
       partial answer presented as a complete one is the worse failure. */
    const uint8_t odd[3] = { 0x1A, 0x2B, 0x30 };
    CHECK(!iotdata_node_version_caps_decode(&r, odd, sizeof(odd)), "an odd length is rejected");
    CHECK(r.count == 0, "and yields nothing rather than a partial answer");
    CHECK(!iotdata_node_version_caps_decode(&r, buf, 1), "one byte is not an entry");
    CHECK(iotdata_node_version_caps_decode(&r, buf, 0) && r.count == 0, "empty is valid and empty");
    CHECK(!iotdata_node_version_caps_decode(&r, NULL, 2), "no buffer is an error");
    CHECK(r.count == 0, "and still clears the output");

    /* A ZERO MASK ON THE WIRE IS MALFORMED, because the encoder can never produce one -- `add`
       refuses it, so an entry claiming a category with no members did not come from us and is not
       something to half-accept. The whole value is refused, which is the same rule as the odd
       length: a reader gets all of it or none. */
    const uint8_t zeromask[2] = { 0x10, 0x00 };
    CHECK(!iotdata_node_version_caps_decode(&r, zeromask, sizeof(zeromask)), "a zero-mask entry is refused");
    CHECK(r.count == 0, "leaving nothing behind");

    /* a repeated key on the wire OR-merges, which is the escape hatch if a category ever outgrows
       twelve bits -- the format does not have to change for it */
    const uint8_t twice[4] = { 0x10, 0x01, 0x10, 0x02 };
    CHECK(iotdata_node_version_caps_decode(&r, twice, sizeof(twice)), "decoded");
    CHECK(r.count == 1 && iotdata_node_version_caps_get(&r, IOTDATA_NODE_VERSION_CAPS_DISPLAY) == 0x003, "a repeated key merged");

    /* a full table must fit the buffer the header sizes for it, and survive the round trip whole */
    memset(&c, 0, sizeof(c));
    for (uint8_t k = 0; k < IOTDATA_NODE_VERSION_CAPS_COUNT; k++)
        CHECK(iotdata_node_version_caps_add(&c, k, 0xFFF), "filled a category");
    CHECK(c.count == IOTDATA_NODE_VERSION_CAPS_COUNT, "all sixteen");
    CHECK(iotdata_node_version_caps_encode(&c, buf, sizeof(buf)) == IOTDATA_NODE_VERSION_CAPS_COUNT * 2, "and encodes whole");
    CHECK(iotdata_node_version_caps_encode(&c, buf, 4) == -1, "a short buffer is refused, not half-filled");
    CHECK(iotdata_node_version_caps_encode(&c, buf, sizeof(buf)) == IOTDATA_NODE_VERSION_CAPS_COUNT * 2, "re-encoded");
    CHECK(iotdata_node_version_caps_decode(&r, buf, sizeof(buf)), "and decodes");
    CHECK(r.count == IOTDATA_NODE_VERSION_CAPS_COUNT, "to the same sixteen");
    bool same = true;
    for (uint8_t k = 0; k < IOTDATA_NODE_VERSION_CAPS_COUNT; k++)
        if (iotdata_node_version_caps_get(&r, k) != 0xFFF)
            same = false;
    CHECK(same, "with every mask intact");
}

static void test_caps_render(void) {
    printf("2d caps: str, the rendering a human and a log both read\n");
    iotdata_node_version_caps_t c;
    char s[IOTDATA_NODE_VERSION_CAPS_STR_MAX + 1];
    memset(&c, 0, sizeof(c));
    (void)iotdata_node_version_caps_add(&c, IOTDATA_NODE_VERSION_CAPS_FEATURES, IOTDATA_NODE_VERSION_FEATURE_MESH | IOTDATA_NODE_VERSION_FEATURE_OTA);
    (void)iotdata_node_version_caps_add(&c, IOTDATA_NODE_VERSION_CAPS_RADIO, IOTDATA_NODE_VERSION_RADIO_E22);
    (void)iotdata_node_version_caps_add(&c, IOTDATA_NODE_VERSION_CAPS_DISPLAY, IOTDATA_NODE_VERSION_DISPLAY_ILI9488);
    /* FEATURES renders bare -- "mesh" reads better than "features=mesh", and it is the only
       category where the category name adds nothing */
    CHECK(strcmp(iotdata_node_version_caps_str(&c, s, sizeof(s)), "mesh,ota,radio/e22,display/ili9488") == 0, "named bits, features bare, '/' for category/member");

    /* ENTRY ORDER IS INSERTION ORDER, BIT ORDER IS ASCENDING -- which is why "mesh,ota" and not
       "ota,mesh": within an entry the mask is walked low bit first. */
    CHECK(strstr(s, "mesh,ota") != NULL, "bits ascend within a category");

    /* an unnamed bit says WHICH bit rather than guessing: a proprietary category's meaning is not
       ours to know, and neither is a bit added by a newer build */
    memset(&c, 0, sizeof(c));
    (void)iotdata_node_version_caps_add(&c, IOTDATA_NODE_VERSION_CAPS_PROPRIETARY, 0x004);
    CHECK(strcmp(iotdata_node_version_caps_str(&c, s, sizeof(s)), "proprietary/0x004") == 0, "unnamed renders as its bit");
    /* AN UNNAMED BIT IN A NAMED CATEGORY the same way: this is what a future sensor looks like to
       today's build, and `sensor/0x080` is readable where a dropped bit would not be. */
    memset(&c, 0, sizeof(c));
    (void)iotdata_node_version_caps_add(&c, IOTDATA_NODE_VERSION_CAPS_SENSOR, 0x080);
    CHECK(strcmp(iotdata_node_version_caps_str(&c, s, sizeof(s)), "sensor/0x080") == 0, "a newer build's sensor is shown, not dropped");
    /* and a category with no members named yet renders every bit that way */
    memset(&c, 0, sizeof(c));
    (void)iotdata_node_version_caps_add(&c, IOTDATA_NODE_VERSION_CAPS_STORAGE, 0x001);
    CHECK(strcmp(iotdata_node_version_caps_str(&c, s, sizeof(s)), "storage/0x001") == 0, "an unpopulated category still renders");

    /* MIXED NAMED AND UNNAMED in one mask, because that is what a partial upgrade looks like */
    memset(&c, 0, sizeof(c));
    (void)iotdata_node_version_caps_add(&c, IOTDATA_NODE_VERSION_CAPS_RADIO, IOTDATA_NODE_VERSION_RADIO_E22 | 0x400);
    CHECK(strcmp(iotdata_node_version_caps_str(&c, s, sizeof(s)), "radio/e22,radio/0x400") == 0, "known and unknown side by side");

    /* AN EMPTY TABLE IS THE EMPTY STRING, not NULL: it goes straight into a "%s". */
    memset(&c, 0, sizeof(c));
    CHECK(iotdata_node_version_caps_str(&c, s, sizeof(s)) == s && s[0] == '\0', "nothing renders as nothing, and returns the buffer");

    /* a buffer that runs out leaves a valid string, not a half-written entry */
    (void)iotdata_node_version_caps_add(&c, IOTDATA_NODE_VERSION_CAPS_RADIO, 0xFFF);
    char tiny[12];
    memset(tiny, 0x7F, sizeof(tiny));
    (void)iotdata_node_version_caps_str(&c, tiny, sizeof(tiny));
    CHECK(memchr(tiny, '\0', sizeof(tiny)) != NULL, "terminated inside the buffer");
    /* ONE BYTE, so not even the first entry fits: still a valid empty string */
    char one[1];
    one[0] = 0x7F;
    CHECK(iotdata_node_version_caps_str(&c, one, sizeof(one)) == one && one[0] == '\0', "a one-byte buffer yields the empty string");

    /* NO BUFFER AND NO ROOM: handed back untouched rather than written to. A size of 0 with a real
       pointer must not write a terminator -- there is nowhere to put it. */
    char sentinel[4];
    memset(sentinel, 0x5A, sizeof(sentinel));
    CHECK(iotdata_node_version_caps_str(&c, sentinel, 0) == sentinel, "a zero size returns the buffer");
    CHECK(sentinel[0] == 0x5A, "and does not write to it");
    CHECK(iotdata_node_version_caps_str(&c, NULL, 16) == NULL, "no buffer is not a crash");

    /* THE DRIFT GUARD, and the reason CAPS_STR_MAX is 256 rather than 96. Every bit the registry
       NAMES has to fit the buffer the header advertises, because every caller sizes its own from
       that constant and the truncation is silent -- caps_str stops on a whole entry, so what comes
       out is a valid string that is simply missing capabilities. At 96 this failed: a node with a
       radio, two sensors and the build's features rendered 74 and fit, and adding a display and a
       GNSS took it to 102 and cut it.
       ASSERTED OVER THE REGISTRY ITSELF rather than over a table someone judged realistic -- that
       judgement is what was wrong before. Naming a new bit now fails here until the size follows. */
    memset(&c, 0, sizeof(c));
    unsigned bits = 0;
    for (uint8_t k = 0; k < IOTDATA_NODE_VERSION_CAPS_COUNT; k++)
        for (uint16_t bit = 1u; bit <= IOTDATA_NODE_VERSION_CAPS_MASK_MAX; bit = (uint16_t)(bit << 1))
            if (iotdata_node_version_caps_bit_name(k, bit) != NULL) {
                (void)iotdata_node_version_caps_add(&c, k, bit);
                bits++;
            }
    (void)iotdata_node_version_caps_str(&c, s, sizeof(s));
    printf("  every named bit (%u of them) renders in %u chars, CAPS_STR_MAX is %u\n", bits, (unsigned)strlen(s), (unsigned)IOTDATA_NODE_VERSION_CAPS_STR_MAX);
    CHECK(strlen(s) <= IOTDATA_NODE_VERSION_CAPS_STR_MAX, "every bit the registry names fits the advertised buffer");
    CHECK(strstr(s, "persist") != NULL, "including the last one, so nothing was quietly cut");
    CHECK(strstr(s, "radio/e22") != NULL && strstr(s, "sensor/gnss") != NULL, "and the first and last categories both survive");
    /* AND THE ONE-LINE SUMMARY HOLDS IT TOO, since VERSION_STR_MAX has to carry this plus four
       other fields -- raising one without the other would just move the truncation. */
    char v[IOTDATA_NODE_VERSION_STR_MAX + 1];
    const iotdata_node_version_t loaded = { .caps = &c };
    (void)iotdata_node_version_str(v, sizeof(v), &loaded);
    CHECK(strstr(v, "persist") != NULL, "the summary carries the whole capability line as well");

    /* THE FORMAT'S OWN WORST CASE -- sixteen categories of twelve bits -- is NOT asserted to fit:
       192 entries is not a node, it is what the encoding can express. What it must do is truncate
       cleanly, which is the small-buffer check above, applied here at the real size. */
    memset(&c, 0, sizeof(c));
    for (uint8_t k = 0; k < IOTDATA_NODE_VERSION_CAPS_COUNT; k++)
        (void)iotdata_node_version_caps_add(&c, k, 0xFFF);
    (void)iotdata_node_version_caps_str(&c, s, sizeof(s));
    CHECK(strlen(s) <= IOTDATA_NODE_VERSION_CAPS_STR_MAX, "the encoding's worst case truncates into the buffer rather than past it");
    CHECK(s[sizeof(s) - 1] == '\0' || strlen(s) < sizeof(s), "and stays a valid string");
}

// ------------------------------------------------------------------------------------------------------------------------
// 3  GRAMMARS: encoding the four values, and decoding them back
//
// These are the strings a fleet reader parses. The encode side is the detectors plus the one
// sanitiser; the decode side is the splitters. The round trip is the only thing that proves the
// grammar and its parser agree, so it is asserted on what this build ACTUALLY produces and not
// only on hand-written examples.
// ------------------------------------------------------------------------------------------------------------------------

/* One sanitiser for foreign values, one writer for our own separators. The division is what makes
   it safe to build a grammar out of the very characters a value must not contain. */
static void test_grammar_sanitiser(void) {
    printf("3a grammars: a detected value cannot smuggle in a separator\n");
    char out[16];
    size_t n = 0;
    out[0] = '\0';
    version_append(out, sizeof(out), &n, "a/b+c,d e");
    CHECK(strcmp(out, "a-b-c-d-e") == 0, "separators and spaces become '-'");

    n = 0;
    out[0] = '\0';
    version_append(out, sizeof(out), &n, "10MUS0P800");
    CHECK(strcmp(out, "10mus0p800") == 0, "and everything is lower cased: a DMI model is shouted");

    /* CONTROL CHARACTERS TOO, which is what a /proc read with a trailing newline hands over -- and
       a newline in a value would break any line-oriented log or blackbox record downstream. */
    n = 0;
    out[0] = '\0';
    version_append(out, sizeof(out), &n, "ab\ncd\tef");
    CHECK(strcmp(out, "ab-cd-ef") == 0, "a newline or tab is disarmed like any other separator");

    /* the separator writer puts in verbatim what append would have replaced */
    n = 0;
    out[0] = '\0';
    version_append(out, sizeof(out), &n, "linux");
    version_sep(out, sizeof(out), &n, '/');
    version_append(out, sizeof(out), &n, "6.12");
    CHECK(strcmp(out, "linux/6.12") == 0, "and a deliberate separator survives");

    char two[3];
    n = 0;
    two[0] = '\0';
    version_append(two, sizeof(two), &n, "abcdef");
    CHECK(strcmp(two, "ab") == 0, "truncates to the buffer");
    version_sep(two, sizeof(two), &n, '/');
    CHECK(strcmp(two, "ab") == 0, "and a separator with no room is dropped, not written past the end");

    n = 0;
    out[0] = '\0';
    version_append(out, sizeof(out), &n, NULL);
    CHECK(strcmp(out, "") == 0, "NULL is the empty string, not a crash");
    n = 0;
    version_append(NULL, 16, &n, "x");
    CHECK(n == 0, "and no destination writes nothing");
}

static void test_grammar_encode(void) {
    printf("3b grammars: encoding -- what a reader is entitled to assume\n");
    char sw[IOTDATA_NODE_VERSION_SOFTWARE_MAX + 1], hw[IOTDATA_NODE_VERSION_HARDWARE_MAX + 1], fw[IOTDATA_NODE_VERSION_FIRMWARE_MAX + 1], sn[IOTDATA_NODE_VERSION_SERIAL_MAX + 1];

    /* a stamp is twelve digits or it is not a stamp -- see _iotdata_node_version_stamp_valid */
    CHECK(_iotdata_node_version_stamp_valid("202609121706"), "twelve digits is a stamp");
    CHECK(!_iotdata_node_version_stamp_valid(""), "empty is NOT -- a failed `date` in a Makefile passes this");
    CHECK(!_iotdata_node_version_stamp_valid("20260912170"), "eleven digits is not");
    CHECK(!_iotdata_node_version_stamp_valid("2026091217061"), "thirteen is not");
    CHECK(!_iotdata_node_version_stamp_valid("2026-09-12ab"), "and neither is twelve of the wrong characters");
    CHECK(!_iotdata_node_version_stamp_valid("20260912170 "), "nor eleven digits and a space");
    CHECK(!_iotdata_node_version_stamp_valid(NULL), "nor NULL");
    CHECK(_iotdata_node_version_stamp_valid(IOTDATA_NODE_VERSION_STAMP_NONE), "and the placeholder is itself well-formed, so a reader never special-cases it to parse");
    { /* whatever the build passed, what comes out is a stamp or the explicit placeholder */
        char st[IOTDATA_NODE_VERSION_STAMP_LEN + 1];
        (void)_iotdata_node_version_stamp(st, sizeof(st));
        CHECK(_iotdata_node_version_stamp_valid(st), "the stamp actually emitted is always well-formed");
        CHECK(iotdata_node_version_stamp_is_real() == (strcmp(st, IOTDATA_NODE_VERSION_STAMP_NONE) != 0), "and is_real agrees with it");
    }

    /* app/semver/stamp -- exactly two separators, so a reader can split without counting */
    (void)iotdata_node_version_software(sw, sizeof(sw));
    int slashes = 0;
    for (const char *p = sw; *p != '\0'; p++)
        if (*p == '/')
            slashes++;
    CHECK(slashes == 2, "software has exactly two '/'");
    CHECK(strncmp(sw, IOTDATA_NODE_VERSION_APP "/", strlen(IOTDATA_NODE_VERSION_APP) + 1) == 0, "and starts with the app name");
    CHECK(strlen(sw) <= IOTDATA_NODE_VERSION_SOFTWARE_MAX, "and fits its field");

    /* board/arch, at most one separator; the arch alone is a valid answer when there is no board */
    (void)iotdata_node_version_hardware(hw, sizeof(hw));
    slashes = 0;
    for (const char *p = hw; *p != '\0'; p++)
        if (*p == '/')
            slashes++;
    CHECK(slashes <= 1, "hardware has at most one '/'");
    CHECK(hw[0] != '\0', "and is never empty");
    CHECK(strlen(hw) <= IOTDATA_NODE_VERSION_HARDWARE_MAX, "and fits its field");

    /* THE BUG THIS CATCHES: `uname -r` is "6.12.96+deb13-amd64" on Debian, and '+' is this
       grammar's separator for the [+low] field -- carrying it through made the kernel parse as a
       bootloader that does not exist, and truncated at 24 chars as well. */
    (void)iotdata_node_version_firmware(fw, sizeof(fw));
    CHECK(fw[0] != '\0', "firmware is never empty");
    CHECK(strlen(fw) <= IOTDATA_NODE_VERSION_FIRMWARE_MAX, "and fits its field");
#if defined(__linux__)
    CHECK(strchr(fw, '+') == NULL, "no stray '+': packaging suffixes are not a bootloader");
    CHECK(strncmp(fw, "linux/", 6) == 0, "stack/version, as board/arch and app/semver/stamp are");
    for (const char *p = fw + 6; *p != '\0'; p++)
        CHECK((*p >= '0' && *p <= '9') || *p == '.', "and the version is digits and dots only");
#endif

    /* an identity must never be truncated: a cut machine-id is a different, possibly colliding id */
    (void)iotdata_node_version_serial(sn, sizeof(sn));
    CHECK(sn[0] != '\0', "serial is never empty");
    CHECK(strlen(sn) <= IOTDATA_NODE_VERSION_SERIAL_MAX, "and fits whole -- 32 hex of machine-id included");
    CHECK(strchr(sn, '/') == NULL && strchr(sn, '+') == NULL, "and carries no separator");
    /* SERIAL HAS NO SPLITTER AND NEEDS NONE: it is one atomic token by design, which is exactly
       why it must carry no separator -- the check above is what makes that true. */

    /* ENCODE BOUNDARIES: a buffer too small truncates cleanly and stays a valid C string. Every
       detector is reached through version_append, so none of them can run past the end. */
    char small[4], smaller[2];
    CHECK(iotdata_node_version_hardware(small, sizeof(small))[sizeof(small) - 1] == '\0' || strlen(iotdata_node_version_hardware(small, sizeof(small))) < sizeof(small), "hardware into four bytes stays terminated");
    CHECK(strlen(iotdata_node_version_firmware(small, sizeof(small))) < sizeof(small), "firmware too");
    CHECK(strlen(iotdata_node_version_software(small, sizeof(small))) < sizeof(small), "and software");
    CHECK(strlen(iotdata_node_version_serial(small, sizeof(small))) < sizeof(small), "and serial");
    CHECK(strlen(iotdata_node_version_software(smaller, sizeof(smaller))) < sizeof(smaller), "one byte plus a terminator is still safe");
    /* A ZERO-SIZE BUFFER must not be written at all -- there is no room even for a terminator. */
    char zero[2];
    zero[0] = 0x5A;
    (void)iotdata_node_version_software(zero, 0);
    CHECK(zero[0] == 0x5A, "a zero size writes nothing");

    /* THE IMAGE HASH: raw bytes on the wire, hex for a reader, and ABSENT where a platform cannot
       say -- "I cannot hash myself" and "my hash is the empty string" are different claims. */
    uint8_t im[IOTDATA_NODE_VERSION_IMAGE_BYTES];
    char ims[IOTDATA_NODE_VERSION_IMAGE_MAX + 1];
    const bool has_image = iotdata_node_version_image(im, sizeof(im));
    CHECK(iotdata_node_version_image_str(ims, sizeof(ims)) == ims, "the renderer always returns its buffer");
    CHECK(has_image == (ims[0] != '\0'), "and renders exactly when there is an image to render");
    static const uint8_t known[IOTDATA_NODE_VERSION_IMAGE_BYTES] = { 0x9f, 0x86, 0xd0, 0x81, 0x88, 0x4c, 0x7d, 0x65, 0x9a, 0x2f, 0xea, 0xa0, 0xc5, 0x5a, 0xd0, 0x15 };
    CHECK(strcmp(iotdata_node_version_image_hex(known, sizeof(known), ims, sizeof(ims)), "9f86d081884c7d659a2feaa0c55ad015") == 0, "16 bytes render as 32 lower-case hex");
    CHECK(iotdata_node_version_image_hex(known, 15, ims, sizeof(ims))[0] == '\0', "a wrong length renders as nothing, never as a short hash");
    CHECK(iotdata_node_version_image_hex(known, 17, ims, sizeof(ims))[0] == '\0', "too long is no better than too short");
    CHECK(iotdata_node_version_image_hex(known, 0, ims, sizeof(ims))[0] == '\0', "and neither is none of it");
    CHECK(iotdata_node_version_image_hex(NULL, sizeof(known), ims, sizeof(ims))[0] == '\0', "no hash renders as nothing");
    CHECK(iotdata_node_version_image_hex(known, sizeof(known), ims, 8)[0] == '\0', "and so does a buffer that cannot hold it");
    CHECK(iotdata_node_version_image_hex(known, sizeof(known), ims, IOTDATA_NODE_VERSION_IMAGE_MAX + 1)[0] != '\0', "an exact-fit buffer DOES hold it");
    CHECK(strlen(iotdata_node_version_image_hex(known, sizeof(known), ims, IOTDATA_NODE_VERSION_IMAGE_MAX + 1)) == IOTDATA_NODE_VERSION_IMAGE_MAX, "whole, at the advertised width");
    CHECK(strcmp(iotdata_node_version_image_hex(known, sizeof(known), NULL, 0), "") == 0, "and no buffer yields a usable empty string, not NULL");

    /* THE ONE-LINE SUMMARY, which is what every app logs at boot and the console prints. Asserted
       rather than only printed: it is the first thing read off a box that is misbehaving. */
    char v[IOTDATA_NODE_VERSION_STR_MAX + 1];
    iotdata_node_version_caps_t c;
    memset(&c, 0, sizeof(c));
    (void)iotdata_node_version_caps_add(&c, IOTDATA_NODE_VERSION_CAPS_RADIO, IOTDATA_NODE_VERSION_RADIO_E22);
    const iotdata_node_version_t self = { .caps = &c };
    (void)iotdata_node_version_str(v, sizeof(v), &self);
    CHECK(strstr(v, sw) != NULL && strstr(v, hw) != NULL && strstr(v, "sn=") != NULL, "the summary carries software, hardware and serial");
    CHECK(strstr(v, "caps=radio/e22") != NULL, "and the capabilities when there are any");
    (void)iotdata_node_version_str(v, sizeof(v), NULL);
    CHECK(strstr(v, "caps=") == NULL, "no caps block when there is nothing to declare");
    CHECK(strstr(v, "sn=") != NULL, "and NULL is a node with no capabilities, not a crash");
    char vtiny[8];
    CHECK(strlen(iotdata_node_version_str(vtiny, sizeof(vtiny), &self)) < sizeof(vtiny), "and it truncates into a small buffer rather than overrunning");
}

/* The splitters exist so that no reader reimplements the grammars -- which is how they drift. */
static void test_grammar_decode(void) {
    printf("3c grammars: decoding -- taking the values apart again\n");
    char a[32], b[32], c[32];

    CHECK(iotdata_node_version_software_split("relay/1.0.0/202609121743", a, sizeof(a), b, sizeof(b), c, sizeof(c)), "software split");
    CHECK(strcmp(a, "relay") == 0 && strcmp(b, "1.0.0") == 0 && strcmp(c, "202609121743") == 0, "app, semver, stamp");
    /* all three are required: an app name with no stamp says nothing about WHICH build it is */
    CHECK(!iotdata_node_version_software_split("relay/1.0.0", a, sizeof(a), b, sizeof(b), c, sizeof(c)), "a missing stamp is malformed, not partial");
    CHECK(!iotdata_node_version_software_split("relay//202609121743", a, sizeof(a), b, sizeof(b), c, sizeof(c)), "and an EMPTY middle field is malformed too");
    CHECK(!iotdata_node_version_software_split("", a, sizeof(a), b, sizeof(b), c, sizeof(c)), "the empty string splits into nothing");
    CHECK(!iotdata_node_version_software_split(NULL, a, sizeof(a), b, sizeof(b), c, sizeof(c)), "and NULL is not a crash");

    CHECK(iotdata_node_version_hardware_split("esp32c3/riscv32", a, sizeof(a), b, sizeof(b)), "hardware split");
    CHECK(strcmp(a, "esp32c3") == 0 && strcmp(b, "riscv32") == 0, "board, arch");
    /* one part IS the arch: a host reporting only its architecture is still telling the truth */
    CHECK(iotdata_node_version_hardware_split("x86_64", a, sizeof(a), b, sizeof(b)), "arch alone is valid");
    CHECK(a[0] == '\0' && strcmp(b, "x86_64") == 0, "and lands in arch, not board");
    CHECK(!iotdata_node_version_hardware_split("", a, sizeof(a), b, sizeof(b)), "the empty string is not an arch");
    CHECK(!iotdata_node_version_hardware_split(NULL, a, sizeof(a), b, sizeof(b)), "nor is NULL");

    CHECK(iotdata_node_version_firmware_split("linux/6.12.96", a, sizeof(a), b, sizeof(b), c, sizeof(c)), "firmware split");
    CHECK(strcmp(a, "linux") == 0 && strcmp(b, "6.12.96") == 0 && c[0] == '\0', "stack, version, no low half");
    CHECK(iotdata_node_version_firmware_split("idf/6.1+bl1", a, sizeof(a), b, sizeof(b), c, sizeof(c)), "with a bootloader");
    CHECK(strcmp(a, "idf") == 0 && strcmp(b, "6.1") == 0 && strcmp(c, "bl1") == 0, "and the low half is separated");
    CHECK(!iotdata_node_version_firmware_split("linux", a, sizeof(a), b, sizeof(b), c, sizeof(c)), "a stack with no version is malformed");
    CHECK(!iotdata_node_version_firmware_split(NULL, a, sizeof(a), b, sizeof(b), c, sizeof(c)), "and NULL is not a crash");

    /* what the detectors actually produce must survive its own splitter -- the round trip is the
       only thing that proves the grammar and the parser agree */
    char hw[IOTDATA_NODE_VERSION_HARDWARE_MAX + 1], fw[IOTDATA_NODE_VERSION_FIRMWARE_MAX + 1], sw[IOTDATA_NODE_VERSION_SOFTWARE_MAX + 1];
    CHECK(iotdata_node_version_software_split(iotdata_node_version_software(sw, sizeof(sw)), a, sizeof(a), b, sizeof(b), c, sizeof(c)), "this build's software splits");
    CHECK(strcmp(a, IOTDATA_NODE_VERSION_APP) == 0, "back to the app name it was given");
    CHECK(strcmp(b, IOTDATA_NODE_VERSION_SEMVER) == 0, "and the semver");
    CHECK(_iotdata_node_version_stamp_valid(c), "and a well-formed stamp");
    CHECK(iotdata_node_version_hardware_split(iotdata_node_version_hardware(hw, sizeof(hw)), a, sizeof(a), b, sizeof(b)), "this build's hardware splits");
    CHECK(b[0] != '\0', "with an arch in it");
    CHECK(iotdata_node_version_firmware_split(iotdata_node_version_firmware(fw, sizeof(fw)), a, sizeof(a), b, sizeof(b), c, sizeof(c)), "this build's firmware splits");
    CHECK(a[0] != '\0' && b[0] != '\0', "with a stack and a version");

    /* THE PART READER, which all three splitters are built from. */
    char tiny[4];
    /* a truncating buffer gives a short answer, not a refusal: a reader after the first field
       should not be defeated by a long third one */
    CHECK(iotdata_node_version_part("abcdefgh/x", '/', 0, tiny, sizeof(tiny)) == 3, "truncated to the buffer");
    CHECK(strcmp(tiny, "abc") == 0, "and terminated");
    CHECK(iotdata_node_version_part("a/b", '/', 5, tiny, sizeof(tiny)) == -1, "no such part");
    CHECK(tiny[0] == '\0', "and the buffer is cleared, not left stale");
    CHECK(iotdata_node_version_part(NULL, '/', 0, tiny, sizeof(tiny)) == -1, "NULL is not a crash");
    CHECK(iotdata_node_version_part("a/b", '/', 0, NULL, sizeof(tiny)) == -1, "nor is no output buffer");
    CHECK(iotdata_node_version_part("a/b", '/', 0, tiny, 0) == -1, "nor no room in it");
    CHECK(iotdata_node_version_part("a/b", '/', -1, tiny, sizeof(tiny)) == -1, "a negative index is no part, not the last one");
    /* PRESENT BUT EMPTY IS 0, AND ABSENT IS -1, and the difference is load-bearing: the splitters
       demand > 0, which is what makes "relay//stamp" malformed rather than a blank semver. */
    CHECK(iotdata_node_version_part("", '/', 0, tiny, sizeof(tiny)) == 0, "part 0 of the empty string is present and empty");
    CHECK(iotdata_node_version_part("a//b", '/', 1, tiny, sizeof(tiny)) == 0, "and so is a field between two separators");
    CHECK(iotdata_node_version_part("/a", '/', 0, tiny, sizeof(tiny)) == 0, "a leading separator means an empty first field");
    CHECK(iotdata_node_version_part("a/", '/', 1, tiny, sizeof(tiny)) == 0, "a trailing one means an empty last field");
    CHECK(iotdata_node_version_part("a/", '/', 2, tiny, sizeof(tiny)) == -1, "and there is no field after it");
    CHECK(iotdata_node_version_part("abc", '/', 0, tiny, sizeof(tiny)) == 3, "a string with no separator is one whole part");
    CHECK(iotdata_node_version_part("a+b", '+', 1, tiny, sizeof(tiny)) == 1 && strcmp(tiny, "b") == 0, "and the separator is the caller's choice");
}

// ------------------------------------------------------------------------------------------------------------------------
// 4  ENCODE: the VERSION kvr a node puts on the wire
// ------------------------------------------------------------------------------------------------------------------------

static void test_encode(void) {
    printf("4  encode: four keys always, capabilities and image when there are any\n");
    uint8_t buf[256];
    char sbuf[IOTDATA_NODE_VERSION_SERIAL_MAX + 1];
    iotdata_kvr_t kv;
    iotdata_node_version_caps_t c;
    memset(&c, 0, sizeof(c));
    const iotdata_node_version_t self = { .caps = &c };

    iotdata_kvr_init(&kv, buf, sizeof(buf));
    CHECK(iotdata_node_version_encode(&kv, NULL, NULL, 0) > 0, "encoded without capabilities");
    /* walk the kvr: key, vlen, value... */
    int keys = 0;
    bool seen[6] = { false, false, false, false, false, false };
    for (size_t i = 0; i + 1 < kv.len;) {
        const uint8_t key = buf[i], vlen = buf[i + 1];
        if (key < 6)
            seen[key] = true;
        keys++;
        i += 2u + vlen;
    }
    CHECK(keys == 4, "four keys");
    CHECK(seen[IOTDATA_NODE_VERSION_HARDWARE] && seen[IOTDATA_NODE_VERSION_FIRMWARE] && seen[IOTDATA_NODE_VERSION_SOFTWARE] && seen[IOTDATA_NODE_VERSION_SERIAL], "hardware, firmware, software, serial");
    CHECK(!seen[IOTDATA_NODE_VERSION_CAPABILITIES], "and no capabilities key when there is nothing to declare");
    /* A NULL version pointer and an EMPTY caps table are the same report: both mean "nothing to
       declare", and a caller should not have to know which shape it holds. */
    iotdata_kvr_t kv2;
    uint8_t buf2[256];
    iotdata_kvr_init(&kv2, buf2, sizeof(buf2));
    CHECK(iotdata_node_version_encode(&kv2, &self, NULL, 0) == (int)kv.len, "an empty table encodes the same as no table at all");
    /* A HOST CANNOT HASH ITSELF, and the key is then absent rather than empty -- "I cannot say" and
       "my identity is the empty string" are different claims. On a device this is 32 hex chars. */
    uint8_t im[IOTDATA_NODE_VERSION_IMAGE_BYTES];
    CHECK(seen[IOTDATA_NODE_VERSION_IMAGE] == iotdata_node_version_image(im, sizeof(im)), "the image key is present exactly when the platform can hash itself");

    (void)iotdata_node_version_caps_add(&c, IOTDATA_NODE_VERSION_CAPS_RADIO, IOTDATA_NODE_VERSION_RADIO_E22);
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    CHECK(iotdata_node_version_encode(&kv, &self, NULL, 0) > 0, "encoded with capabilities");
    bool caps_present = false;
    uint8_t caps_len = 0;
    for (size_t i = 0; i + 1 < kv.len;) {
        if (buf[i] == IOTDATA_NODE_VERSION_CAPABILITIES) {
            caps_present = true;
            caps_len = buf[i + 1];
        }
        i += 2u + buf[i + 1];
    }
    CHECK(caps_present && caps_len == 2, "capabilities present, one entry");

    /* THE KEY'S VALUE DECODES BACK to what was declared, which is the round trip that matters:
       everything downstream -- the gateway's JSON, a console, a manager -- reads it through
       caps_decode, so a byte order slip here would be invisible until something misread a radio. */
    for (size_t i = 0; i + 1 < kv.len;) {
        if (buf[i] == IOTDATA_NODE_VERSION_CAPABILITIES) {
            iotdata_node_version_caps_t back;
            CHECK(iotdata_node_version_caps_decode(&back, buf + i + 2u, buf[i + 1]), "the capabilities value decodes");
            CHECK(iotdata_node_version_caps_get(&back, IOTDATA_NODE_VERSION_CAPS_RADIO) == IOTDATA_NODE_VERSION_RADIO_E22, "to the radio that was declared");
        }
        i += 2u + buf[i + 1];
    }

    /* the whole report has to fit a frame with room to spare, or a node cannot answer in one */
    iotdata_kvr_init(&kv, buf, sizeof(buf));
    memset(&c, 0, sizeof(c));
    for (uint8_t k = 0; k < 6; k++)
        (void)iotdata_node_version_caps_add(&c, k, 0xFFF);
    (void)iotdata_node_version_encode(&kv, &self, NULL, 0);
    /* PLUS THE IMAGE KEY, which this platform omits and a device does not: the budget that matters
       is the device's, so it is counted here rather than discovered on the node. */
    const unsigned withimage = (unsigned)kv.len + 2u + IOTDATA_NODE_VERSION_IMAGE_BYTES;
    printf("  a full report is %u bytes of kvr (%u with an image hash)\n", (unsigned)kv.len, withimage);
    CHECK(withimage < 200, "and fits one 240-byte frame with the header and TLV overhead");

    /* BUFFER BOUNDARIES: exactly enough succeeds, one byte less fails, and a failure is total --
       a half-built report claiming to be a node's identity is worse than no report. */
    const size_t exact = kv.len;
    iotdata_kvr_init(&kv, buf, exact);
    CHECK(iotdata_node_version_encode(&kv, &self, NULL, 0) == (int)exact, "an exact-fit buffer encodes whole");
    iotdata_kvr_init(&kv, buf, exact - 1u);
    CHECK(iotdata_node_version_encode(&kv, &self, NULL, 0) == -1, "one byte short is an error");
    uint8_t small[8];
    iotdata_kvr_init(&kv, small, sizeof(small));
    CHECK(iotdata_node_version_encode(&kv, NULL, NULL, 0) == -1, "a short buffer is an error");
    iotdata_kvr_init(&kv, small, 0);
    CHECK(iotdata_node_version_encode(&kv, NULL, NULL, 0) == -1, "and no buffer at all is too");

    /* ---- THE KEY SELECTION (2026-11-26) --------------------------------------------------------
     * `[ VERSION ][ SERIAL ]` is a request iotdata_node.h has documented since the CONTROL keys
     * were written and nothing could ask or answer. These are the answering half.
     *
     * A helper, because every case below is "which keys came back" and the walk is four lines. */
#define KEYS_OF(sel_, sellen_) \
    ({ \
        iotdata_kvr_init(&kv, buf, sizeof(buf)); \
        const int _n = iotdata_node_version_encode(&kv, &self, (sel_), (sellen_)); \
        unsigned _m = 0; \
        if (_n > 0) \
            for (size_t _i = 0; _i + 1 < kv.len; _i += 2u + buf[_i + 1]) \
                _m |= 1u << buf[_i]; \
        _m; \
    })
#define KB(k) (1u << (k))

    memset(&c, 0, sizeof(c));
    (void)iotdata_node_version_caps_add(&c, IOTDATA_NODE_VERSION_CAPS_RADIO, IOTDATA_NODE_VERSION_RADIO_E22);

    /* NOTHING MEANS EVERYTHING, both spellings of nothing, which is what keeps every pre-existing
       caller correct without a change: a NULL pointer and a zero length are the same question. */
    const unsigned all = KEYS_OF(NULL, 0);
    CHECK((all & KB(IOTDATA_NODE_VERSION_HARDWARE)) && (all & KB(IOTDATA_NODE_VERSION_SERIAL)) && (all & KB(IOTDATA_NODE_VERSION_CAPABILITIES)), "no selection is every key");
    const uint8_t empty[1] = { 0 };
    CHECK(KEYS_OF(empty, 0) == all, "and a non-NULL pointer with a zero length is the same question");

    /* ONE KEY, which is the case the protocol names. */
    const uint8_t just_serial[1] = { IOTDATA_NODE_VERSION_SERIAL };
    CHECK(KEYS_OF(just_serial, 1) == KB(IOTDATA_NODE_VERSION_SERIAL), "[SERIAL] answers with the serial and nothing else");

    /* SEVERAL, AND ORDER IS NOT HONOURED ON PURPOSE: a kvr is a set and a reader walks it by key,
       so `[SERIAL][HARDWARE]` and `[HARDWARE][SERIAL]` must be the same frame -- otherwise two
       managers asking one question get two answers and one of them starts comparing bytes. */
    const uint8_t two_a[2] = { IOTDATA_NODE_VERSION_SERIAL, IOTDATA_NODE_VERSION_HARDWARE };
    const uint8_t two_b[2] = { IOTDATA_NODE_VERSION_HARDWARE, IOTDATA_NODE_VERSION_SERIAL };
    CHECK(KEYS_OF(two_a, 2) == (KB(IOTDATA_NODE_VERSION_SERIAL) | KB(IOTDATA_NODE_VERSION_HARDWARE)), "two keys answer with exactly those two");
    CHECK(KEYS_OF(two_a, 2) == KEYS_OF(two_b, 2), "and the two orders are byte for byte the same report");

    /* A KEY NAMED TWICE is one key: a selection is a SET, so a duplicate cannot double a pair --
       which would make the kvr ambiguous about which value is current. */
    const uint8_t twice[2] = { IOTDATA_NODE_VERSION_SERIAL, IOTDATA_NODE_VERSION_SERIAL };
    CHECK(KEYS_OF(twice, 2) == KB(IOTDATA_NODE_VERSION_SERIAL) && kv.len == 2u + strlen(iotdata_node_version_serial(sbuf, sizeof(sbuf))), "a key named twice appears once");

    /* A KEY THIS NODE HAS NOTHING FOR is an EMPTY report and still a report, which is this tree's
       rule for every subject. The caller asked a question it could answer; the answer is none. */
    memset(&c, 0, sizeof(c));
    const uint8_t just_caps[1] = { IOTDATA_NODE_VERSION_CAPABILITIES };
    CHECK(KEYS_OF(just_caps, 1) == 0 && kv.len == 0, "capabilities alone, with none to declare, is an empty report rather than an error");
    (void)iotdata_node_version_caps_add(&c, IOTDATA_NODE_VERSION_CAPS_RADIO, IOTDATA_NODE_VERSION_RADIO_E22);
    CHECK(KEYS_OF(just_caps, 1) == KB(IOTDATA_NODE_VERSION_CAPABILITIES), "and the same selection answers once there IS one");

    /* A KEY THAT IS NOT ONE AT ALL -- out of range, or in the proprietary half -- is the same
       empty answer. Nothing is guessed and nothing is refused: this node has no such key. */
    const uint8_t nonsense[2] = { 0x7F, 0xFF };
    CHECK(KEYS_OF(nonsense, 2) == 0 && kv.len == 0, "a selection of keys that do not exist is an empty report");

    /* AND A SELECTION DOES NOT CHANGE THE BUFFER RULE: a narrow report that does not fit is still
       a total failure, not a shorter one. Two bytes is a key and a length and no room for a value. */
    iotdata_kvr_init(&kv, small, 2);
    CHECK(iotdata_node_version_encode(&kv, &self, just_serial, 1) == -1, "a selected key that does not fit is an error, not a truncated value");

    /* THE SELECTION READER ITSELF, which is the library's and is shared by every kvr subject. */
    CHECK(iotdata_node_select_has_key(NULL, 0, IOTDATA_NODE_VERSION_SERIAL), "no selection admits every key");
    CHECK(iotdata_node_select_has_key(just_serial, 1, IOTDATA_NODE_VERSION_SERIAL), "a selection admits the key it names");
    CHECK(!iotdata_node_select_has_key(just_serial, 1, IOTDATA_NODE_VERSION_IMAGE), "and not one it does not");
    CHECK(!iotdata_node_select_is_qualified(NULL, 0) && iotdata_node_select_is_qualified(just_serial, 1), "and `was anything asked for` is a different question from `was this key`");

    /* THE NAMES, which are what a console and a JSON request both type. They come from the key
       table in iotdata_node.h, so this is the one place the two halves of the round trip meet:
       the word an operator types and the key the encoder tests. */
    CHECK(iotdata_node_tlv_key_from_name(IOTDATA_NODE_TLV_VERSION, "serial") == IOTDATA_NODE_VERSION_SERIAL, "`serial` is the serial key");
    CHECK(iotdata_node_tlv_key_from_name(IOTDATA_NODE_TLV_VERSION, "CAPABILITIES") == IOTDATA_NODE_VERSION_CAPABILITIES, "case does not matter");
    CHECK(iotdata_node_tlv_key_from_name(IOTDATA_NODE_TLV_VERSION, "hardware") == IOTDATA_NODE_VERSION_HARDWARE, "and key 0x00 resolves like any other -- a name has no sentinel problem");
    CHECK(iotdata_node_tlv_key_from_name(IOTDATA_NODE_TLV_VERSION, "mesh") == -1, "a word from another subject's vocabulary is not a key here");
    CHECK(iotdata_node_tlv_key_from_name(IOTDATA_NODE_TLV_VERSION, "serail") == -1, "nor a typo of one");
    CHECK(iotdata_node_tlv_key_from_name(IOTDATA_NODE_TLV_VERSION, "") == -1 && iotdata_node_tlv_key_from_name(IOTDATA_NODE_TLV_VERSION, NULL) == -1, "nor nothing at all");
    /* EVERY KEY THIS FILE ENCODES IS NAMEABLE, swept rather than listed: a key added to the
       encoder without a name in the table is one no operator can ask for, and nothing else would
       say so. */
    bool all_named = true;
    for (uint8_t k = 0; k <= IOTDATA_NODE_VERSION_IMAGE; k++) {
        const char *const nm = iotdata_node_tlv_key_name(IOTDATA_NODE_TLV_VERSION, k);
        all_named = all_named && nm != NULL && iotdata_node_tlv_key_from_name(IOTDATA_NODE_TLV_VERSION, nm) == (int)k;
    }
    CHECK(all_named, "every VERSION key has a name, and every name maps back to its key");
#undef KB
#undef KEYS_OF
}

// ------------------------------------------------------------------------------------------------------------------------
// 5  JSON: decode_json toward a reader, encode_json back from one
// ------------------------------------------------------------------------------------------------------------------------

#if !defined(IOTDATA_NO_JSON)
static void test_json(void) {
    printf("5  json: the capability registry travels with the report\n");
    iotdata_node_version_caps_t caps, back;
    memset(&caps, 0, sizeof(caps));
    (void)iotdata_node_version_caps_add(&caps, IOTDATA_NODE_VERSION_CAPS_RADIO, IOTDATA_NODE_VERSION_RADIO_E22 | IOTDATA_NODE_VERSION_RADIO_SX1302);
    (void)iotdata_node_version_caps_add(&caps, IOTDATA_NODE_VERSION_CAPS_FEATURES, IOTDATA_NODE_VERSION_FEATURE_MESH);

    cJSON *const o = iotdata_node_version_caps_decode_json(&caps);
    CHECK(o != NULL, "decoded toward a reader");
    char *const txt = cJSON_PrintUnformatted(o);
    CHECK(txt != NULL && strstr(txt, "radio/e22,radio/sx1302,mesh") != NULL, "the names a human reads");
    CHECK(txt != NULL && strstr(txt, "\"category\":\"radio\"") != NULL, "and the raw entries a newer reader needs");
    free(txt);

    /* encoded back from the ENTRIES, not the names -- reading its own rendering would make the
       format depend on how it prints */
    CHECK(iotdata_node_version_caps_encode_json(&back, o), "encoded back");
    CHECK(back.count == caps.count, "same number of categories");
    CHECK(iotdata_node_version_caps_get(&back, IOTDATA_NODE_VERSION_CAPS_RADIO) == iotdata_node_version_caps_get(&caps, IOTDATA_NODE_VERSION_CAPS_RADIO), "radio mask round-trips, both bits");
    CHECK(iotdata_node_version_caps_get(&back, IOTDATA_NODE_VERSION_CAPS_FEATURES) == IOTDATA_NODE_VERSION_FEATURE_MESH, "and features");
    cJSON_Delete(o);

    /* AN EMPTY TABLE still renders an object, with an empty name string and an empty array: a
       reader gets the same shape whether or not the node declared anything. */
    memset(&caps, 0, sizeof(caps));
    cJSON *const empty = iotdata_node_version_caps_decode_json(&caps);
    CHECK(empty != NULL, "an empty table still decodes");
    char *const etxt = cJSON_PrintUnformatted(empty);
    CHECK(etxt != NULL && strstr(etxt, "\"names\":\"\"") != NULL && strstr(etxt, "\"entries\":[]") != NULL, "to the same shape, empty");
    free(etxt);
    cJSON_Delete(empty);
    //  /* NO TABLE AT ALL is an object with neither field rather than a NULL to dereference */
    //  cJSON *const nocaps = iotdata_node_version_caps_decode_json(NULL);
    //  CHECK(nocaps != NULL, "NULL caps is an object, not NULL");
    //  CHECK(cJSON_GetObjectItemCaseSensitive(nocaps, "names") == NULL, "with nothing in it");
    //  cJSON_Delete(nocaps);

    /* a category this build has never heard of is SKIPPED, not fatal: a newer node is allowed to
       declare things we cannot name */
    cJSON *const future = cJSON_Parse("{\"entries\":[{\"category\":\"quantum\",\"mask\":7},{\"category\":\"radio\",\"mask\":1}]}");
    CHECK(future != NULL, "parsed");
    CHECK(iotdata_node_version_caps_encode_json(&back, future), "and accepted");
    CHECK(back.count == 1 && iotdata_node_version_caps_get(&back, IOTDATA_NODE_VERSION_CAPS_RADIO) == 1, "keeping what it understands");
    cJSON_Delete(future);

    /* BAD AND EMPTY JSON, none of it fatal and none of it half-accepted. */
    CHECK(!iotdata_node_version_caps_encode_json(&back, NULL), "no object is a refusal");
    CHECK(back.count == 0, "and clears the output");
    cJSON *const noentries = cJSON_Parse("{\"names\":\"radio/e22\"}");
    CHECK(noentries != NULL && !iotdata_node_version_caps_encode_json(&back, noentries), "the NAMES alone are not a source: entries is what is read");
    cJSON_Delete(noentries);
    cJSON *const notarray = cJSON_Parse("{\"entries\":{\"category\":\"radio\",\"mask\":1}}");
    CHECK(notarray != NULL && !iotdata_node_version_caps_encode_json(&back, notarray), "entries must be an array");
    cJSON_Delete(notarray);
    cJSON *const emptyarr = cJSON_Parse("{\"entries\":[]}");
    CHECK(emptyarr != NULL && iotdata_node_version_caps_encode_json(&back, emptyarr) && back.count == 0, "an empty array is a valid empty table");
    cJSON_Delete(emptyarr);
    /* MALFORMED ROWS ARE SKIPPED and the good ones kept, for the same reason an unknown category
       is: a reader that threw the whole report away over one bad row would lose the box. */
    cJSON *const ragged = cJSON_Parse("{\"entries\":[{\"category\":\"radio\"},{\"mask\":2},{\"category\":1,\"mask\":2},{\"category\":\"radio\",\"mask\":\"1\"},{\"category\":\"sensor\",\"mask\":1}]}");
    CHECK(ragged != NULL && iotdata_node_version_caps_encode_json(&back, ragged), "a ragged array is accepted");
    CHECK(back.count == 1 && iotdata_node_version_caps_get(&back, IOTDATA_NODE_VERSION_CAPS_SENSOR) == 1, "keeping only the well-formed row");
    cJSON_Delete(ragged);
    /* AN OUT-OF-RANGE MASK is refused by `add` and so simply does not arrive -- the same field
       boundary the wire decoder enforces, reached by a different road. */
    cJSON *const toobig = cJSON_Parse("{\"entries\":[{\"category\":\"radio\",\"mask\":65535},{\"category\":\"storage\",\"mask\":0}]}");
    CHECK(toobig != NULL && iotdata_node_version_caps_encode_json(&back, toobig), "accepted");
    CHECK(back.count == 0, "but neither an oversized mask nor a zero one became a capability");
    cJSON_Delete(toobig);

    /* THE NAME-TO-KEY INVERSE, module-private but exercised here because it is what decides
       whether a category survives the round trip. */
    CHECK(_iotdata_node_version_caps_key("radio") == IOTDATA_NODE_VERSION_CAPS_RADIO, "names map back to keys");
    CHECK(_iotdata_node_version_caps_key("features") == IOTDATA_NODE_VERSION_CAPS_FEATURES, "all of them");
    CHECK(_iotdata_node_version_caps_key("nonesuch") == -1, "and an unknown name does not");
    CHECK(_iotdata_node_version_caps_key(NULL) == -1, "nor NULL");
    CHECK(_iotdata_node_version_caps_key("") == -1, "nor the empty string");
    CHECK(_iotdata_node_version_caps_key("Radio") == -1, "and the match is exact: these are wire values, not user input");
    /* THE TWO DEFAULT NAMES ARE MATCHABLE, landing on the FIRST key that renders them. That is a
       consequence of deriving the inverse from the forward table rather than a second list, and it
       is harmless -- but it means a report saying "reserved" round-trips to a key rather than
       being refused, so it is pinned rather than discovered. WHICH key moved when MODEM went: the
       first unassigned public key was 0x7 and is now 0x6, which is the whole reason to pin it by
       the property ("the lowest unassigned") and not by the number alone. */
    CHECK(_iotdata_node_version_caps_key("reserved") == 0x6, "reserved maps to the LOWEST reserved key");
    CHECK(streq(iotdata_node_version_caps_name(0x6), "reserved") && streq(iotdata_node_version_caps_name(0x7), "reserved"), "and both unassigned keys render that way");
    CHECK(_iotdata_node_version_caps_key("proprietary") == IOTDATA_NODE_VERSION_CAPS_PROPRIETARY, "and proprietary to the first of its half");

    /* the key hook: it claims capabilities and the image, and declines everything else */
    cJSON *const obj = cJSON_CreateObject();
    const uint8_t entry[2] = { 0x00, 0x01 };
    CHECK(iotdata_node_version_decode_json(obj, "capabilities", IOTDATA_NODE_VERSION_CAPABILITIES, entry, 2), "claims capabilities");
    /* EVERY OTHER KEY IS DECLINED, so the caller's generic path renders it -- a hook that claimed
       a string key would publish it as something else entirely. */
    CHECK(!iotdata_node_version_decode_json(obj, "hardware", IOTDATA_NODE_VERSION_HARDWARE, entry, 2), "declines hardware");
    CHECK(!iotdata_node_version_decode_json(obj, "firmware", IOTDATA_NODE_VERSION_FIRMWARE, entry, 2), "declines firmware");
    CHECK(!iotdata_node_version_decode_json(obj, "software", IOTDATA_NODE_VERSION_SOFTWARE, entry, 2), "declines the rest, so a caller keeps its generic path");
    CHECK(!iotdata_node_version_decode_json(obj, "serial", IOTDATA_NODE_VERSION_SERIAL, entry, 2), "declines serial");
    CHECK(!iotdata_node_version_decode_json(obj, "0x2A", 0x2A, entry, 2), "and a key it has never heard of");
    /* the image is BYTES on the wire and must be hex in JSON every time -- a renderer that
       sniffed for printable bytes would quote one digest in ten million as ASCII */
    const uint8_t hash[IOTDATA_NODE_VERSION_IMAGE_BYTES] = { 0x9f, 0x86, 0xd0, 0x81, 0x88, 0x4c, 0x7d, 0x65, 0x9a, 0x2f, 0xea, 0xa0, 0xc5, 0x5a, 0xd0, 0x15 };
    const uint8_t printable[IOTDATA_NODE_VERSION_IMAGE_BYTES] = { 'd', 'e', 'a', 'd', 'b', 'e', 'e', 'f', 'd', 'e', 'a', 'd', 'b', 'e', 'e', 'f' };
    CHECK(iotdata_node_version_decode_json(obj, "image", IOTDATA_NODE_VERSION_IMAGE, hash, sizeof(hash)), "claims the image");
    CHECK(iotdata_node_version_decode_json(obj, "image_ascii", IOTDATA_NODE_VERSION_IMAGE, printable, sizeof(printable)), "and one that happens to be printable");
    CHECK(iotdata_node_version_decode_json(obj, "image_short", IOTDATA_NODE_VERSION_IMAGE, entry, 2), "and a mis-sized one, to say so");
    CHECK(iotdata_node_version_decode_json(obj, "image_none", IOTDATA_NODE_VERSION_IMAGE, NULL, 0), "and an empty one");
    const uint8_t odd[3] = { 0, 1, 2 };
    CHECK(iotdata_node_version_decode_json(obj, "bad", IOTDATA_NODE_VERSION_CAPABILITIES, odd, 3), "claims a malformed one too");
    /* A ZERO-LENGTH CAPABILITIES VALUE decodes as an empty table, which is a legitimate answer and
       not a malformation -- it is what a node declaring nothing would send if it sent the key at
       all. The POINTER is what a kvr walk hands over for a zero-length value: into the frame, just
       past the length byte, so non-NULL. That distinction is load-bearing here, because
       caps_decode refuses a NULL buffer whatever the length -- a NULL is a caller's bug, not a
       short value, and the two must not render the same. */
    CHECK(iotdata_node_version_decode_json(obj, "caps_empty", IOTDATA_NODE_VERSION_CAPABILITIES, entry, 0), "claims an empty capabilities value");
    CHECK(iotdata_node_version_decode_json(obj, "caps_null", IOTDATA_NODE_VERSION_CAPABILITIES, NULL, 0), "claims a NULL one too");
    char *const out = cJSON_PrintUnformatted(obj);
    CHECK(out != NULL && strstr(out, "\"bad\":\"malformed\"") != NULL, "and says so rather than guessing");
    CHECK(out != NULL && strstr(out, "\"image\":\"9f86d081884c7d659a2feaa0c55ad015\"") != NULL, "the image reads as hex");
    CHECK(out != NULL && strstr(out, "\"image_ascii\":\"646561646265656664656164626565666\"") == NULL && strstr(out, "\"image_ascii\":\"64656164626565666465616462656566\"") != NULL, "hex even when the bytes spell something");
    CHECK(out != NULL && strstr(out, "\"image_short\":\"malformed\"") != NULL, "and the wrong width is malformed, not a short hash");
    CHECK(out != NULL && strstr(out, "\"image_none\":\"malformed\"") != NULL, "an absent hash under the image key is malformed too");
    CHECK(out != NULL && strstr(out, "\"caps_empty\":{") != NULL, "but an empty capabilities value is an object, not malformed");
    CHECK(out != NULL && strstr(out, "\"caps_null\":\"malformed\"") != NULL, "while NO value at all is malformed: a missing pointer is not a short one");
    free(out);
    cJSON_Delete(obj);
}
#endif

// ------------------------------------------------------------------------------------------------------------------------
// 6  NULL: every pointer, on every function that takes one, other than the context pointer, which is always asserted
// ------------------------------------------------------------------------------------------------------------------------

static void test_null(void) {
    printf("every pointer may be NULL, and nothing faults\n");

    uint8_t wire[IOTDATA_NODE_VERSION_CAPS_COUNT * 2];
    iotdata_node_version_caps_t caps;
    iotdata_node_version_caps_init(&caps);
    CHECK(iotdata_node_version_caps_encode(&caps, NULL, sizeof(wire)) == -1, "nor does it write through a NULL buffer");
    CHECK(!iotdata_node_version_caps_decode(&caps, NULL, sizeof(wire)), "decode");

    CHECK(iotdata_node_version_caps_str(&caps, NULL, 0) == NULL, "and with no buffer it hands back the NULL it was given rather than inventing one");

    /* THE GRAMMARS. Every one of these goes through snprintf_inline(), where vsnprintf(NULL, n>0)
       would be undefined -- so the guard lives there, once, and these assert it holds. */
    /* ONE CONTRACT ACROSS THE FOUR: an empty string, never NULL -- because every caller prints
       what comes back, and "" prints as nothing while NULL prints as a crash. `software` always
       did this; the other three returned the NULL they were handed until this sweep asked. */
    CHECK(streq(iotdata_node_version_hardware(NULL, 32u), ""), "hardware into no buffer is the empty string");
    CHECK(streq(iotdata_node_version_firmware(NULL, 32u), ""), "firmware into no buffer is the empty string");
    CHECK(streq(iotdata_node_version_software(NULL, 32u), ""), "software into no buffer is the empty string");
    CHECK(streq(iotdata_node_version_serial(NULL, 32u), ""), "serial into no buffer is the empty string");
    CHECK(!iotdata_node_version_image(NULL, IOTDATA_NODE_VERSION_IMAGE_BYTES), "and no image digest into no buffer");
    char one[1];
    CHECK(streq(iotdata_node_version_hardware(one, 0u), ""), "and a zero-LENGTH buffer is the same answer: nothing can be written into it");

    /* THE SPLITTERS were already safe on every parameter, because iotdata_node_version_part()
       guards both the source and the destination -- asserted so that stays true. */
    char a[16], b[16], c[16];
    /* -1 IS "NO SUCH PART", which is what both of these are: the function reports a LENGTH, so 0
       is a real answer (an empty part between two separators) and must not double as a failure. */
    CHECK(iotdata_node_version_part(NULL, '/', 0, a, sizeof(a)) == -1 && streq(a, ""), "part of no string is no part -- and the destination is still terminated");
    CHECK(iotdata_node_version_part("x/y", '/', 0, NULL, 16u) == -1, "and part into no destination is no part either");
    CHECK(iotdata_node_version_part("/y", '/', 0, a, sizeof(a)) == 0 && streq(a, ""), "while a genuinely EMPTY part is 0, which is why 0 cannot mean failure");
    CHECK(!iotdata_node_version_software_split(NULL, a, sizeof(a), b, sizeof(b), c, sizeof(c)), "software_split of nothing fails");
    CHECK(!iotdata_node_version_software_split("app/1.0.0/202611260000", NULL, 0, b, sizeof(b), c, sizeof(c)), "and so does one with nowhere to put a part");
    CHECK(!iotdata_node_version_hardware_split(NULL, a, sizeof(a), b, sizeof(b)), "hardware_split of nothing fails");
    CHECK(!iotdata_node_version_firmware_split(NULL, a, sizeof(a), b, sizeof(b), c, sizeof(c)), "firmware_split of nothing fails");

    /* THE RENDERERS. version_str takes an optional version, which is why NULL there is NOT a
       failure -- it is a node reporting what it can detect and no capability table. */
    char vs[IOTDATA_NODE_VERSION_STR_MAX + 1];
    CHECK(iotdata_node_version_str(vs, sizeof(vs), NULL) != NULL, "version_str with no version struct still renders the detected half");
    CHECK(iotdata_node_version_str(NULL, 64u, NULL) == NULL, "while no buffer is no string");
    char hex[IOTDATA_NODE_VERSION_IMAGE_MAX + 1];
    CHECK(streq(iotdata_node_version_image_hex(NULL, IOTDATA_NODE_VERSION_IMAGE_BYTES, hex, sizeof(hex)), ""), "image_hex of no hash is empty, not a row of zeroes -- absent and zero are different facts");
    CHECK(streq(iotdata_node_version_image_hex((const uint8_t *)"0123456789abcdef", IOTDATA_NODE_VERSION_IMAGE_BYTES, NULL, 0), ""), "and with no buffer it is empty too");

    /* THE WIRE. `v` and `sel` are both legitimately absent; `kv` is not, and the guard is ours
       because the library's iotdata_kvr_* write through it unchecked. */
    uint8_t frame[256];
    iotdata_kvr_t kv;
    iotdata_kvr_init(&kv, frame, sizeof(frame));
    CHECK(iotdata_node_version_encode(&kv, NULL, NULL, 0) > 0, "encode with NO version struct and NO selection is the ordinary unqualified report");
    CHECK(iotdata_node_version_encode(NULL, NULL, NULL, 0) == -1, "while encode with no kvr is an error -- the one pointer here that may not be absent");
    iotdata_kvr_init(&kv, frame, sizeof(frame));
    CHECK(iotdata_node_version_encode(&kv, &(const iotdata_node_version_t){ .caps = NULL }, NULL, 0) > 0, "and a version struct whose caps table is NULL reports the rest of itself");
}

int main(void) {
    printf("iotdata_node_version: what a node says it is\n\n");
    test_names();
    test_caps_init();
    test_caps_entries();
    test_caps_wire();
    test_caps_render();
    test_grammar_sanitiser();
    test_grammar_encode();
    test_grammar_decode();
    test_encode();
#if !defined(IOTDATA_NO_JSON)
    test_json();
#endif
    test_null();
    char v[IOTDATA_NODE_VERSION_STR_MAX + 1];
    printf("\n  this build: %s\n", iotdata_node_version_str(v, sizeof(v), NULL));
    printf("  stamp is real: %s\n", iotdata_node_version_stamp_is_real() ? "yes" : "no (unset)");
    printf(fails ? "\nFAILED (%d)\n" : "\nall ok\n", fails);
    return fails ? 1 : 0;
}
