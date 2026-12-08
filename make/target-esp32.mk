# target-esp32.mk — shared ESP-IDF (idf.py) build rules for the esp32 projects.
#
# A project Makefile sets the variables below, then includes this file:
#   PLATFORM      target chip, e.g. esp32c3                 [required]
#   NAME          the app's name, as it REPORTS itself       [default: app]
#   VERSION       release line, hand-set at a release point   [default: 0.0.0]
#   SOURCES       files whose change should force a rebuild   [default: main/app.c]
#   DEVICE        serial port for flash / monitor           [default: /dev/ttyACM0]
#   BUILDER_DEFS  extra `idf.py -D...` cache entries         [optional]
#
# `make release` builds a lean field / OTA image into $(RELEASE_DIR) (default
# build_release/): ESP_LOG compiled out and assertions silenced, so the format
# strings drop out of flash. Kept entirely separate from the verbose build/.
#
# `make stage` then copies that image into THE DEPLOYMENT'S release tree as
# <NAME>-<VERSION>, beside a manifest esp32-tool can flash by name:
#   export IOTDATA_DEPLOYMENT=se-67194          # normally in .bashrc
#   make release && make stage VERSION=0.9.3
#   make stage STAGE_FORCE=1                    # restage over the same name+version
#   esp32-tool deploy -b .../iotdata-deploy/se-67194/release/esp32c3/bin -f relay-0.9.3
# A release belongs to a site, so there is no default deployment and staging
# refuses when $(IOTDATA_DEPLOYMENT) is unset -- see config.mk for why.
# It stages the LEAN build by default, because that is the one that would go out
# over the air -- STAGE_FROM=build to stage the verbose one deliberately.
#
# Source paths come from iotdata-platform/make/config.mk — include that first so
# BUILDER_DEFS can reference the SRC_* variables.

BUILDER      ?= idf.py
# NAME is the app's own name -- what it reports in VERSION, and what a human calls it. It is NOT
# the source path (every project's entry point is main/app.c) and NOT the binary name (that comes
# from project() in CMakeLists.txt, and those names are arbitrary: sensor_depth_snow,
# sensor_tsa_test). Conflating the three is what made this inconsistent.
NAME         ?= app
SOURCES      ?= main/app.c
DEVICE       ?= /dev/ttyACM0
# The stamp is regenerated on EVERY invocation, so a build can never inherit an earlier one's --
# and because it is a build INPUT rather than something the compiler invents, it stays compatible
# with CONFIG_APP_REPRODUCIBLE_BUILD, which leaves esp_app_desc_t.date/.time empty by design (pass
# a fixed IOTDATA_NODE_VERSION_STAMP for a reproducible binary).
VERSION      ?= 0.0.0
VERSION_STAMP ?= $(shell date -u +%Y%m%d%H%M)

BUILDER_DEFS ?=
BUILDER_CFGS ?= build/build.ninja
BUILDER_DEFS += \
    -DIOTDATA_NODE_VERSION_APP=$(NAME) \
    -DIOTDATA_NODE_VERSION_SEMVER=$(VERSION) \
    -DIOTDATA_NODE_VERSION_STAMP=$(VERSION_STAMP)

# The binary IDF actually writes, read out of CMakeLists.txt rather than guessed: project() names
# do not follow from NAME (sds is sensor_depth_snow), and a TARGET that names a file which never
# appears means `make` can never report itself up to date.
PROJECT      ?= $(shell sed -n 's/^project(\(.*\))/\1/p' CMakeLists.txt)
TARGET       ?= build/$(PROJECT).bin

# release image: the dev sdkconfig.defaults is the single source of truth; the release
# config is SYNTHESISED from it on the fly (see the `release` rule) into a separate dir.
SDKCONFIG_DEFAULTS ?= sdkconfig.defaults
RELEASE_DIR        ?= build_release
RELEASE_DEFAULTS   ?= $(RELEASE_DIR)/sdkconfig.defaults

# staging: the deployment's release tree, one subtree per chip, so PLATFORM picks the directory and
# an esp32c3 release can never land in an esp32s3 tree by a typo. The ROOT comes from
# $(IOTDATA_DEPLOYMENT) (config.mk) rather than from this file's own location: what the tree is
# relative to is a site, not a source checkout.
STAGE_ROOT   ?= $(IOTDATA_DEPLOYMENT_RELEASE)
STAGE_FROM   ?= $(RELEASE_DIR)
# STAGE_FROM=build stages the VERBOSE build instead, which is a real thing to want: an OTA delta has
# to be cut against the image the board is actually running, and while debugging that is the dev
# build. What it must not be is quiet -- the two produce the same release NAME from different bytes
# (~40% apart, because the log strings are still in one of them), so the staged release says so and
# the manifest carries `dev: true`. The comparison tolerates a trailing slash on either side.
_STAGE_DEV    = $(if $(filter-out $(patsubst %/,%,$(RELEASE_DIR)),$(patsubst %/,%,$(STAGE_FROM))),--dev)
# The oldest bootloader this app will run on, recorded in the staged manifest and asserted by an OTA
# blob's header. A FLOOR, not an exact match. Bump it when the app starts needing something a newer
# bootloader provides -- and note CONFIG_BOOTLOADER_PROJECT_VER has to actually be set and bumped for
# the floor to mean anything, or every bootloader in the fleet claims version 1 forever.
BOOTLOADER_MIN ?= 1
STAGE_ARGS   ?=
# `make stage STAGE_FORCE=1` -> --force: restage over a release already staged under this name and
# version. 0, no and false are off, so STAGE_FORCE=0 does not read as yes.
#
# NOT called FORCE: that name is already taken in this file by the phony always-rebuild target
# further down, which is a build concept and nothing to do with this. They would not actually
# collide -- make keeps target and variable names apart -- but one word meaning two things in one
# makefile is how the next person loses ten minutes, so the switch wears the STAGE_ prefix the rest
# of staging wears.
STAGE_FORCE  ?=
_STAGE_FORCE  = $(if $(filter-out 0 no false,$(STAGE_FORCE)),--force)
OTA_STAGE    ?= $(_TARGET_ESP32_MK_DIR)/../tools/ota-stage/ota-stage

# The platform IDF config baseline lives beside this makefile. On first build a project's local
# sdkconfig.defaults is SEEDED from it (only when absent — never overwritten), with an optional
# per-host sdkconfig.$(IOTDATA_HOST).defaults appended. Delete the local copy to re-seed after
# the baseline changes. Keeps every esp32 project on one consistent config; host tweaks stay local.
_TARGET_ESP32_MK_DIR       := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
SDKCONFIG_PLATFORM           ?= $(_TARGET_ESP32_MK_DIR)/sdkconfig.defaults
# Optional TRACKED per-project overlay (committed in the project dir); layered ON TOP of the
# platform baseline and BELOW the per-host file. For settings that are project-specific but not
# host-specific, e.g. a solar board's brownout level. Named to dodge the sdkconfig.*.defaults
# gitignore so it stays tracked.
SDKCONFIG_PROJECT_DEFAULTS ?= sdkconfig.defaults.project
# Optional LOCAL per-host overlay (gitignored); layered last so host tweaks win.
SDKCONFIG_HOST_DEFAULTS    ?= sdkconfig.$(IOTDATA_HOST).defaults

.DEFAULT_GOAL := all
.PHONY: all upload debug monitor size setup clean fullclean format release release-size release-upload

all: $(TARGET)

# A CHANGED -D is invisible to make. Its prerequisites are source files, so `make BENCH_BUSY_SLEEP=1`
# straight after a normal build is "Nothing to be done" -- and cmake, which would have noticed, is
# never invoked, so the old image silently stands. (The reverse bites too: cmake CACHES every -D, so
# a later plain `make` inherits the option unless it is passed again, possibly empty.) Recording the
# cache entries in a file and depending on it makes the option a real prerequisite in both
# directions. The build stamp is excluded deliberately: it changes on every invocation, and
# depending on it would rebuild the world every time.
BUILDER_DEFS_TRACKED = $(filter-out -DIOTDATA_NODE_VERSION_STAMP=%,$(BUILDER_DEFS))
BUILDER_DEFS_FILE   ?= build/.builder-defs
BUILDER_DEFS_DEP     =
# Only once the project is CONFIGURED. The stamp lives in the build directory, and creating that
# directory early is actively harmful: idf.py's set-target runs fullclean first, and fullclean
# REFUSES a build/ it does not recognise as a cmake directory ("Refusing to automatically delete
# files"), so a tree that had never been built -- or had just been fullcleaned -- could no longer
# configure itself. Before the first configure there is nothing to force anyway.
ifneq ($(wildcard $(BUILDER_CFGS)),)
BUILDER_DEFS_DEP = $(BUILDER_DEFS_FILE)
# Written whenever it does not match, MISSING INCLUDED. An absent stamp cannot tell us what the
# existing image was built with, so the only safe reading is "unknown, rebuild" -- seeding it
# silently to the current entries instead would swallow exactly the first option change after a
# fresh configure, which is the one most likely to be deliberate. The cost is one rebuild the first
# time a configured tree meets this mechanism.
$(shell printf '%s\n' '$(BUILDER_DEFS_TRACKED)' | cmp -s - $(BUILDER_DEFS_FILE) 2>/dev/null || \
        printf '%s\n' '$(BUILDER_DEFS_TRACKED)' > $(BUILDER_DEFS_FILE))
endif

# FORCE, because make is the wrong tool to decide this and cannot be made right. SOURCES is a
# hand-kept list -- most projects name only main/app.c -- so editing a shared header under
# iotdata-platform leaves make certain the image is current, and it hands you a stale binary with no
# indication. ninja already tracks every header through the compiler's own depfiles, so the honest
# arrangement is: make always asks, ninja decides. A no-op build costs a second or two; a silently
# stale image costs however long you spend debugging the firmware you did not flash.
$(TARGET): $(SOURCES) $(BUILDER_CFGS) $(BUILDER_DEFS_DEP) FORCE
	$(BUILDER) $(BUILDER_DEFS) build

.PHONY: FORCE
FORCE:

$(BUILDER_CFGS): | $(SDKCONFIG_DEFAULTS)
	$(BUILDER) $(BUILDER_DEFS) set-target $(PLATFORM)

# Seed the local sdkconfig.defaults from the platform baseline the first time only: a target with
# no prerequisites runs its recipe just when the file is missing, so an existing (possibly edited)
# local copy is left untouched. Appended after it: the optional per-host overrides. It is an
# ORDER-ONLY prerequisite of the configure step above, so it is created before `set-target` reads
# it, but its mtime never triggers a spurious reconfigure.
$(SDKCONFIG_DEFAULTS):
	@test -f "$(SDKCONFIG_PLATFORM)" || { echo "target-esp32: missing platform baseline $(SDKCONFIG_PLATFORM)"; exit 1; }
	@cp "$(SDKCONFIG_PLATFORM)" "$@"
	@src="platform baseline"; \
	if [ -f "$(SDKCONFIG_PROJECT_DEFAULTS)" ]; then \
	    printf '\n# --- project overrides appended from %s ---\n' "$(SDKCONFIG_PROJECT_DEFAULTS)" >> "$@"; \
	    cat "$(SDKCONFIG_PROJECT_DEFAULTS)" >> "$@"; \
	    src="$$src + $(SDKCONFIG_PROJECT_DEFAULTS)"; \
	fi; \
	if [ -f "$(SDKCONFIG_HOST_DEFAULTS)" ]; then \
	    printf '\n# --- host overrides appended from %s ---\n' "$(SDKCONFIG_HOST_DEFAULTS)" >> "$@"; \
	    cat "$(SDKCONFIG_HOST_DEFAULTS)" >> "$@"; \
	    src="$$src + $(SDKCONFIG_HOST_DEFAULTS)"; \
	fi; \
	echo "target-esp32: seeded $@ from $$src"

# Lean field / OTA image, into a SEPARATE $(RELEASE_DIR) so it never touches build/.
# ESP_LOG is stripped at COMPILE time (drops the format strings from flash — ~18%
# smaller in practice) and assertions are silenced. The release sdkconfig.defaults is
# SYNTHESISED from $(SDKCONFIG_DEFAULTS): the log / assertion / target lines are removed
# and re-set. It is a full derivation, NOT a layered overlay, because a layered overlay
# cannot flip the LOG_MAXIMUM_LEVEL choice (an ESP-IDF quirk) and that is the switch that
# actually removes the strings. Regenerated every run; the source of truth stays the one
# committed $(SDKCONFIG_DEFAULTS). Version stamping is a later TODO.
release: | $(SDKCONFIG_DEFAULTS)
	@test -f $(SDKCONFIG_DEFAULTS) || { echo "release: no $(SDKCONFIG_DEFAULTS) to derive from"; exit 1; }
	@mkdir -p $(RELEASE_DIR)
	@grep -vE '^CONFIG_(IDF_TARGET|LOG_MAXIMUM_LEVEL|LOG_DEFAULT_LEVEL|COMPILER_OPTIMIZATION_ASSERTION)' $(SDKCONFIG_DEFAULTS) > $(RELEASE_DEFAULTS)
	@printf '\n# --- release overrides (generated by make release; do not edit) ---\n' >> $(RELEASE_DEFAULTS)
	@printf 'CONFIG_IDF_TARGET="$(PLATFORM)"\n'                     >> $(RELEASE_DEFAULTS)
	@printf 'CONFIG_LOG_DEFAULT_LEVEL_NONE=y\n'                     >> $(RELEASE_DEFAULTS)
	@printf 'CONFIG_LOG_MAXIMUM_LEVEL_NONE=y\n'                     >> $(RELEASE_DEFAULTS)
	@printf 'CONFIG_COMPILER_OPTIMIZATION_ASSERTIONS_SILENT=y\n'    >> $(RELEASE_DEFAULTS)
	$(BUILDER) -B $(RELEASE_DIR) -D SDKCONFIG=$(RELEASE_DIR)/sdkconfig -D SDKCONFIG_DEFAULTS=$(RELEASE_DEFAULTS) $(BUILDER_DEFS) build
	@echo ""
	@echo "release image: $$(ls $(RELEASE_DIR)/*.bin 2>/dev/null)"
## ---- stage: copy a built image into the deployment's release tree ----------
## Named <NAME>-<VERSION> with a manifest beside it; no compression, no archive, so the staged
## .bin is byte-identical to the build's and a release can be diffed against a rebuild.
stage:
	@$(IOTDATA_DEPLOYMENT_ASSERT)
	@test "$(VERSION)" != "0.0.0" || { echo "stage: VERSION is still the 0.0.0 default -- set it at the release point (make stage VERSION=0.9.3)" >&2; exit 1; }
	@test -d "$(STAGE_ROOT)" || { echo "stage: $(STAGE_ROOT) not found -- deployment '$(IOTDATA_DEPLOYMENT)' has no release tree yet; mkdir it (and give each platform subtree the one-line Makefile that includes iotdata-platform/make/release.mk)" >&2; exit 1; }
	@test -f "$(STAGE_FROM)/flasher_args.json" || { echo "stage: nothing built in $(STAGE_FROM) -- run 'make release' first, or STAGE_FROM=build to stage the verbose build" >&2; exit 1; }
	@# FORCE=1 is the obvious guess and it does nothing here, silently, because FORCE is a target in
	@# this makefile and not this switch. Say so rather than let the guess look like a refusal.
	@test -z "$(FORCE)" || echo "stage: FORCE=$(FORCE) is not the restage switch (FORCE is this makefile's always-rebuild target) -- you want STAGE_FORCE=1" >&2
	@# A FORCED restage replaces an identical name and version with different bytes, so anything cut
	@# from the old one -- an OTA blob, or a delta that used it as a base -- describes an image that
	@# is no longer in the tree, and a node already running the old one cannot be told apart by name.
	@test -z "$(_STAGE_FORCE)" || echo "stage: FORCING over $(NAME)-$(VERSION) -- re-cut anything in ota/ that came from it" >&2
	@test -z "$(_STAGE_DEV)" || echo "stage: from $(STAGE_FROM), NOT $(RELEASE_DIR) -- a development image under a release name; marked dev in the manifest" >&2
	$(OTA_STAGE) -d $(STAGE_ROOT) -n $(NAME) --version $(VERSION) --build $(STAGE_FROM) --bootloader-min $(BOOTLOADER_MIN) $(STAGE_ARGS) $(_STAGE_FORCE) $(_STAGE_DEV)

release-size:
	$(BUILDER) -B $(RELEASE_DIR) size
release-upload:
	$(BUILDER) -B $(RELEASE_DIR) flash -p $(DEVICE)

upload:
	$(BUILDER) flash -p $(DEVICE)
debug:
	$(BUILDER) flash -p $(DEVICE) monitor
monitor:
	$(BUILDER) -p $(DEVICE) monitor
size:
	$(BUILDER) size
setup:
	@echo "try . $(IDF_PATH)/export.sh"
clean:
	$(BUILDER) clean
fullclean:
	$(BUILDER) fullclean
	rm -rf $(RELEASE_DIR)
	rm -f $(SDKCONFIG_DEFAULTS) sdkconfig sdkconfig.old
# SOURCES_TEST IS FORMAT-ONLY, and it exists because an esp32 project's HOST unit tests were outside
# the sweep entirely (found 2026-12-08, setting a format baseline at Matt's request). SOURCES_TARGET
# feeds the BUILD as well, so host-only test files cannot simply be added to it -- they would become
# build inputs for a firmware that never compiles them. target-linux.mk has had this shape all along
# (`SOURCES_ALL ?= $(MAIN) $(TEST_MAIN) $(SOURCES_TARGET)`); the esp32 side just never grew the
# equivalent, so `relay/test/test_tables.c` had drifted unnoticed while every file beside it was
# clean. Empty by default, so a project that declares nothing behaves exactly as before.
format:
	$(FORMAT) -i $(SOURCES_TARGET) $(SOURCES_TEST)
