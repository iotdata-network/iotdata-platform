#ifndef IOTDATA_NODE_CONSOLE_RUNTIME_H
#define IOTDATA_NODE_CONSOLE_RUNTIME_H

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------
//
// iotdata_node_console_runtime.h - the node layer's own counters, on a console. I.28.
//
// THE VERB IS `node stat`, AND THE SPELLING IS NOT A CHOICE. The relay has printed that exact line
// from its own parallel counters since long before this file existed, and every bench habit, every
// `grep` in the system suite and the operator's muscle memory are built on it. A platform verb that
// said the same thing in different words would have made the fleet less uniform, not more -- so
// this says it in the relay's words, and the relay's copy becomes deletable rather than
// contradicted. That deletion is the I.10 reduction this was really for; it is not done here,
// because the relay's line carries mesh fields this one knows nothing about.
//
// WHY A SUBJECT HEADER AND NOT A BUILT-IN. The platform console's built-ins take no node handle --
// `stat` reports the DEVICE (uptime, reset reason, heap) and cannot reach the node layer at all,
// which is exactly what I.28 is about. The counters live in the iotdata_node_t the application
// owns, so the application has to hand it over once, the way it already does for `report`, `conf`
// and `sett`. One attach call and one macro in its console table.
//
// This file may see both iotdata_node_runtime.h and the console's types because it sits ABOVE
// both: it is console glue for a module, like iotdata_node_console_settings.h. Include it after
// iotdata_node_runtime.h -- nothing here includes anything, by this project's unity-build
// convention.
//
// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

/* THE NODE THIS CONSOLE READS. One per image: a console is a place, not a session, and no
   application has two nodes. NULL until the application attaches, and the verb says so plainly
   rather than dereferencing -- a console typed on a half-initialised node is a thing that happens
   while bringing a board up, and it should answer rather than panic. */
static const iotdata_node_t *_iotdata_node_console_runtime_node = NULL;

static inline void iotdata_node_console_runtime_attach(const iotdata_node_t *const n) {
    _iotdata_node_console_runtime_node = n;
}

__attribute__((unused)) static void iotdata_node_console_runtime(const iotdata_node_console_emit_fn emit, __attribute__((unused)) const uint32_t now_ms, const int argc, char **const argv) {
    assert(emit);
    const iotdata_node_t *const n = _iotdata_node_console_runtime_node;
    const char *const sub = (argc >= 2 && argv != NULL && argv[1] != NULL) ? argv[1] : "";

    if (n == NULL) {
        emit("node: nothing attached on this node -- the application has not called iotdata_node_console_runtime_attach()\n");
        return;
    }
    if (argc < 2 || strcmp(sub, "stat") != 0) {
        emit("node: usage -- node stat\n");
        return;
    }
    /* ONE EMIT, ONE LINE, which is this console's rule and not a style preference: a sink that
       reassembles lines cannot be asked to guess where one ended. The buffer is sized for the
       eight numbers at their widest plus a refusal reason, and the formatter truncates rather
       than overruns if a reason is longer than that. */
    iotdata_node_counters_t c;
    iotdata_node_counters(n, &c);
    char line[256];
    if (iotdata_node_counters_str(&c, line, sizeof(line)) < 0)
        emit("node: the counters could not be rendered\n");
    else
        emit("node: %s\n", line);
}

/* Drop this into the application's iotdata_node_console_t array, beside
   IOTDATA_NODE_SETTINGS_CONSOLE_COMMAND -- and call iotdata_node_console_runtime_attach() once at
   init. An application that has its own `node` verb (the relay) keeps its own and omits this. */
#define IOTDATA_NODE_RUNTIME_CONSOLE_COMMAND { "node", iotdata_node_console_runtime, "what this node received, answered, refused and ignored: node stat" }

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#endif
