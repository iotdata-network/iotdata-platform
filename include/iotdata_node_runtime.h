
#ifndef IOTDATA_NODE_RUNTIME_H
#define IOTDATA_NODE_RUNTIME_H

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------
//
// iotdata_node_runtime.h - what a node IS and DOES, as against what it says. The library's
// iotdata_node.h defines the system TLVs -- the wire form every node speaks; this holds the running
// state behind them and the operations over it: identity and sequence, the receive window, building
// and sending the reports, and dispatching an arriving frame.
//
// EVERY ROLE USES THIS. A sensor, a simulator's virtual sensors, a relay and a gateway all keep an
// iotdata_node_t and drive it from here. relay_node.h and iotdata_gateway_node.h are built ON this,
// not instead of it -- they add what their role needs and leave the identity, the sequence rule and
// the window to the code below. (This header spent a while describing itself as the end-device
// counterpart to those two. It was not, and the name said platform, which it never was either.)
//
// WHAT THE WINDOW IS FOR is the end-device case, and it shapes the design even though the other
// roles do not sleep. A sensor is asleep almost always, so it cannot be commanded whenever a manager
// feels like it, because there is nothing listening. Instead it advertises: every
// IOTDATA_NODE_RECEIVE_EVERY_S it puts a RECEIVE TLV in its next outbound frame and then holds its
// receiver on for IOTDATA_NODE_RECEIVE_WINDOW_S. Whoever is holding a downstream frame for it --
// gateway or relay, see iotdata_node_down.h -- sends it in that window. An always-on role simply
// never closes its window, and the same code serves both.
//
// THE DEVICE DECIDES. Only it knows its power budget. A node that never advertises is never sent
// to, and that is the default, costing nothing. Everything above is the node choosing to be
// reachable, not something done to it.
//
// REQUIRES A DECODER on any node that accepts commands; one that only ever transmits could build
// with IOTDATA_NO_DECODE.
//
// SPLIT IN TWO, because a simulator is a fleet in one box: iotdata_node_params_t is per application (what
// the firmware is, how to transmit), iotdata_node_t is per station (identity, sequence, where its
// window has got to). A sensor has one node; a simulator has one per virtual sensor, each with its
// own window, so the simulated fleet behaves like a real one rather than all waking together.
//
// THE CONTEXT POINTER IS NOT OPTIONAL, which is a tree-wide rule and not this module's: a node
// module is largely a class, its first argument is the `this` of that class, and a NULL `this` is
// not a state a caller gets to CHOOSE. So every function below ASSERTS it and none of them guard
// it, and the owner carries the other half of the same rule -- if your pointer may be NULL, do not
// call that pointer's functions. Guards stay where a NULL is a real CONFIGURATION rather than a
// mistake: `n->cfg` on a node nobody attached (the gateway's and the relay's own node layers never
// do), a `state` with nowhere to persist, a table an application never registered. And they stay on
// the arguments AFTER the first, which are a caller's data rather than its identity.
//
// NO PERSISTENCE YET. The periods below are compile-time, and the window state lives whereever the
// caller puts iotdata_node_t -- RTC memory on a deep-sleeping sensor, plain RAM on a simulator. When
// config persistence arrives these become settable through CONFIG and this comment goes away.
//
// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#include <assert.h>

/* THE DIAGNOSTICS SEAM, no-opped here so that this header depends on nothing. The real definitions
   are in iotdata_node_diagnostics_node.h, which an app includes BEFORE this file; the sentinel is
   how that file turns the wrong order into a build error rather than into a node that silently
   records nothing. See that header for the whole argument. */
#ifndef IOTDATA_NODE_DIAG
/* THE ARGUMENTS ARE DISCARDED UNEXPANDED, which is the point and not laziness: a call site names
   IOTDATA_NODE_BB_ND_* constants that only iotdata_node_diagnostics_node.h declares, and a macro
   that discards its arguments never compiles them. So this header stays dependency-free and a
   build with no recorder costs nothing -- at the price that such a build does not TYPE-CHECK these
   call sites. Any build with the module in (every dev build, and the unit suite) does. */
#define IOTDATA_NODE_DIAG(...)       ((void)0)
#define _IOTDATA_NODE_DIAG_DEFAULTED 1
#endif

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#ifndef IOTDATA_NODE_RECEIVE_EVERY_S
#define IOTDATA_NODE_RECEIVE_EVERY_S (6u * 60u * 60u) /* 6 hours between windows */
#endif

/* The SAME number the protocol assumes of a RECEIVE that states no duration, by derivation through
   iotdata_node.h rather than by two copies agreeing: a node whose own window disagreed with what
   everyone else assumes of a silent one would be the odd case rather than the normal one. A manager
   can change it over the air -- it is a SETTINGS value -- so this is a default and not a limit. */
#ifndef IOTDATA_NODE_RECEIVE_WINDOW_S
#define IOTDATA_NODE_RECEIVE_WINDOW_S IOTDATA_NODE_RECEIVE_WINDOW_S_DEFAULT
#endif

/* The cadence cannot be derived the same way -- it is this header's and the settings default is
   declared before this file is read -- so it is asserted instead. A node WITH a settings block and
   one without must wake on the same schedule; they disagreed once, and the configured value turned
   out not to be the one anybody had read. Override one of these and the build says so. */
_Static_assert((unsigned)IOTDATA_NODE_SETTINGS_DEFAULT_INTERVAL_M *(unsigned)IOTDATA_NODE_SETTINGS_PERIOD_UNIT_S == (unsigned)IOTDATA_NODE_RECEIVE_EVERY_S,
               "IOTDATA_NODE_SETTINGS_DEFAULT_INTERVAL_M and IOTDATA_NODE_RECEIVE_EVERY_S must describe the same cadence");
/* AND THE UNIT ITSELF IS CHECKED, which is what makes it a constant rather than a comment: the two
   forms of "a period is minutes" must agree, or every cadence in the tree is wrong by 1000. */
_Static_assert((unsigned)IOTDATA_NODE_SETTINGS_PERIOD_UNIT_MS == (unsigned)IOTDATA_NODE_SETTINGS_PERIOD_UNIT_S * 1000u, "a period's unit in ms and in s must be the same unit");

/* ONE DIAGNOSTIC RECORD, and it has to be as wide as one can BE. It was 128 while
   BLACKBOX_LINE_MAX is 160, and blackbox_pull TRUNCATES silently into whatever buffer it is given
   -- it caps the copy, advances the cursor past the whole record, and returns the short length
   with no way for a caller to tell a truncated 127-byte record from a real one. So every record
   between 128 and 160 bytes went over the air with its tail cut off, and a truncated CSV line can
   still PARSE, one field short, which is the "a plausible wrong value is worse than none" trap
   again. An FRX of a long frame is exactly such a record. See doc/node.md finding 38.
   AND THE API GAP IS CLOSED TOO, 2026-12-04: blackbox_pull now returns BLACKBOX_PULL_TOOLONG for a
   record that did not fit, so the next caller with a narrow buffer is told rather than left to
   publish a tail-less record. The size below is what makes that return unreachable here.
   BLACKBOX_LINE_MAX comes from the recorder, so a build with no recorder keeps the old number --
   it allocates nothing either way, because n->cfg->diag is NULL. */
#ifndef IOTDATA_NODE_DIAG_RECORD_MAX
#if defined(BLACKBOX_LINE_MAX)
#define IOTDATA_NODE_DIAG_RECORD_MAX BLACKBOX_LINE_MAX
#else
#define IOTDATA_NODE_DIAG_RECORD_MAX 128
#endif
#endif

// -----------------------------------------------------------------------------------------------------------------------------------------

/* The app adds its own STATUS keys -- battery, temperature, whatever it has. Called with the
   builder mid-flight, so it just appends. */
/* Fill in what is true of this device; iotdata_node_status_encode does the encoding. The app used to
   write keys into the payload itself, which is how three nodes came to emit three subsets of the
   same list in three orders. */
typedef void (*iotdata_node_status_fn)(uint16_t station, iotdata_node_status_t *out);
typedef bool (*iotdata_node_tx_fn)(const uint8_t *packet, size_t len);

/* A CONTROL key this layer does not know, offered to the application: already split into its
   subject and action, so the app never sees the CONTROL key or re-parses the prefix.
   Answers with one of the three in iotdata_node_control.h -- UNKNOWN (not mine, counted unknown
   and skipped rather than failing the frame), DONE, or REFUSED with an optional `*reason` for the
   console and the log. See WHAT HAPPENED TO IT there for why a bool was not enough. `reason` is
   never NULL; leaving it alone is fine. */
/* NOW_MS IS THE PASS'S CLOCK AND THE HANDLER MUST NOT READ ONE OF ITS OWN -- the same rule, for the
   same reason, as iotdata_node_console.h's dispatch. A module that stamps anything from a fresh
   reading stamps it LATER than the loop's own value, and every `now_ms - then_ms` in the tree is an
   unsigned subtraction: two milliseconds of the wrong sign is 4.29 billion the right one. The
   console learned that when `content insert` timed out in the pass that began it; the offers table
   would learn it as an advertisement that expired a second after it was made. */
typedef iotdata_node_control_result_t (*iotdata_node_control_fn)(uint16_t station, uint8_t subject, uint8_t action, const uint8_t *args, uint8_t arglen, uint32_t now_ms, const char **reason);

/* THE CONTROL TLV'S OWN HOOK, and it takes a KEY and a VALUE rather than a subject and an action
   (2026-12-06). CONTROL is the application's type entire: its 256 keys are the app's to allocate,
   its values are the app's to shape, and this layer reads neither -- it walks the kvr, hands each
   entry over, and counts what comes back. That is the whole difference from `control` below, which
   serves the PLATFORM's verbs arriving as REQUEST and so is told a subject and an action.
   TWO HOOKS AND NOT ONE, because the two types genuinely differ: a verb's value starts with an
   action this layer must read to service REBOOT itself, and an app key's value starts with whatever
   the app says. Conflating them is what made CONTROL look like the platform's for as long as it
   did. */
typedef iotdata_node_control_result_t (*iotdata_node_control_app_fn)(uint16_t station, uint8_t key, const uint8_t *val, uint8_t vlen, uint32_t now_ms, const char **reason);

/* NODE/RESET'S TWO SEAMS (2026-12-07, I.19). The action was declared, advertised and implemented
   nowhere for as long as the NODE subsystem existed; these are what it needed.
 *
 * `config_reset` IS THE CONFIG TABLE'S, and it is a callback for the reason `config_apply` is one:
   the table is a compile-time X-macro this header cannot see, and the DATASTORE it persists to is
   the application's. The platform decides that a reset happens and in what order; the app is the
   only party that can write the result down. An app with no config leaves it NULL and a reset
   simply has no config half, which is the truth for a node with no table.
 *
 * `reset` IS THE APPLICATION'S OWN ACTIVITIES, and it runs AFTER the platform's clears, never
   before -- Matt's requirement, 2026-12-06: "the app might want to do some activities as well as
   clear out config data", acting on a defaulted state rather than racing the clears. It is also
   where FACTORY's wider scope lives: the content store and the recorder are both the app's handles
   (the same reason `content` and `diag` are callbacks), so the platform passes the SCOPE and the
   app clears what it owns. A node with nothing of its own leaves it NULL.
 *
 * NEITHER RETURNS A REBOOT REQUEST, because a reset always reboots and the decision is not the
   app's to make. See iotdata_node_reset(). */
typedef bool (*iotdata_node_config_reset_fn)(void);
typedef void (*iotdata_node_reset_fn)(uint8_t scope);

/* THE FILTER POLICY MOVED, so put it where it is used (2026-12-06). The rows live in SETTINGS and
   the live table is the APPLICATION's -- `filter_t` is above this header, deliberately, and a node
   header that reached into it would be a platform header depending on one of its own callers. So
   the platform says "the policy changed, here it is" and the app does the applying: facts out,
   caller decides, the platform seam's own rule.
   CALLED AFTER THE WRITE HAS BEEN APPLIED AND COMMITTED, so the app reads a settled block, and
   called whether or not the filter rows were the part that moved -- a hook that fired only on the
   one key would need the mask threaded through every caller to save an app a 16-entry loop. */
typedef void (*iotdata_node_filters_fn)(const iotdata_node_settings_t *settings);

/* A CONTENT TLV addressed to this node -- an offer, today, since RANGES and CHUNKS do not exist
   yet. Takes the pass's clock for the reason above: an offer is stamped from it. */
typedef void (*iotdata_node_content_fn)(const uint8_t *val, uint8_t vlen, uint32_t now_ms);
/* The CONTENT inventory, which is the same module's answer in the other direction: the selection
   travels as the bytes it arrived as, `[scope][id:u24]*`, and the builder reads them (§15). */
typedef int (*iotdata_node_inventory_fn)(uint8_t *buf, size_t size, const uint8_t *sel, uint8_t sellen, iotdata_node_partial_t *p);

/* A STATUS TABLE this node keeps: how many rows, and one row at a time. Same pair the relay and the
   gateway have had all along -- an end device could not answer a table scope at all until the
   content store gave it one to answer, so a `stat content` to a sensor came back with the scalars
   and silence where the rows should have been.
 *
 * NO CLOCK, UNLIKE THE HANDLERS ABOVE, and the difference is real rather than an oversight: a row
   REPORTS elapsed time and never stamps anything, so a builder reading the clock a millisecond
   after the pass began makes an age a millisecond larger and nothing else. It is the stamping that
   must take the caller's value, because `now - stamp` is unsigned everywhere in this tree. */
typedef uint8_t (*iotdata_node_table_count_fn)(uint8_t entry);
typedef bool (*iotdata_node_table_row_fn)(uint8_t entry, uint8_t index, uint8_t *row);

/* One diagnostic record per call, from `cursor` (start it at 0), returning its length and 0 when
   there are no more -- the same shape the relay's node layer uses, so a device that gains a
   recorder plugs it in the same way wherever it runs. */
/* A RECORD AT A TIME OUT OF A STORE SOMETHING IS WRITING. `cursor` is where to resume, 0 to
 * begin; `budget` is how many records this walk may still read and the HOOK maintains it -- it
 * snapshots on a begin and decrements per record, so no layer decides what bounds a walk (I.11).
 * A caller that rewinds `cursor` must rewind `budget` with it. Returns 0 at the end of the walk. */
typedef size_t (*iotdata_node_diag_fn)(size_t *cursor, uint32_t *budget, char *out, size_t outsize);

/* The device's own CONFIG. Reached through callbacks rather than by naming iotdata_node_config_table,
   because the table is compiled into the APPLICATION and this header is included before the X-macro
   that expands it -- the same reason the variant and control seams are function pointers.
   Build packs the table (resuming from `partial`); apply takes a record stream that arrived over the
   air and returns whether it committed, setting `reboot_out` when a written row demands one. */
typedef int (*iotdata_node_config_build_fn)(uint8_t *buf, size_t size, iotdata_node_partial_t *partial, const uint8_t *sel, size_t sellen);
typedef bool (*iotdata_node_config_apply_fn)(const uint8_t *buf, size_t len, bool *reboot_out);

/* HOW A DUE REPORT GOES OUT, and the one seam the scheduler needs. The scheduler's job is WHEN; WHAT
   is the node layer's answer, and there are three node layers -- this header's own dispatch, the
   gateway's and the relay's -- each over its own state. A scheduler that named one of them could
   only ever schedule for one role, so it names none and is told.
   Returns whether a frame ACTUALLY WENT, because a refused frame must consume nothing. NULL means
   this header's own path, which is what an end device wants and costs it no call.
   (X1 makes the three dispatches one SHAPE. It does not make them one FUNCTION -- the state behind
   each stays its own layer's -- so this seam survives it.) */
/* NOW_MS IS THE PASS'S AND THE EMITTER MUST NOT READ ONE OF ITS OWN -- the same rule, for the same
   reason, as every other handler in this header. The relay's report path stamps its air pacing from
   it; the gateway's ignores it. */
/* IT CARRIES A SELECTION AND NOT A SCOPE BYTE, for the reason the BUILD seam below already gives
   for the same change: a byte cannot hold one. VERSION's rule asks for a set of keys and SETTINGS'
   for another, and a one-byte scope could carry at most one of each -- so the rule's projection
   (_iotdata_node_sched_select) produces the same `sel`/`sellen` string a REQUEST arrives as, and
   the scheduled path and the asked path are then the same path. An empty selection is everything,
   as everywhere else. */
typedef bool (*iotdata_node_schedule_report_fn)(void *ctx, uint8_t subject, const uint8_t *sel, uint8_t sellen, uint32_t now_ms);

/* WHAT A NODE ANSWERS, one entry per reportable TLV type (X1).
 *
 * The three node layers used to answer "is this type answerable" with a switch each -- this
 * header's, the gateway's and the relay's -- and nothing compared them against the library's claim
 * in iotdata_node_tlv_is_reportable(). So RECEIVE and CONTENT were claimed reportable and answered
 * by none of them, on every node class at once, and no build or test could see it.
 *
 * The BUILDERS stay role-specific, because they must: a gateway's VARIANT packs none because it
 * produces no telemetry, and its STATUS carries mesh and peer tables a sensor has nothing to put
 * in. What stops being role-specific is the DISPATCH -- the mapping from a type to the builder for
 * it -- which is now one function over a table indexed BY THE TYPE ITSELF, so a type the library
 * calls reportable and the layer has no entry for is a hole with a name instead of silence.
 *
 * `ctx` is the node layer's own state, exactly as the emitter seam above takes it, and arrives the
 * same way: through iotdata_node_schedule_attach(). An empty answer is an answer, so an entry
 * returning 0 is correct and only a MISSING entry is a fault.
 *
 * THE SELECTION IS A BYTE STRING AND ITS MEANING IS THE SUBJECT'S -- `sel`/`sellen`, verbatim the
 * bytes a REQUEST carries after the subject byte. It replaced a lone `uint8_t scope`, and the
 * reason is that a scope byte cannot carry a selection: CONTENT is asked for one object by a u24
 * content-id, which does not fit in a byte and has nowhere else to travel. Carrying the string
 * instead costs nothing and ends an adaptation that was already being done by hand -- SETTINGS'
 * builder has always taken (sel, sellen), and the dispatch below used to synthesise a one-element
 * list from the scope byte to feed it.
 *
 * NO SELECTION MEANS EVERYTHING, which is why sellen 0 is not an error: it is the common case, and
 * it is what every caller not answering an explicit request passes.
 *
 * Each subject reads the string its own way, and the vocabularies are in TABLE 2a of iotdata_node.h:
 *
 *   STATUS    sel[0] = the group bitmask         CONFIG   sel[0] = ALL or WRITTEN
 *   VARIANT   sel[0] = the WANT bitmask          CONTENT  sel[0] = the scope, then u24 ids
 *   SETTINGS  a LIST of SETTINGS keys            VERSION  a LIST of VERSION keys
 *   CONTROL / DIAGNOSTICS   ignored
 *
 * so a subject wanting only a scope reads iotdata_node_select_scope() and is done, and a subject
 * selecting by KEY asks iotdata_node_select_has_key() per key and is done -- which is the general
 * shape for a kvr subject (iotdata_node.h, "A SELECTION IS A LIST OF KEYS"). VERSION joined
 * SETTINGS there on 2026-11-26; VARIANT is owed, because its builder still reads sel[0] as the
 * WANT mask rather than as the key list this header's own VARIANT section documents.
 */
typedef int (*iotdata_node_build_fn)(void *ctx, uint8_t *buf, size_t size, const uint8_t *sel, uint8_t sellen, iotdata_node_partial_t *partial);

/* The first selection byte, or 0 when nothing was selected -- which every subject whose selection
   is a single scope byte reads, and which keeps "absent" and "zero" the same answer on purpose:
   both mean "all of it", so a caller never has to decide which one it meant. */
static inline uint8_t iotdata_node_select_scope(const uint8_t *const sel, const uint8_t sellen) {
    return sel && sellen > 0 ? sel[0] : 0u;
}

typedef struct {
    /* What this instance HAS -- the rest of VERSION (chip, IDF, stamp, eFuse serial) is detected
       by iotdata_node_version.h and needs nothing from the app. May be NULL. */
    const iotdata_node_version_caps_t *caps;
    /* Fills iotdata_node_status_t. A plain end device leaves .mesh.present false -- it is in
       nobody's mesh and must OMIT the group rather than report a zeroed one. A node that both
       senses and relays, which is coming, fills the group in and answers the mesh scope as a
       relay does, without needing a second callback to do it. */
    iotdata_node_status_fn status;
    /* Optional, and filled by the CONTENT MODULE rather than by the app: the volume summary STATUS
       carries since the per-object table went (§15). A node with no content module leaves it NULL
       and omits the group, exactly as a node in nobody's mesh omits that one. It is its own
       callback and not part of `status` above because the app does not own these numbers -- the
       module that can see both the store and the offers does. */
    iotdata_node_status_content_fn status_content;
    iotdata_node_tx_fn tx;
    /* Optional: the same app-control seam the relay and the gateway have. `control_actions` is what
       it implements, so the CONTROL report can advertise it -- this layer cannot know, and a
       hardcoded list here would go stale the first time the app changed. */
    iotdata_node_control_fn control;
    /* Optional: the CONTROL TLV, whose keys are the application's own. A node that implements no
       application commands leaves it NULL and every CONTROL key is counted unknown -- which is the
       truth, not a failure: it was sent a command for an application that is not this one. */
    iotdata_node_control_app_fn control_app;
    /* The protocol's own settings, and where they persist. Both or neither: a settings block that
       cannot be flushed would answer a write with a promise rather than a fact. */
    iotdata_node_settings_t *settings;
    iotdata_node_state_t *state;
    /* Optional: told when the settings block has been written, so an app that keeps a live filter
       table can rebuild it from the policy. A node with no filter table leaves it NULL. */
    iotdata_node_filters_fn filters;
    /* The device's own configuration. BOTH OR NEITHER, for the settings pair's reason exactly: a
       table that can be read but not written would answer a write by ignoring it, and a table that
       can be written but not read could not answer with what is now true. A node with no config
       leaves both NULL and answers a CONFIG request with an empty report, which is an answer. */
    iotdata_node_config_build_fn config_build;
    iotdata_node_config_apply_fn config_apply;
    /* Optional: just the rows the last write named (iotdata_node_config_encode_written), which is what
       a write is answered with. Absent, the answer is the whole table, as it always was. */
    int (*config_build_written)(uint8_t *buf, size_t size);
    /* Optional: put every row back to its default AND PERSIST THAT, for NODE/RESET. Separate from
       `config_apply` because it is not a write -- there is no frame, no staging and no validation
       to do, and routing it through apply would mean building a frame naming every row in the table
       just to say "all of them". A node with a table but no reset seam keeps its config across a
       RESET, which is why this is wired wherever `config_apply` is. */
    iotdata_node_config_reset_fn config_reset;
    /* Optional: the application's own half of a RESET, run after the platform's clears. */
    iotdata_node_reset_fn reset;

    /* Optional: where a CONTENT TLV goes. A CALLBACK AND NOT A CALL INTO THE MODULE, even though
       the offers table happens to be visible from here by include order, because this header is
       also compiled on its own -- the host suite drives it with no content module in sight -- and
       because what a node does with an offer is the application's business. Absent, a CONTENT TLV
       is counted unknown, which is the truth for a node that keeps no offers. */
    iotdata_node_content_fn content;
    /* Optional: the other direction -- what this node HAS, when asked. A callback for the reason
       above, and the same seam the gateway's and the relay's own node layers install (§15): the
       content module is what can see both the store and the offers. Absent, a CONTENT request is
       answered EMPTILY, which is the truth for a node that holds nothing. */
    iotdata_node_inventory_fn content_inventory;
    /* Optional: A CONTENT TLV IN A FRAME ADDRESSED TO SOMEBODY ELSE. Opportunism -- "snarfing" --
     * for the case §10's decoupling of asking from collecting makes ordinary: two nodes fetching
     * the same object, one of them asks, and the answer goes past the other on a shared medium.
     * The bytes are useful to both and cost the air nothing extra.
     *
     * WHY IT IS A SECOND CALLBACK AND NOT `content` CALLED TWICE. `content` is the door an offer
     * comes through, and a frame addressed elsewhere MUST NOT reach the offers table -- "nothing
     * off the air may touch an offer of ours" is the rule the 2026-12-11 manifest audit called
     * chief, because one frame could otherwise destroy a gateway's image. Routing foreign frames
     * into the same handler would hand a MANIFEST from a frame we were not sent straight at that
     * table. So this seam exists to be NARROW: the application wires it to the snarf entry point,
     * which takes CHUNKS of an object this node is ALREADY FETCHING and refuses everything else.
     *
     * AND IT COSTS A DECODE OF EVERY FOREIGN DOWN-FRAME, which is why it is optional and why the
     * hook below is gated on its presence. On a windowed node that is a handful of frames per
     * cycle; a relay sees far more, and already decodes them for the hold table. If a profile ever
     * says this is too expensive, the gate wants a "would I want anything" predicate from the
     * application -- not a cheaper decode. */
    iotdata_node_content_fn content_overheard;
    /* Optional, and BOTH OR NEITHER: a count with no row builder would advertise rows nothing can
       produce, and a row builder with no count would never be asked for one. */
    iotdata_node_table_count_fn table_count;
    iotdata_node_table_row_fn table_row;

    /* The (subject, action) verb pairs this device services, advertised in its REQUEST report. */
    const uint8_t *control_actions;
    uint8_t control_actions_count;
    /* And the CONTROL keys its APPLICATION services, advertised in its CONTROL report. One list and
       not pairs, because an application key has no action byte: the key IS the command. */
    const uint8_t *control_app_keys;
    uint8_t control_app_keys_count;
    /* Optional: a recorder. Most end devices have none, and then a diagnostics request is still
       ANSWERED -- see iotdata_node_build_diagnostics. */
    iotdata_node_diag_fn diag;
    /*
     * The receiver is NEVER off: a simulator on the bench, or any mains-powered end device.
     *
     * Such a node does not advertise at all, and the other two fields are ignored. A DOWN frame is
     * always TRANSMITTED first and only then held (see iotdata_node_down.h), so a node that is always
     * listening hears the immediate transmission -- the advertisement exists purely to tell a
     * holder when a SLEEPING node is briefly awake, and there is nothing to tell about a node that
     * never sleeps. The held copy simply goes unused and expires.
     *
     * The one thing given up is the retry path: if that immediate transmission is lost on the air,
     * nothing prompts the holder to try again, so the command has to be reissued. For a bench
     * instrument that is the right trade; a field node that wants the retry should advertise
     * occasionally instead, which is what receive_every_s is for.
     */
    bool receive_always;
    uint32_t receive_every_s;  /* 0 = never open a window: this node cannot be reached */
    uint16_t receive_window_s; /* advertised, so a sender can skip one too short to use */
    uint16_t packet_max;
    /* THE VARIANTS THIS NODE ORIGINATES TELEMETRY FOR, as IOTDATA_NODE_VARIANT_BIT() bits -- NOT
     * the maps the build happens to compile, which is a different and larger set whenever a node
     * holds the suite in order to DECODE its neighbours.
     *
     * 0 IS A GATEWAY, and it is a real answer: "I originate nothing." It is also the default, which
     * is the right default for exactly one reason -- a node that forgets to declare this reports an
     * EMPTY variant suite, which is loud and obviously wrong, rather than over-claiming nine
     * variants it does not produce, which is a plausible wrong answer a decoder acts on. Failing
     * toward silence here, not toward confident nonsense.
     *
     * Added 2026-12-03: the builder used to report every compiled map, so the sensors advertised
     * nine and produced one, and the relay had been given a one-map BUILD to work around it --
     * narrowing what it could decode to fix what it reported, which is the wrong lever. */
    uint16_t variants_produced;
} iotdata_node_params_t;

/* Per station. On a deep-sleeping sensor this must live in RTC memory to survive the sleep. */
typedef struct {
    uint16_t station;
    uint16_t sequence; /* our own, for frames we originate */
    /* Where `sequence` persists. NULL is fine and simply means it does not. The station id
       persists too, in the SETTINGS block -- see iotdata_node_settings_station(). */
    iotdata_node_state_t *state;
    uint32_t elapsed_ms;    /* since the last window closed */
    uint32_t window_end_ms; /* meaningful only while window_open */
    bool window_open;
    bool window_pending; /* due, and to be advertised in the next frame we send */
    uint32_t stat_rx, stat_requests, stat_reports, stat_commands, stat_unreceivable, stat_unknown, stat_windows;
    /* Commands this node owns and declined on a nameable condition -- apart from both of the
       above, for the reason iotdata_node_control.h gives. `refusal` is the last one's words, for
       a console standing right here; it points at a literal and is never freed. */
    uint32_t stat_refused;
    const char *refusal;
    /* The config this node runs against, so that every iotdata_node_* call takes the NODE and nothing else.
       NOT persistent state, even though it lives in a struct that is: it points at function
       pointers and at the running state, so iotdata_node_attach() re-sets it on every boot and it is
       never trusted across one. */
    const iotdata_node_params_t *cfg;
    /* THE SCHEDULE'S RUNNING STATE, and it is VOLATILE on purpose. The rules themselves are policy
       and persist in the settings block; these stamps do not, because a reboot should restart the
       schedule and fire AT_STARTUP, which is what AT_STARTUP is for. One u32 per rule plus a
       pending bit, which at 16 subjects and 2 rules is 132 bytes against this struct's 3.6KB.
       Parallel to the report table rather than inside it, so the persisted image stays policy. */
    uint32_t sched_last_ms[IOTDATA_NODE_SETTINGS_REPORT_MAX][IOTDATA_NODE_SETTINGS_RULES_MAX];
    uint32_t sched_pending[(IOTDATA_NODE_SETTINGS_REPORT_MAX * IOTDATA_NODE_SETTINGS_RULES_MAX + 31u) / 32u];
    /* DOES sched_last_ms HOLD A REAL INSTANT FOR THIS RULE, which the stamp itself cannot say: a
       tick of 0 is a real time, so the sentinel is its own flag -- the rule
       iotdata_gateway_node.h kept its `period_primed` for. Read by ON_PERIOD, which owes its first
       report a phase, and by the change floor, which has nothing to serve a floor from until the
       rule has been serviced at all. */
    uint32_t sched_stamped[(IOTDATA_NODE_SETTINGS_REPORT_MAX * IOTDATA_NODE_SETTINGS_RULES_MAX + 31u) / 32u];
    uint32_t sched_next_ms;  /* the ONE deadline a tick compares against */
    uint32_t sched_begin_ms; /* when the schedule started, for the startup backoff */
    /* THE SCHEDULER'S OWN CLOCK, and it is not the platform's. A sleepy node is the reason: this
       struct lives in RTC memory and survives deep sleep, while esp_timer -- what hw_time_ms()
       reads -- RESTARTS at zero on every wake. Stamps taken against that clock would read as being
       in the far future after the first sleep, every span would underflow, and the node would
       re-run its entire schedule on every wake for ever.
       So the clock below only ever moves FORWARD: a tick adds however much the platform clock has
       advanced since it was last shown one, and a span the platform clock will NOT show -- a deep
       sleep -- is added by iotdata_node_schedule_elapsed(). A clock going backwards is read as the
       platform's having restarted and adds nothing, because the sleep that caused it was already
       accounted for before the node went down. */
    uint32_t sched_clock_ms;
    uint32_t sched_seen_ms;
    bool sched_clock_begun;
    bool sched_idle; /* nothing is scheduled at all: do not wake for it */
    bool sched_begun;
    /* CONSECUTIVE REFUSALS, PER RULE. Per rule and not per node, because one subject's refusals must
       not abandon another subject's owed report -- and because an unbuildable subject would
       otherwise ask its builder on every pass for ever. See THE GIVE-UP in the tick. */
    uint8_t sched_tries[IOTDATA_NODE_SETTINGS_REPORT_MAX][IOTDATA_NODE_SETTINGS_RULES_MAX];
    /* WHEN THIS RULE LAST SPENT ONE, which is what makes the budget above a span of TIME and not a
       count of loop passes. Without it the budget is denominated in the application's cadence --
       and the relay's app_exec() has no delay in it at all, so eight tries elapsed in about eight
       MILLISECONDS against a radio that was merely busy with the frame the rule before it had just
       queued. See THE GIVE-UP in the tick for the failure that found this. Per rule for the same
       reason the counter is: a single per-node stamp would let the rule that happens to come first
       in the table charge every interval and a later one never charge at all, so an unbuildable
       subject sitting behind a busy one would ask its builder for ever -- which is the exact thing
       the budget exists to stop. 128 bytes at 16 subjects and 2 rules, in a struct of 3.6KB. */
    uint32_t sched_try_ms[IOTDATA_NODE_SETTINGS_REPORT_MAX][IOTDATA_NODE_SETTINGS_RULES_MAX];
    /* THE STATUS MODULE'S OWN STORAGE, and it is here because `build_status` has nowhere else: the
       last persistence health this node reported, so a CHANGE in it can be noticed. The module
       contract's first obligation -- store WHAT changed -- for the one status fact that is a
       threshold rather than a running number. See iotdata_node_status_persist_tick(). */
    uint8_t status_persist_last;
    bool status_persist_known;
    uint32_t sched_jitter_ms; /* THIS node's offset within the startup window: see schedule_begin */
    /* WHOSE RULES, AND WHOSE EMITTER. Both NULL on an end device, which then schedules its own
       settings through its own dispatch and needs no call to say so. A node layer that keeps its
       settings and its builders elsewhere -- the gateway does both -- says so once with
       iotdata_node_schedule_attach(). */
    const iotdata_node_settings_t *sched_settings;
    iotdata_node_schedule_report_fn sched_report;
    /* ITS BUILDERS, indexed by TLV type (X1): NULL means this header's own table, which is what an
       end device wants. A layer that supplies one is answered from it for every type, so the table
       it passes must cover every reportable type -- see iotdata_node_build(). */
    const iotdata_node_build_fn *sched_build;
    void *sched_ctx;
    /* REPORTS THAT DID NOT GO, which until X2 was the one thing a dropped report never recorded:
       a builder that refused, or an encode that would not fit, returned false to a caller that had
       nothing to say about it. A node under-reporting with no trace is the same complaint H1 and H2
       make, so it gets a number. (No log line here: a platform header returns facts and the caller
       picks the level -- see iotdata_platform_seam.) */
    uint16_t stat_reports_failed;
    iotdata_encoder_t _encoder;
    iotdata_decoder_t _decoder;
    uint8_t _packet[IOTDATA_MAX_PACKET_SIZE];
    uint8_t _kvbuf[IOTDATA_TLV_VALUE_MAX];
    /* THE ADVERT'S OWN STAGING BUFFER, and it is a separate one ON PURPOSE. iotdata_encode_tlv()
       STORES THE POINTER (`enc->tlv[idx].data = data`) and serialises at encode_end(), so every
       TLV value must outlive the whole frame -- `_kvbuf` above exists for exactly that reason on
       the report path. The advert cannot share it: a frame carrying a report AND an advert would
       have the second clobber the first, which is the same bug wearing a different hat. 18 bytes. */
    uint8_t _rxbuf[IOTDATA_NODE_RECEIVE_BUILD_MAX];
} iotdata_node_t;

// -----------------------------------------------------------------------------------------------------------------------------------------
// THE NODE'S OWN ACCOUNT OF ITSELF -- I.28
// -----------------------------------------------------------------------------------------------------------------------------------------

/*
 * THE EIGHT COUNTERS, GATHERED SO THAT SOMETHING CAN READ THEM. Every one of them was already
 * maintained and not one was readable: `grep` for any of their names returned a declaration and an
 * increment and nothing else, on every application but the relay -- which keeps a PARALLEL set of
 * its own and prints that (`relay_node.h`, `app_console.h`), which is why `reports_failed` was
 * readable on the bench while I.21 was being chased and `refused` could be added there in a line.
 * That is I.10's shape -- a platform fact that is not in force until somebody writes it a second
 * time in the relay -- and this is the half that makes the second writing unnecessary.
 *
 * `stat_windows` is the one with no counterpart anywhere, and it is the one a duty-cycled node most
 * wants: how many receive windows it has actually opened, as against the cadence it advertises.
 *
 * A COUNTER IS A DENOMINATOR; A LOG LINE IS EVIDENCE. `test_16`'s refusal item greps the serial log
 * for a line the application happens to print, because the counter that knows the answer could not
 * be reached. Only one of those two survives a log level change, and only one of them lets a test
 * say "exactly one command was refused" instead of "nothing reached the air" (I.26).
 *
 * NO LOGGING HERE, AND NO FORMATTING DECISIONS: the accessor returns facts and the *_str below
 * renders them into a caller's buffer, per the platform seam -- a node header returns facts and a
 * caller picks the level. The console glue that puts this on a `node stat` line lives in
 * iotdata_node_console_runtime.h, which may see both this header and the console's.
 */
typedef struct {
    uint32_t rx;             /* frames accepted off the air, before anything looked inside one */
    uint32_t requests;       /* REQUESTs understood and answered                               */
    uint32_t reports;        /* reports this node originated and handed to a transport         */
    uint32_t commands;       /* CONTROL commands this node owned and carried out               */
    uint32_t refused;        /* ... and declined on a nameable condition (I.26)                */
    uint32_t unreceivable;   /* cannot receive these types, only transmit                      */
    uint32_t unknown;        /* skipped, not fatal: an older node meeting a newer manager      */
    uint32_t windows;        /* receive windows actually OPENED -- the duty-cycle truth        */
    uint16_t reports_failed; /* built or encoded and never went: the radio's refusal, not ours */
    const char *refusal;     /* the LAST refusal's words, or NULL. Points at a literal         */
} iotdata_node_counters_t;

/* `n` is asserted and `out` is guarded, per the context pointer contract: a NULL node is not a
   choosable state, a NULL destination is a caller's mistake worth surviving. */
static inline void iotdata_node_counters(const iotdata_node_t *const n, iotdata_node_counters_t *const out) {
    assert(n != NULL);
    if (out == NULL)
        return;
    out->rx = n->stat_rx;
    out->requests = n->stat_requests;
    out->reports = n->stat_reports;
    out->commands = n->stat_commands;
    out->refused = n->stat_refused;
    out->unreceivable = n->stat_unreceivable;
    out->unknown = n->stat_unknown;
    out->windows = n->stat_windows;
    out->reports_failed = n->stat_reports_failed;
    out->refusal = n->refusal;
}

/*
 * ONE LINE, IN THE SPELLING THE RELAY ALREADY PRINTS, so that a person reading a sensor and a
 * person reading a relay are reading the same words and a test can grep one pattern for both.
 * Returns the length written, or -1 on a bad argument.
 *
 * THE LAST REFUSAL'S WORDS COME LAST and only when there are any, because they are the one field
 * here that is prose rather than a number: a grep for `refused=` must not have to care whether a
 * reason followed it.
 */
static inline int iotdata_node_counters_str(const iotdata_node_counters_t *const c, char *const buf, const size_t size) {
    if (c == NULL || buf == NULL || size == 0u)
        return -1;
    int at = snprintf(buf, size, "rx=%lu requests=%lu reports=%lu reports_failed=%u commands=%lu refused=%lu unknown=%lu windows=%lu", (unsigned long)c->rx, (unsigned long)c->requests, (unsigned long)c->reports, (unsigned)c->reports_failed,
                      (unsigned long)c->commands, (unsigned long)c->refused, (unsigned long)c->unknown, (unsigned long)c->windows);
    if (at < 0)
        return -1;
    if (c->refusal != NULL && (size_t)at < size) {
        const int more = snprintf(buf + at, size - (size_t)at, " last_refusal=\"%s\"", c->refusal);
        if (more > 0)
            at += more;
    }
    return at;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

/* REQUIRED, ON EVERY BOOT, before anything else touches the node. Separate from bind() because the
   two are not equally optional -- `state` may be NULL and an unpersisted node still works, whereas
   a node with no config cannot answer a request, build a report or decide a window. Separate from
   init() because init runs only on a COLD boot: the struct lives in RTC memory and survives deep
   sleep, so a sleeping node would otherwise keep the pointer the PREVIOUS boot left, which reads
   as correct right up until the binary underneath it changes. */
static inline void iotdata_node_attach(iotdata_node_t *const n, const iotdata_node_params_t *const cfg) {
    assert(n);
    n->cfg = cfg;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline const iotdata_node_params_t *iotdata_node_params(const iotdata_node_t *const n) {
    assert(n);
    return n->cfg;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

/* AN UNATTACHED NODE IS A REAL CONFIGURATION AND NOT A HYPOTHETICAL ONE: the gateway's and the
   relay's own node layers never call iotdata_node_attach(), which is exactly why
   iotdata_node_value_room() below takes a packet size rather than a node. So `cfg` absent answers
   zero -- no window, which for a node that was never told about one is the truth. */
static inline uint16_t iotdata_node_window_s(const iotdata_node_t *const n) {
    assert(n);
    if (n->cfg)
        return n->cfg->settings ? iotdata_node_settings_window_s(n->cfg->settings) : n->cfg->receive_window_s;
    return 0u;
}

static inline uint32_t iotdata_node_window_every_s(const iotdata_node_t *const n) {
    assert(n);
    if (n->cfg)
        return n->cfg->settings ? iotdata_node_settings_interval_s(n->cfg->settings) : n->cfg->receive_every_s;
    return 0u; /* and 0 already means never, so this needs no sentinel of its own */
}

static inline uint32_t iotdata_node_window_ms(const iotdata_node_t *const n) {
    assert(n);
    return (uint32_t)iotdata_node_window_s(n) * 1000u; /* u16 seconds is 18.2h at the top, nowhere near a wrap */
}

/* Saturating, where the window above cannot overflow at all: the settings interval is capped at a
   week, but cfg->receive_every_s is whatever the application put there and a uint32 of milliseconds
   runs out at 49.7 days. A cadence that long and one of 0xFFFFFFFF ms are the same answer in the
   field; what matters is that an absurd one cannot wrap round into a frantic one. 0 is still 0,
   and still means never. */
static inline uint32_t iotdata_node_window_every_ms(const iotdata_node_t *const n) {
    assert(n);
    const uint32_t every_s = iotdata_node_window_every_s(n);
    return (every_s > 0xFFFFFFFFu / 1000u) ? 0xFFFFFFFFu : every_s * 1000u;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

/* WHAT A REPORT'S VALUE MAY ACTUALLY HOLD, and the reason this is a function rather than a
 * sizeof() at each call site (X2).
 *
 * A report is one TLV in one packet. Every paging builder used to be handed the PACKET budget as if
 * it were the VALUE budget -- 256 where the room is 246 -- and a builder that filled what it was
 * given produced a value the encoder then refused, silently: the relay's DIAGNOSTICS answered
 * nothing at all whenever its recorder was non-empty, which is every state except the one the
 * tests left it in. Worse, a kv block of exactly 256 is not even refused: every reader of one takes
 * its length as a uint8_t, so 256 arrives as 0 and the report reads EMPTY.
 *
 * MEASURED against the encoder, with one presence byte: 246 encodes for a lone TLV and 247 is
 * refused by iotdata_encode_tlv(); 243 encodes with a PARTIAL riding along and 244 is refused by
 * iotdata_encode_end(). This returns 246 and 240 -- three short of each measured ceiling, because
 * IOTDATA_TLV_VALUE_MAX reserves the worst-case presence width rather than the one byte a
 * field-free report actually spends. That is deliberate: three bytes on a 240-byte page costs
 * nothing, and the number stays correct if a report ever carries a field.
 *
 * A PARTIAL TLV costs its own header plus its value, which is the 6 bytes the bench measured.
 */
#define IOTDATA_NODE_PARTIAL_TLV_BYTES ((size_t)IOTDATA_TLV_HEADER_BYTES + (size_t)IOTDATA_NODE_PARTIAL_SIZE)

/* IT TAKES THE PACKET SIZE AND NOT THE NODE, which is not a stylistic choice: a node layer of its
   own -- the gateway's, the relay's -- never calls iotdata_node_attach(), so `n->cfg` is NULL on
   its iotdata_node_t and anything reading a budget through it would fault. More than that, the
   caller must pass THE SAME number it then hands iotdata_encode_begin(), or this computes room in
   a packet of one size for a buffer of another, which is the X2 bug moved rather than fixed. */
static inline size_t iotdata_node_value_room(const size_t packet, const bool paging) {
    /* the same subtraction IOTDATA_TLV_VALUE_BUDGET makes, against the packet actually in hand */
    const size_t fixed = ((size_t)IOTDATA_HEADER_BITS + 7u) / 8u + (size_t)IOTDATA_PRES_MAXIMUM + (size_t)IOTDATA_TLV_HEADER_BYTES + (paging ? IOTDATA_NODE_PARTIAL_TLV_BYTES : 0u);
    const size_t room = (packet > fixed) ? packet - fixed : 0u;
    return room < (size_t)IOTDATA_TLV_LENGTH_MAX ? room : (size_t)IOTDATA_TLV_LENGTH_MAX;
}

static inline size_t iotdata_node_packet_budget(const iotdata_node_t *const n) {
    assert(n);
    /* NO PARAMETERS IS THE SAME ANSWER AS packet_max == 0 -- the protocol's own maximum -- which is
       what the line below already does with an attached node that named no limit. */
    const size_t want = (n->cfg && n->cfg->packet_max) ? (size_t)n->cfg->packet_max : (size_t)IOTDATA_MAX_PACKET_SIZE;
    return want < (size_t)IOTDATA_MAX_PACKET_SIZE ? want : (size_t)IOTDATA_MAX_PACKET_SIZE;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

/*
 * ONE STATION, ONE SEQUENCE, and this is where it lives.
 *
 * (station, sequence) is the protocol's whole identity for a packet, so a station that both relays
 * and reports still has a SINGLE stream: two counters under one id give a receiver two interleaved
 * sequences, and then dedup can drop a good frame because the other stream already used that
 * number, while counting gaps to measure loss becomes meaningless. Every module that emits a frame
 * as us takes a pointer to this and none keeps a counter of its own.
 *
 * `state` may be NULL -- an unpersisted node still counts, it just starts from 0 after a reboot.
 */
/* Registration, split out from init because the two happen at DIFFERENT times on a sleeping node.
   The struct lives in RTC memory and must survive a deep sleep, so init -- which memsets -- runs
   only on a cold boot; but the store has to be told about the block on EVERY boot or it has
   nothing to flush or load. An always-on node calls init alone and never notices the difference. */
static inline bool iotdata_node_bind(iotdata_node_t *const n, iotdata_node_state_t *const state, const uint32_t tag) {
    assert(n);
    n->state = state;
    if (state)
        return iotdata_node_state_insert(state, tag, 1u, &n->sequence, sizeof(n->sequence), NULL);
    return false;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

static inline void iotdata_node_init(iotdata_node_t *const n, const uint16_t station, iotdata_node_state_t *const state, const uint32_t tag) {
    assert(n);
    *n = (iotdata_node_t){ .station = station };
#ifdef IOTDATA_NODE_DIAGNOSTICS_H
    /* AND THE RECORDER IS TOLD, because the burst sender's probe frames must name their sender in
       their PAYLOAD: a probe is a DOWN frame, and in a DOWN frame the header's station field is the
       ADDRESSEE, so the sender is anonymous on the wire (see THE BURST in
       iotdata_node_diagnostics.h). MIRRORED AT THE THREE PLACES THE STATION IS EVER SET -- here,
       _restore and _adopt -- rather than registered by each application at startup: a registration
       can be forgotten by a new application and goes stale the moment a station is adopted over the
       air, and both failures are silent in the one direction that matters -- a thousand probes
       claiming to come from station 0x000. */
    iotdata_node_diagnostics_station_set(station);
#endif
    (void)iotdata_node_bind(n, state, tag);
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

static inline uint16_t iotdata_node_station(const iotdata_node_t *const n) {
    assert(n);
    return n->station;
}

static inline bool iotdata_node_station_restore(iotdata_node_t *const n, const iotdata_node_settings_t *const s) {
    assert(n);
    if (s) {
        const uint16_t station = iotdata_node_settings_station(s);
        if (station == n->station || station == 0u || station >= IOTDATA_STATION_MAX)
            return false;
        n->station = station;
#ifdef IOTDATA_NODE_DIAGNOSTICS_H
        iotdata_node_diagnostics_station_set(station); /* see iotdata_node_init() for why */
#endif
        return true;
    }
    return false;
}

static inline bool iotdata_node_station_adopt(iotdata_node_t *const n, const uint16_t station) {
    assert(n);
    if (station != n->station && station != 0u && station < IOTDATA_STATION_MAX) {
        n->station = station;
#ifdef IOTDATA_NODE_DIAGNOSTICS_H
        iotdata_node_diagnostics_station_set(station); /* see iotdata_node_init() for why */
#endif
        n->sequence = 0;
        if (n->state)
            (void)iotdata_node_state_flush(n->state);
        return true;
    }
    return false;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

static inline uint16_t iotdata_node_sequence(const iotdata_node_t *const n) {
    assert(n);
    return n->sequence;
}

static inline void iotdata_node_sequence_used(iotdata_node_t *const n) {
    assert(n);
    n->sequence = iotdata_sequence_next(n->sequence);
    if (n->state)
        iotdata_node_state_touch(n->state);
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

/* THE WINDOW CADENCE, ACROSS A POWER CYCLE -- I.7(c), option 4.
 *
 * `elapsed_ms` survives a deep sleep today only because the application happens to hold the whole
 * node in RTC memory, which this header states as a fact about callers rather than a requirement it
 * enforces. It does NOT survive a cold boot, and the consequence is the worst field symptom in that
 * entry: at the shipped defaults -- a six-hour window interval -- a power-cycled sensor restarts the
 * cadence from zero, so it never opens a window and never advertises one for SIX HOURS. It reports
 * normally throughout, answers everything it is awake for, and is simply unreachable. There is no
 * error, no counter and nothing to grep for.
 *
 * PERSISTENCE RATHER THAN RETENTION, which covers the cold boot as well as the sleep.
 *
 * WHAT IS PERSISTED IS A DURATION, NOT AN INSTANT, and that is what makes this cheap: no clock is
 * needed, so it works on a node that has not yet heard the time from anybody. A node that was five
 * hours fifty into its interval comes back five hours fifty into its interval.
 *
 * AND IT COSTS NO EXTRA FLASH WRITES. A sensor's state blocks are flushed write-through at the end
 * of every cycle already; this adds eight bytes to a write that was happening anyway. (A relay or a
 * gateway is always listening and has no cadence to keep, so neither registers this block.)
 *
 * `window_open`/`window_end_ms` ARE DELIBERATELY NOT HERE. A window opens, polls and closes inside
 * one wake -- the entry says so -- so there is never a meaningful one to restore, and persisting a
 * half-open window would have a cold-booted node believe it was listening when its radio was not
 * even configured. */
#define IOTDATA_NODE_WINDOW_STATE_TAG     0x57494E31u /* "WIN1" */
#define IOTDATA_NODE_WINDOW_STATE_VERSION 1u

typedef struct {
    uint32_t elapsed_ms;
    uint8_t pending; /* 0 or 1, as a byte: the block is a wire-ish image and bool's width is not pinned */
    uint8_t spare[3];
} iotdata_node_window_state_t;

/* Make the image current. Call immediately before the flush, so a stale image cannot be written --
   the same rule the offers table's pack states for the same reason. */
static inline void iotdata_node_window_persist_pack(const iotdata_node_t *const n, iotdata_node_window_state_t *const out) {
    assert(n && out);
    out->elapsed_ms = n->elapsed_ms;
    out->pending = n->window_pending ? 1u : 0u;
    out->spare[0] = out->spare[1] = out->spare[2] = 0u;
}

/* Put it back. Returns the elapsed time restored, which is what a boot line should report: zero and
   "restored" look identical otherwise, and the difference is six hours of reachability.
 *
 * A WINDOW THAT WAS ALREADY DUE STAYS DUE, because the advert it was waiting for demonstrably never
 * went out -- the node went down instead. That is the safe direction: the cost of being wrong is one
 * window opened early, and the cost of the other error is the six hours this exists to remove.
 *
 * NOTHING IS VALIDATED AGAINST THE CURRENT INTERVAL, deliberately. An `elapsed_ms` larger than the
 * interval now configured simply means the next advance opens a window at once, which is correct:
 * the interval was shortened while the node was off, and it is overdue. */
static inline uint32_t iotdata_node_window_persist_restore(iotdata_node_t *const n, const iotdata_node_window_state_t *const in) {
    assert(n);
    if (in == NULL)
        return 0u;
    n->elapsed_ms = in->elapsed_ms;
    n->window_pending = (in->pending != 0u);
    return in->elapsed_ms;
}

/* Account for time passing. Returns true when a window has become due, at which point the next
   frame this node sends should carry a RECEIVE TLV. */
static inline bool iotdata_node_window_advance(iotdata_node_t *const n, const uint32_t delta_ms) {
    assert(n);
    if (n->cfg && !n->cfg->receive_always) {
        const uint32_t every_ms = iotdata_node_window_every_ms(n);
        if (every_ms) {
            if (n->window_pending)
                return true; /* already due and not yet advertised */
            n->elapsed_ms += delta_ms;
            if (n->elapsed_ms >= every_ms) {
                n->window_pending = true;
                return true;
            }
        }
    }
    return false;
}

/* HOW LONG UNTIL THE RECEIVE WINDOW OPENS, in SECONDS, or false when there is nothing to say.
 *
 * THIS IS WHAT MAKES A RECEIVE REPORT WORTH ASKING FOR: "when can I reach you?" is the one question
 * a manager cannot answer from any other subject, and DELAY_S is the answer -- not open now, open
 * in X. The meaning is the ADVERT's, unchanged: a stated delay is how long a holder should wait
 * before sending, and an ABSENT delay means now.
 *
 * NO CLOCK ARGUMENT, deliberately. `elapsed_ms` is maintained by iotdata_node_window_advance() and
 * already includes slept time (iotdata_node_schedule_elapsed()), so the answer is a subtraction
 * over state the node keeps rather than a second opinion about what time it is -- which is the same
 * rule every other reader in this header follows.
 *
 * FOUR CASES, AND THREE OF THEM SAY NOTHING:
 *   receive_always      listening continuously: there is no delay to state.
 *   window open         listening right now: likewise.
 *   window pending      due, and the next frame carries the advert: a delay would be stale.
 *   interval 0          NEVER opens one, which is legal and deliberate (iotdata_node_settings.h).
 *
 * THE LAST ONE IS A KNOWN AMBIGUITY and is named rather than papered over: absent reads as "now",
 * so a node that never opens a window is indistinguishable here from one that is open. Saying
 * DELAY_S_MAX instead would be a worse lie -- a manager would wait two days for nothing. The honest
 * fix is a key that says "never", which is RECEIVE's own vocabulary question (E2/U2) and not this
 * function's to invent.
 *
 * AND A FIFTH CASE THAT IS NOT A CORNER: NO PARAMETERS AT ALL. A node LAYER -- the gateway's, the
 * relay's -- keeps its state in its own struct and never calls iotdata_node_attach(), which the
 * dispatch above says in as many words, so its inner node has !cfg and none of this window
 * machinery runs on it. Those nodes are always-on routers with no receive window to describe, so
 * "nothing to say" is not a guard against a crash, it is the right answer. (It is also a guard
 * against a crash: reading cfg->receive_always there is what a NULL deref looks like, and it is
 * what the relay's suite caught the moment this function was first written without it.) */
static inline bool iotdata_node_window_delay_s(const iotdata_node_t *const n, uint32_t *const out) {
    assert(n);
    if (n->cfg && out)
        if (!n->cfg->receive_always && !n->window_open && !n->window_pending) {
            const uint32_t every_ms = iotdata_node_window_every_ms(n);
            if (every_ms && n->elapsed_ms < every_ms) {
                *out = (every_ms - n->elapsed_ms) / 1000u;
                return true;
            }
        }
    return false;
}

/* THE SAME FOUR CASES AS window_delay_s ABOVE, and for the same reason it gives in as many words:
   an unattached node has no window machinery and must answer rather than fault. */
static inline bool iotdata_node_window_pending(const iotdata_node_t *const n) {
    assert(n);
    return n->window_pending;
}

static inline void iotdata_node_window_begin(iotdata_node_t *const n, const uint32_t now_ms) {
    assert(n);
    n->window_pending = false;
    n->window_open = true;
    n->window_end_ms = now_ms + iotdata_node_window_ms(n);
    n->elapsed_ms = 0;
    n->stat_windows++;
}

static inline bool iotdata_node_window_active(const iotdata_node_t *const n, const uint32_t now_ms) {
    assert(n);
    return n->cfg && (n->cfg->receive_always || (n->window_open && (int32_t)(n->window_end_ms - now_ms) > 0));
}

static inline void iotdata_node_window_end(iotdata_node_t *const n) {
    assert(n);
    n->window_open = false;
}

/* HOW MUCH LONGER THIS NODE WILL BE LISTENING, in milliseconds -- which is a different question from
   `window_active` and the one an outgoing REQUEST has to ask.
 *
 * WHY IT EXISTS (2026-12-12). A duty-cycled node that asks a question needs the answer to arrive
 * while it is still awake, and an answer is not instant: the holder reads the ask on its own tick,
 * builds a burst and airs it, measured at 5-10s on this bench. So an ask sent in the last second of
 * a window cannot be answered, and the exchange is not merely slow, it is WASTED -- the ask spends
 * airtime, stamps the quiet clock, and the re-ask period then has to elapse before anything is tried
 * again. Measured: a 128-byte object whose fetch command landed 20ms before the window closed went
 * `asked 3, served 0, chunks 0` and failed after 260s, while the gateway's journal shows it answered
 * all three asks in full. The same object transfers in one exchange when the ask goes out 4s after a
 * window opens.
 *
 * ZERO WHEN THE WINDOW IS SHUT, and UINT32_MAX for a node that is always listening -- there is no
 * window to run out of, so "how long have I got" has no upper bound and every caller's comparison
 * against a required margin is then trivially true, which is the correct answer for a relay.
 *
 * IT DOES NOT CONSIDER SLEEP INHIBITION, deliberately, and a caller that cares must ask separately.
 * An inhibitor holds a node AWAKE, which is not the same as holding it LISTENING: the deep-sleep
 * path's wait loop runs with the radio already stopped -- see the long notes on the console lock and
 * on _iapp_content_inhibits_sleep, which is the same lesson twice. This answers only for the window,
 * which is the one state in which frames actually arrive. */
static inline uint32_t iotdata_node_window_left_ms(const iotdata_node_t *const n, const uint32_t now_ms) {
    assert(n);
    if (n->cfg != NULL && n->cfg->receive_always)
        return UINT32_MAX;
    if (!n->window_open)
        return 0u;
    const int32_t left = (int32_t)(n->window_end_ms - now_ms);
    return (left > 0) ? (uint32_t)left : 0u;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// Builders. Same contract as the relay and gateway: the length, or -1 if it could not be built.
// Length 0 is a valid answer, so callers test for -1 and never for 0.
// -----------------------------------------------------------------------------------------------------------------------------------------

/* `iotdata_node_add_str()` lived here -- a skip-the-empty-string wrapper over iotdata_kvr_add_str()
   -- and was deleted 2026-12-04 with no caller anywhere in any repo, no suite naming it, and no
   production site: the one thing the audit of 274 functions classified as dead rather than thin
   (doc/node.md finding 29). Every builder that wants the behaviour writes the test it needs, and a
   wrapper nothing calls is a decision nobody has made. */

// -----------------------------------------------------------------------------------------------------------------------------------------

/* NON-CONST SINCE 2026-12-03, AND THAT IS THE FIX RATHER THAN A TIDY-UP.
 *
 * THE BUG: this staged the advert in a LOCAL array and handed the pointer to iotdata_encode_tlv(),
 * which RETAINS it (`enc->tlv[idx].data = data`) and serialises at encode_end() -- and every caller
 * runs encode_end AFTER this function returns. So the bytes that reached the air were dead stack.
 * Measured on the host: receive_build produced `00 02 00 1e` (duration = 30 seconds) and the
 * assembled frame carried `00 08 00 00`. Decoded by the shipped reader, that is has_duration=false,
 * which a holder reads as "unstated, assume the default" -- so a node with a NON-DEFAULT window
 * advertised nothing and was reached on somebody else's schedule, while a node on the default
 * looked perfectly healthy. Live on both bench sensors and the TSA node, which append this to every
 * telemetry frame they send.
 *
 * It is the same class of bug test_node_partial.c already documents as shipped once -- a staging
 * buffer that dies before the encoder reads it -- and the same cure: the buffer belongs to the NODE,
 * so it cannot go out of scope while a frame is open. That is why `n` is no longer const. */
/* FORWARD, because the advert below states this mask and the definition sits beside the DISPATCH it
   is derived from -- which is where a reader has to be standing for it to mean anything (I.9). */
static inline uint16_t iotdata_node_receive_types(const iotdata_node_t *const n);

static inline bool iotdata_node_receive_append(iotdata_node_t *const n, iotdata_encoder_t *const enc) {
    assert(n);
    if (n->cfg && enc) {
        /* 0 = unstated = "listening, for anything", which is the whole truth for an always-on node.
         *
         * NO DELAY EITHER, and that is a decision rather than an omission: this node advertises when its
         * window is open or about to be, so the countdown is zero. A node that wanted to state a future
         * window -- transmit at noon, listen in the evening -- would pass it here, but it must not until
         * the holder side acts on it (iotdata_node_down.h holds such a window rather than serving it). */
        /* THE KIND MASK COMES FROM THE RULE, which is what makes it manageable: a node advertises what
        its own RECEIVE rule says its windows are for, so narrowing one is a SETTINGS write over the
        air rather than a firmware change (U2). 0 -- every node's default -- states nothing and costs
        no bytes.
        THE DELAY IS STILL 0, AND THAT IS THE RECORDED STATE rather than an omission: letting an
        application state one is the producer half of a FUTURE IMPLEMENTATION (NOTES_NODE §3.1), and
        it is not worth having without the holder half -- a stated delay is held until the next snoop
        rather than woken for, so it would cost a delivery instead of earning one. A node that wants
        to state one passes it to iotdata_node_receive_build() directly, which already takes it. */
        /* THE TYPES MASK IS STATED NOW (I.9, 2026-12-08) where this passed a hard 0 -- see
           iotdata_node_receive_types(), which derives it from the dispatch rather than restating it.
           THE ADVERT'S WORST CASE GREW BY FOUR BYTES and IOTDATA_NODE_RECEIVE_BUILD_MAX already
           accounts for it: its own comment warned that the buffer "cannot truncate TODAY only
           because that caller passes types=0", and this is that day. */
        const size_t kvlen = iotdata_node_receive_build(n->_rxbuf, sizeof(n->_rxbuf), n->cfg->receive_always ? 0u : iotdata_node_window_s(n), iotdata_node_receive_types(n),
                                                        n->cfg->settings ? iotdata_node_settings_kinds(n->cfg->settings) : (uint16_t)IOTDATA_CONTENT_KINDS_ANY, 0u);
        return iotdata_encode_tlv(enc, IOTDATA_NODE_TLV_RECEIVE, n->_rxbuf, (uint8_t)kvlen) == IOTDATA_OK;
    }
    return false;
}

static inline bool iotdata_node_receive_announce(iotdata_node_t *const n) {
    assert(n);
    if (n->cfg && n->cfg->tx) {
        size_t len = 0;
        if (iotdata_encode_begin(&n->_encoder, n->_packet, iotdata_node_packet_budget(n), 0, n->station, n->sequence) == IOTDATA_OK && iotdata_node_receive_append(n, &n->_encoder) && iotdata_encode_end(&n->_encoder, &len) == IOTDATA_OK) {
            iotdata_node_sequence_used(n);
            return n->cfg->tx(n->_packet, len);
        }
    }
    return false;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline int iotdata_node_build_version(const iotdata_node_t *const n, uint8_t *const buf, const size_t size, const uint8_t *const sel, const uint8_t sellen) {
    assert(n);
    if (n->cfg) {
        iotdata_kvr_t kv;
        iotdata_kvr_init(&kv, buf, size);
        return iotdata_node_version_encode(&kv, &(const iotdata_node_version_t){ .caps = n->cfg->caps }, sel, sellen);
    }
    return -1;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

/* THE NODE IS NO LONGER UNUSED HERE, which is the point: the produced set is a property of the NODE
   and not of the build, so the shared builder is where it belongs: every app gets it by declaring
   one field, and the sensors -- which do NOT override this and so reported every compiled map --
   are fixed by that declaration alone. The gateway and the relay keep their own overrides, each
   for its own reasons, and pass the mask explicitly. */
static inline int iotdata_node_build_variant(const iotdata_node_t *const n, uint8_t *const buf, const size_t size, const uint8_t *const sel, const uint8_t sellen, iotdata_node_partial_t *const p) {
    return iotdata_node_variant_encode(buf, size, sel, sellen, p, (n->cfg != NULL) ? n->cfg->variants_produced : IOTDATA_NODE_VARIANT_PRODUCES_NONE);
}

// -----------------------------------------------------------------------------------------------------------------------------------------

/*
 * THE SCALARS, THEN THE ROWS, and it is the relay's node_build_status() algorithm deliberately --
 * one report shape for every role, so a manager reading a sensor's answer and a relay's is reading
 * the same thing. Paged through `partial` for the same reason the other builders are: a table can
 * outgrow one frame, and a report that quietly stopped would be a node under-reporting what it
 * holds with nothing to say so.
 *
 * COUNTS BEFORE THE APP'S CALLBACK, so an application can override one it knows better. `has_image`
 * after it, because that is the firmware layer's answer and not the app's to give.
 *
 * NOTHING IS CLAIMED ABOUT THE TABLES AN END DEVICE DOES NOT KEEP. A relay sets has_stations and
 * has_filters unconditionally, because "I have heard nobody" is worth reporting from a node whose
 * job is hearing people; a sensor has neither table, so it says nothing about them rather than
 * reporting two zeroes forever. `content` IS claimed whenever the node has the table at all, count
 * zero included -- a manager asking whether an offer landed wants "no" rather than silence.
 */
/* THE STORE'S HEALTH AS THE PROTOCOL STATES IT, and it lives here rather than in
   iotdata_node_state.h on that header's own instruction: state is "read and written by the firmware
   ONLY ... no names, no validators, no adapters and no wire format -- it is native bytes", so a
   mapping onto a STATUS enum is exactly what does not belong in it. (It was written there first and
   the build said so: several translation units include the state module without the protocol.) This
   header already holds both halves, which makes it the seam.

   FILLED HERE AND NOT BY THE APPLICATION, for the same reason the image is: this layer holds the
   store pointer and an app would only be copying a fact out of it. A node with no store answers
   NONE, which is an answer rather than a silence. */
static inline bool _iotdata_node_persist_status(const iotdata_node_state_t *const st, uint8_t *const out) {
    if (out) {
        *out = st && st->ds ? (!iotdata_node_state_fits(st) ? (uint8_t)IOTDATA_NODE_STATUS_PERSIST_OVERSIZE
                               : (st->stat_failed > 0u)     ? (uint8_t)IOTDATA_NODE_STATUS_PERSIST_FAILING
                                                            : (uint8_t)IOTDATA_NODE_STATUS_PERSIST_OK)
                            : (uint8_t)IOTDATA_NODE_STATUS_PERSIST_NONE;
        return true;
    }
    return false;
}

static inline int iotdata_node_build_status(const iotdata_node_t *const n, uint8_t *const buf, const size_t size, const uint8_t *const sel, const uint8_t sellen, iotdata_node_partial_t *const p) {
    assert(n);
    if (n->cfg && buf && size > 0) {
        /* `[scope][key]*', which is the shape STATUS has because it is the subject with BOTH: its six
        GROUPS are a coarser unit than its forty KEYS, and a rule narrows by the coarser one (the
        scheduler projects a scope byte and no keys, so `keylen' is 0 and nothing below narrows).
        A request may give neither, the scope alone, or the scope and then keys. */
        const uint8_t scope = (sellen > 0u) ? sel[0] : 0u;
        const uint8_t *const keys = (sellen > 1u) ? sel + 1 : NULL;
        const size_t keylen = (sellen > 1u) ? (size_t)(sellen - 1u) : 0u;
        iotdata_kvr_t kv;
        iotdata_kvr_init(&kv, buf, size);
        const uint32_t cursor = p ? p->cursor : 0u;
        uint8_t ti = (uint8_t)(cursor >> 16), ri = (uint8_t)(cursor & 0xFFFFu);
        uint8_t packed = 0;
        bool more = false;
        if (cursor == 0u) {
            iotdata_node_status_t s = { 0 };
            if (n->cfg->status)
                n->cfg->status(n->station, &s); /* the app knows its own uptime, battery, heap */
            /* THE CONTENT VOLUME, from the module rather than from the app, and after it for the reason
            the persistence health is after it: this layer holds the pointer and the app would only
            be copying facts back out of it (§15). */
            if (n->cfg->status_content)
                n->cfg->status_content(&s.content);
            s.has_image = iotdata_node_firmware_image_status(&s.image);
            s.has_persist = _iotdata_node_persist_status(n->cfg->state, &s.persist);
            if (iotdata_node_status_encode(&s, &kv, scope, keys, keylen) < 0)
                return -1;
        }
        if (n->cfg->table_count && n->cfg->table_row)
            while (ti < IOTDATA_NODE_STATUS_TABLE_COUNT && !more) {
                const iotdata_node_status_table_t *const t = &iotdata_node_status_tables[ti];
                /* A TABLE IS ONE KEY, so a key list narrows the row walk exactly as it narrows the
                scalars: `stat all node-peers-entry' is the rows without the forty fields around them. */
                if ((scope & t->scope) && iotdata_node_select_has_key(keys, keylen, t->entry)) {
                    const uint8_t count = n->cfg->table_count(t->entry);
                    for (; ri < count; ri++) {
                        if (kv.len + 2u + (size_t)t->width > size) {
                            more = true;
                            break;
                        }
                        uint8_t row[IOTDATA_NODE_STATUS_ENTRY_MAX] = { 0 };
                        if (n->cfg->table_row(t->entry, ri, row)) {
                            iotdata_kvr_add(&kv, t->entry, row, t->width);
                            packed++;
                        }
                    }
                }
                /* ADVANCED ONLY WHEN A TABLE FINISHED, which is why this is not the loop's own
                increment any more: an increment runs when the inner loop BREAKS as well as when it
                completes, so a page that stopped mid-table had `ri` reset to 0 under it and the
                cursor said "this table, first row" every single time. The report then re-sent its
                first page for as long as the caller kept asking. Nothing caught it because every
                table in this tree happens to fit one frame -- it was the CONTENT table, spanning a
                store and a set of offers, that did not, and that table has since become a summary
                (§15). The fix stays, and so does the note: the next table to outgrow a frame would
                walk into this again, and the tables that are left are tables of stations. */
                if (!more) {
                    ti++;
                    ri = 0;
                }
            }
        if (p) {
            /* THE TOTAL IS THE ROWS THE SELECTION ADMITS, ACROSS EVERY TABLE IN SCOPE, and it was
             * MISSING until 2026-12-03: this builder set chunk, more and cursor and left total at
             * whatever the caller's struct held, which for every real caller was 0.
             *
             * WHAT THAT PUT ON THE WIRE: a marker saying "this report has 0 records" while carrying
             * 38 of 200, with `more` set. A receiver deciding "have I got it all?" the obvious way,
             * `index + chunk >= total`, is told YES by the first chunk and stops -- believing it
             * holds a whole table when it holds a fifth of one. Worse than no marker, because the
             * numbers look authoritative. Measured as count=200 carried=38 total=0.
             *
             * It was unreachable for the same reason as the other two PARTIAL defects found the same
             * day: no application ever paged, because they all passed a throwaway partial. STATUS
             * pages the moment a node keeps more station or filter rows than a frame holds.
             *
             * UNITS ARE ROWS, matching `packed`/`chunk`: the scalars that precede the rows are not
             * counted on either side, so total, index and chunk are all in the same unit. SATURATES
             * AT 255 rather than wrapping -- the wire field is one byte, and a wrapped total is a
             * confident wrong answer where a pinned one is merely a floor. */
            uint8_t total = 0;
            if (n->cfg->table_count && n->cfg->table_row)
                for (uint8_t tj = 0; tj < IOTDATA_NODE_STATUS_TABLE_COUNT; tj++) {
                    const iotdata_node_status_table_t *const tt = &iotdata_node_status_tables[tj];
                    if ((scope & tt->scope) && iotdata_node_select_has_key(keys, keylen, tt->entry)) {
                        const unsigned sum = (unsigned)total + (unsigned)n->cfg->table_count(tt->entry);
                        total = (uint8_t)(sum > 255u ? 255u : sum);
                    }
                }
            p->total = total;
            p->chunk = packed;
            p->more = more;
            p->cursor = more ? (uint32_t)(((uint32_t)ti << 16) | ri) : 0u; /* ti is still the table that did not finish */
        }
        if (!kv.overflow)
            return (int)kv.len;
    }
    return -1;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

/* CONFIG's scope, as STATUS has one: 0 is the whole table -- what a request is answered with -- and
   WRITTEN is the rows a write named, which is what the write is answered with. */
/* the scope constants are the PROTOCOL's: see IOTDATA_NODE_CONFIG_SCOPE_* in iotdata_node.h */

static inline int iotdata_node_build_config(const iotdata_node_t *const n, uint8_t *const buf, const size_t size, const uint8_t *const sel, const uint8_t sellen, iotdata_node_partial_t *const partial) {
    assert(n);
    if (n->cfg && buf && size > 0) {
        /* `[scope][id:u16]*' -- the same shape STATUS and CONTENT have, at CONFIG's own unit width. Its
        rows are not kvr pairs and have no 8-bit key: a row is addressed by a TWELVE-BIT id, so the
        selection is a list of u16s. The SCOPE still comes first and still means ALL or WRITTEN.
        The scheduler projects a scope byte and no ids, so a rule behaves exactly as it always did. */
        const uint8_t scope = (sellen > 0u) ? sel[0] : (uint8_t)IOTDATA_NODE_CONFIG_SCOPE_ALL;
        const uint8_t *const ids = (sellen > 1u) ? sel + 1 : NULL;
        const size_t idlen = (sellen > 1u) ? (size_t)(sellen - 1u) : 0u;
        /* WRITTEN IGNORES THE IDS, and says so rather than appearing to honour them: the answer to a
        write is "the rows the write named", which is already a selection -- a second one over the
        top of it could only ever narrow it to nothing or to what it already is. */
        if (scope == IOTDATA_NODE_CONFIG_SCOPE_WRITTEN && n->cfg->config_build_written)
            return n->cfg->config_build_written(buf, size);
        if (n->cfg->config_build)
            return n->cfg->config_build(buf, size, partial, ids, idlen);
        return 0;
    }
    return -1;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

/* WHAT MAY BE SENT AS A REQUEST -- the askable subjects AND the verbs, since the verbs travel here
   (2026-12-06). It took no report struct while the answer was only the reportable type set; the
   verb pairs are the device's, so now it does. The asymmetry the old comment described has
   inverted: REQUEST is the platform's, fixed set plus this device's verbs, and CONTROL is the
   application's entire. */
static inline int iotdata_node_build_request(const iotdata_node_t *const n, uint8_t *const buf, const size_t size, const uint8_t *const sel, const uint8_t sellen) {
    assert(n);
    if (n->cfg) {
        iotdata_kvr_t kv;
        iotdata_kvr_init(&kv, buf, size);
        return iotdata_node_request_encode(&kv, &(const iotdata_node_control_report_t){ .actions = n->cfg->control_actions, .actions_count = n->cfg->control_actions_count }, sel, sellen);
    }
    return -1;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline int iotdata_node_build_control(const iotdata_node_t *const n, uint8_t *const buf, const size_t size, const uint8_t *const sel, const uint8_t sellen) {
    assert(n);
    if (n->cfg) {
        iotdata_kvr_t kv;
        iotdata_kvr_init(&kv, buf, size);
        /* THE APPLICATION'S KEYS, and a node with none answers emptily -- which is an answer */
        return iotdata_node_control_encode(&kv, n->cfg->control_app_keys, n->cfg->control_app_keys_count, sel, sellen);
    }
    return -1;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline int iotdata_node_build_diagnostics(const iotdata_node_t *const n, uint8_t *const buf, const size_t size, iotdata_node_partial_t *const p) {
    assert(n);
    if (n->cfg && buf && size > 0) {
        iotdata_kvr_t kv;
        iotdata_kvr_init(&kv, buf, size);
        uint8_t packed = 0;
        bool more = false;
        if (n->cfg->diag) {
            static char rec[IOTDATA_NODE_DIAG_RECORD_MAX];
            /* RESUME WHERE THE LAST CHUNK STOPPED, which this builder did not do until 2026-12-04.
               `cursor` was a LOCAL initialised to 0 on every call, so the second chunk of a paged
               DIAGNOSTICS report walked the store from the beginning and sent the SAME records
               again -- for ever, while index and total on the wire claimed progress. Four other
               builders (VARIANT, CONFIG, the mesh tables, content manifests) all read p->cursor;
               this was the only one that did not, and it is the subject whose dump is the most
               likely in the tree to need a second frame. See doc/node.md finding 37.
               The partial's cursor is 32-bit and a store offset is a size_t: these nodes have a
               few KB of pool or a few hundred KB of flash, so the narrowing is safe -- but it is a
               narrowing, which is why it is written out rather than implied. */
            size_t cursor = p ? (size_t)p->cursor : 0u, reclen;
            /* BOUNDED BY WHAT WAS THERE WHEN THE WALK BEGAN (I.11). A dump WRITES -- an ND BUILD
               and an ND TRANSMIT per frame, plus an FTX at a radio seam -- so a walk bounded only
               by the end of the store chases a write head it is itself moving, and on hardware it
               lost ground two to one and never stopped.
               THE BUDGET RIDES THE HOOK, not a call from here, and that is the platform seam
               rather than a preference: this header includes nothing and must not reach up into
               the recorder (which is why IOTDATA_NODE_DIAG is a macro with a no-op fallback). So
               the hook snapshots the budget itself when `cursor == 0` and spends it down, and this
               builder carries the two numbers it already owns -- and rewinds BOTH, because a
               record put back must not stay paid for. A layer cannot forget the budget, because it
               cannot call the hook without one. */
            uint32_t budget = p ? p->bound : 0u;
            size_t prev = cursor;
            uint32_t prev_budget = budget;
            iotdata_kvr_add_u8(&kv, IOTDATA_NODE_DIAGNOSTICS_TYPE, IOTDATA_NODE_DIAGNOSTICS_TYPE_BLACKBOX);
            while ((reclen = n->cfg->diag(&cursor, &budget, rec, sizeof(rec))) > 0) {
                if (reclen > 255u || kv.len + 2u + reclen > size) {
                    /* PUT IT BACK. This builder did not, and the record it had read and could not
                       pack was LOST -- one per frame boundary, silently, while the comment said it
                       "waits for the next request". The relay's and the gateway's copies of this
                       same loop both rewind, and only this one did not: I.10's cost, found by
                       reading the three side by side. The budget rewinds with it, or the walk
                       would have spent a record it never sent. */
                    cursor = prev;
                    budget = prev_budget;
                    more = true;
                    break;
                }
                iotdata_kvr_add(&kv, IOTDATA_NODE_DIAGNOSTICS_DATA, rec, (uint8_t)reclen);
                packed++;
                prev = cursor;
                prev_budget = budget;
            }
            if (p) {
                p->cursor = more ? (uint32_t)cursor : 0u; /* 0: the walk is done, a later request starts again */
                p->bound = more ? budget : 0u;
            }
        }
        if (p) {
            p->chunk = packed;
            p->more = more;
            p->total = (uint8_t)(p->index + packed + (more ? 1u : 0u));
        }
        if (!kv.overflow)
            return (int)kv.len;
    }
    return -1;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline int iotdata_node_build_settings(const iotdata_node_t *const n, uint8_t *const buf, const size_t size, const uint8_t *const sel, const uint8_t sellen) {
    assert(n);
    if (n->cfg && buf && size > 0) {
        iotdata_kvr_t kv;
        iotdata_kvr_init(&kv, buf, size);
        if (n->cfg->settings)
            return iotdata_node_settings_encode(n->cfg->settings, &kv, sel, sellen);
        if (!kv.overflow)
            return (int)kv.len;
    }
    return -1;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

/* RECEIVE WAS THE ONE DELIBERATE HOLE, AND H1 IS NOW CLOSED (2026-11-26) -- but only because the
 * scheduler half went in with it, which is the whole reason it stayed open.
 *
 * WHAT WENT WRONG LAST TIME, kept because it is the reason this file looks the way it does: wiring
 * a builder here alone made the relay stop reporting STATUS on its period.
 * iotdata_node_settings.h says why plainly -- "RECEIVE's rule IS the window: its period is how
 * often the window opens, its scope is how long it stays open". The record in the rules table is a
 * WINDOW SPECIFICATION that iotdata_node_settings_window_s() and _interval_s() read as CONFIG. It
 * is not a request to emit anything, and its default period is the same six hours as STATUS's, so
 * a builder turned every node's window spec into a periodic report that also took the one frame a
 * tick that STATUS wanted.
 *
 * ANSWERING A REQUEST AND FIRING A RULE ARE TWO DIFFERENT THINGS, and only the first was ever
 * wanted. So the builder is here and the rule is skipped in the scheduler --
 * _iotdata_node_sched_is_specification() in iotdata_node_schedule.h, which is the half that was
 * missing. Before it, RECEIVE's rule DID fire, failed for want of a builder, and burned the
 * eight-refusal give-up budget on every boot of every node.
 *
 * WHAT IT HONESTLY HAS TO SAY, which is two of its four keys and not four:
 *
 *   DURATION_S  the configured window length. iotdata_node_window_s() is the one true reader.
 *   KINDS       the content kinds this node will accept in a window -- the rule's `specific`.
 *   DELAY_S     HOW LONG UNTIL THE WINDOW OPENS -- the point of the whole report, and the one
 *               question no other subject answers: "when can I reach you?".
 *               iotdata_node_window_delay_s() above, which also says when there is nothing to say.
 *   TYPES       NOTHING TO SAY: no per-node accepted-types mask is stored anywhere. That is E2/U2,
 *               still open, and the advert passes 0 for the same reason.
 *
 * ABSENT IS MEANINGFUL and this is where a key selection earns its keep: `recv types` comes back as
 * a RECEIVE report with ZERO pairs, which says "understood, and I have nothing for that" -- where
 * silence or a refusal would not. */
/* WHICH SYSTEM TLV TYPES THIS NODE ACCEPTS, as the u16 bitmask RECEIVE states (I.9, built
 * 2026-12-08). Until now every producer in the tree passed 0 -- so `has_types` was false on every
 * frame ever aired, and `iotdata_node_receive_accepts()` returned true unconditionally for the life
 * of the project. The codec was tested, the predicate was tested, and nothing WROTE the key.
 *
 * IT IS DERIVED FROM THE DISPATCH, NOT DECLARED BESIDE IT, and that is the whole design. The
 * authority on what this node accepts is the TLV arm list in `iotdata_node_on_frame()`: a type with
 * an arm is acted on, a type without one is counted as REFUSED -- `stat_unreceivable` for an
 * uplink-only subject this node only ever transmits, `stat_unknown` for a type this build has no
 * arm for at all. The mask's claim is the union of those two: it says RECEIVED, and it does not
 * distinguish the two ways of not being. A hand-maintained mask would be a second statement of the
 * same fact, which is the shape that produced I.10 four times -- so this function mirrors those
 * arms, and `test_node_receive_types_agree()` in test_node_runtime.c drives a frame of EVERY system
 * type through `iotdata_node_on_frame()` and asserts that one of those two counters moves exactly
 * when the bit here is clear. Add an arm there without adding it here, or here without adding it
 * there, and that test fails.
 *
 * CONTENT IS THE ONE CONDITIONAL, because its arm is: `n->cfg->content` is a callback an
 * application either installed or did not, and a node with no store should not be sent bulk it will
 * only drop. That is the bit worth stating -- it is the one that saves a holder real airtime.
 *
 * WHAT A STATED MASK COSTS, SAID PLAINLY: the gate is `accepts(rx, IOTDATA_NODE_DOWN_HELD_TYPE)`
 * and that constant is REQUEST, because a held slot does not record what is inside its frame. So a
 * mask that omitted REQUEST would stop EVERY delivery to this node, not narrow it -- which is why
 * REQUEST, CONTROL, CONFIG and SETTINGS are unconditional here exactly as their arms are. The mask
 * narrows nothing that was open; it only tells a holder what was never going to be read.
 *
 * DISCRIMINATOR'S BIT IS SET because its arm exists and is deliberate: a frame carrying one is NOT
 * counted unknown. Nothing gates on it today (the held type is REQUEST), but if per-slot typing
 * ever arrives -- the refinement iotdata_node_down.h names -- a discriminated retry must not be
 * refused by the mask, and the bit being right now costs nothing.
 *
 * TYPES ABOVE 15 CANNOT BE EXPRESSED AT ALL: the key is a u16 and `iotdata_node_receive_accepts()`
 * range-checks against IOTDATA_TLV_TYPE_SYSTEM_MAX (0x1F), so a type in 16..31 reads as "not
 * accepted" from any node that states a mask. Every system type today is <= 0x0A, so nothing is
 * affected; recorded because the two limits disagree and the next type added past 15 inherits it. */
static inline uint16_t iotdata_node_receive_types(const iotdata_node_t *const n) {
    assert(n);
    uint16_t m = 0;
    m = (uint16_t)(m | (uint16_t)(1u << IOTDATA_NODE_TLV_CONFIG));
    m = (uint16_t)(m | (uint16_t)(1u << IOTDATA_NODE_TLV_REQUEST));
    m = (uint16_t)(m | (uint16_t)(1u << IOTDATA_NODE_TLV_CONTROL));
    m = (uint16_t)(m | (uint16_t)(1u << IOTDATA_NODE_TLV_SETTINGS));
    if (n->cfg && n->cfg->content)
        m = (uint16_t)(m | (uint16_t)(1u << IOTDATA_NODE_TLV_CONTENT));
    m = (uint16_t)(m | (uint16_t)(1u << IOTDATA_NODE_TLV_DISCRIMINATOR));
    return m;
}

static inline int iotdata_node_build_receive(const iotdata_node_t *const n, uint8_t *const buf, const size_t size, const uint8_t *const sel, const size_t sellen) {
    assert(n);
    if (n->cfg && buf && size > 0) {
        iotdata_kvr_t kv;
        iotdata_kvr_init(&kv, buf, size);
        if (iotdata_node_select_has_key(sel, sellen, IOTDATA_NODE_RECEIVE_DURATION_S)) {
            /* 0 IS NOT A DURATION, it is "unstated", which a holder reads as the system default -- so a
            node that listens CONTINUOUSLY says nothing here rather than saying zero. */
            const uint16_t duration_s = n->cfg->receive_always ? 0u : iotdata_node_window_s(n);
            if (duration_s)
                iotdata_kvr_add_u16(&kv, IOTDATA_NODE_RECEIVE_DURATION_S, duration_s);
        }
        /* AND THE TYPES MASK, which this builder never wrote either (I.9, 2026-12-08). Unlike
           DURATION there is no "unstated" reading worth preferring: a node that can say what it
           accepts should, because the alternative -- silence -- is what made the holder's gate dead
           for the life of the project. Not conditioned on `settings`, because it is not a setting:
           it is what this build's dispatch does. */
        if (iotdata_node_select_has_key(sel, sellen, IOTDATA_NODE_RECEIVE_TYPES))
            iotdata_kvr_add_u16(&kv, IOTDATA_NODE_RECEIVE_TYPES, iotdata_node_receive_types(n));
        if (iotdata_node_select_has_key(sel, sellen, IOTDATA_NODE_RECEIVE_KINDS) && n->cfg->settings) {
            const uint16_t kinds = iotdata_node_settings_kinds(n->cfg->settings);
            if (kinds != (uint16_t)IOTDATA_CONTENT_KINDS_ANY)
                iotdata_kvr_add_u16(&kv, IOTDATA_NODE_RECEIVE_KINDS, kinds);
        }
        uint32_t delay_s = 0;
        if (iotdata_node_select_has_key(sel, sellen, IOTDATA_NODE_RECEIVE_DELAY_S) && iotdata_node_window_delay_s(n, &delay_s))
            iotdata_kvr_add_u32(&kv, IOTDATA_NODE_RECEIVE_DELAY_S, (delay_s > (uint32_t)IOTDATA_NODE_RECEIVE_DELAY_S_MAX) ? (uint32_t)IOTDATA_NODE_RECEIVE_DELAY_S_MAX : delay_s);
        if (!kv.overflow)
            return (int)kv.len;
    }
    return -1;
}

/* CONTENT: THE INVENTORY, and an EMPTY ANSWER when no module is installed -- empty being a real
   answer rather than a placeholder, which this header says for CONFIG ("answers a CONFIG request
   with an empty report, which is an answer"), for DIAGNOSTICS ("a diagnostics request is still
   ANSWERED") and for VARIANT ("an empty VARIANT is a report, not a failure to answer"). So a node
   that holds nothing says so, instead of the silence a manager cannot tell apart from a node that
   is gone.
   NOT A KVR WHEN THERE IS ONE, because CONTENT is the one system TLV that never was: the module
   returns packed positional bytes. The kvr below is only the empty case, where 0 bytes is 0 bytes
   either way.
   WIRED 2026-11-25 with §15's step 4, and it had to be: this layer's STATUS now reports the VOLUME
   of what a node holds, so leaving the inventory a stub would have had one subject describing
   content that the subject whose job it is denied having. */
static inline int iotdata_node_build_content(const iotdata_node_t *const n, uint8_t *const buf, const size_t size, const uint8_t *const sel, const uint8_t sellen, iotdata_node_partial_t *const partial) {
    assert(n);
    if (n->cfg && buf && size > 0) {
        if (n->cfg->content_inventory)
            return n->cfg->content_inventory(buf, size, sel, sellen, partial);
        iotdata_kvr_t kv;
        iotdata_kvr_init(&kv, buf, size);
        if (!kv.overflow)
            return (int)kv.len;
    }
    return -1;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

/* THE ONE DISPATCH (X1). One mapping from a type to the builder for it, indexed by the type, for
 * every node layer -- this header's own table below, or the layer's own when it attached one.
 *
 * It is ONE FUNCTION and the tables are not one table, which is the distinction the emitter seam
 * above already draws: the state behind each layer stays its own layer's, so a sensor never
 * compiles the gateway's answers. What they no longer get to disagree about is WHICH TYPES EXIST.
 *
 * A type the library calls reportable and the table has no entry for returns -1 -- the same as an
 * unreportable type, but for the opposite reason, and the two are worth telling apart: use
 * iotdata_node_build_missing() to find the holes. A COMPLETE table is the right shape because an
 * empty answer is an answer, so there is no reportable type a node legitimately cannot answer.
 */
static inline iotdata_node_build_fn iotdata_node_build_entry(const iotdata_node_t *const n, const uint8_t type) {
    assert(n);
    if (iotdata_node_tlv_is_reportable(type) && type < (uint8_t)IOTDATA_NODE_TLV_SYSTEM_COUNT)
        if (n->sched_build)
            return n->sched_build[type];
    return NULL;
}

/* Every reportable type this node cannot answer, as a bitmask over the type numbers. 0 is a
   complete table, which is what every layer owes; anything else names a hole, and a test asserting
   this is what stops a tenth reportable type being added with nowhere to land. */
static inline uint16_t iotdata_node_build_missing(const iotdata_node_t *const n);

static inline int iotdata_node_build(const iotdata_node_t *const n, const uint8_t type, uint8_t *const buf, const size_t size, const uint8_t *const sel, const uint8_t sellen, iotdata_node_partial_t *const partial) {
    assert(n);
    if (iotdata_node_tlv_is_reportable(type)) {
        if (n->sched_build) {
            if (type < (uint8_t)IOTDATA_NODE_TLV_SYSTEM_COUNT && n->sched_build[type])
                return n->sched_build[type](n->sched_ctx, buf, size, sel, sellen, partial);
        } else {
            /* NEITHER A LAYER'S TABLE NOR THIS HEADER'S PARAMETERS, which is a node nothing can answer for:
            the builders below all read iotdata_node_params_t, and a node layer of its own never attaches
            one (its parameters live in its own state). Refusing beats faulting -- and it is worth saying
            that this is the shape of a MISSING iotdata_node_build_attach(), not of a node with nothing
            to report. */
            if (n->cfg)
                /* NO SCOPE BYTE HERE ANY MORE, and its absence is the normalisation finishing (2026-11-26):
                every subject below now takes the SELECTION itself, so there is nothing left for this layer
                to flatten. The ones with a scope of their own -- STATUS, CONFIG -- read it from sel[0] in
                their own builders, where the vocabulary lives; this dispatch no longer needs to know which
                subjects those are. iotdata_node_select_scope() stays for a layer that wants the adaptation,
                but this header has stopped being one of them. */
                switch (type) {
                case IOTDATA_NODE_TLV_RECEIVE:
                    return iotdata_node_build_receive(n, buf, size, sel, sellen); /* H1, closed -- a REQUEST is answered, the RULE never fires */
                case IOTDATA_NODE_TLV_VERSION:
                    /* A KEY LIST, STRAIGHT THROUGH, as SETTINGS' is -- see the seam's note above */
                    return iotdata_node_build_version(n, buf, size, sel, sellen);
                case IOTDATA_NODE_TLV_VARIANT:
                    return iotdata_node_build_variant(n, buf, size, sel, sellen, partial); /* A KEY LIST, STRAIGHT THROUGH, as VERSION's and SETTINGS' are */
                case IOTDATA_NODE_TLV_STATUS:
                    return iotdata_node_build_status(n, buf, size, sel, sellen, partial);
                case IOTDATA_NODE_TLV_CONFIG:
                    return iotdata_node_build_config(n, buf, size, sel, sellen, partial);
                case IOTDATA_NODE_TLV_REQUEST:
                    return iotdata_node_build_request(n, buf, size, sel, sellen);
                case IOTDATA_NODE_TLV_CONTROL:
                    return iotdata_node_build_control(n, buf, size, sel, sellen);
                case IOTDATA_NODE_TLV_DIAGNOSTICS:
                    return iotdata_node_build_diagnostics(n, buf, size, partial);
                case IOTDATA_NODE_TLV_CONTENT:
                    return iotdata_node_build_content(n, buf, size, sel, sellen, partial);
                case IOTDATA_NODE_TLV_SETTINGS:
                    /* STRAIGHT THROUGH, because SETTINGS' selection was always a LIST of keys rather than a
                    scope -- this is the hand adaptation the seam change removed. */
                    return iotdata_node_build_settings(n, buf, size, sel, sellen);
                default:
                    return -1; /* unreachable while the table above covers the reportable set */
                }
        }
    }
    return -1;
}

/* Defined after the dispatch because it asks it the question: for a layer with its own table the
   entry is the answer, and for this header's own the switch above is exhaustive by construction,
   so only an attached table can have holes. */
// -----------------------------------------------------------------------------------------------------------------------------------------
// WHAT A LAYER TAKES ON WHEN IT SUBSTITUTES ITS OWN NODE IMPLEMENTATION (I.10)
//
// A layer that calls iotdata_node_build_attach() stops using this header's switch and answers for
// itself. Two do: the relay and the gateway. Nothing made them agree with the rules written here,
// and the same gap produced a surprise four times in one week -- a platform rule was simply not in
// force on the relay until somebody noticed and wrote it there a second time:
//
//   - its RECEIVE builder had no `receive_always`, so it reported a 30s window it never keeps (I.7(d))
//   - it honours down_transmit's verdict where the gateway does not (I.8, an asymmetry nobody chose)
//   - diagnostics records added to the platform's paged report did not reach it at all (finding 35)
//   - the platform's counters are structurally zero there, so STATUS published refused=0 (I.28/I.31)
//
// NONE OF THOSE IS A MISSING SYMBOL, so no linker and no signature can catch them: the layer
// compiles perfectly while meaning something different. What CAN be caught is the moment the list
// of duties GROWS -- and that is the moment the forgetting happens, because a rule added here is
// invisible to a layer that already builds.
//
// SO THE LIST IS THE ARTEFACT, and a layer states how many of them it has answered. Add a duty
// below and every substituting layer stops compiling until its author has read the new one and
// either implemented it or written down why it does not apply. The assert carries the instruction,
// because a count mismatch on its own would just be a puzzle.
//
// IT DELIBERATELY DOES NOT CHECK THE ANSWERS. A duty like "honours the down verdict" is a semantic
// claim no macro can verify, and a seam that pretended to verify it would be the third thing in
// this file that reads as implemented and is not. What it enforces is that the question was ASKED.

#define IOTDATA_NODE_LAYER_DUTIES(X) \
    X(BUILD_TABLE, "a builder for every reportable type -- assert iotdata_node_build_missing() == 0 in your tests") \
    X(RECEIVE_WINDOW, "whether it listens continuously: if so RECEIVE states NO duration, never a zero (I.7(d))") \
    X(DOWN_VERDICT, "whether it honours iotdata_node_down_transmit()'s verdict, and says which (I.8)") \
    X(PAGED_REPORT, "the diagnostics instrumentation on a paged report, if it pages its own (finding 35)") \
    X(COUNTERS, "which iotdata_node_t counters it maintains ITSELF -- the platform's are zero here (I.28/I.31)")

#define _IOTDATA_NODE_LAYER_DUTY_ONE(name, doc) +1
#define IOTDATA_NODE_LAYER_DUTY_COUNT           (0 IOTDATA_NODE_LAYER_DUTIES(_IOTDATA_NODE_LAYER_DUTY_ONE))

/* Put this in a substituting layer beside its build table, with the count of duties it has
   answered, and answer them in the comment above it. */
#define IOTDATA_NODE_LAYER_DECLARE(answered) \
    _Static_assert((answered) == IOTDATA_NODE_LAYER_DUTY_COUNT, "This node layer has answered a different number of duties than IOTDATA_NODE_LAYER_DUTIES now lists. " \
                                                                "A duty was added to iotdata_node_runtime.h and this layer has not been told: read the list, implement " \
                                                                "the new one or write down why it does not apply here, then update the count. This is I.10 -- a platform " \
                                                                "rule is not in force on a substituting layer until somebody writes it there a second time.")

// -----------------------------------------------------------------------------------------------------------------------------------------

/* THE GUARD WAS INVERTED UNTIL 2026-12-08, so this could not find the thing it exists to find.
 *
 * It read `if (!n->sched_build)`, and `iotdata_node_build_entry()` returns NULL whenever there is no
 * table -- so a layer WITH a table never entered the loop and always scored 0 ("complete"), holes
 * and all, while a node using this header's own switch scored "every type missing" because the
 * entry lookup needs a table it does not have. Both answers were the opposite of the truth. The
 * relay's `build_table_complete` test has asserted 0 against this since it was written, which is
 * exactly the shape I.10 keeps producing: the check that would have caught a forgotten hook was
 * itself unable to fail.
 *
 * IT NOW MIRRORS THE DISPATCH, because that is the only definition of "can answer" that matters:
 * a layer's table answers from its entries, and a node without one answers from this header's
 * switch -- which covers every reportable type, but only if it has parameters to read. */
static inline uint16_t iotdata_node_build_missing(const iotdata_node_t *const n) {
    assert(n);
    uint16_t missing = 0;
    for (uint8_t t = 0; t < (uint8_t)IOTDATA_NODE_TLV_SYSTEM_COUNT; t++) {
        if (!iotdata_node_tlv_is_reportable(t))
            continue;
        const bool answerable = n->sched_build ? (iotdata_node_build_entry(n, t) != NULL) : (n->cfg != NULL);
        if (!answerable)
            missing = (uint16_t)(missing | (uint16_t)(1u << t));
    }
    return missing;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

/* Reply with one system TLV, as an ordinary frame from us. A report says who SENT it, so there is
   no addressing to do -- whoever is listening republishes it. */
/* `sel`/`sellen` are the SUBJECT's selection, as the build seam above defines them; an empty
   selection is "all of it", which is what every caller that is not answering an explicit request
   passes. iotdata_node_report_scoped() is the one-scope-byte convenience over this. */
/* One chunk of a report. `partial` NULL is the old behaviour exactly; non-NULL carries the walk
   across calls and comes back with `more` set while records remain.
 *
 * The CALLER decides when to send the next one. Looping in here would put a whole report on the
 * air back-to-back, and at 2.4kbps against a 180ms inter-frame floor that is a node colliding with
 * itself -- so a paged report goes out on the application's own transmit cadence, one chunk a
 * cycle. */
static inline bool iotdata_node_report_paged(iotdata_node_t *const n, const uint8_t type, const uint8_t *const sel, const uint8_t sellen, iotdata_node_partial_t *const partial) {
    assert(n);
    if (n->cfg && n->cfg->tx) {
        iotdata_node_partial_begin(partial, n->sequence);
        /* THE VALUE ROOM, not the packet budget (X2) -- and `partial` is the test for whether a
        PARTIAL may ride along, decided BEFORE the builder runs because the builder needs the number.
        A report handed a partial it then does not need spends 6 bytes it could have used, which is
        the right way round: the other way round is a report that cannot be encoded. */
        const size_t budget = iotdata_node_packet_budget(n);
        const size_t room = iotdata_node_value_room(budget, partial != NULL);
        const int kvlen = iotdata_node_build(n, type, n->_kvbuf, room < sizeof(n->_kvbuf) ? room : sizeof(n->_kvbuf), sel, sellen, partial);
        if (kvlen < 0) {
            n->stat_reports_failed++;
            /* A SUBJECT THAT WOULD NOT BUILD, which is the gap findings 1 and 15 both live in: the
               node accepted the question, counted it, and produced nothing. The counter says how
               many; this says WHICH. */
            IOTDATA_NODE_DIAG(type, IOTDATA_NODE_BB_ND_BUILD, IOTDATA_NODE_BB_ND_NO_STATION, 0, IOTDATA_NODE_BB_ND_INVALID);
            return false;
        }
        IOTDATA_NODE_DIAG(type, IOTDATA_NODE_BB_ND_BUILD, IOTDATA_NODE_BB_ND_NO_STATION, (uint16_t)kvlen, iotdata_node_partial_needed(partial) ? IOTDATA_NODE_BB_ND_PARTIAL : (kvlen == 0 ? IOTDATA_NODE_BB_ND_EMPTY : IOTDATA_NODE_BB_ND_OK));
        size_t len = 0;
        if (iotdata_encode_begin(&n->_encoder, n->_packet, budget, 0, n->station, n->sequence) != IOTDATA_OK) {
            n->stat_reports_failed++;
            IOTDATA_NODE_DIAG(type, IOTDATA_NODE_BB_ND_BUILD, IOTDATA_NODE_BB_ND_NO_STATION, (uint16_t)kvlen, IOTDATA_NODE_BB_ND_NOSPACE);
            return false;
        }
        if (iotdata_node_partial_needed(partial) && !iotdata_node_partial_emit(&n->_encoder, partial)) {
            n->stat_reports_failed++;
            IOTDATA_NODE_DIAG(type, IOTDATA_NODE_BB_ND_BUILD, IOTDATA_NODE_BB_ND_NO_STATION, (uint16_t)kvlen, IOTDATA_NODE_BB_ND_NOSPACE);
            return false;
        }
        if (iotdata_encode_tlv(&n->_encoder, type, n->_kvbuf, (uint8_t)kvlen) != IOTDATA_OK) {
            n->stat_reports_failed++;
            IOTDATA_NODE_DIAG(type, IOTDATA_NODE_BB_ND_BUILD, IOTDATA_NODE_BB_ND_NO_STATION, (uint16_t)kvlen, IOTDATA_NODE_BB_ND_NOSPACE);
            return false;
        }
        if (iotdata_encode_end(&n->_encoder, &len) != IOTDATA_OK) {
            n->stat_reports_failed++;
            IOTDATA_NODE_DIAG(type, IOTDATA_NODE_BB_ND_BUILD, IOTDATA_NODE_BB_ND_NO_STATION, (uint16_t)kvlen, IOTDATA_NODE_BB_ND_NOSPACE);
            return false;
        }
        n->stat_reports++;
        if (n->cfg->tx(n->_packet, len)) {
            iotdata_node_sequence_used(n);      /* only now: the rule is that a refused frame consumes nothing */
            iotdata_node_partial_sent(partial); /* only now: a refused frame must not skip its records */
            IOTDATA_NODE_DIAG(type, IOTDATA_NODE_BB_ND_TRANSMIT, IOTDATA_NODE_BB_ND_NO_STATION, (uint16_t)len, IOTDATA_NODE_BB_ND_OK);
            return true;
        }
        /* BUILT AND NOT SENT, and the two are worth telling apart: everything above this line is
           the node's own doing, and this is the radio's. `stat_reports` has already counted it. */
        IOTDATA_NODE_DIAG(type, IOTDATA_NODE_BB_ND_TRANSMIT, IOTDATA_NODE_BB_ND_NO_STATION, (uint16_t)len, IOTDATA_NODE_BB_ND_NOSPACE);
    }
    return false;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

/* One chunk, with a selection: the rest needs a caller that loops. */
static inline bool iotdata_node_report_select(iotdata_node_t *const n, const uint8_t type, const uint8_t *const sel, const uint8_t sellen) {
    return iotdata_node_report_paged(n, type, sel, sellen, &(iotdata_node_partial_t){ 0 });
}

/* The same, for the subjects whose selection is one scope byte. 0 stays "all of it" and travels as
   NO selection, which is the same answer by the seam's own rule. */
static inline bool iotdata_node_report_scoped(iotdata_node_t *const n, const uint8_t type, const uint8_t scope) {
    return iotdata_node_report_select(n, type, scope ? &scope : NULL, scope ? 1u : 0u);
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline bool iotdata_node_report(iotdata_node_t *const n, const uint8_t type) {
    return iotdata_node_report_scoped(n, type, 0); /* 0 = every group */
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

/* NODE/RESET -- BUILT 2026-12-07, after being declared, advertised and implemented nowhere since
 * the NODE subsystem existed (I.19). Three decisions had been reserved and all three are made here.
 *
 * THE IDENTITY TOKEN IS THE NODE'S OWN STATION ID, which is the one fact a BROADCAST cannot carry.
 * That is the whole job of the argument: `addressed_to()` admits a broadcast frame as readily as a
 * directed one, so without a token a single frame would factory-reset a site. A sender must know
 * WHICH node it is resetting, and a sender that does cannot be addressing all of them. It is not a
 * secret and is not pretending to be one -- anything on the air can read a station id off any frame
 * the node sends -- so this is a guard against breadth and accident, never against an attacker.
 * See `args` below for why it is not merely a confirm byte: a constant would be satisfied by every
 * node at once, which is precisely the case being excluded.
 *
 * A NODE WITH NO STATION OF ITS OWN CANNOT BE RESET, and refuses saying so. There is no token it
 * could check against, and a node that has not been commissioned has nothing worth clearing.
 *
 * WHAT EACH SCOPE CLEARS, the second reserved decision:
 *
 *   RESET_DEFAULTS  the settings block and the config table, both persisted.
 *   RESET_FACTORY   those, plus whatever the application owns -- its content store and its
 *                   recorder -- through the `reset` hook, which is told the scope.
 *
 * THE STATION ID SURVIVES BOTH, and that is a deliberate narrowing of "wipe everything". Losing it
 * costs a SITE VISIT -- the whole argument of the state-version note in iotdata_node_settings.h --
 * and a command that can be sent from a warm room must not be able to create a job that needs a
 * van. A node that comes back defaulted still answers, still reports, and can be configured again
 * over the air; a node that comes back nameless cannot be reached at all. If an operator genuinely
 * wants to decommission one, that is a different act and belongs with the hands that will move it.
 *
 * IT ALWAYS REBOOTS AND NOTHING GOES OUT FIRST, the third. Reusing the deferred reboot flag that
 * CONFIG's FLAG_REBOOT already drives means every subsystem is re-initialised from the defaulted
 * values rather than running on state it read at startup -- which is exactly the disagreement I.27
 * found in one row, and a reset would otherwise create it across the whole node at once. No report
 * first: a node mid-reset has nothing trustworthy to say, the transmission would spend a sleepy
 * node's budget on it, and the restart is observable anyway through the reason it reports next
 * time. The result still does not reach the operator, which is I.26 and not this.
 *
 * THE ORDER IS PLATFORM FIRST, APP SECOND, REBOOT LAST, which was decided before any of the above
 * (Matt, 2026-12-06): the app's hook acts on a defaulted state instead of racing the clears.
 *
 * AND IT IS IN TWO FREE FUNCTIONS, NOT ONE METHOD ON iotdata_node_t, WHICH IS THE POINT. Three
 * layers service NODE verbs -- this one, `relay_node.h` and `iotdata_gateway_node.h` -- each with
 * its own state struct, and the two outside this file have historically had to reimplement
 * everything written here a second and a third time. That is I.10, which has now produced a
 * surprise five times, and writing `iotdata_node_reset()` as a method on our own struct would have
 * made this the sixth before it was even finished. So the POLICY takes plain arguments and no node
 * type at all: `_check` is pure and `_apply` takes the handles every one of the three already has.
 * A layer supplies its own plumbing and cannot supply its own policy, which is the shape I.10 named
 * as the fix and this is the first thing built to it. */
static inline iotdata_node_control_result_t iotdata_node_reset_check(const uint16_t station, const uint8_t *const args, const uint8_t arglen, uint8_t *const scope_out, const char **const reason) {
    /* [token:u16][scope:u8], big-endian like every multi-byte field on this wire, and the order the
       action's own declaration has always given: "args: identity token, then RESET_*". */
    if (args == NULL || arglen < 3u) {
        *reason = "reset needs [station:u16][scope:u8]: the station is the identity token";
        return IOTDATA_NODE_CONTROL_RESULT_REFUSED;
    }
    const uint16_t token = (uint16_t)(((uint16_t)args[0] << 8) | (uint16_t)args[1]);
    const uint8_t scope = args[2];
    if (station == 0u || station >= (uint16_t)IOTDATA_STATION_BROADCAST) {
        *reason = "this node has no station id of its own, so there is no token it could check";
        return IOTDATA_NODE_CONTROL_RESULT_REFUSED;
    }
    if (token != station) {
        /* THE REFUSAL A BROADCAST GETS, and the common case this exists for. */
        *reason = "the identity token is not this node's station id";
        return IOTDATA_NODE_CONTROL_RESULT_REFUSED;
    }
    if (scope != (uint8_t)IOTDATA_NODE_RESET_FACTORY && scope != (uint8_t)IOTDATA_NODE_RESET_DEFAULTS) {
        *reason = "reset scope must be factory or defaults";
        return IOTDATA_NODE_CONTROL_RESULT_REFUSED;
    }
    if (scope_out)
        *scope_out = scope;
    return IOTDATA_NODE_CONTROL_RESULT_DONE;
}

/* THE CLEARS, IN THE ONE ORDER THEY MAY HAPPEN IN. Every argument is optional except the station:
   a layer with no settings block passes NULL and gets no settings half, which is the truth for a
   node that has none, and the same for each hook. */
static inline void iotdata_node_reset_apply(iotdata_node_settings_t *const settings, iotdata_node_state_t *const state, const uint16_t station, const uint8_t scope, const iotdata_node_filters_fn filters,
                                            const iotdata_node_config_reset_fn config_reset, const iotdata_node_reset_fn reset) {
    /* THE SETTINGS BLOCK, keeping the station -- which is what passing it back in means. The commit
       is not optional: a block defaulted in RAM and not flushed would come back on the next boot as
       whatever was stored, so a reset that could not persist would be a reset that did not happen,
       and the node would reboot into the state it was asked to leave. */
    if (settings && state) {
        iotdata_node_settings_defaults(settings, station);
        (void)iotdata_node_settings_commit(settings, state);
        /* The live filter table is the app's, and the policy it was built from has just gone, so it
           is told the same way a write tells it. */
        if (filters)
            filters(settings);
    }
    if (config_reset)
        (void)config_reset();
    /* AND THE APPLICATION'S OWN, LAST, on an already-defaulted node. FACTORY's extra scope lives
       entirely here: the content store and the recorder are the app's handles, not this layer's. */
    if (reset)
        reset(scope);
}

/* This layer's own plumbing over the policy above -- and all a layer should ever have to write. */
static inline iotdata_node_control_result_t iotdata_node_reset(iotdata_node_t *const n, const uint8_t *const args, const uint8_t arglen, const char **const reason) {
    assert(n);
    uint8_t scope = 0;
    const iotdata_node_control_result_t r = iotdata_node_reset_check(n->station, args, arglen, &scope, reason);
    if (r != IOTDATA_NODE_CONTROL_RESULT_DONE)
        return r;
    iotdata_node_reset_apply(n->cfg->settings, n->cfg->state, n->station, scope, n->cfg->filters, n->cfg->config_reset, n->cfg->reset);
    return IOTDATA_NODE_CONTROL_RESULT_DONE;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
/* ONE SUBSYSTEM VERB: [action][args] under a subject at 0x40 or above. Its own function because
   REQUEST carries it now (2026-12-06) and the relay and the gateway each have a layer that must do
   exactly this; what used to be inline in the CONTROL walk is the body of it. */
static inline void _iotdata_node_do_action(iotdata_node_t *const n, const uint8_t subject, const uint8_t *const val, const uint8_t vlen, const uint32_t now_ms, bool *const reboot_out) {
    const uint8_t action = val[0];
    const uint8_t *const args = (vlen > 1) ? val + 1 : NULL, arglen = (uint8_t)(vlen - 1);
    if (subject == IOTDATA_NODE_SUBJECT_NODE && action == IOTDATA_NODE_ACTION_NODE_REBOOT) {
        n->stat_commands++;
        if (reboot_out)
            *reboot_out = true;
    } else if (subject == IOTDATA_NODE_SUBJECT_NODE && action == IOTDATA_NODE_ACTION_NODE_ROLLBACK) {
        if (iotdata_node_firmware_rollback_possible())
            (void)iotdata_node_firmware_rollback(); /* does not return when it works */
        n->stat_refused++;
        n->refusal = "no fallback image to roll back to";
    } else if (subject == IOTDATA_NODE_SUBJECT_NODE && action == IOTDATA_NODE_ACTION_NODE_RESET) {
        const char *reason = NULL;
        if (iotdata_node_reset(n, args, arglen, &reason) == IOTDATA_NODE_CONTROL_RESULT_DONE) {
            n->stat_commands++;
            if (reboot_out) /* ALWAYS, and see iotdata_node_reset for why it is not the app's call */
                *reboot_out = true;
        } else {
            n->stat_refused++;
            n->refusal = reason ? reason : "refused, without saying why";
        }
    } else {
        /* not ours: offer it to the app before giving up. A mesh command reaching a node with
        no mesh lands here and is correctly counted unknown. */
        const char *reason = NULL;
        switch (n->cfg->control ? n->cfg->control(n->station, subject, action, args, arglen, now_ms, &reason) : IOTDATA_NODE_CONTROL_RESULT_UNKNOWN) {
        case IOTDATA_NODE_CONTROL_RESULT_DONE:
            n->stat_commands++;
            break;
        case IOTDATA_NODE_CONTROL_RESULT_REFUSED:
            n->stat_refused++;
            n->refusal = reason ? reason : "refused, without saying why";
            break;
        default:
            n->stat_unknown++; /* skipped, not fatal: an older node meeting a newer manager */
            break;
        }
    }
}

/* A QUESTION ARRIVED. Its own function since the split (2026-11-27), because it is its own TLV --
   and the halves were always independent anyway: nothing in here looked at a command and nothing in
   the command loop looked at a request. They shared one loop only because they shared one type.
   THE KV BLOCK COMES OFF THE AIR, so an absent one is a driver with nothing to hand over. */
static inline void iotdata_node_process_request(iotdata_node_t *const n, const uint8_t *const kv, const size_t kvlen, const uint32_t now_ms, bool *const reboot_out) {
    assert(n);
    if (n->cfg && kv) {
        size_t cur = 0;
        uint8_t key, vlen;
        const uint8_t *val;
        while (iotdata_kvr_next(kv, kvlen, &cur, &key, &val, &vlen)) {
            /* REQUEST: THE KEY IS THE SUBJECT and the value is the selection entire. A subject that
            is a TLV type is answered by a report of that type, and THE SELECTION GOES THROUGH
            VERBATIM -- it used to be read here, as one byte, for STATUS alone, which is why no
            other subject could be asked a narrowed question over the air. What the bytes mean is
            the subject's, so this layer does not look at them: an EMPTY VALUE is "all of it", which
            is also the whole of an unqualified request, and a subject with no selection vocabulary
            ignores whatever came.
            NO LENGTH FLOOR, and that is the shape of it: an entry carries its subject in the key,
            so there is no value left that a request needs in order to be one. */
            const uint8_t subject = key;
            /* A SUBSYSTEM IS A VERB, AND IT ARRIVES HERE NOW (2026-12-06). The first half of this
            migration numbered the verbs' subjects at 0x40 and up; this is the half that moved their
            TRANSPORT, so REQUEST carries both the questions and the commands and CONTROL is the
            application's entire. The subject's RANGE is what says which this is -- which is what
            making that range load-bearing bought, and why there is no second type to consult and no
            list to keep in step.
            A VERB STILL NEEDS ITS ACTION BYTE, so that is the one length floor in here: a subsystem
            key with an empty value names no verb and is unknown, where a REPORT subject with an
            empty value is the unqualified request and perfectly well formed. */
            if (iotdata_node_subject_has_action(subject)) {
                if (vlen >= 1u) {
                    IOTDATA_NODE_DIAG(subject, IOTDATA_NODE_BB_ND_PROCESS, IOTDATA_NODE_BB_ND_NO_STATION, (uint16_t)val[0], IOTDATA_NODE_BB_ND_OK);
                    _iotdata_node_do_action(n, subject, val, vlen, now_ms, reboot_out);
                } else {
                    n->stat_unknown++;
                    IOTDATA_NODE_DIAG(subject, IOTDATA_NODE_BB_ND_PROCESS, IOTDATA_NODE_BB_ND_NO_STATION, 0, IOTDATA_NODE_BB_ND_INVALID);
                }
            }
            /* counted a request only once it is one we can answer: a subject we do not implement is
            unknown rather than serviced */
            else if (iotdata_node_tlv_is_reportable(subject)) {
                n->stat_requests++;
                /* ASKED, recorded BEFORE the answer: the pair of records either side of this one is
                   what shows a request that was accepted and never answered. The station is
                   deliberately absent -- a down frame carries its TARGET, not its origin, so this
                   layer genuinely does not know who asked. */
                IOTDATA_NODE_DIAG(subject, IOTDATA_NODE_BB_ND_REQUEST, IOTDATA_NODE_BB_ND_NO_STATION, (uint16_t)vlen, IOTDATA_NODE_BB_ND_OK);
                (void)iotdata_node_report_select(n, subject, (vlen > 0u) ? val : NULL, vlen);
            } else {
                n->stat_unknown++; /* a proprietary subject, or one from a newer manager: skipped, not fatal */
                IOTDATA_NODE_DIAG(subject, IOTDATA_NODE_BB_ND_REQUEST, IOTDATA_NODE_BB_ND_NO_STATION, (uint16_t)vlen, IOTDATA_NODE_BB_ND_UNKNOWN);
            }
        }
    }
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline void iotdata_node_process_settings(iotdata_node_t *const n, const uint8_t *const kv, const size_t kvlen, __attribute__((unused)) bool *const reboot_out) {
    assert(n);
    if (n->cfg && kv) {
        n->stat_commands++;
        if (n->cfg->settings && iotdata_node_settings_apply(n->cfg->settings, kv, kvlen)) {
            (void)iotdata_node_settings_commit(n->cfg->settings, n->cfg->state);
            (void)iotdata_node_station_adopt(n, iotdata_node_settings_station(n->cfg->settings));
            /* AFTER THE COMMIT, so what the app reads is what survived. The station is adopted by
               this layer because it owns the identity; the filter table is not this layer's, so it
               is handed over instead. */
            if (n->cfg->filters)
                n->cfg->filters(n->cfg->settings);
        } else
            /* APPLY RETURNED FALSE, which is NOT a failure and is the trap §1.9 names: a frame
               every field of which was already the node's value, or was pinned, changes nothing
               and says so. The per-key records from iotdata_node_settings_apply() are what tell
               those apart; this one says the frame arrived and moved nothing. */
            IOTDATA_NODE_DIAG(IOTDATA_NODE_TLV_SETTINGS, IOTDATA_NODE_BB_ND_PROCESS, IOTDATA_NODE_BB_ND_NO_STATION, (uint16_t)kvlen, IOTDATA_NODE_BB_ND_EMPTY);
        (void)iotdata_node_report_scoped(n, IOTDATA_NODE_TLV_SETTINGS, 0);
    }
}

// -----------------------------------------------------------------------------------------------------------------------------------------

/* THE KV BLOCK COMES OFF THE AIR, so an absent one is a driver with nothing to hand over rather
   than a programming error -- and `reboot_out` is genuinely optional: a caller that cannot reboot
   has no use for it. */
static inline void iotdata_node_process_config(iotdata_node_t *const n, const uint8_t *const kv, const size_t kvlen, bool *const reboot_out) {
    assert(n);
    if (n->cfg && kv) {
        n->stat_commands++;
        if (n->cfg->config_apply)
            (void)n->cfg->config_apply(kv, kvlen, reboot_out);
        (void)iotdata_node_report_scoped(n, IOTDATA_NODE_TLV_CONFIG, IOTDATA_NODE_CONFIG_SCOPE_WRITTEN); /* what it named, not the table */
    }
}

// -----------------------------------------------------------------------------------------------------------------------------------------

/* CONTROL IS THE APPLICATION'S, ENTIRELY, AND HAS NO SYSTEM KEYS AT ALL (2026-12-06).
 *
 * This walk used to BE the verb dispatch -- key as subject, value as [action][args] -- which is why
 * the first half of the migration did not finish the job: the verbs' subjects moved to 0x40 and up
 * and their TRANSPORT stayed here, so CONTROL was still the verb channel and the claim that the
 * application owned it was not true. The verbs are in REQUEST now (see _do_action above, called
 * from iotdata_node_process_request) and what is left here is a kvr whose keys are the app's own,
 * all 256 of them, with no range rule, no action byte, and nothing this layer reads.
 *
 * A NODE WITH NO APP HOOK counts every key unknown, which is the truth: it was sent a command for
 * an application that is not this one. */
static inline void iotdata_node_process_control(iotdata_node_t *const n, const uint8_t *const kv, const size_t kvlen, const uint32_t now_ms, __attribute__((unused)) bool *const reboot_out) {
    assert(n);
    if (n->cfg && kv) {
        size_t cur = 0;
        uint8_t key, vlen;
        const uint8_t *val;
        while (iotdata_kvr_next(kv, kvlen, &cur, &key, &val, &vlen)) {
            const char *reason = NULL;
            switch (n->cfg->control_app ? n->cfg->control_app(n->station, key, val, vlen, now_ms, &reason) : IOTDATA_NODE_CONTROL_RESULT_UNKNOWN) {
            case IOTDATA_NODE_CONTROL_RESULT_DONE:
                n->stat_commands++;
                IOTDATA_NODE_DIAG(IOTDATA_NODE_TLV_CONTROL, IOTDATA_NODE_BB_ND_PROCESS, IOTDATA_NODE_BB_ND_NO_STATION, (uint16_t)key, IOTDATA_NODE_BB_ND_OK);
                break;
            case IOTDATA_NODE_CONTROL_RESULT_REFUSED:
                n->stat_refused++;
                n->refusal = reason ? reason : "refused, without saying why";
                IOTDATA_NODE_DIAG(IOTDATA_NODE_TLV_CONTROL, IOTDATA_NODE_BB_ND_PROCESS, IOTDATA_NODE_BB_ND_NO_STATION, (uint16_t)key, IOTDATA_NODE_BB_ND_INVALID);
                break;
            default:
                n->stat_unknown++;
                IOTDATA_NODE_DIAG(IOTDATA_NODE_TLV_CONTROL, IOTDATA_NODE_BB_ND_PROCESS, IOTDATA_NODE_BB_ND_NO_STATION, (uint16_t)key, IOTDATA_NODE_BB_ND_UNKNOWN);
                break;
            }
        }
    }
}

// -----------------------------------------------------------------------------------------------------------------------------------------

static inline void iotdata_node_process_content(iotdata_node_t *const n, const uint8_t *const kv, const size_t kvlen, const uint32_t now_ms) {
    assert(n);
    if (n->cfg && kv)
        n->cfg->content(kv, (uint8_t)kvlen, now_ms);
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

// -----------------------------------------------------------------------------------------------------------------------------------------
// THE SCHEDULER MOVED OUT, to iotdata_node_schedule.h (2026-11-26) -- unchanged, and included
// AFTER this header because it reads the sched_* fields of iotdata_node_t below. The state stayed
// here; only the behaviour left. What is still here and looks like it: iotdata_node_build_attach()
// just below, which sets the BUILD TABLE seam (sched_build / sched_ctx) and which the scheduler
// never touches, and _iotdata_node_persist_status() up with the STATUS builders that use it.
// -----------------------------------------------------------------------------------------------------------------------------------------

/* SAY WHOSE BUILDERS, which is a SEPARATE call from iotdata_node_schedule_attach() on purpose
 * (X1) -- which lives in iotdata_node_schedule.h since the scheduler was lifted out, though
 * the two still pair: a layer calls both from its begin().
 *
 * The rules and the emitter cannot be known until there are settings to read, so the layers attach
 * those late -- the relay from node_settings_attach(), which "most callers pass NULL". The builders
 * are known the moment the layer exists, and the difference matters: a layer that had its own
 * builders but had not attached yet would otherwise be answered from THIS header's table instead,
 * silently, which is a worse failure than the one X1 set out to remove. So this is called from the
 * layer's begin(), where it cannot be skipped.
 *
 * `build` must cover every type iotdata_node_tlv_is_reportable() admits; iotdata_node_build_missing()
 * is the assertion, and an entry that answers emptily is a complete entry. */
static inline void iotdata_node_build_attach(iotdata_node_t *const n, const iotdata_node_build_fn *const build, void *const ctx) {
    assert(n);
    n->sched_build = build;
    n->sched_ctx = ctx;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

static inline bool iotdata_node_on_frame(iotdata_node_t *const n, const uint8_t *const buf, const size_t len, const uint32_t now_ms, bool *const reboot_out) {
    assert(n);
    bool acted = false;
    if (buf && len >= IOTDATA_MIN_PACKET_SIZE) {
        uint8_t variant;
        uint16_t station, sequence;

        if (iotdata_peek(buf, len, &variant, &station, &sequence) != IOTDATA_OK)
            return false;
        if (variant == IOTDATA_VARIANT_MESH || !iotdata_node_is_down(sequence))
            return false;
        if (!iotdata_node_addressed_to(station, n->station)) {
            /* NOT OURS -- BUT ITS CONTENT MIGHT STILL BE WORTH HEARING. See `content_overheard`.
               Nothing else about the frame is acted on: no counter moves, no report is made, and
               the return is the same `false` it always was, so a node with no such callback behaves
               exactly as it did before this hook existed. */
            if (n->cfg && n->cfg->content_overheard && iotdata_decode(buf, len, &n->_decoder) == IOTDATA_OK) {
                for (uint8_t i = 0; i < n->_decoder.tlv_count; i++) {
                    const iotdata_decoder_tlv_t *const t = &n->_decoder.tlv[i];
                    if (t->type == IOTDATA_NODE_TLV_CONTENT && t->format == IOTDATA_TLV_FMT_RAW)
                        n->cfg->content_overheard(t->raw, t->length, now_ms);
                }
            }
            return false;
        }
        if (iotdata_decode(buf, len, &n->_decoder) != IOTDATA_OK || n->_decoder.tlv_count == 0)
            return false;
        n->stat_rx++;

        for (uint8_t i = 0; i < n->_decoder.tlv_count; i++) {
            const iotdata_decoder_tlv_t *const t = &n->_decoder.tlv[i];
            if (t->type == IOTDATA_NODE_TLV_REQUEST && t->format == IOTDATA_TLV_FMT_RAW) {
                iotdata_node_process_request(n, t->raw, t->length, now_ms, reboot_out);
                // IOTDATA_NODE_DIAG(IOTDATA_NODE_TLV_REQUEST, IOTDATA_NODE_BB_ND_PROCESS, station, t->length, IOTDATA_NODE_BB_ND_OK);
                acted = true;
            } else if (t->type == IOTDATA_NODE_TLV_SETTINGS && t->format == IOTDATA_TLV_FMT_RAW) {
                iotdata_node_process_settings(n, t->raw, t->length, reboot_out);
                // IOTDATA_NODE_DIAG(IOTDATA_NODE_TLV_SETTINGS, IOTDATA_NODE_BB_ND_PROCESS, station, t->length, IOTDATA_NODE_BB_ND_OK);
                acted = true;
            } else if (t->type == IOTDATA_NODE_TLV_CONFIG && t->format == IOTDATA_TLV_FMT_RAW) {
                iotdata_node_process_config(n, t->raw, t->length, reboot_out);
                IOTDATA_NODE_DIAG(IOTDATA_NODE_TLV_CONFIG, IOTDATA_NODE_BB_ND_PROCESS, station, t->length, IOTDATA_NODE_BB_ND_OK);
                acted = true;
            } else if (t->type == IOTDATA_NODE_TLV_CONTROL && t->format == IOTDATA_TLV_FMT_RAW) {
                iotdata_node_process_control(n, t->raw, t->length, now_ms, reboot_out);
                IOTDATA_NODE_DIAG(IOTDATA_NODE_TLV_CONTROL, IOTDATA_NODE_BB_ND_PROCESS, station, t->length, IOTDATA_NODE_BB_ND_OK);
                acted = true;
            } else if (t->type == IOTDATA_NODE_TLV_CONTENT && t->format == IOTDATA_TLV_FMT_RAW && n->cfg->content) {
                iotdata_node_process_content(n, t->raw, t->length, now_ms);
                IOTDATA_NODE_DIAG(IOTDATA_NODE_TLV_CONTENT, IOTDATA_NODE_BB_ND_PROCESS, station, t->length, IOTDATA_NODE_BB_ND_OK);
                acted = true;
            } else if (t->type == IOTDATA_NODE_TLV_DISCRIMINATOR) {
                // ignored
            } else if (t->type == IOTDATA_NODE_TLV_VERSION || t->type == IOTDATA_NODE_TLV_VARIANT || t->type == IOTDATA_NODE_TLV_STATUS || t->type == IOTDATA_NODE_TLV_DIAGNOSTICS || t->type == IOTDATA_NODE_TLV_RECEIVE) {
                n->stat_unreceivable++;
                IOTDATA_NODE_DIAG(t->type, IOTDATA_NODE_BB_ND_PROCESS, station, t->length, IOTDATA_NODE_BB_ND_UNRECEIVABLE);
            } else {
                n->stat_unknown++;
                IOTDATA_NODE_DIAG(t->type, IOTDATA_NODE_BB_ND_PROCESS, station, t->length, IOTDATA_NODE_BB_ND_UNKNOWN);
            }
        }
    }
    return acted;
}

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#endif /* IOTDATA_NODE_RUNTIME_H */
