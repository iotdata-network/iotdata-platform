#ifndef IOTDATA_NODE_OFFLINE_H
#define IOTDATA_NODE_OFFLINE_H

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------
//
// TAKE A NODE OFF THE AIR, ON PURPOSE, SO THAT TWO OTHER NODES CAN BE WATCHED ALONE.
//
// WHY THIS EXISTS. A bench with a gateway, a relay and two sensors has four stations talking at
// once: offers re-advertised on a cadence, reports every cycle, a relay flooding everything it
// hears. For a working system that is the point. For UNDERSTANDING ONE EXCHANGE it is noise --
// every log is interleaved with three other conversations, and the one sequence you are trying to
// read is the one you cannot see. So this silences a node, and the air left over is the pair you
// care about.
//
// IT SILENCES TRANSMIT AND LEAVES RECEIVE UP, which is a deliberate choice and not half a job:
//
//   IT IS ENOUGH. A node that cannot transmit makes no reports, re-advertises no offers, answers
//   no request and -- on a relay -- forwards nothing. That is the whole of its contribution to the
//   air. Silencing receive as well would remove nothing further from a log being read somewhere
//   else.
//
//   IT IS SAFER. A node that still HEARS is a node that can still be told things, so this cannot
//   wedge a board that is otherwise healthy. A node that had stopped listening as well could only
//   be recovered at a cable.
//
//   AND IT KEEPS THE DIAGNOSTIC HONEST. The silenced node goes on decoding what it hears and
//   counting it, so its own log still says what was on the air around it. A node that heard nothing
//   would be a node with nothing to say about the very window under examination.
//
// RAM ONLY, AND IT EXPIRES. Both halves matter. RAM only means a reset is always a way back, which
// is the same promise iotdata_node_drop.h makes for the same reason: a test fixture that can
// outlive the test that set it is a fixture that silently poisons the next one (friction P.16).
// Expiry matters because of a trap specific to doing this OVER THE AIR to a duty-cycled node: a
// sensor that stops transmitting stops advertising its receive window, and a gateway holds down
// frames until it hears a station announce one -- so an `online` command would never be delivered.
// THE TIMER IS THE ONLY WAY BACK, which is why the over-air door must demand one and the console
// door need not: at a console there is a cable in your hand.
//
// NOT A CONFIG ROW, DELIBERATELY. Offline is a thing you do for ten minutes while you read a log,
// and a persistent row is a thing you discover six weeks later on a node that has been mute since
// the day somebody was debugging. The cost of the choice is that it does not survive a reboot,
// which is exactly the property wanted.
//
// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

/* 0 means "until cleared or reset", which only the console may ask for -- see the note above. */
#define IOTDATA_NODE_OFFLINE_FOREVER 0u

typedef struct {
    bool on;
    bool forever;
    uint32_t until_ms;   /* meaningful only while `on` and not `forever` */
    uint32_t set_ms;     /* when it was asked for, so a reader can say how long it has been mute */
    uint32_t stat_muted; /* frames this state has kept off the air, which is the evidence that it
                            was in force at all -- a silent node and a node nobody asked to speak
                            look identical in a log otherwise. */
} iotdata_node_offline_t;

static iotdata_node_offline_t _iotdata_node_offline;

/* GO QUIET. `seconds` of 0 is indefinite and the CALLER decides whether that is allowed: this
   function does not know which door it came through. See iotdata_node_offline_set_checked(). */
static inline void iotdata_node_offline_set(const uint32_t seconds, const uint32_t now_ms) {
    _iotdata_node_offline.on = true;
    _iotdata_node_offline.forever = (seconds == IOTDATA_NODE_OFFLINE_FOREVER);
    _iotdata_node_offline.until_ms = now_ms + (seconds * 1000u);
    _iotdata_node_offline.set_ms = now_ms;
}

/* THE OVER-AIR DOOR'S VERSION, which refuses an indefinite mute for the reason the header gives:
   nothing could deliver the command that undid it. Returns false if it refused. */
static inline bool iotdata_node_offline_set_checked(const uint32_t seconds, const uint32_t now_ms) {
    if (seconds == IOTDATA_NODE_OFFLINE_FOREVER)
        return false;
    iotdata_node_offline_set(seconds, now_ms);
    return true;
}

static inline void iotdata_node_offline_clear(void) {
    const uint32_t muted = _iotdata_node_offline.stat_muted; /* the counter outlives the state: it
                                                                answers "was this node ever muted
                                                                during the run", which is a
                                                                question asked after the fact. */
    _iotdata_node_offline = (iotdata_node_offline_t){ 0 };
    _iotdata_node_offline.stat_muted = muted;
}

/* AM I OFF THE AIR -- and this is also where expiry happens, deliberately. There is no tick to
   register and nothing to remember to call: the state lapses the first time anybody asks after its
   deadline, which on a node that transmits is within one cycle. A separate expiry tick would be a
   second thing to wire into three applications and a fourth to forget.
 *
 * COMPARED AS A DIFFERENCE, never as `now > until`: these are tick counts that wrap at 24.855 days
 * and a plain comparison picks the wrong answer across the wrap (friction's tick-zero entry). */
static inline bool iotdata_node_offline(const uint32_t now_ms) {
    if (!_iotdata_node_offline.on)
        return false;
    if (!_iotdata_node_offline.forever && (int32_t)(now_ms - _iotdata_node_offline.until_ms) >= 0) {
        iotdata_node_offline_clear();
        return false;
    }
    return true;
}

/* THE ONE CALL A TRANSMIT PATH MAKES. Separate from the predicate above so that the counter counts
   FRAMES WITHHELD rather than questions asked -- a transmit path that tested the predicate twice
   would otherwise double every figure, and a reader comparing this against a peer's receive count
   would be chasing a discrepancy that was never on the air. */
static inline bool iotdata_node_offline_withholds(const uint32_t now_ms) {
    if (!iotdata_node_offline(now_ms))
        return false;
    _iotdata_node_offline.stat_muted++;
    return true;
}

static inline uint32_t iotdata_node_offline_muted(void) {
    return _iotdata_node_offline.stat_muted;
}

/* One line for an operator: what the state is, how long is left, and what it has cost so far. */
static inline const char *iotdata_node_offline_str(char *const out, const size_t size, const uint32_t now_ms) {
    if (out == NULL || size == 0u)
        return "";
    if (!iotdata_node_offline(now_ms))
        (void)snprintf(out, size, "online%s", (_iotdata_node_offline.stat_muted > 0u) ? " (was muted earlier this run)" : "");
    else if (_iotdata_node_offline.forever)
        (void)snprintf(out, size, "OFFLINE indefinitely, %" PRIu32 "s so far, %" PRIu32 " frame(s) withheld", (now_ms - _iotdata_node_offline.set_ms) / 1000u, _iotdata_node_offline.stat_muted);
    else
        (void)snprintf(out, size, "OFFLINE, %" PRIu32 "s left of %" PRIu32 "s, %" PRIu32 " frame(s) withheld", (_iotdata_node_offline.until_ms - now_ms) / 1000u,
                       (_iotdata_node_offline.until_ms - _iotdata_node_offline.set_ms) / 1000u, _iotdata_node_offline.stat_muted);
    return out;
}

#define IOTDATA_NODE_OFFLINE_HELP "[<seconds> | forever | online]  -- stop transmitting; receive stays up"

#endif
