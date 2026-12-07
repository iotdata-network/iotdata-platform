// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------
//
// test_node_platform.c - the UMBRELLA, and the boot sequence every application shares.
//
// WHY IT IS ITS OWN SUITE. iotdata_node_platform.h is the one file allowed to include node headers,
// so what it includes IS the mandatory set and the order it includes them in IS the seam contract.
// Every other suite in this directory names its own headers, in its own order, for its own reason --
// so until today NOTHING here compiled the umbrella, and the two functions it adds on top had zero
// references in any suite in any repo while being called by all five applications
// (doc/node.md finding 29). This file is both halves of that: it includes the facade exactly as an
// application does, which is a compile-time assertion that the order still holds, and then it drives
// the boot pair, which is the run-time one.
//
// WHAT THE BOOT PAIR IS FOR, and why its assertions read as they do: a returned node is asked one
// question -- "what was it RUNNING" -- and these two functions are the whole answer. A log line for
// whoever is standing in front of it, and a RECORD for whoever is not, because a log line is gone
// the moment the console is unplugged. So the test captures the print hook and reads the store, and
// the two together are the claim.
//
// ------------------------------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------------------------------

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "iotdata_variant.h"
#include "iotdata.c"
#include "iotdata_node.h"

#include "device/d_platform_linux.h"
#include "device/d_common.h"
#include "device/d_format.h"
#include "device/d_module_version_linux.h"
#include "device/d_firmware_linux.h"
#include "device/d_console_linux.h"
#include "device/d_module_buffers.h"
#include "device/d_module_datastore_linux.h"
#include "device/d_module_filestore.h"
#include "device/d_module_filestore_linux.h"
#include "device/d_module_otaslot_linux.h"
#include "device/d_module_inflate_linux.h"
#include "device/d_module_hpatch.h"

/* AND THEN THE ONE INCLUDE AN APPLICATION MAKES. Nothing below it names a node header: that is the
   rule this file exists to hold, and the day it is broken this is where it shows. */
#include "iotdata_node_platform.h"

static int fails = 0;
#define CHECK(c, m) \
    do { \
        if (!(c)) { \
            printf("  FAIL: %s (line %d)\n", m, __LINE__); \
            fails++; \
        } \
    } while (0)

// ------------------------------------------------------------------------------------------------------------------------

/* what the boot said, in the order it said it */
static struct {
    int n;
    platform_log_level_t level[8];
    char what[8][16];
    char detail[8][96];
} said;

static void say(const platform_log_level_t level, const char *const what, const char *const detail) {
    if (said.n < (int)(sizeof(said.what) / sizeof(said.what[0]))) {
        said.level[said.n] = level;
        (void)snprintf(said.what[said.n], sizeof(said.what[0]), "%s", what ? what : "");
        (void)snprintf(said.detail[said.n], sizeof(said.detail[0]), "%s", detail ? detail : "");
        said.n++;
    }
}

static int caps_fn_calls = 0;
static void add_caps(iotdata_node_version_caps_t *const caps) {
    caps_fn_calls++;
    (void)iotdata_node_version_caps_add(caps, IOTDATA_NODE_VERSION_CAPS_SENSOR, 0x001u);
}

// ------------------------------------------------------------------------------------------------------------------------

/* 1. THE RECORDER FIRST, which is the order the pair is called in and the reason it is a pair: the
 *    second function writes records, so the first has to have started the store or they are lost.
 *    An application that called them the other way round would boot, log, and remember nothing --
 *    which is the failure the whole diagnostics subject exists to prevent. */
static void test_diagnostics_begin(void) {
    printf("\n1. the recorder starts before anything has anything to record\n");
    CHECK(iotdata_node_platform_diagnostics_begin(NULL), "the recorder starts with no emit hook: a store nobody is watching is still a store");
    CHECK(iotdata_node_diagnostics_handle() != NULL, "and there is a handle afterwards");
    blackbox_status_t st;
    CHECK(blackbox_status(iotdata_node_diagnostics_handle(), &st), "which answers for its state");
    CHECK(st.count > 0u, "and already holds the lifecycle record for this boot -- a start is itself an event");
}

/* 2. AND THEN WHAT IS RUNNING, said twice: once out loud and once into the store. */
static void test_platform_begin(void) {
    printf("\n2. the boot says what it is running, to a console and to the store\n");
    memset(&said, 0, sizeof(said));
    caps_fn_calls = 0;
    iotdata_node_version_caps_t caps;
    memset(&caps, 0, sizeof(caps));

    CHECK(iotdata_node_platform_begin(&(const iotdata_node_platform_conf_t){ .caps = &caps, .caps_fn = add_caps, .cold_boot = true, .print_fn = say }), "a cold boot with somewhere to put the identity succeeds");
    /* TWO FACTS, IN THIS ORDER: the software, then the hardware under it. */
    CHECK(said.n == 2, "and says exactly two things");
    CHECK(said.n == 2 && strcmp(said.what[0], "version") == 0, "the first is the version");
    CHECK(said.n == 2 && strcmp(said.what[1], "firmware") == 0, "the second is the firmware");
    /* AND IT NAMES THIS BUILD, rather than announcing an empty string -- the version line is what a
       preflight reads back off a node to decide whether a test run means anything. */
    CHECK(said.n > 0 && strstr(said.detail[0], IOTDATA_NODE_VERSION_APP) != NULL, "the version line names the application");
    CHECK(said.n > 0 && strstr(said.detail[0], IOTDATA_NODE_VERSION_SEMVER) != NULL, "and its semver");
    CHECK(said.n > 1 && said.detail[1][0] != '\0', "and the firmware line is not empty either");
    CHECK(said.n > 0 && said.level[0] == PLATFORM_LOG_INFO, "a boot that can say what it is is INFO, not a warning");

    /* A COLD BOOT BUILDS THE CAPABILITY SET; A WARM ONE INHERITS IT. That distinction is the whole
       reason `cold_boot` is a field: on an esp32 the caps survive a restart in RTC memory, and
       re-deriving them would discard whatever the application had added since. */
    CHECK(caps_fn_calls == 1, "a cold boot asks the application what else it has");
    CHECK(iotdata_node_version_caps_get(&caps, IOTDATA_NODE_VERSION_CAPS_SENSOR) == 0x001u, "and keeps the answer");
    CHECK(iotdata_node_version_caps_get(&caps, IOTDATA_NODE_VERSION_CAPS_FEATURES) != 0u, "beside the features the build itself decides");
    CHECK(iotdata_node_version_caps_add(&caps, IOTDATA_NODE_VERSION_CAPS_SENSOR, 0x002u), "something added after the boot");
    CHECK(iotdata_node_platform_begin(&(const iotdata_node_platform_conf_t){ .caps = &caps, .caps_fn = add_caps, .cold_boot = false, .print_fn = say }), "a warm boot succeeds too");
    CHECK(caps_fn_calls == 1, "and does NOT ask again");
    CHECK(iotdata_node_version_caps_get(&caps, IOTDATA_NODE_VERSION_CAPS_SENSOR) == 0x003u, "so nothing it had is erased: a restart is not a new device");
    CHECK(said.n == 4, "while still saying what it is running, because that is per BOOT and not per cold boot");
}

/* 3. THE REFUSALS, which are a configuration and not a fault -- and which must say nothing, because
 *    a half-run boot that logged a version it had nowhere to keep is worse than a silent refusal. */
static void test_platform_begin_refuses(void) {
    printf("\n3. nowhere to put the identity is a refusal, and a silent one\n");
    memset(&said, 0, sizeof(said));
    CHECK(!iotdata_node_platform_begin(NULL), "no conf at all is refused");
    CHECK(!iotdata_node_platform_begin(&(const iotdata_node_platform_conf_t){ .caps = NULL, .cold_boot = true, .print_fn = say }), "and so is a conf with nowhere to put the capabilities");
    CHECK(said.n == 0, "and neither said anything: an application that gets false here is expected to stop");

    /* AND A BOOT WITH NO CONSOLE IS SILENT AND STILL A BOOT. The records are the other half of the
       pair and they do not depend on anybody listening -- which is the case on every sensor in the
       field, none of which has a console attached at all. */
    iotdata_node_version_caps_t caps;
    memset(&caps, 0, sizeof(caps));
    CHECK(iotdata_node_platform_begin(&(const iotdata_node_platform_conf_t){ .caps = &caps, .cold_boot = true }), "a boot with no print hook succeeds");
    CHECK(said.n == 0, "and says nothing to a console that is not there");
}

/* 4. AND THE RECORDS, which is the half a field node actually keeps. Read back out of the store by
 *    the module's own reader, because a record that was written and cannot be read is not a record
 *    -- that is finding 32's lesson, and the NDT text record is the one carrying the version.
 *
 *    THE LAST ASSERTION HERE IS WHY THIS FILE EARNED ITS PLACE. Every NDT the boot wrote must carry
 *    a version string that is actually a version string: the facade used to build that string INSIDE
 *    the print macro, which evaluates its argument only when a print hook exists, so a boot with no
 *    console recorded uninitialised stack as this node's version -- and the record goes over the
 *    air. Finding 46, found by group 3's silent boot above and fixed in the facade. */
static void test_the_store_remembers_the_boot(void) {
    printf("\n4. and the store remembers the boot after the console has gone\n");
    size_t cursor = 0; /* blackbox_pull direct on the handle: no walk bound needed */
    char rec[IOTDATA_NODE_DIAG_RECORD_MAX];
    int lifecycle = 0, version_text = 0, startup = 0, version_text_bad = 0;
    while (blackbox_pull(iotdata_node_diagnostics_handle(), &cursor, rec, sizeof(rec)) > 0) {
        if (strncmp(rec, "LC,", 3) == 0)
            lifecycle++;
        if (strncmp(rec, "ND,", 3) == 0)
            startup++;
        if (strncmp(rec, "NDT,", 4) == 0 && strstr(rec, ",version,") != NULL) {
            if (strstr(rec, IOTDATA_NODE_VERSION_SEMVER) != NULL)
                version_text++;
            else
                version_text_bad++;
        }
    }
    CHECK(lifecycle > 0, "the boot itself is recorded");
    CHECK(version_text > 0, "and a text record carries the version string -- the escape hatch, because a version has no fixed field to live in");
    CHECK(startup > 0, "and an ND says a VERSION startup happened, with a result saying whether the stamp was real");
    CHECK(version_text_bad == 0, "and EVERY version record names this build: not one is stack that nobody filled, which is what a boot with no console used to write");
}

// ------------------------------------------------------------------------------------------------------------------------

int main(void) {
    setbuf(stdout, NULL);
    printf("iotdata_node_platform: the umbrella, and the boot sequence all five applications share\n");
    test_diagnostics_begin();
    test_platform_begin();
    test_platform_begin_refuses();
    test_the_store_remembers_the_boot();
    printf(fails ? "\nFAILED (%d)\n" : "\nall ok\n", fails);
    return fails ? 1 : 0;
}
