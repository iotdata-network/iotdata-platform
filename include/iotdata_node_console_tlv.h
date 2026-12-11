#ifndef IOTDATA_NODE_CONSOLE_TLV_H
#define IOTDATA_NODE_CONSOLE_TLV_H

/*
 * THE CONSOLE'S TOP LEVEL IS THE NODE TLV SET, AND EACH WORD HAS ONE OWNER.
 *
 * THE RULE (Matt, 2026-12-10). A node's console verbs at the top level are the node TLVs as they
 * are named over the air -- `vers vari stat recv ctrl conf diag cont sett requ` -- and each one may
 * then do whatever is SPECIFIC to its own module. Some TLVs are only ever packaged and sent, so
 * their verb has exactly one outcome: print the thing (vers, vari, stat). Others own actions, and
 * those actions are the same ones the TLV accepts over the air: conf gets and sets config, sett
 * changes scheduling, cont interacts with content, diag drives the recorder. One vocabulary, two
 * ways in. Nothing here touches the SECOND level -- the subcommands under each verb are a separate
 * pass, deliberately not started.
 *
 * WHAT WAS ACTUALLY WRONG, having enumerated it rather than assumed it: of the ten top-level verbs,
 * eight already conformed. Two did not.
 *
 *   `diag` HAD TWO OWNERS AND NO NODE HAD BOTH. iotdata_node_console_subject.h claims it for the
 *   DIAGNOSTICS report, one verb per TLV, which is what every app on the simple template got. The
 *   relay instead reached the RECORDER (stat/flush/filter/panic/send) because its app_console.h
 *   dispatched the word by hand rather than listing a table entry -- so `diag` on a sensor and
 *   `diag` on a relay were unrelated commands and an operator who learned one was misled by the
 *   other. The platform could not even notice: the two definitions never met in one translation
 *   unit, so there was no redefinition to report until something tried to list both.
 *
 *   `cont`'s ACTIONS LIVED UNDER `content`. The CONTENT report was `cont` and the store's own words
 *   were `content list`, `content fetch` and so on -- the one TLV whose actions did not sit under
 *   its own name. (That spelling is not arbitrary: it mirrors the AIR vocabulary, where the report
 *   is requested as `cont` and the actions are `content-manifest`, `content-advertise`. So the air
 *   has the same split, and whether THOSE should also become `cont-*` is a vocabulary migration
 *   with a `make check` guard watching it -- a separate, deliberate change, not this one.)
 *
 * SO THE WORD IS COMPOSED HERE: bare verb prints that TLV's report, exactly as the other four
 * subject verbs do, and a SUBCOMMAND is that module's own console. The report stays the default
 * because that is what the family already promises and because it is the harmless answer.
 *
 * DISPATCH IS ON argc AND NOT ON THE SUBCOMMAND'S SPELLING. An unrecognised subcommand must reach
 * the module's console so that IT can say what it offers; falling through to a report the operator
 * did not ask for would read as the verb ignoring them.
 */

#include "iotdata_node_console_subject.h"

#include "iotdata_node_console_diagnostics.h"

/*
 * TWO SHIMS, FOR ONE REASON EACH. The console's emit is VARIADIC and printf-checked; a module's is
 * a plain string. They are not interchangeable, and handing a line to a format parameter would be a
 * format-string bug the first time a hex dump or a filename contained a per-cent sign. So each
 * module's emit is pointed at a non-variadic function that forwards through "%s".
 */
static iotdata_node_console_emit_fn _iotdata_node_console_tlv_emit = NULL;
static void _iotdata_node_console_tlv_line(const char *const line) {
    if (_iotdata_node_console_tlv_emit != NULL)
        _iotdata_node_console_tlv_emit("%s", line);
}

static inline void iotdata_node_console_tlv_diag(const iotdata_node_console_emit_fn emit, const uint32_t now_ms, const int argc, char **const argv) {
    if (argc < 2) {
        iotdata_node_subject_console(emit, now_ms, argc, argv);
        return;
    }
    _iotdata_node_console_tlv_emit = emit;
    const iotdata_node_diagnostics_emit_fn was = iotdata_node_diagnostics_emit_set(_iotdata_node_console_tlv_line);
    if (!iotdata_node_diagnostics_console(now_ms, argc, argv))
        emit("diag: %s\n", IOTDATA_NODE_DIAGNOSTICS_CONSOLE_HELP);
    (void)iotdata_node_diagnostics_emit_set(was);
    _iotdata_node_console_tlv_emit = NULL;
}

/*
 * THE MACROS ARE REDEFINED RATHER THAN ADDED TO, so that an app which already writes
 * IOTDATA_NODE_SUBJECT_CONSOLE_COMMANDS gets the composed verbs by including this header and
 * changing nothing else. A separate macro each app had to remember is the failure this codebase has
 * already paid for once -- a console surface that silently does not exist on the node you are
 * standing in front of (see iotdata_node_console.h on `config`). Consistent by default beats
 * consistent by diligence.
 *
 * Each replacement is a STRICT SUPERSET of what it replaces: a bare verb still reaches
 * iotdata_node_subject_console exactly as before, so nothing that worked stops working.
 */
#undef IOTDATA_NODE_DIAGNOSTICS_CONSOLE_COMMAND
#define IOTDATA_NODE_DIAGNOSTICS_CONSOLE_COMMAND { "diag", iotdata_node_console_tlv_diag, "the DIAGNOSTICS report, or the recorder with a subcommand: " IOTDATA_NODE_DIAGNOSTICS_CONSOLE_HELP }

/* `cont` IS NOT COMPOSED HERE, and that is a scoping decision rather than an omission. The relay
   already bridges its content words through the CONTROL vocabulary -- so `cont list` reaches the
   same `content-*` actions the air uses, which is the rule satisfied -- while the platform's own
   content console is a smaller surface (insert, download). Composing it here would couple every app
   that wants `diag` to a store console it may not have. The top-level WORD is what this pass fixes;
   the relay's rename from `content` to `cont` is done at its own table. */

#endif /* IOTDATA_NODE_CONSOLE_TLV_H */
