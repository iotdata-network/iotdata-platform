// -----------------------------------------------------------------------------------------------------------------------------------------
// RECEIVE (0x00) -- WHEN THIS NODE CAN BE REACHED, and the two different answers it gives to that.
//
// WHY A SEPARATE FILE FROM test_node_runtime.c. That suite already pins the parts of the window a
// reader would think of first, and pins them well: advance/pending/active/begin, the `_s` vs `_ms`
// conversions, a saturating absurd cadence, a cadence of zero meaning never, and all four cases of
// window_delay_s. This file takes only what an audit BY FUNCTION showed was never reached:
//
//     iotdata_node_window_end      0 references in any unit suite
//     iotdata_node_receive_append  0 references in any unit suite
//     iotdata_node_receive_announce 1
//
// `receive_append` is the one that matters: it is the ADVERT, the bytes that tell a holder when to
// send, and nothing had ever decoded one. (doc/node.md §1.0 called the whole area "always-on mode
// only", which the audit showed was stale -- enumerating the functions is what found the truth, in
// both directions.)
//
// THE CLAIM THIS FILE IS BUILT AROUND: **RECEIVE has two producers and they deliberately disagree.**
//
//   iotdata_node_receive_append()   the ADVERT, appended to an outbound frame:
//                                   "my window is open or about to be" -- so delay is hard 0
//   iotdata_node_build_receive()    the REPORT, the answer to a request:
//                                   "when can you be reached" -- so delay is the COUNTDOWN
//
// Same subject, same keys, two meanings, and nothing in the code makes them agree or forces them to
// differ. A reader who assumed one shape would be wrong about the other half the time, and a change
// that made the advert state a real delay would silently cost deliveries rather than earn them --
// `iotdata_node_down.h` HOLDS a stated future window rather than waking for it, which the append
// path says in as many words.
// -----------------------------------------------------------------------------------------------------------------------------------------

#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <inttypes.h>
#include "iotdata_config.h"
#include "iotdata_variant.h"
#include "iotdata.h"
#include "iotdata_node.h"
#include "device/d_format.h"
#include "iotdata_node_version.h"
#include "iotdata_node_status_mesh.h"
#include "iotdata_node_status_content.h"
#include "iotdata_node_status.h"
#include "iotdata_node_control.h"
#include "iotdata_node_partial.h"
#include "iotdata_node_variant.h"
#include "device/d_module_datastore_linux.h"
#include "iotdata_node_state.h"
#include "iotdata_node_settings.h"
#include "iotdata_node_firmware.h"
#include "iotdata_node_runtime.h"

static int fails = 0;
#define CHECK(c, m) \
    do { \
        if (!(c)) { \
            printf("  FAIL: %s (line %d)\n", m, __LINE__); \
            fails++; \
        } \
    } while (0)

#define FIXTURE_PRODUCES ((uint16_t)0x01FFu)

static void st_cb(uint16_t s, iotdata_node_status_t *o) {
    (void)s;
    o->uptime_s = 99;
}

/* THE LAST FRAME THIS NODE SENT, kept so announce() can be read rather than merely counted. */
static uint8_t tx_buf[256];
static size_t tx_len = 0;
static unsigned tx_calls = 0;
static bool tx_cb(const uint8_t *p, size_t n) {
    tx_calls++;
    tx_len = n < sizeof(tx_buf) ? n : sizeof(tx_buf);
    memcpy(tx_buf, p, tx_len);
    return true;
}

static iotdata_node_version_caps_t caps;

/* READ WITH THE PRODUCT'S OWN DECODER, which is both more honest and less work: a holder reads an
   advert with iotdata_node_receive_find() off a decoded frame, so a test that hand-walks the kvr is
   testing its own walker. The first version of this file did exactly that and failed twice over --
   once on byte order (the wire is BIG-endian: add_u16 writes `{v >> 8, v}`, so a little-endian read
   of 30 comes back as 7680) and once by reading `tlv[i].raw` without checking `tlv[i].format`,
   which receive_find() checks precisely because a TLV can arrive in another form. Both bugs were in
   the test. Using the shipped reader puts iotdata_node_receive_find/_decode under test as well,
   which is the function a gateway's hold table actually calls. */
static bool advert_of(const uint8_t *const frame, const size_t len, iotdata_node_receive_t *const out) {
    iotdata_decoder_t dec;
    memset(out, 0, sizeof(*out));
    if (iotdata_decode(frame, len, &dec) != IOTDATA_OK)
        return false;
    return iotdata_node_receive_find(&dec, out);
}

static void report_of(const uint8_t *const buf, const int len, iotdata_node_receive_t *const out) {
    memset(out, 0, sizeof(*out));
    if (len > 0)
        iotdata_node_receive_decode(buf, (uint8_t)len, out);
}

/* ---- 1. THE WHOLE CYCLE, ON A DRIVEN CLOCK, INCLUDING THE CLOSE ------------------------------
 *
 * `window_end` had NO test. The cycle it completes is the node's entire reachability contract, and
 * the interesting part is not that end() closes the window -- it is what the NEXT period does,
 * because `elapsed_ms` is reset by begin() and not by end(). So a node that has just closed a
 * window is a full cadence away from the next one, and nothing anywhere states that. */
static void test_the_cycle(void) {
    printf("\n1. a full window cycle, close included\n");
    iotdata_node_t n;
    const iotdata_node_params_t sleeper = { .caps = &caps, .variants_produced = FIXTURE_PRODUCES, .status = st_cb, .tx = tx_cb, .receive_always = false, .receive_every_s = 60u, .receive_window_s = 30u };
    iotdata_node_init(&n, 0x57Du, NULL, 0u);
    iotdata_node_attach(&n, &sleeper);

    CHECK(!iotdata_node_window_pending(&n), "a fresh node is not pending: nothing to advertise yet");
    CHECK(!iotdata_node_window_active(&n, 0u), "and not listening");

    CHECK(iotdata_node_window_advance(&n, 60u * 1000u), "a full cadence makes a window DUE");
    CHECK(iotdata_node_window_pending(&n), "which is pending until a frame carries the advert");

    /* AND A DUE WINDOW STAYS DUE. advance() returns early while pending rather than accumulating,
       so a node that cannot send for ten minutes has ONE window owing and not ten. */
    CHECK(iotdata_node_window_advance(&n, 10u * 60u * 1000u), "still due ten minutes later, because an unsent advert does not expire");
    CHECK(iotdata_node_window_pending(&n), "and still pending exactly once -- a backlog of windows is not a thing");

    const uint32_t opened = 1000u;
    iotdata_node_window_begin(&n, opened);
    CHECK(!iotdata_node_window_pending(&n), "opening the window clears the pending advert");
    CHECK(iotdata_node_window_active(&n, opened), "the window is active the instant it opens");
    CHECK(iotdata_node_window_active(&n, opened + 29u * 1000u), "and a second before its end");
    CHECK(!iotdata_node_window_active(&n, opened + 30u * 1000u), "and shut at exactly its advertised duration -- the boundary is not inclusive");

    /* THE CLOSE, which nothing had ever called. */
    iotdata_node_window_end(&n);
    CHECK(!iotdata_node_window_active(&n, opened + 1u), "once ENDED it is shut even at a moment it would otherwise still be open");
    CHECK(!iotdata_node_window_pending(&n), "and ending a window does not queue another one");

    /* AND THE NEXT PERIOD IS A WHOLE CADENCE AWAY, counted from begin() and not from end(). */
    CHECK(!iotdata_node_window_advance(&n, 59u * 1000u), "fifty-nine seconds after it OPENED, the next window is not due");
    CHECK(iotdata_node_window_advance(&n, 1u * 1000u), "and due on the sixtieth -- the cadence is measured from open to open");
}

/* ---- 1b. THE CADENCE ACROSS A POWER CYCLE -- I.7(c) --------------------------------------- */

/* THE SYMPTOM THIS IS AGAINST, stated so a future reader knows what the block is buying: at the
 * shipped six-hour interval, a power-cycled sensor used to restart its cadence from zero, so it
 * opened no window and advertised none for SIX HOURS -- reporting normally throughout, with no
 * error, no counter and nothing to grep for. The test uses a 60s interval because the arithmetic is
 * the same and the point is the restore, not the duration. */
static void test_the_cadence_survives_a_power_cycle(void) {
    printf("\n1b. the window cadence, across a power cycle\n");
    const iotdata_node_params_t sleeper = { .caps = &caps, .variants_produced = FIXTURE_PRODUCES, .status = st_cb, .tx = tx_cb, .receive_always = false, .receive_every_s = 60u, .receive_window_s = 30u };
    iotdata_node_window_state_t image = { 0 };

    iotdata_node_t n;
    iotdata_node_init(&n, 0x57Du, NULL, 0u);
    iotdata_node_attach(&n, &sleeper);
    CHECK(!iotdata_node_window_advance(&n, 50u * 1000u), "fifty seconds in, no window is due yet");
    iotdata_node_window_persist_pack(&n, &image);
    CHECK(image.elapsed_ms == 50u * 1000u, "and the image holds the fifty seconds as a DURATION -- no clock is involved, which is why this works on a node that has never heard the time");
    CHECK(image.pending == 0u, "with nothing pending");

    /* THE POWER CYCLE. A fresh node, as a cold boot gives: everything the sleep would have kept in
       RTC memory is gone, and only the persisted image is left. */
    iotdata_node_t cold;
    iotdata_node_init(&cold, 0x57Du, NULL, 0u);
    iotdata_node_attach(&cold, &sleeper);
    CHECK(!iotdata_node_window_advance(&cold, 9u * 1000u), "WITHOUT the restore, nine seconds after a cold boot is nine seconds -- the old behaviour, and the whole interval to wait");

    iotdata_node_t warm;
    iotdata_node_init(&warm, 0x57Du, NULL, 0u);
    iotdata_node_attach(&warm, &sleeper);
    CHECK(iotdata_node_window_persist_restore(&warm, &image) == 50u * 1000u, "the cadence is restored, and says how far in it was");
    CHECK(!iotdata_node_window_advance(&warm, 9u * 1000u), "nine seconds later it is still not due -- fifty-nine of sixty");
    CHECK(iotdata_node_window_advance(&warm, 1u * 1000u), "AND DUE ON THE SIXTIETH, counted across the power cycle rather than from the boot");

    /* A DUE WINDOW STAYS DUE, because the advert it was waiting for demonstrably never went out --
       the node went down instead of sending it. */
    iotdata_node_window_persist_pack(&warm, &image);
    CHECK(image.pending == 1u, "a pending advert is in the image");
    iotdata_node_t again;
    iotdata_node_init(&again, 0x57Du, NULL, 0u);
    iotdata_node_attach(&again, &sleeper);
    (void)iotdata_node_window_persist_restore(&again, &image);
    CHECK(iotdata_node_window_pending(&again), "and comes back pending: the frame that would have carried it never went");

    /* AND AN INTERVAL SHORTENED WHILE THE NODE WAS OFF leaves it overdue, which is correct. */
    const iotdata_node_params_t hurried = { .caps = &caps, .variants_produced = FIXTURE_PRODUCES, .status = st_cb, .tx = tx_cb, .receive_always = false, .receive_every_s = 10u, .receive_window_s = 30u };
    iotdata_node_window_state_t late = { .elapsed_ms = 50u * 1000u, .pending = 0u };
    iotdata_node_t shortened;
    iotdata_node_init(&shortened, 0x57Du, NULL, 0u);
    iotdata_node_attach(&shortened, &hurried);
    (void)iotdata_node_window_persist_restore(&shortened, &late);
    CHECK(iotdata_node_window_advance(&shortened, 0u), "fifty seconds into a ten-second interval is OVERDUE, and opens at once rather than being clamped away");
}

/* ---- 2. THE ADVERT'S BYTES, decoded off the frame a holder would hear --------------------- */
static void test_the_advert(void) {
    printf("\n2. the advert, as a holder reads it\n");
    iotdata_node_t n;
    const iotdata_node_params_t sleeper = { .caps = &caps, .variants_produced = FIXTURE_PRODUCES, .status = st_cb, .tx = tx_cb, .receive_always = false, .receive_every_s = 60u, .receive_window_s = 30u };
    iotdata_node_init(&n, 0x57Du, NULL, 0u);
    iotdata_node_attach(&n, &sleeper);

    tx_calls = 0;
    tx_len = 0;
    CHECK(iotdata_node_receive_announce(&n), "a node can announce its window in a frame of its own");
    CHECK(tx_calls == 1u && tx_len > 0u, "which reaches the transport exactly once");

    iotdata_node_receive_t a;
    CHECK(advert_of(tx_buf, tx_len, &a), "and the frame really carries a RECEIVE advert, found the way a holder finds one");
    CHECK(a.has_duration && a.duration_s == 30u, "the advert states the DURATION a holder may use");

    /* THE DELAY IS 0 BY DECISION, and the comment in receive_append explains why at length: this
       node advertises when its window is open or about to be, so there is no countdown. A future
       window would have to be HELD by the sender (down.h holds rather than wakes), so stating one
       here would cost a delivery instead of earning one. Pinned because it is a decision, not an
       accident -- if somebody makes the advert state a real delay, this fails and sends them to
       the holder side first. */
    CHECK(!a.has_delay && a.delay_s == 0u, "and states NO delay at all: the advert means 'now', which is the holder's convention -- and 0, stated or not, reads the same way");

    /* THE ADVERTISED DURATION IS WHAT THE WINDOW HONOURS. Two different functions read the window
       length -- receive_append for the wire, window_ms for the schedule -- and nothing but this
       asserts they are the same number. A build where one came from settings and the other from
       cfg would advertise a window it does not keep, which is indistinguishable on the air from a
       lost frame. */
    const uint32_t opened = 5000u;
    iotdata_node_window_begin(&n, opened);
    CHECK(iotdata_node_window_active(&n, opened + (uint32_t)a.duration_s * 1000u - 1u), "the window is still open one millisecond before the duration it ADVERTISED");
    CHECK(!iotdata_node_window_active(&n, opened + (uint32_t)a.duration_s * 1000u), "and shut at it: the node keeps exactly the window it promised");
}

/* ---- 3. TWO PRODUCERS, ONE SUBJECT, DELIBERATELY DIFFERENT ANSWERS ------------------------ */
static void test_advert_is_not_report(void) {
    printf("\n3. the advert and the report answer two different questions\n");
    iotdata_node_t n;
    const iotdata_node_params_t sleeper = { .caps = &caps, .variants_produced = FIXTURE_PRODUCES, .status = st_cb, .tx = tx_cb, .receive_always = false, .receive_every_s = 60u, .receive_window_s = 30u };
    iotdata_node_init(&n, 0x57Du, NULL, 0u);
    iotdata_node_attach(&n, &sleeper);

    /* Twenty seconds in: forty to go. The REPORT must say so. */
    (void)iotdata_node_window_advance(&n, 20u * 1000u);

    uint8_t report[64];
    const int rlen = iotdata_node_build_receive(&n, report, sizeof(report), NULL, 0u);
    CHECK(rlen > 0, "a node builds a RECEIVE report when asked");
    iotdata_node_receive_t r;
    report_of(report, rlen, &r);
    CHECK(r.has_duration && r.duration_s == 30u, "the report states the same duration as the advert");
    CHECK(r.has_delay && r.delay_s == 40u, "but states a DELAY that counts down -- 'reach me in forty seconds', which is the one question no other subject answers");

    /* THE ADVERT, AT THE SAME INSTANT, SAYS SOMETHING ELSE. */
    tx_calls = 0;
    CHECK(iotdata_node_receive_announce(&n), "and the same node announces");
    iotdata_node_receive_t a;
    CHECK(advert_of(tx_buf, tx_len, &a), "with a RECEIVE advert of its own");
    CHECK(a.duration_s == r.duration_s, "the two agree about the DURATION, which is a property of the node");
    CHECK(a.delay_s == 0u && r.delay_s == 40u, "and disagree about the DELAY, which is a property of the QUESTION -- the advert means now, the report means when");
}

/* ---- 4. AN ALWAYS-LISTENING NODE SAYS NOTHING RATHER THAN ZERO ---------------------------- */
static void test_always_listening_omits(void) {
    printf("\n4. a node that never sleeps omits the duration instead of claiming zero\n");
    iotdata_node_t n;
    const iotdata_node_params_t awake = { .caps = &caps, .variants_produced = FIXTURE_PRODUCES, .status = st_cb, .tx = tx_cb, .receive_always = true };
    iotdata_node_init(&n, 0xF1Bu, NULL, 0u);
    iotdata_node_attach(&n, &awake);

    uint8_t report[64];
    const int rlen = iotdata_node_build_receive(&n, report, sizeof(report), NULL, 0u);
    CHECK(rlen >= 0, "an always-listening node still ANSWERS a RECEIVE request");
    iotdata_node_receive_t r;
    report_of(report, rlen, &r);
    /* 0 IS NOT A DURATION, IT IS "UNSTATED" -- the header says so, and the difference is the whole
       point: a holder reading duration=0 would compute a window it can never fit a frame into,
       while a holder reading NOTHING applies the system default and sends. */
    CHECK(!r.has_duration, "and omits duration_s entirely: 0 would read as a window too short to use, where absent reads as 'the default'");
    CHECK(!r.has_delay, "and states no delay either, because there is nothing to wait for");
    CHECK(iotdata_node_window_active(&n, 12345u) && iotdata_node_window_active(&n, 0u), "while being, in fact, reachable at any moment");
}

/* ---- 5. THE CLOCK WRAP -- a field node runs for months -------------------------------------
 *
 * THE ms CLOCK WRAPS EVERY 49.7 DAYS and a solar sensor is expected to outlive that many times
 * over. `window_active` compares `(int32_t)(window_end_ms - now_ms) > 0` precisely so a window
 * straddling the wrap still reads as open; nothing tested it, and the naive `end > now` version
 * would slam the window shut for the 30 seconds either side of the boundary -- once every seven
 * weeks, in the field, with no way to tell it from a lost frame. */
static void test_the_wrap(void) {
    printf("\n5. a window that straddles the 49.7-day clock wrap\n");
    iotdata_node_t n;
    const iotdata_node_params_t sleeper = { .caps = &caps, .variants_produced = FIXTURE_PRODUCES, .status = st_cb, .tx = tx_cb, .receive_always = false, .receive_every_s = 60u, .receive_window_s = 30u };
    iotdata_node_init(&n, 0x57Du, NULL, 0u);
    iotdata_node_attach(&n, &sleeper);

    /* Open it ten seconds before the wrap, so its end is twenty seconds PAST it. */
    const uint32_t opened = 0xFFFFFFFFu - (10u * 1000u);
    iotdata_node_window_begin(&n, opened);
    CHECK(iotdata_node_window_active(&n, opened), "open at the moment it opens, ten seconds before the clock wraps");
    CHECK(iotdata_node_window_active(&n, opened + 5u * 1000u), "open five seconds later, still before the wrap");
    CHECK(iotdata_node_window_active(&n, opened + 15u * 1000u), "AND OPEN FIVE SECONDS AFTER THE WRAP, which a plain `end > now` comparison would have closed");
    CHECK(iotdata_node_window_active(&n, opened + 29u * 1000u), "open at twenty-nine seconds, nineteen of them past the boundary");
    CHECK(!iotdata_node_window_active(&n, opened + 30u * 1000u), "and shut at thirty: the duration is honoured ACROSS the wrap, not restarted by it");
}

/* ---- 6. AN UNATTACHED NODE ANSWERS RATHER THAN FAULTS -------------------------------------- */
static void test_unattached(void) {
    printf("\n6. a node with no params answers every window question\n");
    iotdata_node_t u;
    iotdata_node_init(&u, 0x001u, NULL, 0u);
    /* The header states this rule twice, and runtime.h's own NULL sweep found that almost all of
       these faulted before 2026-11-26. end() and append() were not in that sweep. */
    CHECK(!iotdata_node_window_advance(&u, 60u * 1000u), "advance: never due, because there is no cadence to be due against");
    CHECK(!iotdata_node_window_active(&u, 1000u), "active: not reachable");
    CHECK(!iotdata_node_window_pending(&u), "pending: nothing to advertise");
    iotdata_node_window_end(&u); /* must not fault */
    CHECK(!iotdata_node_window_active(&u, 1000u), "end: closes a window that was never open, without faulting");
    CHECK(!iotdata_node_receive_append(&u, NULL), "append: declines a NULL encoder rather than writing through it");
    uint8_t report[32];
    CHECK(iotdata_node_build_receive(&u, report, sizeof(report), NULL, 0u) <= 0, "and builds no report, rather than one describing a node that is not configured");
}

int main(void) {
    setbuf(stdout, NULL);
    printf("iotdata_node_receive: when this node can be reached\n");
    iotdata_node_version_caps_init(&caps);
    test_the_cycle();
    test_the_cadence_survives_a_power_cycle();
    test_the_advert();
    test_advert_is_not_report();
    test_always_listening_omits();
    test_the_wrap();
    test_unattached();
    printf(fails ? "\nFAILED (%d)\n" : "\nall ok\n", fails);
    return fails ? 1 : 0;
}
