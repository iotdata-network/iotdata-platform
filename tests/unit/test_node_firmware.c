//
// test_node_firmware.c - the PROBATION an image serves, and what the protocol is told about it.
//
// THREE BUILDS OF THIS ONE FILE, because the header has three configurations and two of them are
// what a host really is:
//
//   (none)           no d_firmware provider named in the build at all
//   FIRMWARE_LINUX   device/d_firmware_linux.h: a provider that answers "this platform has no slots"
//   FIRMWARE_FAKE    a SCRIPTED provider, defined below, that can report any slot and any state
//
// THE FIRST TWO ARE INDISTINGUISHABLE FROM ABOVE, and that is asserted rather than regretted: a
// build that FORGOT its provider answers exactly like a host that correctly has nothing to say.
// Nothing in the code can tell them apart, so the only defence is the app's include list, and the
// test that says so is here to stop someone "fixing" it later by making absence an error.
//
// THE THIRD IS WHY THE SPLIT HAPPENED. Until the esp_ota_* calls moved down into
// device/d_firmware_esp32.h, the probation clock could not run on a host at all -- the whole policy
// was inside #if defined(ESP_PLATFORM) and no host suite could reach a line of it. It is platform
// free now, so a scripted provider reaches all of it: the period boundary, the retry, the wrap, and
// the two mappings into the wire's vocabulary.
//
// WHAT IS STILL NOT COVERED HERE, said plainly: d_firmware_esp32.h itself. Whether esp_ota's enum
// really maps the way _d_firmware_state_of says, and whether a factory subtype really reads back as
// it should, are questions about the device layer and need the device layer to be testable. That is
// a separate job and deliberately not started.
//

#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "iotdata_variant.h"
#include "iotdata.c"
#include "iotdata_node.h"
#include "device/d_format.h" /* snprintf_inline, which the wording below goes through */

/* ------------------------------------------------------------------------------------------- */
/* THE PROVIDER, chosen by the build. See the header comment.                                   */

#if defined(FIRMWARE_FAKE)

#include "device/d_firmware.h"

#define D_FIRMWARE_PROVIDED 1
#define D_FIRMWARE_SLOTTED  1

typedef struct {
    bool answers; /* false: no slot to speak of -- what an unslotted platform says */
    uint8_t slot;
    d_firmware_state_t state;
    uint32_t address, size_bytes;
    const char *label;
    bool fallback_present, fallback_described;
    const char *fb_label, *fb_project, *fb_version;
    bool confirm_ok, can_rollback, rollback_ok;
    int n_slot, n_image, n_confirm, n_rollback, n_can_rollback;
} fake_fw_t;

static fake_fw_t fw;

static inline bool firmware_slot(uint8_t *const out_slot, d_firmware_state_t *const out_state) {
    fw.n_slot++;
    if (!fw.answers)
        return false;
    if (out_slot != NULL)
        *out_slot = fw.slot;
    if (out_state != NULL)
        *out_state = fw.state;
    return true;
}

static inline bool firmware_image(d_firmware_image_t *const out) {
    fw.n_image++;
    if (out == NULL || !fw.answers)
        return false;
    memset(out, 0, sizeof(*out));
    out->slot = fw.slot;
    out->state = fw.state;
    out->address = fw.address;
    out->size_bytes = fw.size_bytes;
    (void)snprintf(out->label, sizeof(out->label), "%s", fw.label != NULL ? fw.label : "");
    out->fallback_present = fw.fallback_present;
    out->fallback_described = fw.fallback_described;
    (void)snprintf(out->fallback_label, sizeof(out->fallback_label), "%s", fw.fb_label != NULL ? fw.fb_label : "");
    (void)snprintf(out->fallback_project, sizeof(out->fallback_project), "%s", fw.fb_project != NULL ? fw.fb_project : "");
    (void)snprintf(out->fallback_version, sizeof(out->fallback_version), "%s", fw.fb_version != NULL ? fw.fb_version : "");
    return true;
}

static inline bool firmware_confirm(void) {
    fw.n_confirm++;
    return fw.confirm_ok;
}
static inline bool firmware_rollback_possible(void) {
    fw.n_can_rollback++;
    return fw.can_rollback;
}
static inline bool firmware_rollback(void) {
    fw.n_rollback++;
    return fw.rollback_ok;
}

/* A SLOT THAT ANSWERS, as the starting point every group below edits one field of. */
static void fake_reset(void) {
    memset(&fw, 0, sizeof(fw));
    fw.answers = true;
    fw.slot = 1u;
    fw.state = D_FIRMWARE_STATE_VALID;
    fw.address = 0x110000u;
    fw.size_bytes = 1536u * 1024u;
    fw.label = "ota_1";
    fw.confirm_ok = true;
}

#elif defined(FIRMWARE_LINUX)

#include "device/d_firmware_linux.h"

#endif

#include "iotdata_node_firmware.h"

/* ------------------------------------------------------------------------------------------- */

static int fails = 0;
/* EVERY NAME COMPARISON GOES THROUGH HERE: half of what the NULL group asserts is that a call
   returns "" rather than NULL, and a bare strcmp against NULL FAULTS -- turning a failed assertion
   into a crash with no line number. The same helper, for the same reason, as in test_node_utils.c. */
static bool streq(const char *const a, const char *const b) {
    return a != NULL && b != NULL && strcmp(a, b) == 0;
}
static bool has(const char *const hay, const char *const needle) {
    return hay != NULL && needle != NULL && strstr(hay, needle) != NULL;
}
#define CHECK(c, m) \
    do { \
        if (!(c)) { \
            printf("  FAIL: %s (line %d)\n", m, __LINE__); \
            fails++; \
        } \
    } while (0)

#define PERIOD_MS ((uint32_t)IOTDATA_NODE_FIRMWARE_VALIDATE_S * 1000u)

/* ------------------------------------------------------------------------------------------- */
/* WHAT EVERY BUILD OWES, provider or not. Three functions must answer without faulting and     */
/* without inventing anything, because an application calls them before it knows what it is on. */

static void test_contract(void) {
    printf("\nevery build answers the same three questions, whoever is underneath\n");

    char buf[IOTDATA_NODE_FIRMWARE_STR_MAX + 1];
    CHECK(iotdata_node_firmware_str(buf, sizeof(buf)) != NULL, "firmware_str never returns NULL -- every caller prints what comes back");
    CHECK(buf[0] != '\0', "and never the empty string for a legal buffer: there is always something to say");
    CHECK(strlen(buf) <= IOTDATA_NODE_FIRMWARE_STR_MAX, "the line fits the size the header advertises, which is what every caller sizes against");

    /* THE BUFFER IS NOT OPTIONAL and the degradation is the documented one. */
    CHECK(streq(iotdata_node_firmware_str(NULL, sizeof(buf)), ""), "firmware_str with NO buffer is the empty string, never NULL");
    CHECK(streq(iotdata_node_firmware_str(buf, 0u), ""), "and a zero-length buffer is the same answer: nothing can be written into it");

    /* image_status's out-parameter IS required: there is nowhere to put the answer without it. */
    CHECK(!iotdata_node_firmware_image_status(NULL), "image_status with nowhere to report refuses rather than pretending");
}

/* ------------------------------------------------------------------------------------------- */

#if !defined(FIRMWARE_FAKE)

/* THE TWO INERT BUILDS, asserted to be identical. See the header comment: this is the known
   hazard, pinned so that nobody turns a forgotten include into a compile error by accident and
   nobody turns a real "no slots here" platform into a fault. */
static void test_unslotted(void) {
    printf("\na platform with no slots, and a build that forgot to say: the same answers\n");

    uint8_t packed = 0xA5u;
    CHECK(!iotdata_node_firmware_image_status(&packed), "image_status refuses: there is no slot to describe");
    CHECK(packed == 0xA5u, "AND LEAVES THE CALLER'S BYTE ALONE -- a refused read must not write a misleading zero");

    char buf[IOTDATA_NODE_FIRMWARE_STR_MAX + 1];
    CHECK(has(iotdata_node_firmware_str(buf, sizeof(buf)), "not a slotted platform"), "firmware_str says so in words: it is an answer, not a failure");

    CHECK(!iotdata_node_firmware_rollback_possible(), "there is nowhere to roll back to");
    CHECK(!iotdata_node_firmware_rollback(), "and rolling back refuses rather than rebooting into a hole");

    /* AND THE CLOCK NEVER ARMS, which is the property that makes tick() free to call from a host
       loop: no provider can report PENDING, so no amount of time produces an event. */
    iotdata_node_firmware_begin(0u);
    CHECK(!iotdata_node_firmware_on_probation(), "begin() finds nothing on probation, because nothing here can be");
    CHECK(iotdata_node_firmware_tick(0u) == IOTDATA_NODE_FIRMWARE_EVENT_NONE, "tick at the same instant does nothing");
    CHECK(iotdata_node_firmware_tick(PERIOD_MS) == IOTDATA_NODE_FIRMWARE_EVENT_NONE, "tick a whole validate period later still does nothing");
    CHECK(iotdata_node_firmware_tick(0xFFFFFFFFu) == IOTDATA_NODE_FIRMWARE_EVENT_NONE, "and tick at the far end of the clock does nothing: there is nothing to confirm");
}

/* A TINY BUFFER IS NOT A CRASH. The wording is longer than the buffer in every case below, so this
   is the truncation path, and the only thing it owes is a terminated string. */
static void test_boundaries_unslotted(void) {
    printf("\nthe wording truncates into a buffer too small for it, and stays a string\n");

    char one[1] = { 'x' };
    CHECK(streq(iotdata_node_firmware_str(one, sizeof(one)), ""), "a one-byte buffer holds the terminator and nothing else");

    char two[2] = { 'x', 'x' };
    const char *const r2 = iotdata_node_firmware_str(two, sizeof(two));
    CHECK(r2 != NULL && strlen(r2) == 1u, "a two-byte buffer holds one character and the terminator");

    char some[12];
    memset(some, 'x', sizeof(some));
    const char *const rs = iotdata_node_firmware_str(some, sizeof(some));
    CHECK(rs != NULL && strlen(rs) == sizeof(some) - 1u, "a buffer shorter than the line is filled exactly to its last byte");
}

#else

/* ------------------------------------------------------------------------------------------- */
/* THE PROBATION CLOCK. The reason the policy was worth keeping above the seam.                  */

static void test_probation_arming(void) {
    printf("\nprobation arms on PENDING and on nothing else\n");

    const d_firmware_state_t others[] = { D_FIRMWARE_STATE_UNKNOWN, D_FIRMWARE_STATE_VALID, D_FIRMWARE_STATE_NEW, D_FIRMWARE_STATE_INVALID, D_FIRMWARE_STATE_ABORTED };
    for (size_t i = 0; i < sizeof(others) / sizeof(others[0]); i++) {
        fake_reset();
        fw.state = others[i];
        iotdata_node_firmware_begin(1000u);
        CHECK(!iotdata_node_firmware_on_probation(), "a state that is not PENDING does not put us on probation");
    }

    fake_reset();
    fw.state = D_FIRMWARE_STATE_PENDING;
    iotdata_node_firmware_begin(1000u);
    CHECK(iotdata_node_firmware_on_probation(), "PENDING does -- this boot is being judged");

    /* A CABLE FLASH READS BACK AS UNKNOWN on a real board, so this is that case by its own name. */
    fake_reset();
    fw.state = D_FIRMWARE_STATE_UNKNOWN;
    iotdata_node_firmware_begin(1000u);
    CHECK(!iotdata_node_firmware_on_probation(), "a cable flash, which has no recorded state, is not on probation");

    /* BEGIN() RE-READS rather than accumulating: calling it again on a platform that is no longer
       pending must clear a flag an earlier call set, or a confirmed image stays on probation. */
    fw.state = D_FIRMWARE_STATE_PENDING;
    iotdata_node_firmware_begin(1000u);
    CHECK(iotdata_node_firmware_on_probation(), "armed");
    fw.state = D_FIRMWARE_STATE_VALID;
    iotdata_node_firmware_begin(2000u);
    CHECK(!iotdata_node_firmware_on_probation(), "a second begin() CLEARS a flag the first one set: it reads the state, it does not remember");

    /* AND A PLATFORM THAT CANNOT ANSWER IS NOT ON PROBATION -- "I do not know" must not be read as
       "being judged", because the consequence of that mistake is confirming an image blindly. */
    fake_reset();
    fw.answers = false;
    iotdata_node_firmware_begin(1000u);
    CHECK(!iotdata_node_firmware_on_probation(), "a provider that cannot read the slot leaves us off probation, not on it");
}

static void test_probation_period(void) {
    printf("\nthe confirmation waits a full validate period of the loop actually running\n");

    fake_reset();
    fw.state = D_FIRMWARE_STATE_PENDING;
    iotdata_node_firmware_begin(1000u);

    CHECK(iotdata_node_firmware_tick(1000u) == IOTDATA_NODE_FIRMWARE_EVENT_NONE, "the instant we began is not a period");
    CHECK(iotdata_node_firmware_tick(1000u + PERIOD_MS - 1u) == IOTDATA_NODE_FIRMWARE_EVENT_NONE, "ONE MILLISECOND SHORT is still short");
    CHECK(fw.n_confirm == 0, "and nothing has been marked yet -- the mark is the irreversible part");
    CHECK(iotdata_node_firmware_on_probation(), "still on probation");

    CHECK(iotdata_node_firmware_tick(1000u + PERIOD_MS) == IOTDATA_NODE_FIRMWARE_EVENT_CONFIRMED, "EXACTLY a period confirms: the comparison is < and not <=");
    CHECK(fw.n_confirm == 1, "the mark was landed exactly once");
    CHECK(!iotdata_node_firmware_on_probation(), "and we are off probation");

    /* ONCE IS ONCE. A confirmed image must not keep marking itself every pass for the rest of its
       life -- on a real board that is an NVS write per loop iteration. */
    CHECK(iotdata_node_firmware_tick(1000u + PERIOD_MS * 2u) == IOTDATA_NODE_FIRMWARE_EVENT_NONE, "a later tick has nothing to do");
    CHECK(iotdata_node_firmware_tick(0xFFFFFFFFu) == IOTDATA_NODE_FIRMWARE_EVENT_NONE, "nor has one much later");
    CHECK(fw.n_confirm == 1, "AND NEITHER MARKED AGAIN: confirmation is a one-time act, not a heartbeat");
}

static void test_probation_retry(void) {
    printf("\na mark that will not land is retried, a full period at a time\n");

    fake_reset();
    fw.state = D_FIRMWARE_STATE_PENDING;
    fw.confirm_ok = false;
    iotdata_node_firmware_begin(0u);

    CHECK(iotdata_node_firmware_tick(PERIOD_MS) == IOTDATA_NODE_FIRMWARE_EVENT_CONFIRM_FAILED, "the first attempt fails and says so");
    CHECK(iotdata_node_firmware_on_probation(), "AND WE STAY ON PROBATION: giving up here loses a good image at the next restart");
    CHECK(fw.n_confirm == 1, "one attempt so far");

    /* THE CLOCK IS RE-ARMED, which is the part worth pinning: a failed mark must not be retried on
       every single loop pass, because a persistently failing store would then fill the log. */
    CHECK(iotdata_node_firmware_tick(PERIOD_MS + 1u) == IOTDATA_NODE_FIRMWARE_EVENT_NONE, "the very next pass does NOT retry -- the period restarted");
    CHECK(iotdata_node_firmware_tick(PERIOD_MS * 2u - 1u) == IOTDATA_NODE_FIRMWARE_EVENT_NONE, "nor does one a millisecond short of another full period");
    CHECK(fw.n_confirm == 1, "still one attempt: the retry is paced, not spun");

    CHECK(iotdata_node_firmware_tick(PERIOD_MS * 2u) == IOTDATA_NODE_FIRMWARE_EVENT_CONFIRM_FAILED, "a full period later it tries again");
    CHECK(fw.n_confirm == 2, "two attempts");

    /* AND IT EVENTUALLY LANDS. The store coming back is the case the retry exists for. */
    fw.confirm_ok = true;
    CHECK(iotdata_node_firmware_tick(PERIOD_MS * 3u) == IOTDATA_NODE_FIRMWARE_EVENT_CONFIRMED, "when the store comes back, the retry succeeds");
    CHECK(!iotdata_node_firmware_on_probation(), "and probation is over");
    CHECK(fw.n_confirm == 3, "three attempts in total, the last of which worked");
}

static void test_probation_wrap(void) {
    printf("\nthe period survives the millisecond clock wrapping past 2^32\n");

    /* 49.7 DAYS OF UPTIME is where this bites, which is well inside a deployed node's life and
       nowhere near a test's -- so it is asserted here rather than waited for. */
    fake_reset();
    fw.state = D_FIRMWARE_STATE_PENDING;
    const uint32_t late = 0xFFFFFF00u; /* a period from here lands on the other side of zero */
    iotdata_node_firmware_begin(late);

    CHECK(iotdata_node_firmware_tick((uint32_t)(late + PERIOD_MS - 1u)) == IOTDATA_NODE_FIRMWARE_EVENT_NONE, "a short period measured ACROSS the wrap is still short");
    CHECK(fw.n_confirm == 0, "nothing marked");
    CHECK(iotdata_node_firmware_tick((uint32_t)(late + PERIOD_MS)) == IOTDATA_NODE_FIRMWARE_EVENT_CONFIRMED, "and a full one across the wrap confirms, rather than waiting another 49 days");
}

/* ------------------------------------------------------------------------------------------- */
/* THE TWO MAPPINGS INTO THE WIRE. Pure functions over the seam, and the reason the device layer */
/* has an enum of its own instead of passing the bootloader's straight through.                  */

static void test_state_mapping(void) {
    printf("\nthe device's states map onto the protocol's, one for one\n");

    struct {
        d_firmware_state_t from;
        uint8_t to;
        const char *name;
    } const cases[] = {
        { D_FIRMWARE_STATE_VALID, IOTDATA_NODE_STATUS_IMAGE_STATE_VALID, "valid" },
        { D_FIRMWARE_STATE_PENDING, IOTDATA_NODE_STATUS_IMAGE_STATE_PENDING, "pending" },
        { D_FIRMWARE_STATE_NEW, IOTDATA_NODE_STATUS_IMAGE_STATE_NEW, "new" },
        { D_FIRMWARE_STATE_INVALID, IOTDATA_NODE_STATUS_IMAGE_STATE_INVALID, "invalid" },
        { D_FIRMWARE_STATE_ABORTED, IOTDATA_NODE_STATUS_IMAGE_STATE_ABORTED, "aborted" },
        { D_FIRMWARE_STATE_UNKNOWN, IOTDATA_NODE_STATUS_IMAGE_STATE_UNKNOWN, "unknown" },
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        fake_reset();
        fw.state = cases[i].from;
        uint8_t packed = 0;
        CHECK(iotdata_node_firmware_image_status(&packed), "image_status answers");
        CHECK(IOTDATA_NODE_STATUS_IMAGE_STATE_OF(packed) == cases[i].to, "the state packs as its protocol counterpart");
        CHECK(streq(iotdata_node_tlv_status_image_state_str(IOTDATA_NODE_STATUS_IMAGE_STATE_OF(packed)), cases[i].name), "and renders under the name the protocol gives it");
    }

    /* A STATE THIS LAYER HAS NEVER HEARD OF must pack as UNKNOWN and not as whatever number it is:
       the switch has a default for exactly this, and a cast would have let it through. */
    fake_reset();
    fw.state = (d_firmware_state_t)99;
    uint8_t packed = 0;
    CHECK(iotdata_node_firmware_image_status(&packed), "a nonsense state still produces an answer");
    CHECK(IOTDATA_NODE_STATUS_IMAGE_STATE_OF(packed) == IOTDATA_NODE_STATUS_IMAGE_STATE_UNKNOWN, "AND IT IS 'unknown' -- a wider device enum must never pack as a state it is not");
}

static void test_slot_mapping(void) {
    printf("\nthe slot narrows to four bits here, where the narrowness belongs\n");

    struct {
        uint8_t from, to;
        const char *what;
    } const cases[] = {
        { 0u, 0x0u, "slot 0 is slot 0" },
        { 1u, 0x1u, "slot 1 is slot 1" },
        { 13u, 0xDu, "SLOT 13 IS THE LAST ONE EXPRESSIBLE, and it survives" },
        { 14u, IOTDATA_NODE_STATUS_IMAGE_SLOT_UNKNOWN, "SLOT 14 CANNOT BE SAID: its number is the one FACTORY uses, so it reports unknown" },
        { 15u, IOTDATA_NODE_STATUS_IMAGE_SLOT_UNKNOWN, "and slot 15 the same, rather than colliding with unknown itself" },
        { 200u, IOTDATA_NODE_STATUS_IMAGE_SLOT_UNKNOWN, "a slot number from a platform with far more of them is unknown, not truncated" },
        { D_FIRMWARE_SLOT_FACTORY, IOTDATA_NODE_STATUS_IMAGE_SLOT_FACTORY, "the factory sentinel maps to the protocol's factory" },
        { D_FIRMWARE_SLOT_UNKNOWN, IOTDATA_NODE_STATUS_IMAGE_SLOT_UNKNOWN, "and the unknown sentinel to the protocol's unknown" },
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        fake_reset();
        fw.slot = cases[i].from;
        uint8_t packed = 0;
        CHECK(iotdata_node_firmware_image_status(&packed), "image_status answers");
        CHECK(IOTDATA_NODE_STATUS_IMAGE_SLOT_OF(packed) == cases[i].to, cases[i].what);
    }

    /* THE TWO HALVES DO NOT BLEED. One byte, two nibbles, and the pack macro masks both. */
    fake_reset();
    fw.slot = 13u;
    fw.state = D_FIRMWARE_STATE_ABORTED;
    uint8_t packed = 0;
    CHECK(iotdata_node_firmware_image_status(&packed), "image_status answers");
    CHECK(packed == IOTDATA_NODE_STATUS_IMAGE_PACK(0xDu, IOTDATA_NODE_STATUS_IMAGE_STATE_ABORTED), "slot and state occupy their own nibbles and neither disturbs the other");

    /* AND A PROVIDER THAT CANNOT ANSWER WRITES NOTHING. */
    fake_reset();
    fw.answers = false;
    uint8_t keep = 0x5Au;
    CHECK(!iotdata_node_firmware_image_status(&keep), "a provider that cannot read the slot refuses");
    CHECK(keep == 0x5Au, "and leaves the caller's byte untouched rather than zeroing it");
}

/* ------------------------------------------------------------------------------------------- */
/* THE WORDING, which is this layer's business and nobody else's.                                */

static void test_wording(void) {
    printf("\nthe banner line says where we run, what the bootloader thinks, and what we fall back to\n");

    char buf[IOTDATA_NODE_FIRMWARE_STR_MAX + 1];

    /* NOTHING TO FALL BACK TO is the honest answer on a fresh board, and the reason the rollback
       command refuses there -- so it has to be visible in the one line an operator reads. */
    fake_reset();
    CHECK(has(iotdata_node_firmware_str(buf, sizeof(buf)), "fallback=none"), "no other slot at all says 'none'");
    CHECK(has(buf, "slot=ota_1"), "the running slot is named");
    CHECK(has(buf, "0x110000"), "with the address it runs from");
    CHECK(has(buf, "1536K"), "and its size in K, which is the unit a partition table is read in");
    CHECK(has(buf, "state=valid"), "and the bootloader's verdict");

    /* A SECOND SLOT THAT IS EMPTY is a different fact from no second slot: the net is strung but
       there is nothing on the other end of it yet. */
    fake_reset();
    fw.fallback_present = true;
    fw.fb_label = "ota_0";
    CHECK(has(iotdata_node_firmware_str(buf, sizeof(buf)), "fallback=ota_0 (empty)"), "a second slot holding nothing is named AND called empty");

    fake_reset();
    fw.fallback_present = true;
    fw.fallback_described = true;
    fw.fb_label = "ota_0";
    fw.fb_project = "relay";
    fw.fb_version = "0.9.10";
    CHECK(has(iotdata_node_firmware_str(buf, sizeof(buf)), "fallback=ota_0 (relay 0.9.10)"), "and one holding an image names the image we would land on");

    /* ON PROBATION IS READ FROM THE STATE, NOT FROM OUR FLAG. begin() has deliberately not been
       called here: a boot banner prints before it, and must still say so. */
    fake_reset();
    fw.state = D_FIRMWARE_STATE_PENDING;
    CHECK(!iotdata_node_firmware_on_probation(), "begin() has not run, so our own flag says nothing");
    CHECK(has(iotdata_node_firmware_str(buf, sizeof(buf)), "ON PROBATION"), "BUT THE LINE STILL SHOUTS IT, because it reads the bootloader's state and not our flag");
    CHECK(has(buf, "state=pending"), "and names the state too");

    fake_reset();
    fw.state = D_FIRMWARE_STATE_VALID;
    CHECK(!has(iotdata_node_firmware_str(buf, sizeof(buf)), "ON PROBATION"), "a confirmed image does not shout it");

    /* NO RECORDED STATE reads as "none" rather than "unknown": the slot is known, the verdict is
       simply absent, and that is what a cable-flashed factory image looks like. */
    fake_reset();
    fw.state = D_FIRMWARE_STATE_UNKNOWN;
    CHECK(has(iotdata_node_firmware_str(buf, sizeof(buf)), "state=none"), "a slot with no recorded verdict says 'none', not 'unknown'");

    /* A PROVIDER THAT CANNOT READ THE SLOT is a fault on a slotted platform, and says so
       differently from the unslotted build -- which is the whole point of D_FIRMWARE_SLOTTED. */
    fake_reset();
    fw.answers = false;
    CHECK(streq(iotdata_node_firmware_str(buf, sizeof(buf)), "slot=unknown"), "a slotted platform that cannot read its slot says 'unknown', NOT 'not a slotted platform'");

    /* AN UNNAMED SLOT still produces a parsable line rather than an empty field. */
    fake_reset();
    fw.label = "";
    CHECK(has(iotdata_node_firmware_str(buf, sizeof(buf)), "slot=?"), "a slot the platform could not name shows '?' rather than nothing at all");
}

static void test_boundaries(void) {
    printf("\nthe widest line any platform can produce still fits the size the header advertises\n");

    /* THE WIDEST CASE, built on purpose: every string field full, the longest state name, on
       probation, a described fallback, and a four-digit megabyte slot at a high address. If this
       fits, IOTDATA_NODE_FIRMWARE_STR_MAX is honest; if it does not, every caller's buffer is
       short and the line silently loses its tail -- which is where the fallback lives. */
    fake_reset();
    fw.slot = 13u;
    fw.state = D_FIRMWARE_STATE_PENDING; /* longest, once " ON PROBATION" is added */
    fw.address = 0xFFFFFFu;
    fw.size_bytes = 0xFFFFFFFFu;
    fw.label = "0123456789012345678"; /* 19: the field holds 20 including the terminator */
    fw.fallback_present = true;
    fw.fallback_described = true;
    fw.fb_label = "9876543210987654321";
    fw.fb_project = "0123456789012345678901234567890"; /* 31: as wide as esp_app_desc_t's own */
    fw.fb_version = "9876543210987654321098765432109";

    char buf[IOTDATA_NODE_FIRMWARE_STR_MAX + 1];
    memset(buf, 'x', sizeof(buf));
    const char *const r = iotdata_node_firmware_str(buf, sizeof(buf));
    CHECK(r != NULL && strlen(r) < IOTDATA_NODE_FIRMWARE_STR_MAX, "the widest possible line fits, with room to spare");
    CHECK(has(r, "fallback="), "AND THE FALLBACK SURVIVED -- it is last, so it is what truncation eats first");
    CHECK(has(r, "ON PROBATION"), "and so did the probation warning");

    /* THE PROJECT AND VERSION ARE CLIPPED HERE, deliberately, to 16 and 14: the device reports the
       platform's full fields and the banner takes what it can afford. */
    CHECK(has(r, "0123456789012345 "), "the project is clipped to 16 characters");
    CHECK(!has(r, "0123456789012345678901"), "and the rest of it is not in the line");

    /* AND TRUNCATION ITSELF IS SAFE, at the sizes a caller might get wrong by one. */
    char one[1] = { 'x' };
    CHECK(streq(iotdata_node_firmware_str(one, sizeof(one)), ""), "a one-byte buffer holds the terminator and nothing else");
    char exact[IOTDATA_NODE_FIRMWARE_STR_MAX];
    const char *const re = iotdata_node_firmware_str(exact, sizeof(exact));
    CHECK(re != NULL && strlen(re) < sizeof(exact), "a buffer of exactly STR_MAX is terminated inside itself");
}

static void test_rollback(void) {
    printf("\nrollback is asked in two parts, so the point of no return is the caller's to choose\n");

    fake_reset();
    fw.can_rollback = false;
    CHECK(!iotdata_node_firmware_rollback_possible(), "nothing valid to go back to");
    CHECK(fw.n_can_rollback == 1, "and the question reached the platform");

    fake_reset();
    fw.can_rollback = true;
    CHECK(iotdata_node_firmware_rollback_possible(), "a board with a good previous image can go back");
    CHECK(fw.n_rollback == 0, "ASKING DOES NOT DO IT: the two calls are separate so a caller can tidy up in between");

    fw.rollback_ok = true;
    CHECK(iotdata_node_firmware_rollback(), "and then it goes");
    CHECK(fw.n_rollback == 1, "once");

    /* THE PLATFORM REFUSES ON ITS OWN when there is nothing to go back to, so the second call is
       not merely a formality that trusts the first. */
    fake_reset();
    fw.can_rollback = true;
    fw.rollback_ok = false;
    CHECK(!iotdata_node_firmware_rollback(), "a platform that refuses the rollback is reported as refusing, not as gone");
}

#endif /* FIRMWARE_FAKE */

/* ------------------------------------------------------------------------------------------- */

int main(void) {
#if defined(FIRMWARE_FAKE)
    printf("test_node_firmware [scripted slot: the probation policy and the wire mappings]\n");
    fake_reset();
    test_contract();
    test_probation_arming();
    test_probation_period();
    test_probation_retry();
    test_probation_wrap();
    test_state_mapping();
    test_slot_mapping();
    test_wording();
    test_boundaries();
    test_rollback();
#elif defined(FIRMWARE_LINUX)
    printf("test_node_firmware [d_firmware_linux: a provider that says there are no slots]\n");
    test_contract();
    test_unslotted();
    test_boundaries_unslotted();
#else
    printf("test_node_firmware [no provider: what a build that names none answers]\n");
    test_contract();
    test_unslotted();
    test_boundaries_unslotted();
#endif
    printf(fails ? "\nFAILED (%d)\n" : "\nall ok\n", fails);
    return fails ? 1 : 0;
}
