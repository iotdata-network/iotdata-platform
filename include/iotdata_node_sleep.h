#ifndef IOTDATA_NODE_SLEEP_H
#define IOTDATA_NODE_SLEEP_H

/*
 * MAY THIS NODE SLEEP? -- ONE QUESTION, ANY NUMBER OF REASONS TO SAY NO.
 *
 * WHY IT IS A FACILITY AND NOT AN `if` (Matt, 2026-12-10): *"more generally, the node runtime can
 * expose a 'not allowed to sleep' or something? and the console currently is a reason for that but
 * there might be more reasons in future."* Exactly so. The console lock was the first reason, and
 * writing it as a direct call from the sleep path to the console would have made the SECOND reason a
 * second edit to that path -- and every reason after it another one, each in a file that has nothing
 * to do with sleeping. Instead the sleep path asks ONE question and whoever has a stake answers.
 *
 * REASONS ALREADY VISIBLE FROM HERE, none of them built yet, all of them the same shape:
 *   - a CONTENT TRANSFER in flight: a sleeper that goes down mid-burst wastes every frame already
 *     sent, because the store's insert is strictly sequential (see NOTES_CONTENT.md s10).
 *   - an OTA image being written: sleeping between chunks is how a half-image gets committed.
 *   - a commissioning or calibration sequence that needs several rounds with a person present.
 * Each becomes a registration and nothing in the sleep path changes.
 *
 * A PREDICATE, NOT A FLAG, and that is the design decision worth defending. A flag has to be
 * CLEARED, and the thing that should clear it is exactly the thing that has just crashed, timed out,
 * or returned early -- so a flag's failure mode is a node that never sleeps again, which on a solar
 * sensor is a dead node. A predicate is asked afresh every time and owns its own expiry, so the
 * failure mode of a buggy registrant is bounded by that registrant.
 *
 * IT IS ADVICE, AND THE CALLER DECIDES. Nothing here can stop a sleep: the sleep path chooses to
 * ask. That is what lets the brownout guard sleep straight through every inhibit there is -- when
 * the supply is failing, staying awake is the harm, not the remedy.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <assert.h>

/* `why` IS AN OUT-PARAMETER AND NOT A RETURN, so a registrant can name itself in a log line without
   the sleep path holding a table of names for subsystems it does not know about. A registrant that
   inhibits MUST set it: the whole value of this over a bare bool is being able to say WHY a node
   that should have slept did not. */
typedef bool (*iotdata_node_sleep_inhibit_fn)(uint32_t now_ms, const char **why);

#ifndef IOTDATA_NODE_SLEEP_INHIBITORS_MAX
#define IOTDATA_NODE_SLEEP_INHIBITORS_MAX 4u
#endif

static iotdata_node_sleep_inhibit_fn _iotdata_node_sleep_inhibitors[IOTDATA_NODE_SLEEP_INHIBITORS_MAX];
static size_t _iotdata_node_sleep_inhibitor_count = 0u;

/* REGISTERING THE SAME PREDICATE TWICE IS A NO-OP, and that is not leniency -- it is what the
   semantics already are. iotdata_node_sleep_inhibited() returns on the FIRST voice that says no, so
   a predicate listed twice could never change an answer; the only thing a duplicate can do is
   consume a slot. Deduplicating here is therefore free, and it is what makes registration safe to
   do from an init function that may run more than once in one process.
   FOUND BY THE UNIT SUITE, which inits a console many times in a single host process and overflowed
   the table on the fifth -- a device inits once, so this would have sat here unseen until the day
   some app re-inited, and then asserted in the field rather than on a build box.

   RUNNING OUT OF SLOTS IS STILL ASSERTED. That is a build-time fact about how many subsystems an
   application wired up, not a runtime condition to recover from -- and an inhibitor dropped in
   silence is a node that sleeps through the one thing that needed it awake. */
static inline void iotdata_node_sleep_inhibit_register(const iotdata_node_sleep_inhibit_fn fn) {
    assert(fn != NULL);
    for (size_t i = 0u; i < _iotdata_node_sleep_inhibitor_count; i++)
        if (_iotdata_node_sleep_inhibitors[i] == fn)
            return;
    assert(_iotdata_node_sleep_inhibitor_count < IOTDATA_NODE_SLEEP_INHIBITORS_MAX);
    _iotdata_node_sleep_inhibitors[_iotdata_node_sleep_inhibitor_count++] = fn;
}

/* THE FIRST REASON WINS AND THE REST ARE NOT ASKED. One name is what a log line can use, and a node
   held awake for two reasons is held awake either way -- so there is nothing to gain by collecting
   them, and a predicate with a side effect would be asked a different number of times depending on
   who registered before it. */
static inline bool iotdata_node_sleep_inhibited(const uint32_t now_ms, const char **const why) {
    for (size_t i = 0u; i < _iotdata_node_sleep_inhibitor_count; i++) {
        const char *reason = NULL;
        if (_iotdata_node_sleep_inhibitors[i](now_ms, &reason)) {
            if (why != NULL)
                *why = (reason != NULL) ? reason : "unnamed";
            return true;
        }
    }
    if (why != NULL)
        *why = NULL;
    return false;
}

#endif /* IOTDATA_NODE_SLEEP_H */
