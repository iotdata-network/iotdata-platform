#ifndef IOTDATA_NODE_CONSOLE_REPORT_H
#define IOTDATA_NODE_CONSOLE_REPORT_H

// ------------------------------------------------------------------------------------------------------------------------
// iotdata_node_console_report.h - the `report` console command: build and emit a subject's report NOW.
// ------------------------------------------------------------------------------------------------------------------------
//
// THE THIRD STIMULUS, AND THE ONLY ONE WITH NO AIR IN FRONT OF IT. A node emits a report for exactly
// two reasons: a REQUEST arrived (ASKED), or a rule in SETTINGS came due (OFFERED). Both of those
// put something on the air BEFORE the builder runs -- a request has to arrive, or a minute has to
// pass -- and that is what made the builder hard to test and harder to diagnose.
//
// WHAT IT COST, which is why this exists (2026-12-02). When a report does not reach the gateway,
// three different failures look identical: the request never arrived, the builder refused, or the
// reply was lost. A node's own counters can tell them apart -- the relay's `node stat` prints
// requests=, reports= and reports_failed= -- but only if you know how many times the builder was
// ASKED, and over the air you do not. A sweep of ten full VERSION requests landed six, and nothing
// could say whether the other four were lost going out, lost coming back, or never built at all.
//
// WITH A LOCAL STIMULUS THE AMBIGUITY IS GONE. The instruction cannot be lost, so reports= is the
// number of reports BUILT and reports_failed= is the number the builder gave up on, both readable
// at the same console that issued the command. Whether the frame then arrives is a separate
// question asked somewhere else, which is the rule in iotdata-testing/README.md: the air is in the
// ACT, never in the ASSERT.
//
// IT IS THE OFFERED PATH AND NOT A SECOND ONE. The callback below is wired to the same report
// function a due rule calls, so what this exercises is what a rule exercises -- and a test built on
// it tests the thing that runs in the field. It does NOT answer the console: the report goes
// wherever this node's reports go, and all the console says is whether it was built and handed over.
//
// AND IT IS AN OPERATOR'S VERB, not a test hook. "Say what you are, now" is a thing a person at a
// bench wants of a node that has just come up, or of one whose last report nobody saw. The cost is
// one frame of air time, decided by whoever typed it.
//
// ------------------------------------------------------------------------------------------------------------------------
//
// WHY A CALLBACK AND NOT A CALL. There are THREE report emitters in this tree and they do not share
// a signature: iotdata_node_report_select() in the runtime takes no clock, the relay's
// node_report_select() takes now_ms because its node layer is its own, and the gateway's takes no
// clock again. A console verb that named one of them would work on one device class and fail to
// compile on the others -- so the app hands over the one function it has, which is the seam this
// layer is supposed to use (see THE PLATFORM SEAM: no node header may test for a platform, and a
// node header asks for a function rather than assuming one).
//
// THAT THE THREE EXIST AT ALL IS A SEPARATE PROBLEM, and a known one -- the same divergence that put
// a cursor bug in all three paging implementations at once. This verb does not fix it; it does make
// the divergence visible at one more point, which is worth recording rather than smoothing over.
//
// WHY THE SUBJECT VOCABULARY IS NOT WRITTEN HERE. iotdata_node_subject_from_name() already resolves
// every subject name, derived off iotdata_node_tlv_name() rather than a list of its own -- so this
// command speaks exactly the words the over-the-air selection speaks, a new TLV is addressable here
// the day it is named there, and there is no second table to fall out of step.

// ------------------------------------------------------------------------------------------------------------------------

/* Build and emit one subject's report, returning whether it was handed to the transport. `now_ms`
   is passed because one of the three emitters wants it; an adapter that does not need it ignores it. */
typedef bool (*iotdata_node_report_console_fn)(uint8_t subject, uint32_t now_ms);

/* ATTACHED RATHER THAN PASSED, which is the pattern iotdata_node_console_settings.h set: a console
   handler's signature is fixed by the console table and carries no context, so whoever owns the
   state hands it over once at init. A node that attaches nothing says so when the verb is typed,
   rather than reporting nothing and looking broken. */
static iotdata_node_report_console_fn _iotdata_node_report_console_emit = NULL;

static inline void iotdata_node_report_console_attach(const iotdata_node_report_console_fn fn) {
    _iotdata_node_report_console_emit = fn;
}

// ------------------------------------------------------------------------------------------------------------------------

/* The subjects a node can report, listed from the PROTOCOL rather than from a string: reportability
   is the TLV's property and not the module's, so a build whose module is absent still names the
   subject -- and `report` on it is then answered by the builder refusing, which is a different and
   more useful answer than the word being unknown. */
static inline void _iotdata_node_report_console_subjects(const iotdata_node_console_emit_fn emit) {
    assert(emit);
    /* ONE EMIT, ONE LINE, and that is a rule of this console and not a style preference. Every
       emit() call is one RECORD: the sink stamps it (`C (20798) ...`) and flushes it, which is what
       makes the output scriptable at all -- so a list built one word per call comes back with a
       tag wedged between every word (`subjects:C (20798)  receiveC (20798)  version...`), which is
       neither readable nor parseable. Compose the whole line here and hand it over once. The
       pattern is iotdata_node_console_settings.h's, with the truncation actually checked. */
    char line[256]; // XXX CONSOLE_LINE_MAX
    size_t at = 0;
    line[0] = '\0';
    for (uint8_t t = 0; t < (uint8_t)IOTDATA_NODE_TLV_SYSTEM_COUNT; t++) {
        if (iotdata_node_tlv_is_reportable(t)) {
            const char *const nm = iotdata_node_subject_name(t);
            if (nm) {
                const int n = snprintf(line + at, sizeof(line) - at, "%s%s", at > 0 ? " " : "", nm);
                if (n < 0 || (size_t)n >= sizeof(line) - at)
                    break;
                at += (size_t)n;
            }
        }
    }
    emit("  subjects: %s\n", line);
}

// ------------------------------------------------------------------------------------------------------------------------

__attribute__((unused)) static void iotdata_node_report_console(const iotdata_node_console_emit_fn emit, const uint32_t now_ms, const int argc, char **const argv) {
    assert(emit);
    if (!_iotdata_node_report_console_emit) {
        emit("report: nothing attached to emit a report on this node\n");
        return;
    }
    if (argc < 2 || !argv[1]) {
        emit("report <subject> -- build and emit that subject's report now, as a due rule would\n");
        _iotdata_node_report_console_subjects(emit);
        return;
    }

    const int subject = iotdata_node_subject_from_name(argv[1]);
    /* A WORD THAT IS NOT A SUBJECT IS REFUSED AND NAMED, and the whole command goes with it. The
       alternative -- reporting something else, or reporting everything -- would answer a different
       question in the affirmative, which is the rule a VERSION key selection follows already. */
    if (subject < 0) {
        emit("report: '%s' is not a subject\n", argv[1]);
        _iotdata_node_report_console_subjects(emit);
        return;
    }
    /* AND A SUBJECT THAT IS NOT REPORTABLE IS A DIFFERENT REFUSAL, said differently, because a typo
       and a category error are not the same mistake and one message for both would read alike.
       WHICH SUBJECTS THOSE ARE, measured on the bench rather than assumed: the non-type subjects,
       NODE (0x40) and MESH (0x41). They are real -- both bear ACTIONS, which is why they exist --
       but nothing OFFERS them, so `report mesh` lands here. (An earlier draft of this comment said
       CONTROL and REQUEST, and that was wrong: both ARE reportable, their reports being the
       capability inventories of what this node may be asked and told. iotdata_node.h says so.)
       Note the other half cannot reach here at all: iotdata_node_subject_from_name() resolves only
       over names, so DISCRIMINATOR -- a type nothing selects by word -- is refused above as not a
       subject, which is the honest answer for a word that addresses nothing. */
    if (!iotdata_node_tlv_is_reportable((uint8_t)subject)) {
        emit("report: %s is a subject but is not reportable -- nothing offers it unasked\n", argv[1]);
        _iotdata_node_report_console_subjects(emit);
        return;
    }
    /* NO SELECTION, DELIBERATELY, AND ONLY FOR NOW. Every emitter takes one, and the narrowing is
       worth stimulating too -- `report version serial` would exercise the key window a scoped rule
       applies, without waiting out a period to watch it. What that needs is a parser for each
       subject's selection grammar ([key...] for VERSION, [scope][key...] for STATUS,
       [scope][id:u16]* for CONFIG), and that grammar already exists once, in the ARG_* kinds in
       iotdata_node_control.h. Reaching it from here is a pass of its own: writing a second parser
       here is exactly how two vocabularies come to disagree. */
    const bool sent = _iotdata_node_report_console_emit((uint8_t)subject, now_ms);
    /* WHAT THIS LINE CLAIMS AND DOES NOT. It says the builder ran and the frame was handed to the
       transport. It does not say anybody heard it -- nothing on this node can know that -- so it is
       worded as the handover it is, and the counters are named because that is where the next
       question gets answered. */
    const char *const nm = iotdata_node_subject_name((uint8_t)subject);
    if (sent)
        emit("report %s: built and handed to the transport\n", nm ? nm : "?");
    else
        emit("report %s: NOT SENT -- the builder refused or it did not fit (see `node stat`: reports_failed)\n", nm ? nm : "?");
}

// ------------------------------------------------------------------------------------------------------------------------

/* Registered by the app the way `conf` and `sett` are, so a node that wants the verb adds one line
   to its console table and one attach call, and a node that does not carries none of it.

   AND NAMED THE WAY THEY ARE, which took a correction (2026-12-02): the family is FILE
   `console_<x>.h` but SYMBOLS `<x>_console` -- `iotdata_node_settings_console` /
   `IOTDATA_NODE_SETTINGS_CONSOLE_COMMAND`, and the same for config and diagnostics. This file first
   shipped as `console_report` in both halves, a convention of one, and it had no include guard
   either -- which nothing caught because the platform umbrella includes it exactly once, and that
   umbrella is itself guarded. A second include anywhere would have redefined a static function and
   a typedef. Both fixed; the FILE and the GUARD keep the `console_report` spelling, which is what
   the siblings do. */
#define IOTDATA_NODE_REPORT_CONSOLE_COMMAND { "report", iotdata_node_report_console, "build and emit a subject's report now: report [<subject>]" }

// ------------------------------------------------------------------------------------------------------------------------

#endif
