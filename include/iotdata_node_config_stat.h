#ifndef IOTDATA_NODE_CONFIG_STAT_H
#define IOTDATA_NODE_CONFIG_STAT_H

// -----------------------------------------------------------------------------------------------------------------------------------------
// iotdata_node_config_stat.h - CONFIG rows for reporting a node's own statistics.
//
// FOUR GROUPS, AND EACH IS ONE ROW. Split along two axes that really are independent -- WHERE the
// numbers go (shown locally, or published somewhere), and WHICH numbers they are:
//
//     IOTDATA_NODE_CONFIG_ENTRIES_STAT_DISPLAY(X)       show the node's own execution stats, and how often
//     IOTDATA_NODE_CONFIG_ENTRIES_STAT_PUBLISH(X)       publish them, and how often
//     IOTDATA_NODE_CONFIG_ENTRIES_STAT_PUBLISH_MQTT(X)  ...when the publish path is MQTT: where to
//     IOTDATA_NODE_CONFIG_ENTRIES_STAT_DISPLAY_NETW(X)  show the stations this node knows of, and how often
//
// The groups exist because the capabilities are genuinely separable. Everything with a log can
// display; only a node with a transport can publish; only one whose transport is MQTT needs a
// topic; only one that meshes has a table to show. A sensor takes DISPLAY alone. A gateway takes
// all four. Nothing composes a row it will never read, which is what keeps a CONFIG report a
// description of the node rather than of the family it belongs to.
//
// AN INTERVAL OF ZERO IS OFF, which is why "whether" needs no row of its own. That was the obvious
// way to make this verbose -- an enable beside each interval, two rows per group, eight in total,
// and two ways for an operator to turn one thing off that can then disagree. Zero already means
// "never" for a report schedule and "unbounded" for a recorder bound; it means "never" here too.
//
// SECONDS, everywhere, because these are human-scale cadences -- a person deciding how often they
// want to look at something. Nothing here is in a scheduler's milliseconds.
//
//     #include "iotdata_node_config.h"            // the types
//     #include "iotdata_node_config_stat.h"       // the row blocks
//     #define IOTDATA_NODE_CONFIG_ENTRIES(X)
//         X(...this app's own...)
//         IOTDATA_NODE_CONFIG_ENTRIES_STAT_DISPLAY(X)
//         IOTDATA_NODE_CONFIG_ENTRIES_STAT_PUBLISH(X)
//     #include "iotdata_node_config.h"            // expand
//
// 0x0C0-0x0CF, one realm for all four groups. A realm holds sixteen and this uses four, so there is
// no reason to spend three more realms on making the grouping visible in the numbering -- the
// mesh header already establishes that a row's id says where it was ISSUED, not which group holds
// it today.
// -----------------------------------------------------------------------------------------------------------------------------------------

#ifndef IOTDATA_NODE_CONFIG_STAT_INTERVAL_S
#define IOTDATA_NODE_CONFIG_STAT_INTERVAL_S 300u
#endif
#ifndef IOTDATA_NODE_CONFIG_STAT_DISPLAY_INTERVAL_S
#define IOTDATA_NODE_CONFIG_STAT_DISPLAY_INTERVAL_S IOTDATA_NODE_CONFIG_STAT_INTERVAL_S
#endif
#ifndef IOTDATA_NODE_CONFIG_STAT_PUBLISH_INTERVAL_S
#define IOTDATA_NODE_CONFIG_STAT_PUBLISH_INTERVAL_S IOTDATA_NODE_CONFIG_STAT_INTERVAL_S
#endif
#ifndef IOTDATA_NODE_CONFIG_STAT_DISPLAY_NETW_INTERVAL_S
#define IOTDATA_NODE_CONFIG_STAT_DISPLAY_NETW_INTERVAL_S IOTDATA_NODE_CONFIG_STAT_INTERVAL_S
#endif
#ifndef IOTDATA_NODE_CONFIG_STAT_PUBLISH_NETW_INTERVAL_S
#define IOTDATA_NODE_CONFIG_STAT_PUBLISH_NETW_INTERVAL_S 900u
#endif
#ifndef IOTDATA_NODE_CONFIG_STAT_PUBLISH_MQTT_TOPIC
#define IOTDATA_NODE_CONFIG_STAT_PUBLISH_MQTT_TOPIC "iotdata/stats"
#endif
#ifndef IOTDATA_NODE_CONFIG_STAT_PUBLISH_MQTT_TOPIC_MAX
#define IOTDATA_NODE_CONFIG_STAT_PUBLISH_MQTT_TOPIC_MAX 63
#endif

// -----------------------------------------------------------------------------------------------------------------------------------------

#ifndef IOTDATA_NODE_CONFIG_STAT_INTERVAL_S_MAX
#define IOTDATA_NODE_CONFIG_STAT_INTERVAL_S_MAX 3600
#endif

// -----------------------------------------------------------------------------------------------------------------------------------------

#ifndef IOTDATA_NODE_CONFIG_STAT_NOTIFY
static inline bool iotdata_node_config_stat_changed(__attribute__((unused)) const iotdata_node_config_row_t *const row, __attribute__((unused)) const iotdata_node_config_value_t *const was,
                                                    __attribute__((unused)) const iotdata_node_config_info_t *const info) {
    return false;
}
#define IOTDATA_NODE_CONFIG_STAT_NOTIFY iotdata_node_config_stat_changed
#endif

// -----------------------------------------------------------------------------------------------------------------------------------------

#define IOTDATA_NODE_CFGID_STAT_DISPLAY_INTERVAL_S        0x50
#define IOTDATA_NODE_CFGID_STAT_PUBLISH_INTERVAL_S        0x51
#define IOTDATA_NODE_CFGID_STAT_PUBLISH_MQTT_TOPIC_PREFIX 0x52
#define IOTDATA_NODE_CFGID_STAT_DISPLAY_NETW_INTERVAL_S   0x53
#define IOTDATA_NODE_CFGID_STAT_PUBLISH_NETW_INTERVAL_S   0x54

/* Anything with somewhere to write a line. */
#define IOTDATA_NODE_CONFIG_ENTRIES_STAT_DISPLAY(X) \
    X(STAT_DISPLAY_INTERVAL_S, IOTDATA_NODE_CFGID_STAT_DISPLAY_INTERVAL_S, U16, 0, IOTDATA_NODE_CONFIG_STAT_INTERVAL_S_MAX, IOTDATA_NODE_CONFIG_STAT_DISPLAY_INTERVAL_S, IOTDATA_NODE_CONFIG_FLAG_NONE, NULL, IOTDATA_NODE_CONFIG_STAT_NOTIFY, \
      "how often to show this node's own counters, in seconds (0 = never)")
/* Anything with a transport to send them over. */
#define IOTDATA_NODE_CONFIG_ENTRIES_STAT_PUBLISH(X) \
    X(STAT_PUBLISH_INTERVAL_S, IOTDATA_NODE_CFGID_STAT_PUBLISH_INTERVAL_S, U16, 0, IOTDATA_NODE_CONFIG_STAT_INTERVAL_S_MAX, IOTDATA_NODE_CONFIG_STAT_PUBLISH_INTERVAL_S, IOTDATA_NODE_CONFIG_FLAG_NONE, NULL, IOTDATA_NODE_CONFIG_STAT_NOTIFY, \
      "how often to publish this node's own counters, in seconds (0 = never)")
/* ...when that transport is MQTT. Separate from PUBLISH because the cadence is a decision about
   how much you want to know and the topic is a decision about a broker's namespace; a node that
   publishes over something else keeps the first and has no use for the second. */
#define IOTDATA_NODE_CONFIG_ENTRIES_STAT_PUBLISH_MQTT(X) \
    X(STAT_PUBLISH_MQTT_TOPIC_PREFIX, IOTDATA_NODE_CFGID_STAT_PUBLISH_MQTT_TOPIC_PREFIX, STRING, 1, IOTDATA_NODE_CONFIG_STAT_PUBLISH_MQTT_TOPIC_MAX, IOTDATA_NODE_CONFIG_STAT_PUBLISH_MQTT_TOPIC, IOTDATA_NODE_CONFIG_FLAG_NONE, NULL, \
      IOTDATA_NODE_CONFIG_STAT_NOTIFY, "the topic the counters are published under")
/* Only a node with a table of other stations to show. NETW rather than MESH because the table also
 * carries plain sensors that never mesh -- it is the network as this node sees it, not the tree.
 *
 * WHAT THAT TABLE IS differs by what the node can know, and the row does not try to hide it. A
 * gateway merges everything into one view, because neighbour reports hand it everyone else's
 * receptions as well as its own. A relay has no such source: it knows its own beacon peers and its
 * own receptions, and nothing of the far side of the tree, so it shows those two separately. Both
 * are "the network from here"; one is simply a smaller answer. */
#define IOTDATA_NODE_CONFIG_ENTRIES_STAT_DISPLAY_NETW(X) \
    X(STAT_DISPLAY_NETW_INTERVAL_S, IOTDATA_NODE_CFGID_STAT_DISPLAY_NETW_INTERVAL_S, U16, 0, IOTDATA_NODE_CONFIG_STAT_INTERVAL_S_MAX, IOTDATA_NODE_CONFIG_STAT_DISPLAY_NETW_INTERVAL_S, IOTDATA_NODE_CONFIG_FLAG_NONE, NULL, \
      IOTDATA_NODE_CONFIG_STAT_NOTIFY, "how often to show the stations this node knows about, in seconds (0 = never)")
/* Only a node that can both hold that table and send it somewhere. Separate from the display for
   the same reason PUBLISH is separate from DISPLAY above: one is for watching, one is for keeping. */
#define IOTDATA_NODE_CONFIG_ENTRIES_STAT_PUBLISH_NETW(X) \
    X(STAT_PUBLISH_NETW_INTERVAL_S, IOTDATA_NODE_CFGID_STAT_PUBLISH_NETW_INTERVAL_S, U16, 0, IOTDATA_NODE_CONFIG_STAT_INTERVAL_S_MAX, IOTDATA_NODE_CONFIG_STAT_PUBLISH_NETW_INTERVAL_S, IOTDATA_NODE_CONFIG_FLAG_NONE, NULL, \
      IOTDATA_NODE_CONFIG_STAT_NOTIFY, "how often to publish the network table, in seconds (0 = never)")

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#endif /* IOTDATA_NODE_CONFIG_STAT_H */
