##
## Host tests for the shared headers in iotdata-platform/include.
##
## They live here because the headers belong to no single project: their consumers are ESP-IDF
## applications a host toolchain cannot build, so this is the only place they get compiled with
## warnings on and actually run.
##

IOTDATA_SRC          = ../../..
IOTDATA_SRC_LIBRARY  = $(IOTDATA_SRC)/iotdata-library
IOTDATA_SRC_PLATFORM = $(IOTDATA_SRC)/iotdata-platform
IOTDATA_SRC_EXAMPLE  = $(IOTDATA_SRC)/iotdata-example
IOTDATA_SRC_BLACKBOX = $(IOTDATA_SRC)/iotdata-depend/blackbox/include
IOTDATA_SRC_HPATCH   = $(IOTDATA_SRC)/iotdata-depend/hpatchlite

## a variant has to be named: the library includes no default by design
IOTDATA_VARIANT ?= $(abspath $(IOTDATA_SRC_PLATFORM)/include/iotdata_variant_weather_station.h)

## WHERE iotdata.c IS COMPILED AS ITS OWN TRANSLATION UNIT (the targets that pass it on the command
## line rather than #include it), the variant header the TEST includes is invisible to it, so it has
## to be told which maps to resolve against: the suite table the test's own TU defines, by extern.
## Until 2026-11-24 nothing said so and the library quietly installed its single built-in map
## instead -- the test TU holding the 9-variant suite while the library answered from a different
## table altogether. They agreed at index 0 by coincidence, so every test passed. The count comes
## from the suite's own vocabulary header rather than a literal, so it cannot drift.
LIB_MAPS = -include $(abspath $(IOTDATA_SRC_PLATFORM)/include/iotdata_variant_weather_station_defs.h) \
           -DIOTDATA_VARIANT_MAPS=iotdata_variant_suite -DIOTDATA_VARIANT_MAPS_COUNT=IOTDATA_VSUITE_COUNT

TEST_CC     ?= gcc
## _DEFAULT_SOURCE because -std=c11 is strict ISO, which hides POSIX from the system headers --
## iotdata_node_utils.h calls gethostname() to derive a node identity on a host, and anything that
## includes it needs the declaration. Set once here rather than per test, since the reach spreads.
TEST_CFLAGS ?= -std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -Werror -Wconversion -Wshadow \
               -I$(IOTDATA_SRC_LIBRARY) -I$(IOTDATA_SRC_PLATFORM)/include -I$(IOTDATA_SRC_EXAMPLE)/include \
               -DIOTDATA_VARIANT='"$(IOTDATA_VARIANT)"' -DIOTDATA_NO_JSON
TEST_DIR    ?= build_test
TEST_VERSION_DEFS ?= -DIOTDATA_NODE_VERSION_APP='"testapp"' -DIOTDATA_NODE_VERSION_SEMVER='"1.2.3"' -DIOTDATA_NODE_VERSION_STAMP='"$(shell date -u +%Y%m%d%H%M)"'

.PHONY: test test-clean

test:
	@mkdir -p $(TEST_DIR)
	@$(TEST_CC) $(TEST_CFLAGS) test_node_runtime.c $(LIB_MAPS) $(IOTDATA_SRC_LIBRARY)/iotdata.c -o $(TEST_DIR)/test_node_runtime -lm
## THE WINDOW ITSELF, which an audit BY FUNCTION showed was the least-covered thing in the node:
## window_end and receive_append had zero references anywhere. Chiefly it pins that RECEIVE has TWO
## producers that deliberately disagree -- the advert means "now", the report means "when".
	@$(TEST_CC) $(TEST_CFLAGS) test_node_receive.c $(LIB_MAPS) $(IOTDATA_SRC_LIBRARY)/iotdata.c -o $(TEST_DIR)/test_node_receive -lm
	@$(TEST_DIR)/test_node_receive
## THE DELIVERY HALF OF RECEIVE. Only the four functions no suite anywhere reached -- the relay's
## own test_node.c already exercises the flood, offers, topics and TTLs properly, which a first
## audit missed by reading only this directory. Group 4 is finding 22's cost stated as arithmetic.
	@$(TEST_CC) $(TEST_CFLAGS) -I$(IOTDATA_SRC_PLATFORM)/include/device test_node_down.c $(LIB_MAPS) $(IOTDATA_SRC_LIBRARY)/iotdata.c -o $(TEST_DIR)/test_node_down -lm
	@$(TEST_DIR)/test_node_down
	@$(TEST_DIR)/test_node_runtime
# VARIANT: its own suite since the key re-key (2026-12-03), because [flavour:3][variant:4] made 45
# keys out of 2 and every old behaviour changed in a way that still DECODES -- the variant byte left
# the value, labels reindexed by one, and an empty selection went from "ids" to "everything". It is
# also where PARTIAL is driven to completion for the first time anywhere.
	@$(TEST_CC) $(TEST_CFLAGS) test_node_variant.c $(LIB_MAPS) $(IOTDATA_SRC_LIBRARY)/iotdata.c -o $(TEST_DIR)/test_node_variant -lm
	@$(TEST_DIR)/test_node_variant
# AND AGAINST THE LIBRARY'S SINGLE BUILT-IN MAP, which is the configuration a one-variant node ships
# with -- three pairs, which FIT one frame. So this is the build where the paging path must NOT fire,
# and the only one that can prove the suite is asserting the contract rather than the number 9. The
# suite prints which configuration it is and asserts the paging expectation from the count, because
# a two-build suite that cannot tell its builds apart is two runs of one test (see the host-suite
# notes: `-DIOTDATA_DIAGNOSTICS` named a macro that did not exist and both builds reported OUT).
	@$(TEST_CC) $(TEST_CFLAGS) -DIOTDATA_VARIANT_MAPS_WEATHER_STATION test_node_variant.c $(IOTDATA_SRC_LIBRARY)/iotdata.c -o $(TEST_DIR)/test_node_variant_single -lm
	@$(TEST_DIR)/test_node_variant_single
# PARTIAL: the marker that says "the TLV after this one carries only some of its records". Excluded
# from the antecedent sweep on purpose -- Matt's condition was a real TLV that really pages rather
# than a fixture that never resumes -- and VARIANT is now that TLV, so this is the moment.
	@$(TEST_CC) $(TEST_CFLAGS) test_node_partial.c $(LIB_MAPS) $(IOTDATA_SRC_LIBRARY)/iotdata.c -o $(TEST_DIR)/test_node_partial -lm
	@$(TEST_DIR)/test_node_partial
# the scheduler: the OFFERED half, against a test double, so every branch is reachable before any
# real module is plumbed in. Needs the library, because it decodes the frames it caused.
	@$(TEST_CC) $(TEST_CFLAGS) test_node_schedule.c $(LIB_MAPS) $(IOTDATA_SRC_LIBRARY)/iotdata.c -o $(TEST_DIR)/test_node_schedule -lm
	@$(TEST_DIR)/test_node_schedule
# again with a tighter rule list, which is the only way "no room for another rule" is reachable
	@$(TEST_CC) $(TEST_CFLAGS) -DIOTDATA_NODE_SETTINGS_RULES_MAX=1 test_node_schedule.c $(LIB_MAPS) $(IOTDATA_SRC_LIBRARY)/iotdata.c -o $(TEST_DIR)/test_node_schedule_tight -lm
	@$(TEST_DIR)/test_node_schedule_tight
# AND ONCE WITH A WIDER TABLE, which is the only way the pending/stamped bitmaps need more than one
# 32-bit word. At the default 16 report slots x 2 rules the bitmap is exactly 32 bits, so `slot/32u`
# always selects word 0 and the word indexing cannot be wrong in a way any test could see -- proved
# by replacing that index with a literal 0 and watching nothing fail. 24 slots makes it two words.
	@$(TEST_CC) $(TEST_CFLAGS) -DIOTDATA_NODE_SETTINGS_REPORT_MAX=24 test_node_schedule.c $(LIB_MAPS) $(IOTDATA_SRC_LIBRARY)/iotdata.c -o $(TEST_DIR)/test_node_schedule_wide -lm
	@$(TEST_DIR)/test_node_schedule_wide
# JSON ON for this one: -UIOTDATA_NO_JSON and cJSON, because the version header's encoders are
# only compiled when a project has JSON, and a test that skips them tests nothing.
	@$(TEST_CC) $(TEST_CFLAGS) -UIOTDATA_NO_JSON -DPLATFORM_LINUX $(TEST_VERSION_DEFS) test_node_version.c -o $(TEST_DIR)/test_node_version -lm -lcjson
	@$(TEST_DIR)/test_node_version
# JSON on: the point of this suite is that the two media agree, so it needs both of them.
# BUILT BOTH WAYS, and the define is IOTDATA_NODE_DIAGNOSTICS -- it was spelled IOTDATA_DIAGNOSTICS
# until 2026-12-02, a macro that exists nowhere, so the header's own `#ifndef -> 0` fired in BOTH
# builds and the "on" build compiled the recorder OUT. Both printed "compiled OUT" and the whole
# `#if IOTDATA_NODE_DIAGNOSTICS` half of the suite had never run. Every other two-build line in this
# file names the real macro; this one did not, and nothing can catch that but reading the output.
# built both ways: the disabled build is the one that used to be a per-app deletion
	@$(TEST_CC) $(TEST_CFLAGS) -DIOTDATA_NODE_DIAGNOSTICS=1 -I$(IOTDATA_SRC_BLACKBOX) test_node_diagnostics.c -o $(TEST_DIR)/test_node_diagnostics_on -lm
	@$(TEST_DIR)/test_node_diagnostics_on
	@$(TEST_CC) $(TEST_CFLAGS) -DIOTDATA_NODE_DIAGNOSTICS=0 -I$(IOTDATA_SRC_BLACKBOX) test_node_diagnostics.c -o $(TEST_DIR)/test_node_diagnostics_off -lm
	@$(TEST_DIR)/test_node_diagnostics_off
## THE RECORD TYPES of the three additions (power, frame, node), and the FIRST CALLER anywhere of a
## blackbox record DECODER -- every codec in this module had been written and maintained without its
## reading half ever being run, because the host-side reader is blackbox/js/csv2json.js. A round trip
## is also the only test that pins the FIELD ORDER, which is what drifts when a field is inserted.
	@$(TEST_CC) $(TEST_CFLAGS) -DIOTDATA_NODE_DIAGNOSTICS=1 -I$(IOTDATA_SRC_BLACKBOX) test_node_diagnostics_records.c -o $(TEST_DIR)/test_node_diagnostics_records -lm
	@$(TEST_DIR)/test_node_diagnostics_records
## THE INSTRUMENTATION, which is a different claim from the records: this one drives a node and then
## reads the store to see whether anything was written. It is also the only test of the INCLUDE
## ORDER the trace seam depends on -- reorder its includes and it fails to compile, by #error.
	@$(TEST_CC) $(TEST_CFLAGS) -DIOTDATA_NODE_DIAGNOSTICS=1 -I$(IOTDATA_SRC_BLACKBOX) test_node_diagnostics_instrument.c $(TEST_VERSION_DEFS) -o $(TEST_DIR)/test_node_diagnostics_instrument -lm
	@$(TEST_DIR)/test_node_diagnostics_instrument
## THE BURST SENDER, which is the SENDER half of every assertion the radio-layer suite makes
## (iotdata-testing/doc/radio.md). A sender that lies about its denominator looks exactly like a
## lossy link, so this one asserts the BYTES handed to a fake radio and not the module's counters.
	@$(TEST_CC) $(TEST_CFLAGS) -DIOTDATA_NODE_DIAGNOSTICS=1 -I$(IOTDATA_SRC_BLACKBOX) test_node_diagnostics_burst.c $(TEST_VERSION_DEFS) -o $(TEST_DIR)/test_node_diagnostics_burst -lm
	@$(TEST_DIR)/test_node_diagnostics_burst
## THE UMBRELLA ITSELF, which no other suite here includes: every one of them names its own headers
## in its own order, so until 2026-12-04 nothing compiled iotdata_node_platform.h on a host and the
## two functions it adds -- the boot pair all five applications call -- had no reference in any suite
## in any repo. Including it IS half the test (the seam order is a compile-time claim) and driving
## the pair is the other. The store goes under $(TEST_DIR) rather than the default "diag" in the
## source tree: the FILE backend takes its path from this, and a test must not leave a record file
## beside the code it tests.
	@$(TEST_CC) $(TEST_CFLAGS) -I$(IOTDATA_SRC_BLACKBOX) -I$(IOTDATA_SRC_HPATCH) -DIOTDATA_NODE_DIAGNOSTICS_PARTITION='"$(TEST_DIR)/diag-platform"' test_node_platform.c $(TEST_VERSION_DEFS) -o $(TEST_DIR)/test_node_platform -lm
	@rm -f $(TEST_DIR)/diag-platform
	@$(TEST_DIR)/test_node_platform
	@$(TEST_CC) $(TEST_CFLAGS) -UIOTDATA_NO_JSON test_node_status.c -o $(TEST_DIR)/test_node_status -lm -lcjson
	@$(TEST_DIR)/test_node_status
# THE GROUP SPLIT, built BOTH WAYS -- with the mesh group and without it -- because the whole point
# of the split is that a node which runs no mesh carries none of it. The suite PRINTS which build it
# is and #errors if the -D and the actual header presence ever disagree, so the two builds cannot
# silently become one build (which is what happened to test_node_diagnostics for want of a macro
# name; see the note on its lines below).
	@$(TEST_CC) $(TEST_CFLAGS) -UIOTDATA_NO_JSON test_node_status_groups.c -o $(TEST_DIR)/test_node_status_groups_mesh -lm -lcjson
	@$(TEST_DIR)/test_node_status_groups_mesh
	@$(TEST_CC) $(TEST_CFLAGS) -UIOTDATA_NO_JSON -DTEST_STATUS_NO_MESH test_node_status_groups.c -o $(TEST_DIR)/test_node_status_groups_nomesh -lm -lcjson
	@$(TEST_DIR)/test_node_status_groups_nomesh
# the filestore SEAM lives in include/device now, and content.h is written against it
	@$(TEST_CC) $(TEST_CFLAGS) -I$(IOTDATA_SRC_PLATFORM)/include/device test_node_content_ota.c -o $(TEST_DIR)/test_node_content_ota -lm
	@$(TEST_DIR)/test_node_content_ota
# both ways, because the table is a size/speed knob and an untested alternative implementation is
# worse than no alternative. -ldl: the suite dlopens liblzma to check itself against the reference.
	@$(TEST_CC) $(TEST_CFLAGS) -I$(IOTDATA_SRC_PLATFORM)/include/device test_node_crc64.c -o $(TEST_DIR)/test_node_crc64 -ldl
	@$(TEST_DIR)/test_node_crc64
	@$(TEST_CC) $(TEST_CFLAGS) -I$(IOTDATA_SRC_PLATFORM)/include/device -D_IOTDATA_CRC64_TABLE=0 test_node_crc64.c -o $(TEST_DIR)/test_node_crc64_bitwise -ldl
	@$(TEST_DIR)/test_node_crc64_bitwise
# the RAM backend lives in include/device, so this needs that on the path as the cart test does
	@$(TEST_CC) $(TEST_CFLAGS) -I$(IOTDATA_SRC_PLATFORM)/include/device test_node_content.c -o $(TEST_DIR)/test_node_content -lm
	@$(TEST_DIR)/test_node_content
# again with a table smaller than the store, which is the only way the ownership overflow -- a
# misdimensioning, counted rather than hidden -- is reachable at all
	@$(TEST_CC) $(TEST_CFLAGS) -I$(IOTDATA_SRC_PLATFORM)/include/device -DIOTDATA_NODE_CONTENT_OWNED_MAX=4 test_node_content.c -o $(TEST_DIR)/test_node_content_tight -lm
	@$(TEST_DIR)/test_node_content_tight
# the DIRECTORY backend, against a real filesystem -- and driven side by side with the exact RAM
# model, which is the comparison that backend was written for and had no host counterpart until now
	@$(TEST_CC) $(TEST_CFLAGS) -I$(IOTDATA_SRC_PLATFORM)/include/device test_node_filestore_linux.c -o $(TEST_DIR)/test_node_filestore_linux -lm
	@$(TEST_DIR)/test_node_filestore_linux
# the OTA CONSUMER, with a scripted slot and a scripted digest -- which is why claim decisions, the
# write failures and the attempt counter across a reboot are all reachable without a cable
# -lz: the suite inflates a REAL raw-deflate stream through d_module_inflate_linux.h, rather than
# standing in for one -- see the note in that header
	@$(TEST_CC) $(TEST_CFLAGS) -I$(IOTDATA_SRC_PLATFORM)/include/device -I$(IOTDATA_SRC_HPATCH) test_node_content_ota_apply.c -o $(TEST_DIR)/test_node_content_ota_apply -lm -lz
	@$(TEST_DIR)/test_node_content_ota_apply
# the OFFERS table: the manifest half, which is the store's protocol-aware counterpart. Needs the
# library on the path as well as the seam, because a manifest IS protocol -- its codec, its expiry
# sentinels and its revocation rule all live in iotdata_node.h.
	@$(TEST_CC) $(TEST_CFLAGS) -I$(IOTDATA_SRC_PLATFORM)/include/device test_node_content_manifest.c $(LIB_MAPS) $(IOTDATA_SRC_LIBRARY)/iotdata.c -o $(TEST_DIR)/test_node_content_manifest -lm
	@$(TEST_DIR)/test_node_content_manifest
# again with a table of two rows, which is the only way the full-table refusal is reachable
	@$(TEST_CC) $(TEST_CFLAGS) -I$(IOTDATA_SRC_PLATFORM)/include/device -DIOTDATA_NODE_CONTENT_MANIFESTS_MAX=2 test_node_content_manifest.c $(LIB_MAPS) $(IOTDATA_SRC_LIBRARY)/iotdata.c -o $(TEST_DIR)/test_node_content_manifest_tight -lm
	@$(TEST_DIR)/test_node_content_manifest_tight
# A MANIFEST'S WHOLE LIFE, across four nodes on a fake air, with real frames: authored in two
# places, advertised, heard or ignored for each of the four reasons, pulled, checked against the
# offer that described it, superseded, revoked. The receive branch in that suite is the one the
# applications will call, written where it can be driven.
# READVERTISE_MIN_S=0: this suite is about REACH -- who hears an offer and who does not -- and it
# re-originates several times within a simulated second to get there. The floor under
# re-origination has its own tests in test_node_content_manifest.c, where the clock is explicit.
	@$(TEST_CC) $(TEST_CFLAGS) -I$(IOTDATA_SRC_PLATFORM)/include/device -DIOTDATA_NODE_CONTENT_READVERTISE_MIN_S=0 test_node_content_lifecycle.c $(LIB_MAPS) $(IOTDATA_SRC_LIBRARY)/iotdata.c -o $(TEST_DIR)/test_node_content_lifecycle -lm
	@$(TEST_DIR)/test_node_content_lifecycle
# THE BYTES MOVING: RANGES in, CHUNKS out, between two stores on a table. Needs the library for the
# same reason the manifest suite does -- the codec is iotdata_node.h's -- and is the layer BELOW the
# lifecycle suite, which puts real frames on a fake bus. Here the test is the bus.
# FILESTORE_RAM_BYTES=16384: one range names at most 255 chunks (its count is a u8), and the only
# way to reach that ceiling is an object bigger than 8160 bytes -- which the default 4096-byte RAM
# store cannot hold, so the cap would go untested and a wrapped count would look like a slow link.
	@$(TEST_CC) $(TEST_CFLAGS) -DFILESTORE_RAM_BYTES=16384 -I$(IOTDATA_SRC_PLATFORM)/include/device test_node_content_transfer.c $(LIB_MAPS) $(IOTDATA_SRC_LIBRARY)/iotdata.c -o $(TEST_DIR)/test_node_content_transfer -lm
	@$(TEST_DIR)/test_node_content_transfer
# THE DELIBERATE-LOSS INSTRUMENT. No filestore and no store: this suite is the matcher alone, fed
# content values built by the library's own encoders, because what it has to get right is which of a
# stream of values to discard -- and every lossiness test built on it inherits that correctness.
	@$(TEST_CC) $(TEST_CFLAGS) test_node_drop.c $(LIB_MAPS) $(IOTDATA_SRC_LIBRARY)/iotdata.c -o $(TEST_DIR)/test_node_drop -lm
	@$(TEST_DIR)/test_node_drop
# THE OTHER DELIBERATE FAULT: taking a node off the air so a PAIR of other nodes can be read without
# it. A time comparison and an expiry, both of which have a history here -- `now > until` picks the
# wrong answer across the 24.855-day wrap, and an expiry nothing calls never fires.
	@$(TEST_CC) $(TEST_CFLAGS) test_node_offline.c $(LIB_MAPS) $(IOTDATA_SRC_LIBRARY)/iotdata.c -o $(TEST_DIR)/test_node_offline -lm
	@$(TEST_DIR)/test_node_offline
# THE DECODED FRAME TRACE, validated against frames the library's own encoders built -- P.11, because
# a trace is an instrument and a mislabelled range sends a reader after the wrong thing for an
# afternoon while wearing the uniform of evidence.
	@$(TEST_CC) $(TEST_CFLAGS) test_node_trace.c $(LIB_MAPS) $(IOTDATA_SRC_LIBRARY)/iotdata.c -o $(TEST_DIR)/test_node_trace -lm
	@$(TEST_DIR)/test_node_trace
# the console and CONTROL words over that same backend. The one suite here that catches stdout,
# because for a download the reply IS the protocol that esp32-tool parses.
	@$(TEST_CC) $(TEST_CFLAGS) -I$(IOTDATA_SRC_PLATFORM)/include/device test_node_console_content.c -o $(TEST_DIR)/test_node_console_content -lm
	@$(TEST_DIR)/test_node_console_content
	@$(TEST_CC) $(TEST_CFLAGS) test_node_config_blocks.c -o $(TEST_DIR)/test_node_config_blocks -lm
	@$(TEST_DIR)/test_node_config_blocks
	@$(TEST_CC) $(TEST_CFLAGS) test_node_utils.c -o $(TEST_DIR)/test_node_utils -lm
	@$(TEST_DIR)/test_node_utils
# THREE BUILDS, because the header has three configurations and two of them are what a host really
# is: no provider at all, device/d_firmware_linux.h (a provider that says there are no slots), and a
# SCRIPTED provider. The third is the one that matters -- the probation clock, the retry and the two
# mappings into the wire were unreachable from any host suite until the esp_ota_* calls moved down
# into device/d_firmware_esp32.h, because the whole policy sat inside #if defined(ESP_PLATFORM).
	@$(TEST_CC) $(TEST_CFLAGS) test_node_firmware.c -o $(TEST_DIR)/test_node_firmware -lm
	@$(TEST_DIR)/test_node_firmware
	@$(TEST_CC) $(TEST_CFLAGS) -DFIRMWARE_LINUX test_node_firmware.c -o $(TEST_DIR)/test_node_firmware_linux -lm
	@$(TEST_DIR)/test_node_firmware_linux
	@$(TEST_CC) $(TEST_CFLAGS) -DFIRMWARE_FAKE test_node_firmware.c -o $(TEST_DIR)/test_node_firmware_fake -lm
	@$(TEST_DIR)/test_node_firmware_fake
	@$(TEST_CC) $(TEST_CFLAGS) test_node_stations.c -o $(TEST_DIR)/test_node_stations -lm
	@$(TEST_DIR)/test_node_stations
	@$(TEST_CC) $(TEST_CFLAGS) test_node_console.c -o $(TEST_DIR)/test_node_console -lm
	@$(TEST_DIR)/test_node_console
## WHETHER THIS NODE MAY SLEEP -- the registry the sleep path trusts without being able to see it.
## A wrong answer here is a node that sleeps through an OTA, or one that never sleeps again; neither
## presents as a crash. It is also what caught the console's init registering its predicate afresh
## on every call (2026-12-10).
	@$(TEST_CC) $(TEST_CFLAGS) test_node_sleep.c -o $(TEST_DIR)/test_node_sleep -lm
	@$(TEST_DIR)/test_node_sleep
## ONE CONSOLE VERB PER NODE TLV, and group 1 is a DRIFT GUARD: add a subject to the protocol and
## this suite fails until the subject has a console door. That is the guarantee Matt asked for
## (2026-12-03) expressed as a test rather than a comment.
	@$(TEST_CC) $(TEST_CFLAGS) test_node_console_subject.c -o $(TEST_DIR)/test_node_console_subject -lm
	@$(TEST_DIR)/test_node_console_subject
	@$(TEST_CC) $(TEST_CFLAGS) -UIOTDATA_NO_JSON test_node_control.c -o $(TEST_DIR)/test_node_control -lm -lcjson
	@$(TEST_DIR)/test_node_control
	@$(TEST_CC) $(TEST_CFLAGS) test_format.c -o $(TEST_DIR)/test_format
	@$(TEST_DIR)/test_format
	@$(TEST_CC) $(TEST_CFLAGS) test_module_buffers.c -o $(TEST_DIR)/test_module_buffers
	@$(TEST_DIR)/test_module_buffers
	@$(TEST_CC) $(TEST_CFLAGS) -D_GNU_SOURCE -pthread test_module_buffers_locked.c -o $(TEST_DIR)/test_module_buffers_locked
	@$(TEST_DIR)/test_module_buffers_locked
	@$(TEST_CC) $(TEST_CFLAGS) -D_GNU_SOURCE test_node_state.c -o $(TEST_DIR)/test_node_state -lm
	@$(TEST_DIR)/test_node_state
	@$(TEST_CC) $(TEST_CFLAGS) -D_GNU_SOURCE test_node_config.c -o $(TEST_DIR)/test_node_config -lm
	@$(TEST_DIR)/test_node_config
	@$(TEST_CC) $(TEST_CFLAGS) -D_GNU_SOURCE test_node_config_mesh.c -o $(TEST_DIR)/test_node_config_mesh -lm
	@$(TEST_DIR)/test_node_config_mesh
	@$(TEST_CC) $(TEST_CFLAGS) -D_GNU_SOURCE test_node_config_console.c -o $(TEST_DIR)/test_node_config_console -lm
	@$(TEST_DIR)/test_node_config_console
	@$(TEST_CC) $(TEST_CFLAGS) -D_GNU_SOURCE test_node_config_string.c -o $(TEST_DIR)/test_node_config_string -lm
	@$(TEST_DIR)/test_node_config_string
	@$(TEST_CC) $(TEST_CFLAGS) -D_GNU_SOURCE test_node_console_settings.c -o $(TEST_DIR)/test_node_console_settings -lm
	@$(TEST_DIR)/test_node_console_settings
# SETTINGS' OWN SUITE. Until 2026-11-26 this thousand-line header -- where every report's timing
# comes from -- had no suite of its own: it was covered only sideways, through `sett` above and
# through the rule table in test_node_schedule.c. This drives the module's own API.
	@$(TEST_CC) $(TEST_CFLAGS) -D_GNU_SOURCE test_node_settings.c -o $(TEST_DIR)/test_node_settings -lm
	@$(TEST_DIR)/test_node_settings
# the sensor-group bit contract, shared by the relay's MEASURE and the sensor's. Four constants and
# two pure functions, so it needs no seam at all -- and it is the one part of either application's
# sensor handling that a host toolchain can compile, which is exactly why it was split out.
	@$(TEST_CC) $(TEST_CFLAGS) test_node_sensor_mask.c -o $(TEST_DIR)/test_node_sensor_mask -lm
	@$(TEST_DIR)/test_node_sensor_mask
# a device header, which is unusual here: it is testable on the host because its whole seam is one
# gpio pair and a clock, both of which a test can own outright.
	@$(TEST_CC) $(TEST_CFLAGS) -I$(IOTDATA_SRC_PLATFORM)/include/device test_interface_cart.c -o $(TEST_DIR)/test_interface_cart -lm
	@$(TEST_DIR)/test_interface_cart
# another device header, and the only one here that links a third-party library: the subscriber
# table routes with mosquitto's own topic matcher, which is pure string work -- no broker, no
# connection, nothing started. -lmosquitto is for that one function.
	@$(TEST_CC) $(TEST_CFLAGS) -I$(IOTDATA_SRC_PLATFORM)/include/device test_module_mqtt_linux.c -o $(TEST_DIR)/test_module_mqtt_linux -lm -lmosquitto
	@$(TEST_DIR)/test_module_mqtt_linux

test-clean:
	@rm -rf $(TEST_DIR)
